#include "jit_runtime.hpp"
#include "lir.hpp"

#ifdef SE_JIT

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <emscripten.h>
#include <unordered_map>
#include <vector>

// clang-format off
EM_JS(int, se_wasm_jit_init, (int stubIndex), {
    if (Module.seJit) return 1;
    if (typeof WebAssembly === 'undefined' || typeof wasmTable === 'undefined' || typeof wasmMemory === 'undefined') return 0;
    Module.seJit = {stub: wasmTable.get(stubIndex), pending: 0, failed: 0, installed: 0, generation: []};
    return 1;
});

EM_JS(int, se_wasm_jit_new_slot, (), {
    const jit = Module.seJit;
    const before = wasmTable.length;
    wasmTable.grow(1, jit.stub);
    return before;
});

EM_JS(void, se_wasm_jit_reset_slot, (int slot), {
    const jit = Module.seJit;
    jit.generation[slot] = -1;
    wasmTable.set(slot, jit.stub);
});

EM_JS(void, se_wasm_jit_compile, (int slot, const uint8_t *bytes, int length, int generation), {
    const jit = Module.seJit;
    const copy = HEAPU8.slice(bytes, bytes + length);
    jit.generation[slot] = generation;
    try {
    	// try to compile synchronously
        const instance = new WebAssembly.Instance(new WebAssembly.Module(copy), {env: {memory: wasmMemory, table: wasmTable}});
        wasmTable.set(slot, instance.exports.f);
        jit.installed++;
        return;
    } catch (error) {}
    jit.pending++;
    WebAssembly.instantiate(copy, {env: {memory: wasmMemory, table: wasmTable}}).then(function(result) {
        jit.pending--;
        if (jit.generation[slot] !== generation) return;
        wasmTable.set(slot, result.instance.exports.f);
        jit.installed++;
    }).catch(function(error) {
        jit.pending--;
        jit.failed++;
        if (jit.failed <= 3) console.warn('wasm jit module rejected', error);
    });
});
// clang-format on

