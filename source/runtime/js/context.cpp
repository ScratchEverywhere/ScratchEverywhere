#include <js/context.hpp>

#include <quickjs.h>

#include <type_traits>

namespace js {

struct ContextImpl {
    JSRuntime *rt = nullptr;
    JSContext *ctx = nullptr;
    ContextLimits limits;
    std::chrono::steady_clock::time_point deadline;
    std::vector<NativeFn> natives;

    void armWatchdog() {
        deadline = std::chrono::steady_clock::now() + limits.maxRunTime;
        JS_UpdateStackTop(rt);
    }
};

static int interruptHandler(JSContext *, void *opaque) {
    auto *impl = static_cast<ContextImpl *>(opaque);
    return std::chrono::steady_clock::now() > impl->deadline ? 1 : 0;
}

static JSModuleDef *moduleLoader(JSContext *ctx, const char *name, void *) {
    JSValue global = JS_GetGlobalObject(ctx);
    JSValue host = JS_GetPropertyStr(ctx, global, "__se");
    JSValue fn = JS_GetPropertyStr(ctx, host, "moduleSource");
    JSModuleDef *module = nullptr;
    if (JS_IsFunction(ctx, fn)) {
        JSValue arg = JS_NewString(ctx, name);
        JSValue source = JS_Call(ctx, fn, host, 1, &arg);
        JS_FreeValue(ctx, arg);
        if (JS_IsString(source)) {
            size_t length = 0;
            const char *text = JS_ToCStringLen(ctx, &length, source);
            JSValue compiled = JS_Eval(ctx, text, length, name, JS_EVAL_TYPE_MODULE | JS_EVAL_FLAG_COMPILE_ONLY);
            JS_FreeCString(ctx, text);
            if (!JS_IsException(compiled)) {
                module = static_cast<JSModuleDef *>(JS_VALUE_GET_PTR(compiled));
                JS_FreeValue(ctx, compiled);
            }
        } else if (!JS_IsException(source)) {
            JS_ThrowReferenceError(ctx, "could not load module '%s'", name);
        }
        JS_FreeValue(ctx, source);
    } else {
        JS_ThrowReferenceError(ctx, "could not load module '%s'", name);
    }
    JS_FreeValue(ctx, fn);
    JS_FreeValue(ctx, host);
    JS_FreeValue(ctx, global);
    return module;
}

static std::string describeException(JSContext *ctx) {
    JSValue exc = JS_GetException(ctx);
    std::string out;

    const char *msg = JS_ToCString(ctx, exc);
    out = msg ? msg : "unknown error";
    if (msg) JS_FreeCString(ctx, msg);

    if (JS_IsObject(exc)) {
        JSValue stack = JS_GetPropertyStr(ctx, exc, "stack");
        if (!JS_IsUndefined(stack)) {
            const char *s = JS_ToCString(ctx, stack);
            if (s && *s) out += "\n" + std::string(s);
            if (s) JS_FreeCString(ctx, s);
        }
        JS_FreeValue(ctx, stack);
    }
    JS_FreeValue(ctx, exc);
    return out;
}

static JSValue toJs(JSContext *ctx, const Scalar &value) {
    return std::visit(
        [ctx](const auto &v) -> JSValue {
            using T = std::decay_t<decltype(v)>;
            if constexpr (std::is_same_v<T, std::monostate>) return JS_UNDEFINED;
            else if constexpr (std::is_same_v<T, bool>) return JS_NewBool(ctx, v);
            else if constexpr (std::is_same_v<T, double>) return JS_NewFloat64(ctx, v);
            else if constexpr (std::is_same_v<T, Bytes>) return JS_NewArrayBufferCopy(ctx, v.data.data(), v.data.size());
            else return JS_NewStringLen(ctx, v.data(), v.size());
        },
        value);
}

static JSValue toJs(JSContext *ctx, const Arg &arg) {
    if (const auto *object = std::get_if<ObjectArg>(&arg)) {
        JSValue out = JS_NewObject(ctx);
        for (const auto &[key, value] : *object)
            JS_SetPropertyStr(ctx, out, key.c_str(), toJs(ctx, value));
        return out;
    }
    return std::visit(
        [ctx](const auto &v) -> JSValue {
            using T = std::decay_t<decltype(v)>;
            if constexpr (std::is_same_v<T, ObjectArg>) return JS_UNDEFINED;
            else if constexpr (std::is_same_v<T, std::monostate>) return JS_UNDEFINED;
            else if constexpr (std::is_same_v<T, bool>) return JS_NewBool(ctx, v);
            else if constexpr (std::is_same_v<T, double>) return JS_NewFloat64(ctx, v);
            else if constexpr (std::is_same_v<T, Bytes>) return JS_NewArrayBufferCopy(ctx, v.data.data(), v.data.size());
            else return JS_NewStringLen(ctx, v.data(), v.size());
        },
        arg);
}

static Scalar fromJs(JSContext *ctx, JSValueConst value) {
    if (JS_IsUndefined(value) || JS_IsNull(value)) return std::monostate{};
    if (JS_IsBool(value)) return static_cast<bool>(JS_ToBool(ctx, value));
    if (JS_IsNumber(value)) {
        double d = 0;
        JS_ToFloat64(ctx, &d, value);
        return d;
    }
    if (JS_IsObject(value)) {
        size_t size = 0;
        uint8_t *bytes = JS_IsArrayBuffer(value) ? JS_GetArrayBuffer(ctx, &size, value) : JS_GetUint8Array(ctx, &size, value);
        if (bytes || size == 0) {
            JSValue ignored = JS_GetException(ctx); // a failed probe above leaves a TypeError pending
            JS_FreeValue(ctx, ignored);
            if (bytes) return Bytes{std::vector<uint8_t>(bytes, bytes + size)};
        }
    }
    size_t len = 0;
    const char *s = JS_ToCStringLen(ctx, &len, value);
    if (!s) {
        JSValue ignored = JS_GetException(ctx);
        JS_FreeValue(ctx, ignored);
        return std::string();
    }
    std::string out(s, len);
    JS_FreeCString(ctx, s);
    return out;
}

static JSValue nativeTrampoline(JSContext *ctx, JSValueConst, int argc, JSValueConst *argv, int, JSValueConst *data) {
    int32_t index = 0;
    JS_ToInt32(ctx, &index, data[0]);
    void *opaque = JS_GetContextOpaque(ctx);
    auto *impl = static_cast<ContextImpl *>(opaque);

    std::vector<Scalar> args;
    args.reserve(argc);
    for (int i = 0; i < argc; i++)
        args.push_back(fromJs(ctx, argv[i]));
    const auto started = std::chrono::steady_clock::now();
    Scalar result = impl->natives[index](args);
    impl->deadline += std::chrono::steady_clock::now() - started;
    return toJs(ctx, result);
}

Context::Context(const ContextLimits &limits) : impl(new ContextImpl()) {
    impl->limits = limits;
    impl->rt = JS_NewRuntime();
    JS_SetMemoryLimit(impl->rt, limits.memoryBytes);
    JS_SetMaxStackSize(impl->rt, limits.stackBytes);
    impl->ctx = JS_NewContext(impl->rt);
    JS_SetContextOpaque(impl->ctx, impl);
    JS_SetInterruptHandler(impl->rt, interruptHandler, impl);
    JS_SetModuleLoaderFunc(impl->rt, nullptr, moduleLoader, impl);
}

Context::~Context() {
    if (impl->ctx) JS_FreeContext(impl->ctx);
    if (impl->rt) JS_FreeRuntime(impl->rt);
    delete impl;
}

nonstd::expected<std::string, std::string> Context::eval(const std::string &source, const std::string &filename) {
    impl->armWatchdog();
    JSValue result = JS_Eval(impl->ctx, source.c_str(), source.size(), filename.c_str(), JS_EVAL_TYPE_GLOBAL);
    if (JS_IsException(result)) return nonstd::make_unexpected(describeException(impl->ctx));

    std::string out;
    const char *s = JS_ToCString(impl->ctx, result);
    if (s) {
        out = s;
        JS_FreeCString(impl->ctx, s);
    }
    JS_FreeValue(impl->ctx, result);
    return out;
}

void Context::defineNative(const std::string &path, NativeFn fn) {
    JSContext *ctx = impl->ctx;
    const int32_t index = static_cast<int32_t>(impl->natives.size());
    impl->natives.push_back(std::move(fn));

    JSValue parent = JS_GetGlobalObject(ctx);
    size_t start = 0;
    for (;;) {
        size_t dot = path.find('.', start);
        std::string part = path.substr(start, dot == std::string::npos ? std::string::npos : dot - start);
        if (dot == std::string::npos) {
            JSValue data = JS_NewInt32(ctx, index);
            JSValue function = JS_NewCFunctionData(ctx, nativeTrampoline, 0, 0, 1, &data);
            JS_FreeValue(ctx, data);
            JS_SetPropertyStr(ctx, parent, part.c_str(), function);
            break;
        }
        JSValue child = JS_GetPropertyStr(ctx, parent, part.c_str());
        if (!JS_IsObject(child)) {
            JS_FreeValue(ctx, child);
            child = JS_NewObject(ctx);
            JS_SetPropertyStr(ctx, parent, part.c_str(), JS_DupValue(ctx, child));
        }
        JS_FreeValue(ctx, parent);
        parent = child;
        start = dot + 1;
    }
    JS_FreeValue(ctx, parent);
}

nonstd::expected<Scalar, std::string> Context::call(const std::string &path, const std::vector<Arg> &args) {
    JSContext *ctx = impl->ctx;

    JSValue parent = JS_UNDEFINED;
    JSValue function = JS_GetGlobalObject(ctx);
    size_t start = 0;
    for (;;) {
        size_t dot = path.find('.', start);
        std::string part = path.substr(start, dot == std::string::npos ? std::string::npos : dot - start);
        JSValue next = JS_GetPropertyStr(ctx, function, part.c_str());
        JS_FreeValue(ctx, parent);
        parent = function;
        function = next;
        if (dot == std::string::npos) break;
        start = dot + 1;
    }

    if (!JS_IsFunction(ctx, function)) {
        JS_FreeValue(ctx, function);
        JS_FreeValue(ctx, parent);
        return nonstd::make_unexpected("'" + path + "' is not a function");
    }

    std::vector<JSValue> jsArgs;
    jsArgs.reserve(args.size());
    for (const Arg &arg : args)
        jsArgs.push_back(toJs(ctx, arg));

    impl->armWatchdog();
    JSValue result = JS_Call(ctx, function, parent, static_cast<int>(jsArgs.size()), jsArgs.data());
    for (JSValue v : jsArgs)
        JS_FreeValue(ctx, v);
    JS_FreeValue(ctx, function);
    JS_FreeValue(ctx, parent);

    if (JS_IsException(result)) return nonstd::make_unexpected(describeException(ctx));

    if (JS_PromiseState(ctx, result) >= 0) {
        (void)runPendingJobs();
        const auto state = JS_PromiseState(ctx, result);
        if (state == JS_PROMISE_PENDING) {
            JS_FreeValue(ctx, result);
            return nonstd::make_unexpected("'" + path + "' returned a promise that has not settled (async functions are not supported yet)");
        }
        JSValue settled = JS_PromiseResult(ctx, result);
        JS_FreeValue(ctx, result);
        if (state == JS_PROMISE_REJECTED) {
            JS_Throw(ctx, settled);
            return nonstd::make_unexpected(describeException(ctx));
        }
        result = settled;
    }

    Scalar out = fromJs(ctx, result);
    JS_FreeValue(ctx, result);
    return out;
}

nonstd::expected<int, std::string> Context::runPendingJobs() {
    int count = 0;
    for (;;) {
        impl->armWatchdog();
        JSContext *jobCtx = nullptr;
        int r = JS_ExecutePendingJob(impl->rt, &jobCtx);
        if (r == 0) return count;
        if (r < 0) return nonstd::make_unexpected(describeException(jobCtx ? jobCtx : impl->ctx));
        count++;
    }
}

size_t Context::memoryUsed() const {
    JSMemoryUsage usage;
    JS_ComputeMemoryUsage(impl->rt, &usage);
    return static_cast<size_t>(usage.memory_used_size);
}

} // namespace js