namespace BytecodeJitLir {

namespace {

enum : uint8_t {
    OP_UNREACHABLE = 0x00,
    OP_BLOCK = 0x02,
    OP_LOOP = 0x03,
    OP_IF = 0x04,
    OP_ELSE = 0x05,
    OP_END = 0x0b,
    OP_BR = 0x0c,
    OP_BR_IF = 0x0d,
    OP_BR_TABLE = 0x0e,
    OP_RETURN = 0x0f,
    OP_CALL_INDIRECT = 0x11,
    OP_DROP = 0x1a,
    OP_SELECT = 0x1b,
    OP_LOCAL_GET = 0x20,
    OP_LOCAL_SET = 0x21,
    OP_LOCAL_TEE = 0x22,
    OP_I32_LOAD = 0x28,
    OP_F64_LOAD = 0x2b,
    OP_I32_LOAD8_U = 0x2d,
    OP_I32_LOAD16_U = 0x2f,
    OP_I32_STORE = 0x36,
    OP_F64_STORE = 0x39,
    OP_I32_STORE8 = 0x3a,
    OP_I32_STORE16 = 0x3b,
    OP_I32_CONST = 0x41,
    OP_I64_CONST = 0x42,
    OP_F64_CONST = 0x44,
    OP_I32_EQZ = 0x45,
    OP_I32_EQ = 0x46,
    OP_I32_NE = 0x47,
    OP_I32_LT_S = 0x48,
    OP_I32_LT_U = 0x49,
    OP_I32_GT_S = 0x4a,
    OP_I32_GT_U = 0x4b,
    OP_I32_LE_S = 0x4c,
    OP_I32_LE_U = 0x4d,
    OP_I32_GE_S = 0x4e,
    OP_I32_GE_U = 0x4f,
    OP_I64_NE = 0x52,
    OP_F64_EQ = 0x61,
    OP_F64_NE = 0x62,
    OP_F64_LT = 0x63,
    OP_F64_GT = 0x64,
    OP_F64_LE = 0x65,
    OP_F64_GE = 0x66,
    OP_I32_ADD = 0x6a,
    OP_I32_SUB = 0x6b,
    OP_I32_MUL = 0x6c,
    OP_I32_DIV_S = 0x6d,
    OP_I32_REM_S = 0x6f,
    OP_I32_AND = 0x71,
    OP_I32_OR = 0x72,
    OP_I32_XOR = 0x73,
    OP_I32_SHL = 0x74,
    OP_I32_SHR_S = 0x75,
    OP_I32_SHR_U = 0x76,
    OP_I64_MUL = 0x7e,
    OP_I64_SHR_U = 0x88,
    OP_I32_WRAP_I64 = 0xa7,
    OP_F64_CONVERT_I32_S = 0xb7,
    OP_I64_EXTEND_I32_S = 0xac,
    OP_I64_EXTEND_I32_U = 0xad,
    OP_F64_ABS = 0x99,
    OP_F64_SQRT = 0x9f,
    OP_F64_ADD = 0xa0,
    OP_F64_SUB = 0xa1,
    OP_F64_MUL = 0xa2,
    OP_F64_DIV = 0xa3,
    OP_PREFIX_FC = 0xfc,
    TYPE_I32 = 0x7f,
    TYPE_I64 = 0x7e,
    TYPE_F64 = 0x7c,
};

constexpr uint8_t SAT_TRUNC_F64_S = 0x02;

constexpr uint32_t LOCAL_CONTEXT = 0, LOCAL_ARGUMENT = 1;
constexpr uint32_t LOCAL_R0 = 2;
constexpr uint32_t LOCAL_S2 = 8;
constexpr uint32_t LOCAL_PC = 14, LOCAL_FLAG_Z = 15, LOCAL_FLAG_O = 16, LOCAL_FLAG_L = 17;
constexpr uint32_t LOCAL_T0 = 18, LOCAL_T1 = 19, LOCAL_T2 = 20;
constexpr uint32_t LOCAL_WIDE0 = 21, LOCAL_WIDE1 = 22;
constexpr uint32_t LOCAL_F0 = 23;
constexpr uint32_t I32_LOCAL_COUNT = 19;

struct Bytes {
    std::vector<uint8_t> data;
    void u8(uint8_t v) { data.push_back(v); }
    void u32(uint32_t v) {
        do {
            uint8_t byte = v & 0x7f;
            v >>= 7;
            if (v != 0) byte |= 0x80;
            data.push_back(byte);
        } while (v != 0);
    }
    void s32(int32_t v) {
        bool more = true;
        while (more) {
            uint8_t byte = v & 0x7f;
            v >>= 7;
            if ((v == 0 && (byte & 0x40) == 0) || (v == -1 && (byte & 0x40) != 0)) more = false;
            else byte |= 0x80;
            data.push_back(byte);
        }
    }
    void s64(int64_t v) {
        bool more = true;
        while (more) {
            uint8_t byte = v & 0x7f;
            v >>= 7;
            if ((v == 0 && (byte & 0x40) == 0) || (v == -1 && (byte & 0x40) != 0)) more = false;
            else byte |= 0x80;
            data.push_back(byte);
        }
    }
    void f64(double v) {
        uint8_t raw[8];
        std::memcpy(raw, &v, 8);
        data.insert(data.end(), raw, raw + 8);
    }
    void append(const Bytes &other) { data.insert(data.end(), other.data.begin(), other.data.end()); }
    void name(const char *text) {
        const size_t length = std::strlen(text);
        u32(static_cast<uint32_t>(length));
        data.insert(data.end(), text, text + length);
    }
    void section(uint8_t id, const Bytes &body) {
        u8(id);
        u32(static_cast<uint32_t>(body.data.size()));
        append(body);
    }
};

struct Slots {
    std::vector<int> free;
    int generation = 0;
};

Slots &slots() {
    static Slots instance;
    return instance;
}

bool &jsReady() {
    static bool ready = se_wasm_jit_init(static_cast<int>(reinterpret_cast<uintptr_t>(&BytecodeJitInternal::Runtime::jitDeclineEntry))) != 0;
    return ready;
}

class Translator {
  public:
    explicit Translator(Builder &b) : b_(b) {}

    bool run(Bytes &module) {
        collect();
        if (failed_) return false;
        const size_t blockCount = blocks_ + 1;
        floatCount_ = 0;
        for (const Instr &i : b_.code)
            if (i.kind == Kind::Enter) floatCount_ = i.counts[2];
        if (floatCount_ <= 0 || floatCount_ > 200) return false;
        wideF_ = LOCAL_F0 + static_cast<uint32_t>(floatCount_);

        Bytes &c = code_;
        c.u8(OP_LOOP);
        c.u8(0x40);
        for (size_t k = 0; k < blockCount; k++) {
            c.u8(OP_BLOCK);
            c.u8(0x40);
        }
        c.u8(OP_LOCAL_GET);
        c.u32(LOCAL_PC);
        c.u8(OP_BR_TABLE);
        c.u32(static_cast<uint32_t>(blockCount));
        for (size_t k = 0; k < blockCount; k++)
            c.u32(static_cast<uint32_t>(k));
        c.u32(static_cast<uint32_t>(blockCount - 1));
        c.u8(OP_END);

        current_ = 0;
        total_ = blockCount;
        for (const Instr &i : b_.code) {
            if (failed_) return false;
            emit(i);
        }
        if (failed_) return false;
        c.u8(OP_UNREACHABLE);
        c.u8(OP_END);
        c.u8(OP_UNREACHABLE);
        c.u8(OP_END);
        assemble(module);
        return true;
    }

  private:
    Builder &b_;
    Bytes code_;
    std::vector<Sig> types_;
    std::unordered_map<const Label *, size_t> labelBlock_;
    std::unordered_map<const Jump *, const Label *> targets_;
    size_t blocks_ = 0;
    size_t current_ = 0;
    size_t total_ = 0;
    int floatCount_ = 0;
    uint32_t wideF_ = 0;
    int nesting_ = 0;
    bool failed_ = false;
    bool floatFlags_ = false;

    void fail(const char *why) {
        failed_ = true;
    }

    void collect() {
        for (const Instr &i : b_.code) {
            if (i.kind == Kind::SetLabel) targets_[i.jump] = i.label;
            if (i.kind == Kind::LabelOp) {
                labelBlock_[i.label] = ++blocks_;
                i.label->real = reinterpret_cast<void *>(blocks_);
            }
        }
    }

    uint32_t floatLocal(Opnd o) {
        if (o < FR0 || o >= FR0 + floatCount_) {
            fail("bad float register");
            return LOCAL_F0;
        }
        return LOCAL_F0 + static_cast<uint32_t>(o - FR0);
    }

    uint32_t intLocal(Opnd o) {
        if (o >= R0 && o <= R5) return LOCAL_R0 + static_cast<uint32_t>(o - R0);
        if (o == S0) return LOCAL_CONTEXT;
        if (o == S1) return LOCAL_ARGUMENT;
        if (o >= S2 && o <= S7) return LOCAL_S2 + static_cast<uint32_t>(o - S2);
        fail("bad register");
        return LOCAL_R0;
    }

    static bool isMemory(Opnd o) { return (o & (MEM_FLAG | MEM2_FLAG)) != 0; }
    static bool isImmediate(Opnd o) { return (o & IMM) != 0; }

    void op(uint8_t o) { code_.u8(o); }
    void get(uint32_t local) {
        code_.u8(OP_LOCAL_GET);
        code_.u32(local);
    }
    void set(uint32_t local) {
        code_.u8(OP_LOCAL_SET);
        code_.u32(local);
    }
    void tee(uint32_t local) {
        code_.u8(OP_LOCAL_TEE);
        code_.u32(local);
    }
    void i32const(int32_t v) {
        code_.u8(OP_I32_CONST);
        code_.s32(v);
    }
    void memarg(uint32_t offset) {
        code_.u32(0);
        code_.u32(offset);
    }

    uint32_t pushAddress(Opnd o, Word w) {
        if ((o & MEM2_FLAG) != 0) {
            get(intLocal(memBase(o)));
            get(intLocal(memIndex(o)));
            i32const(static_cast<int32_t>(w));
            op(OP_I32_SHL);
            op(OP_I32_ADD);
            return 0;
        }
        const Opnd base = memBase(o);
        if (base == 0) {
            i32const(0);
            return static_cast<uint32_t>(w);
        }
        get(intLocal(base));
        if (w >= 0) return static_cast<uint32_t>(w);
        i32const(static_cast<int32_t>(w));
        op(OP_I32_ADD);
        return 0;
    }

    void loadWidth(Op o) {
        switch (baseOp(o)) {
        case MOV_U8:
            op(OP_I32_LOAD8_U);
            break;
        case MOV_U16:
            op(OP_I32_LOAD16_U);
            break;
        default:
            op(OP_I32_LOAD);
            break;
        }
    }

    void narrow(Op o) {
        switch (baseOp(o)) {
        case MOV_U8:
            i32const(0xff);
            op(OP_I32_AND);
            break;
        case MOV_U16:
            i32const(0xffff);
            op(OP_I32_AND);
            break;
        default:
            break;
        }
    }

    void pushMove(Op o, Opnd src, Word w) {
        if (isImmediate(src)) {
            Word value = w;
            if (baseOp(o) == MOV_U8) value &= 0xff;
            else if (baseOp(o) == MOV_U16) value &= 0xffff;
            i32const(static_cast<int32_t>(value));
        } else if (isMemory(src)) {
            const uint32_t offset = pushAddress(src, w);
            loadWidth(o);
            memarg(offset);
        } else {
            get(intLocal(src));
            narrow(o);
        }
    }

    void pushInt(Opnd src, Word w) {
        if (isImmediate(src)) {
            i32const(static_cast<int32_t>(w));
        } else if (isMemory(src)) {
            const uint32_t offset = pushAddress(src, w);
            op(OP_I32_LOAD);
            memarg(offset);
        } else {
            get(intLocal(src));
        }
    }

    void pushFloat(Opnd src, Word w) {
        if (src >= FR0 && !isMemory(src) && !isImmediate(src)) {
            get(floatLocal(src));
        } else if (isMemory(src)) {
            const uint32_t offset = pushAddress(src, w);
            op(OP_F64_LOAD);
            memarg(offset);
        } else {
            fail("bad float operand");
        }
    }

    template <typename F>
    void store(Op o, Opnd dst, Word w, F produce) {
        if (isMemory(dst)) {
            const uint32_t offset = pushAddress(dst, w);
            produce();
            switch (baseOp(o)) {
            case MOV_U8:
                op(OP_I32_STORE8);
                break;
            case MOV_U16:
                op(OP_I32_STORE16);
                break;
            default:
                op(OP_I32_STORE);
                break;
            }
            memarg(offset);
        } else if (isRegister(dst) && dst < FR0) {
            produce();
            set(intLocal(dst));
        } else {
            fail("bad destination");
        }
    }

    template <typename F>
    void storeFloat(Opnd dst, Word w, F produce) {
        if (isMemory(dst)) {
            const uint32_t offset = pushAddress(dst, w);
            produce();
            op(OP_F64_STORE);
            memarg(offset);
        } else if (dst >= FR0) {
            produce();
            set(floatLocal(dst));
        } else {
            fail("bad float destination");
        }
    }

    void integerCompareOp(Cond type) {
        switch (type & 0xff) {
        case EQUAL:
            op(OP_I32_EQ);
            break;
        case NOT_EQUAL:
        case NOT_ZERO:
            op(OP_I32_NE);
            break;
        case LESS_EQUAL:
            op(OP_I32_LE_U);
            break;
        case GREATER:
            op(OP_I32_GT_U);
            break;
        case GREATER_EQUAL:
            op(OP_I32_GE_U);
            break;
        case SIG_LESS:
            op(OP_I32_LT_S);
            break;
        case SIG_LESS_EQUAL:
            op(OP_I32_LE_S);
            break;
        case SIG_GREATER:
            op(OP_I32_GT_S);
            break;
        case SIG_GREATER_EQUAL:
            op(OP_I32_GE_S);
            break;
        default:
            fail("unsupported integer condition");
            break;
        }
    }

    void floatCompareOp(Cond type, uint32_t left, uint32_t right) {
        switch (type & 0xff) {
        case UNORDERED:
            get(left);
            get(left);
            op(OP_F64_NE);
            get(right);
            get(right);
            op(OP_F64_NE);
            op(OP_I32_OR);
            break;
        case ORDERED_EQUAL:
        case F_EQUAL:
            get(left);
            get(right);
            op(OP_F64_EQ);
            break;
        case ORDERED_NOT_EQUAL:
            get(left);
            get(right);
            op(OP_F64_LT);
            get(left);
            get(right);
            op(OP_F64_GT);
            op(OP_I32_OR);
            break;
        case ORDERED_LESS:
        case F_LESS:
            get(left);
            get(right);
            op(OP_F64_LT);
            break;
        case ORDERED_GREATER:
        case F_GREATER:
            get(left);
            get(right);
            op(OP_F64_GT);
            break;
        case ORDERED_LESS_EQUAL:
            get(left);
            get(right);
            op(OP_F64_LE);
            break;
        case ORDERED_GREATER_EQUAL:
            get(left);
            get(right);
            op(OP_F64_GE);
            break;
        case UNORDERED_OR_NOT_EQUAL:
            get(left);
            get(right);
            op(OP_F64_NE);
            break;
        case UNORDERED_OR_GREATER_EQUAL:
            get(left);
            get(right);
            op(OP_F64_LT);
            op(OP_I32_EQZ);
            break;
        default:
            fail("unsupported float condition");
            break;
        }
    }

    void pushFlagCondition(Cond type) {
        switch (type & 0xff) {
        case EQUAL:
            get(LOCAL_FLAG_Z);
            break;
        case NOT_EQUAL:
        case NOT_ZERO:
            get(LOCAL_FLAG_Z);
            op(OP_I32_EQZ);
            break;
        case OVERFLOW_SET:
            get(LOCAL_FLAG_O);
            break;
        case SIG_LESS:
            get(LOCAL_FLAG_L);
            break;
        case SIG_GREATER_EQUAL:
            get(LOCAL_FLAG_L);
            op(OP_I32_EQZ);
            break;
        case F_EQUAL:
        case F_LESS:
        case F_GREATER:
            if (!floatFlags_) {
                fail("float condition without a compare");
                break;
            }
            floatCompareOp(type, wideF_, wideF_ + 1);
            break;
        default:
            fail("condition without matching flags");
            break;
        }
    }

    const Label *targetOf(const Jump *jump) {
        auto found = targets_.find(jump);
        if (found == targets_.end()) {
            return nullptr;
        }
        return found->second;
    }

    void unlabeledJump(bool conditional) {
        auto trap = [&]() {
            i32const(1);
            i32const(0);
            op(OP_I32_DIV_S);
            op(OP_DROP);
        };
        if (conditional) {
            op(OP_IF);
            op(0x40);
            trap();
            op(OP_END);
        } else {
            trap();
        }
    }

    void branchTo(const Label *label, bool conditional) {
        const size_t target = labelBlock_[label];
        if (target > current_) {
            op(conditional ? OP_BR_IF : OP_BR);
            code_.u32(static_cast<uint32_t>(target - current_ - 1 + nesting_));
            return;
        }
        if (conditional) {
            op(OP_IF);
            op(0x40);
            nesting_++;
        }
        i32const(static_cast<int32_t>(target));
        set(LOCAL_PC);
        op(OP_BR);
        code_.u32(static_cast<uint32_t>(total_ - 1 - current_ + nesting_));
        if (conditional) {
            nesting_--;
            op(OP_END);
        }
    }

    uint32_t typeIndex(Sig sig) {
        for (size_t k = 0; k < types_.size(); k++)
            if (types_[k] == sig) return static_cast<uint32_t>(k + 1);
        types_.push_back(sig);
        return static_cast<uint32_t>(types_.size());
    }

    void emitCall(const Instr &i) {
        int integers = 0, floats = 0;
        for (int index = 0; index < 4 && sigArgument(i.sig, index) != ArgType::Void; index++) {
            if (sigArgument(i.sig, index) == ArgType::F64) get(floatLocal(FR(floats++)));
            else get(LOCAL_R0 + static_cast<uint32_t>(integers++));
        }
        if (isImmediate(i.src1)) i32const(static_cast<int32_t>(i.src1w));
        else pushInt(i.src1, i.src1w);
        op(OP_CALL_INDIRECT);
        code_.u32(typeIndex(i.sig));
        code_.u32(0);
        switch (sigReturn(i.sig)) {
        case ArgType::W:
        case ArgType::P:
        case ArgType::I32:
            set(LOCAL_R0);
            break;
        case ArgType::F64:
            set(floatLocal(FR0));
            break;
        default:
            break;
        }
    }

    void arithmetic(Op base) {
        switch (base) {
        case ADD:
            op(OP_I32_ADD);
            break;
        case SUB:
            op(OP_I32_SUB);
            break;
        case MUL:
            op(OP_I32_MUL);
            break;
        case AND:
            op(OP_I32_AND);
            break;
        case OR:
            op(OP_I32_OR);
            break;
        case XOR:
            op(OP_I32_XOR);
            break;
        case SHL:
            op(OP_I32_SHL);
            break;
        case LSHR:
            op(OP_I32_SHR_U);
            break;
        case ASHR:
            op(OP_I32_SHR_S);
            break;
        default:
            fail("unsupported integer operation");
            break;
        }
    }

    void emitOp2(const Instr &i, bool storeResult) {
        const Op base = baseOp(i.op);
        if ((i.op & (SET_Z | SET_OVERFLOW | SET_SIG_LESS)) == 0) {
            if (!storeResult) return;
            store(i.op, i.dst, i.dstw, [&]() {
                pushInt(i.src1, i.src1w);
                pushInt(i.src2, i.src2w);
                arithmetic(base);
            });
            return;
        }
        pushInt(i.src1, i.src1w);
        set(LOCAL_T0);
        pushInt(i.src2, i.src2w);
        set(LOCAL_T1);
        get(LOCAL_T0);
        get(LOCAL_T1);
        arithmetic(base);
        set(LOCAL_T2);
        if ((i.op & SET_Z) != 0) {
            get(LOCAL_T2);
            op(OP_I32_EQZ);
            set(LOCAL_FLAG_Z);
        }
        if ((i.op & SET_OVERFLOW) != 0) {
            if (base == ADD || base == SUB) {
                get(LOCAL_T0);
                get(base == ADD ? LOCAL_T2 : LOCAL_T1);
                op(OP_I32_XOR);
                get(base == ADD ? LOCAL_T1 : LOCAL_T2);
                get(base == ADD ? LOCAL_T2 : LOCAL_T0);
                op(OP_I32_XOR);
                if (base == SUB) {
                    op(OP_I32_AND);
                } else {
                    op(OP_I32_AND);
                }
                i32const(31);
                op(OP_I32_SHR_U);
                set(LOCAL_FLAG_O);
            } else if (base == MUL) {
                get(LOCAL_T0);
                op(OP_I64_EXTEND_I32_S);
                get(LOCAL_T1);
                op(OP_I64_EXTEND_I32_S);
                op(OP_I64_MUL);
                get(LOCAL_T2);
                op(OP_I64_EXTEND_I32_S);
                op(OP_I64_NE);
                set(LOCAL_FLAG_O);
            } else {
                fail("overflow flag for an unsupported operation");
            }
        }
        if ((i.op & SET_SIG_LESS) != 0) {
            get(LOCAL_T0);
            get(LOCAL_T1);
            op(OP_I32_LT_S);
            set(LOCAL_FLAG_L);
        }
        if (storeResult) store(i.op, i.dst, i.dstw, [&]() { get(LOCAL_T2); });
    }

    void emitFloat1(const Instr &i) {
        switch (baseOp(i.op)) {
        case MOV_F64:
            storeFloat(i.dst, i.dstw, [&]() { pushFloat(i.src1, i.src1w); });
            break;
        case ABS_F64:
            storeFloat(i.dst, i.dstw, [&]() {
                pushFloat(i.src1, i.src1w);
                op(OP_F64_ABS);
            });
            break;
        case SQRT_F64:
            storeFloat(i.dst, i.dstw, [&]() {
                pushFloat(i.src1, i.src1w);
                op(OP_F64_SQRT);
            });
            break;
        case CMP_F64:
            pushFloat(i.dst, i.dstw);
            set(wideF_);
            pushFloat(i.src1, i.src1w);
            set(wideF_ + 1);
            floatFlags_ = true;
            break;
        case CONV_F64_FROM_SW:
        case CONV_F64_FROM_S32:
            storeFloat(i.dst, i.dstw, [&]() {
                pushInt(i.src1, i.src1w);
                op(OP_F64_CONVERT_I32_S);
            });
            break;
        case CONV_SW_FROM_F64:
        case CONV_S32_FROM_F64:
            store(MOV, i.dst, i.dstw, [&]() {
                pushFloat(i.src1, i.src1w);
                op(OP_PREFIX_FC);
                code_.u32(SAT_TRUNC_F64_S);
            });
            break;
        default:
            fail("unsupported float operation");
            break;
        }
    }

    void emitOp0(const Instr &i) {
        const uint32_t a = LOCAL_R0, b = LOCAL_R0 + 1;
        if (baseOp(i.op) == DIVMOD_S32) {
            get(b);
            i32const(1);
            op(OP_I32_ADD);
            i32const(1);
            op(OP_I32_LE_U);
            op(OP_IF);
            op(0x40);
            get(b);
            op(OP_I32_EQZ);
            op(OP_IF);
            op(0x40);
            i32const(0);
            set(a);
            op(OP_ELSE);
            i32const(0);
            get(a);
            op(OP_I32_SUB);
            set(a);
            op(OP_END);
            i32const(0);
            set(b);
            op(OP_ELSE);
            get(a);
            get(b);
            op(OP_I32_DIV_S);
            set(LOCAL_T0);
            get(a);
            get(b);
            op(OP_I32_REM_S);
            set(b);
            get(LOCAL_T0);
            set(a);
            op(OP_END);
        } else if (baseOp(i.op) == LMUL_UW) {
            get(a);
            op(OP_I64_EXTEND_I32_U);
            get(b);
            op(OP_I64_EXTEND_I32_U);
            op(OP_I64_MUL);
            set(LOCAL_WIDE0);
            get(LOCAL_WIDE0);
            op(OP_I32_WRAP_I64);
            set(a);
            get(LOCAL_WIDE0);
            code_.u8(OP_I64_CONST);
            code_.s64(32);
            op(OP_I64_SHR_U);
            op(OP_I32_WRAP_I64);
            set(b);
        } else {
            fail("unsupported op0");
        }
    }

    void emit(const Instr &i) {
        switch (i.kind) {
        case Kind::Enter:
            return;
        case Kind::SetLabel:
            return;
        case Kind::LabelOp:
            op(OP_END);
            current_ = labelBlock_[i.label];
            nesting_ = 0;
            return;
        case Kind::Return:
            pushMove(i.op, i.src1, i.src1w);
            op(OP_RETURN);
            return;
        case Kind::Op0:
            emitOp0(i);
            return;
        case Kind::Op1:
            store(i.op, i.dst, i.dstw, [&]() { pushMove(i.op, i.src1, i.src1w); });
            return;
        case Kind::Op2:
            emitOp2(i, true);
            return;
        case Kind::Op2U:
            emitOp2(i, false);
            return;
        case Kind::OpFlags:
            store(i.op, i.dst, i.dstw, [&]() { pushFlagCondition(i.counts[0]); });
            return;
        case Kind::FOp1:
            emitFloat1(i);
            return;
        case Kind::FOp2:
            storeFloat(i.dst, i.dstw, [&]() {
                pushFloat(i.src1, i.src1w);
                pushFloat(i.src2, i.src2w);
                switch (baseOp(i.op)) {
                case ADD_F64:
                    op(OP_F64_ADD);
                    break;
                case SUB_F64:
                    op(OP_F64_SUB);
                    break;
                case MUL_F64:
                    op(OP_F64_MUL);
                    break;
                case DIV_F64:
                    op(OP_F64_DIV);
                    break;
                default:
                    fail("unsupported float operation");
                    break;
                }
            });
            return;
        case Kind::FSet64:
            code_.u8(OP_F64_CONST);
            code_.f64(i.value);
            set(floatLocal(i.dst));
            return;
        case Kind::IJump: {
            if ((i.src1 & MEM2_FLAG) == 0) {
                fail("indirect jump that is not an entry dispatch");
                return;
            }
            pushInt(i.src1, i.src1w);
            set(LOCAL_PC);
            op(OP_BR);
            code_.u32(static_cast<uint32_t>(total_ - 1 - current_ + nesting_));
            return;
        }
        case Kind::ICall:
            emitCall(i);
            return;
        case Kind::JumpOp: {
            const Label *label = targetOf(i.jump);
            if ((i.op & 0xff) == JUMP) {
                if (label == nullptr) unlabeledJump(false);
                else branchTo(label, false);
            } else {
                pushFlagCondition(i.op);
                if (label == nullptr) unlabeledJump(true);
                else branchTo(label, true);
            }
            return;
        }
        case Kind::Cmp: {
            const Label *label = targetOf(i.jump);
            pushInt(i.src1, i.src1w);
            pushInt(i.src2, i.src2w);
            integerCompareOp(i.op);
            if (label == nullptr) unlabeledJump(true);
            else branchTo(label, true);
            return;
        }
        case Kind::FCmp: {
            const Label *label = targetOf(i.jump);
            pushFloat(i.src1, i.src1w);
            set(wideF_ + 2);
            pushFloat(i.src2, i.src2w);
            set(wideF_ + 3);
            floatCompareOp(i.op, wideF_ + 2, wideF_ + 3);
            if (label == nullptr) unlabeledJump(true);
            else branchTo(label, true);
            return;
        }
        }
    }

    void assemble(Bytes &out) {
        out.u8(0x00);
        out.u8(0x61);
        out.u8(0x73);
        out.u8(0x6d);
        out.u8(0x01);
        out.u8(0x00);
        out.u8(0x00);
        out.u8(0x00);

        Bytes typeSection;
        typeSection.u32(static_cast<uint32_t>(types_.size() + 1));
        typeSection.u8(0x60);
        typeSection.u32(2);
        typeSection.u8(TYPE_I32);
        typeSection.u8(TYPE_I32);
        typeSection.u32(1);
        typeSection.u8(TYPE_I32);
        for (Sig sig : types_) {
            typeSection.u8(0x60);
            int count = 0;
            while (count < 4 && sigArgument(sig, count) != ArgType::Void)
                count++;
            typeSection.u32(static_cast<uint32_t>(count));
            for (int k = 0; k < count; k++)
                typeSection.u8(sigArgument(sig, k) == ArgType::F64 ? TYPE_F64 : TYPE_I32);
            switch (sigReturn(sig)) {
            case ArgType::Void:
                typeSection.u32(0);
                break;
            case ArgType::F64:
                typeSection.u32(1);
                typeSection.u8(TYPE_F64);
                break;
            default:
                typeSection.u32(1);
                typeSection.u8(TYPE_I32);
                break;
            }
        }
        out.section(1, typeSection);

        Bytes imports;
        imports.u32(2);
        imports.name("env");
        imports.name("memory");
        imports.u8(0x02);
        imports.u8(0x00);
        imports.u32(1);
        imports.name("env");
        imports.name("table");
        imports.u8(0x01);
        imports.u8(0x70);
        imports.u8(0x00);
        imports.u32(0);
        out.section(2, imports);

        Bytes functions;
        functions.u32(1);
        functions.u32(0);
        out.section(3, functions);

        Bytes exports;
        exports.u32(1);
        exports.name("f");
        exports.u8(0x00);
        exports.u32(0);
        out.section(7, exports);

        Bytes body;
        body.u32(3);
        body.u32(I32_LOCAL_COUNT);
        body.u8(TYPE_I32);
        body.u32(2);
        body.u8(TYPE_I64);
        body.u32(static_cast<uint32_t>(floatCount_ + 4));
        body.u8(TYPE_F64);
        body.append(code_);
        Bytes codeSection;
        codeSection.u32(1);
        codeSection.u32(static_cast<uint32_t>(body.data.size()));
        codeSection.append(body);
        out.section(10, codeSection);
    }
};

} // namespace

void *wasmGenerate(Builder &b) {
    if (!jsReady()) return nullptr;
    Translator translator(b);
    Bytes module;
    if (!translator.run(module)) return nullptr;
    Slots &s = slots();
    int slot;
    if (!s.free.empty()) {
        slot = s.free.back();
        s.free.pop_back();
    } else {
        slot = se_wasm_jit_new_slot();
    }
    b.machineSize = module.data.size();
    se_wasm_jit_compile(slot, module.data.data(), static_cast<int>(module.data.size()), ++s.generation);
    return reinterpret_cast<void *>(static_cast<uintptr_t>(slot));
}

void wasmRelease(Builder &) {}

void wasmFreeMachine(void *machine) {
    const int slot = static_cast<int>(reinterpret_cast<uintptr_t>(machine));
    se_wasm_jit_reset_slot(slot);
    slots().free.push_back(slot);
}

UWord wasmLabelAddress(Label *label) { return reinterpret_cast<UWord>(label->real); }

bool wasmUsable() { return jsReady(); }

const BackendOps wasmOps = {"wasm", &wasmUsable, &wasmGenerate, &wasmRelease, &wasmFreeMachine, &wasmLabelAddress, false};

} // namespace BytecodeJitLir

#endif
