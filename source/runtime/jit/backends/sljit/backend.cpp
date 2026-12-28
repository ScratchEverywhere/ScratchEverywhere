#include "lir.hpp"

#ifdef SE_JIT

#include <sljitLir.h>

#ifdef SE_SLJIT_SOFT_F64
#include "../../jit_word.hpp"
#include "soft_f64.hpp"
#include <cstring>
#include <log.hpp>
#include <string>
#include <vector>
#endif

namespace BytecodeJitInternal {
bool sljitProbe();
}

namespace BytecodeJitLir {

namespace {

sljit_s32 reg(Opnd o) {
    if (o >= FR0) return SLJIT_FR(o - FR0);
    if (o >= S0) return SLJIT_S(o - S0);
    return SLJIT_R(o - R0);
}

sljit_s32 operand(Opnd o) {
    if (o == NONE) return 0;
    if ((o & IMM) != 0) return SLJIT_IMM;
    if ((o & MEM2_FLAG) != 0) return SLJIT_MEM2(reg(memBase(o)), reg(memIndex(o)));
    if ((o & MEM_FLAG) != 0) return memBase(o) == 0 ? SLJIT_MEM0() : SLJIT_MEM1(reg(memBase(o)));
    return reg(o);
}

sljit_s32 baseOperation(Op op) {
    switch (baseOp(op)) {
    case MOV:
        return SLJIT_MOV;
    case MOV_U8:
        return SLJIT_MOV_U8;
    case MOV_U16:
        return SLJIT_MOV_U16;
    case MOV_U32:
        return SLJIT_MOV_U32;
    case MOV_S32:
        return SLJIT_MOV_S32;
    case MOV32:
        return SLJIT_MOV32;
    case ADD:
        return SLJIT_ADD;
    case SUB:
        return SLJIT_SUB;
    case MUL:
        return SLJIT_MUL;
    case AND:
        return SLJIT_AND;
    case OR:
        return SLJIT_OR;
    case XOR:
        return SLJIT_XOR;
    case SHL:
        return SLJIT_SHL;
    case LSHR:
        return SLJIT_LSHR;
    case ASHR:
        return SLJIT_ASHR;
    case LMUL_UW:
        return SLJIT_LMUL_UW;
    case DIVMOD_S32:
        return SLJIT_DIVMOD_S32;
    case MOV_F64:
        return SLJIT_MOV_F64;
    case ADD_F64:
        return SLJIT_ADD_F64;
    case SUB_F64:
        return SLJIT_SUB_F64;
    case MUL_F64:
        return SLJIT_MUL_F64;
    case DIV_F64:
        return SLJIT_DIV_F64;
    case ABS_F64:
        return SLJIT_ABS_F64;
    case CMP_F64:
        return SLJIT_CMP_F64;
    case CONV_F64_FROM_SW:
        return SLJIT_CONV_F64_FROM_SW;
    case CONV_F64_FROM_S32:
        return SLJIT_CONV_F64_FROM_S32;
    case CONV_SW_FROM_F64:
        return SLJIT_CONV_SW_FROM_F64;
    default:
        return SLJIT_CONV_S32_FROM_F64;
    }
}

sljit_s32 operation(Op op) {
    sljit_s32 out = baseOperation(op);
    if ((op & OP32) != 0) out |= SLJIT_32;
    if ((op & SET_Z) != 0) out |= SLJIT_SET_Z;
    if ((op & SET_OVERFLOW) != 0) out |= SLJIT_SET_OVERFLOW;
    if ((op & SET_SIG_LESS) != 0) out |= SLJIT_SET_SIG_LESS;
    if ((op & SET_F_LESS) != 0) out |= SLJIT_SET_F_LESS;
    if ((op & SET_F_GREATER) != 0) out |= SLJIT_SET_F_GREATER;
    if ((op & SET_F_EQUAL) != 0) out |= SLJIT_SET_F_EQUAL;
    return out;
}

sljit_s32 condition(Cond c) {
    if ((c & OP32) != 0) return condition(c & ~OP32) | SLJIT_32;
    switch (c) {
    case JUMP:
        return SLJIT_JUMP;
    case CALL:
        return SLJIT_CALL;
    case EQUAL:
        return SLJIT_EQUAL;
    case NOT_EQUAL:
        return SLJIT_NOT_EQUAL;
    case NOT_ZERO:
        return SLJIT_NOT_ZERO;
    case LESS_EQUAL:
        return SLJIT_LESS_EQUAL;
    case GREATER:
        return SLJIT_GREATER;
    case GREATER_EQUAL:
        return SLJIT_GREATER_EQUAL;
    case SIG_LESS:
        return SLJIT_SIG_LESS;
    case SIG_LESS_EQUAL:
        return SLJIT_SIG_LESS_EQUAL;
    case SIG_GREATER:
        return SLJIT_SIG_GREATER;
    case SIG_GREATER_EQUAL:
        return SLJIT_SIG_GREATER_EQUAL;
    case OVERFLOW_SET:
        return SLJIT_OVERFLOW;
    case UNORDERED:
        return SLJIT_UNORDERED;
    case ORDERED_EQUAL:
        return SLJIT_ORDERED_EQUAL;
    case ORDERED_NOT_EQUAL:
        return SLJIT_ORDERED_NOT_EQUAL;
    case ORDERED_LESS:
        return SLJIT_ORDERED_LESS;
    case ORDERED_GREATER:
        return SLJIT_ORDERED_GREATER;
    case ORDERED_LESS_EQUAL:
        return SLJIT_ORDERED_LESS_EQUAL;
    case ORDERED_GREATER_EQUAL:
        return SLJIT_ORDERED_GREATER_EQUAL;
    case UNORDERED_OR_NOT_EQUAL:
        return SLJIT_UNORDERED_OR_NOT_EQUAL;
    case UNORDERED_OR_GREATER_EQUAL:
        return SLJIT_UNORDERED_OR_GREATER_EQUAL;
    case F_EQUAL:
        return SLJIT_F_EQUAL;
    case F_LESS:
        return SLJIT_F_LESS;
    default:
        return SLJIT_F_GREATER;
    }
}

sljit_s32 argumentType(ArgType t) {
    switch (t) {
    case ArgType::W:
        return SLJIT_ARG_TYPE_W;
    case ArgType::P:
        return SLJIT_ARG_TYPE_P;
    case ArgType::F64:
        return SLJIT_ARG_TYPE_F64;
    default:
        return SLJIT_ARG_TYPE_32;
    }
}

sljit_s32 signature(Sig s) {
    sljit_s32 out = sigReturn(s) == ArgType::Void ? SLJIT_ARG_RETURN(SLJIT_ARG_TYPE_RET_VOID) : SLJIT_ARG_RETURN(argumentType(sigReturn(s)));
    for (int i = 0; i < 4 && sigArgument(s, i) != ArgType::Void; i++)
        out |= SLJIT_ARG_VALUE(argumentType(sigArgument(s, i)), i + 1);
    return out;
}

void emitSqrt(sljit_compiler *c, const Instr &i) {
    const sljit_s32 dst = reg(i.dst);
    if (i.src1 != i.dst) sljit_emit_fop1(c, SLJIT_MOV_F64, dst, 0, operand(i.src1), i.src1w);
    const sljit_s32 r = sljit_get_register_index(SLJIT_FLOAT_REGISTER, dst);
#if (defined SLJIT_CONFIG_X86_64 && SLJIT_CONFIG_X86_64)
    sljit_u8 code[5];
    sljit_u32 size = 0;
    code[size++] = 0xf2;
    if (r >= 8) code[size++] = 0x45;
    code[size++] = 0x0f;
    code[size++] = 0x51;
    code[size++] = static_cast<sljit_u8>(0xc0 | ((r & 7) << 3) | (r & 7));
    sljit_emit_op_custom(c, code, size);
#elif (defined SLJIT_CONFIG_ARM_64 && SLJIT_CONFIG_ARM_64)
    sljit_u32 code = 0x1e61c000u | (static_cast<sljit_u32>(r) << 5) | static_cast<sljit_u32>(r);
    sljit_emit_op_custom(c, &code, 4);
#elif (defined SLJIT_CONFIG_ARM_32 && SLJIT_CONFIG_ARM_32)
    sljit_u32 code = 0xeeb10bc0u | (static_cast<sljit_u32>(r) << 12) | static_cast<sljit_u32>(r);
    sljit_emit_op_custom(c, &code, 4);
#elif (defined SLJIT_CONFIG_PPC && SLJIT_CONFIG_PPC)
    sljit_u32 code = 0xfc00002cu | (static_cast<sljit_u32>(r) << 21) | (static_cast<sljit_u32>(r) << 11);
    sljit_emit_op_custom(c, &code, 4);
#else
    (void)r;
#endif
}

#ifdef SE_SLJIT_SOFT_F64

class SoftLowering {
  public:
    explicit SoftLowering(sljit_compiler *compiler) : c_(compiler), fast_(!SoftF64::accurate()) {}

    bool failed() const { return failed_; }
    const std::string &why() const { return why_; }

    void enter(const Instr &i) {
        if (fast_ && i.counts[0] < 4) fail("too few scratch registers to convert doubles");
        frames_ = fast_ ? 4 : i.counts[2];
        floats_ = i.counts[2];
        scratch_ = i.counts[0] < maxScratch ? i.counts[0] : maxScratch;
        frameBase_ = (static_cast<sljit_sw>(i.counts[3]) + 7) & ~static_cast<sljit_sw>(7);
        saveBase_ = frameBase_ + 8 * frames_;
        tempBase_ = saveBase_ + scratch_ * word;
        convBase_ = tempBase_ + temps * word;
        const sljit_sw size = convBase_ + convWords * word;
        sljit_emit_enter(c_, 0, signature(i.sig), i.counts[0] | (fast_ ? SLJIT_ENTER_FLOAT(i.counts[2] + 2) : 0), i.counts[1], size);
    }

    bool lower(const Instr &i) {
        if (fast_) return lowerFast(i);
        switch (i.kind) {
        case Kind::FOp1:
            fop1(i);
            return true;
        case Kind::FOp2:
            fop2(i);
            return true;
        case Kind::FSet64:
            fset64(i);
            return true;
        case Kind::OpFlags:
            if (!isFloatFlag(i.counts[0])) return false;
            opFlags(i);
            return true;
        case Kind::JumpOp:
            if (!isFloatFlag(i.op)) return false;
            i.jump->real = sljit_emit_cmp(c_, SLJIT_NOT_EQUAL, SLJIT_MEM1(SLJIT_SP), temp(flagWord), SLJIT_IMM, 0);
            return true;
        case Kind::FCmp:
            fcmp(i);
            return true;
        case Kind::ICall:
            if (!hasDouble(i.sig)) return false;
            icall(i);
            return true;
        default:
            return false;
        }
    }

  private:
    static constexpr int maxScratch = 6;
    static constexpr int temps = 4;
    static constexpr int convWords = 6;
    static constexpr int resultWord = 0, calleeWord = 1, flagWord = 2;
    static constexpr sljit_sw word = sizeof(sljit_sw);
    static constexpr int hiHalf = BytecodeJitInternal::bigEndian ? 0 : 1;

    sljit_compiler *c_;
    bool fast_;
    int frames_ = 0, scratch_ = 0, floats_ = 0;
    sljit_sw frameBase_ = 0, saveBase_ = 0, tempBase_ = 0, convBase_ = 0;
    bool failed_ = false;
    std::string why_;

    void fail(const char *reason) {
        if (!failed_) {
            failed_ = true;
            why_ = reason;
        }
    }

    sljit_sw temp(int n) const { return tempBase_ + n * word; }
    sljit_sw saved(int n) const { return saveBase_ + n * word; }

    static bool isFloatFlag(Cond type) { return type == F_EQUAL || type == F_LESS || type == F_GREATER; }
    static bool hasDouble(Sig s) {
        if (sigReturn(s) == ArgType::F64) return true;
        for (int i = 0; i < 4; i++)
            if (sigArgument(s, i) == ArgType::F64) return true;
        return false;
    }

    bool memoryOf(Opnd o, Word w, int half, sljit_s32 &mem, sljit_sw &offset) {
        if (isRegister(o) && o >= FR0) {
            mem = SLJIT_MEM1(SLJIT_SP);
            offset = frameBase_ + 8 * (o - FR0) + 4 * half;
        } else if ((o & MEM2_FLAG) != 0) {
            fail("indexed floating point operand");
            return false;
        } else if ((o & MEM_FLAG) != 0) {
            mem = memBase(o) == 0 ? SLJIT_MEM0() : SLJIT_MEM1(reg(memBase(o)));
            offset = w + 4 * half;
        } else {
            fail("floating point operand in an integer register");
            return false;
        }
        return true;
    }

    void baseValue(sljit_s32 target, Opnd base) {
        if (base >= S0) {
            sljit_emit_op1(c_, SLJIT_MOV, target, 0, reg(base), 0);
        } else if (base - R0 < scratch_) {
            sljit_emit_op1(c_, SLJIT_MOV, target, 0, SLJIT_MEM1(SLJIT_SP), saved(base - R0));
        } else {
            fail("base register outside the scratch registers");
        }
    }

    void address(sljit_s32 target, Opnd o, Word w) {
        if (isRegister(o) && o >= FR0) {
            sljit_get_local_base(c_, target, 0, frameBase_ + 8 * (o - FR0));
        } else if ((o & MEM2_FLAG) != 0) {
            fail("indexed floating point operand");
        } else if ((o & MEM_FLAG) != 0) {
            if (memBase(o) == 0) {
                sljit_emit_op1(c_, SLJIT_MOV, target, 0, SLJIT_IMM, w);
            } else {
                baseValue(target, memBase(o));
                if (w != 0) sljit_emit_op2(c_, SLJIT_ADD, target, 0, target, 0, SLJIT_IMM, w);
            }
        } else {
            fail("floating point operand in an integer register");
        }
    }

    void wordValue(sljit_s32 target, Opnd o, Word w) {
        if ((o & IMM) != 0) sljit_emit_op1(c_, SLJIT_MOV, target, 0, SLJIT_IMM, w);
        else if (isRegister(o) && o >= S0) sljit_emit_op1(c_, SLJIT_MOV, target, 0, reg(o), 0);
        else if (isRegister(o) && o - R0 < scratch_) sljit_emit_op1(c_, SLJIT_MOV, target, 0, SLJIT_MEM1(SLJIT_SP), saved(o - R0));
        else fail("integer operand of a conversion");
    }

    void saveScratch() {
        for (int n = 0; n < scratch_; n++)
            sljit_emit_op1(c_, SLJIT_MOV, SLJIT_MEM1(SLJIT_SP), saved(n), SLJIT_R(n), 0);
    }

    void restoreScratch() {
        for (int n = 0; n < scratch_; n++)
            sljit_emit_op1(c_, SLJIT_MOV, SLJIT_R(n), 0, SLJIT_MEM1(SLJIT_SP), saved(n));
    }

    void call(void *function, sljit_s32 sig) { sljit_emit_icall(c_, SLJIT_CALL, sig, SLJIT_IMM, reinterpret_cast<sljit_sw>(function)); }

    void copy(Opnd dst, Word dstw, Opnd src, Word srcw, bool clearSign) {
        for (int half = 0; half < 2; half++) {
            sljit_s32 dstMem, srcMem;
            sljit_sw dstOffset, srcOffset;
            if (!memoryOf(dst, dstw, half, dstMem, dstOffset) || !memoryOf(src, srcw, half, srcMem, srcOffset)) return;
            if (clearSign && half == hiHalf) sljit_emit_op2(c_, SLJIT_AND, dstMem, dstOffset, srcMem, srcOffset, SLJIT_IMM, 0x7fffffff);
            else if (dstMem != srcMem || dstOffset != srcOffset) sljit_emit_op1(c_, SLJIT_MOV, dstMem, dstOffset, srcMem, srcOffset);
        }
    }

    void binary(void *function, const Instr &i) {
        saveScratch();
        address(SLJIT_R0, i.dst, i.dstw);
        address(SLJIT_R1, i.src1, i.src1w);
        address(SLJIT_R2, i.src2, i.src2w);
        call(function, SLJIT_ARGS3V(P, P, P));
        restoreScratch();
    }

    void compare(Cond type, Opnd a, Word aw, Opnd b, Word bw, int resultTemp) {
        const SoftF64::Compare function = SoftF64::comparison(type);
        if (function == nullptr) {
            fail("unsupported floating point comparison");
            return;
        }
        saveScratch();
        address(SLJIT_R0, a, aw);
        address(SLJIT_R1, b, bw);
        call(reinterpret_cast<void *>(function), SLJIT_ARGS2(W, P, P));
        sljit_emit_op1(c_, SLJIT_MOV, SLJIT_MEM1(SLJIT_SP), temp(resultTemp), SLJIT_R0, 0);
        restoreScratch();
    }

    void fop1(const Instr &i) {
        switch (baseOp(i.op)) {
        case MOV_F64:
            copy(i.dst, i.dstw, i.src1, i.src1w, false);
            return;
        case ABS_F64:
            copy(i.dst, i.dstw, i.src1, i.src1w, true);
            return;
        case SQRT_F64:
            fail("square root");
            return;
        case CMP_F64: {
            const Cond type = (i.op & SET_F_EQUAL) != 0 ? F_EQUAL : (i.op & SET_F_LESS) != 0 ? F_LESS
                                                                                             : F_GREATER;
            compare(type, i.dst, i.dstw, i.src1, i.src1w, flagWord);
            return;
        }
        case CONV_F64_FROM_SW:
        case CONV_F64_FROM_S32:
            saveScratch();
            address(SLJIT_R0, i.dst, i.dstw);
            wordValue(SLJIT_R1, i.src1, i.src1w);
            call(reinterpret_cast<void *>(baseOp(i.op) == CONV_F64_FROM_SW ? &SoftF64::fromWord : &SoftF64::fromS32), SLJIT_ARGS2V(P, W));
            restoreScratch();
            return;
        case CONV_SW_FROM_F64:
        case CONV_S32_FROM_F64:
            saveScratch();
            address(SLJIT_R0, i.src1, i.src1w);
            call(reinterpret_cast<void *>(baseOp(i.op) == CONV_SW_FROM_F64 ? &SoftF64::toWord : &SoftF64::toS32), SLJIT_ARGS1(W, P));
            sljit_emit_op1(c_, SLJIT_MOV, SLJIT_MEM1(SLJIT_SP), temp(resultWord), SLJIT_R0, 0);
            restoreScratch();
            sljit_emit_op1(c_, SLJIT_MOV, operand(i.dst), i.dstw, SLJIT_MEM1(SLJIT_SP), temp(resultWord));
            return;
        default:
            fail("floating point operation");
            return;
        }
    }

    void fop2(const Instr &i) {
        switch (baseOp(i.op)) {
        case ADD_F64:
            binary(reinterpret_cast<void *>(&SoftF64::add), i);
            return;
        case SUB_F64:
            binary(reinterpret_cast<void *>(&SoftF64::sub), i);
            return;
        case MUL_F64:
            binary(reinterpret_cast<void *>(&SoftF64::mul), i);
            return;
        case DIV_F64:
            binary(reinterpret_cast<void *>(&SoftF64::div), i);
            return;
        default:
            fail("floating point operation");
            return;
        }
    }

    void fset64(const Instr &i) {
        uint64_t bits;
        std::memcpy(&bits, &i.value, sizeof(bits));
        const uint32_t low = static_cast<uint32_t>(bits), high = static_cast<uint32_t>(bits >> 32);
        for (int half = 0; half < 2; half++) {
            sljit_s32 mem;
            sljit_sw offset;
            if (!memoryOf(i.dst, 0, half, mem, offset)) return;
            sljit_emit_op1(c_, SLJIT_MOV, mem, offset, SLJIT_IMM, static_cast<sljit_sw>(static_cast<int32_t>(half == hiHalf ? high : low)));
        }
    }

    void opFlags(const Instr &i) {
        if (baseOp(i.op) != MOV && baseOp(i.op) != MOV32) {
            fail("flag operation");
            return;
        }
        sljit_emit_op1(c_, SLJIT_MOV, operand(i.dst), i.dstw, SLJIT_MEM1(SLJIT_SP), temp(flagWord));
    }

    void fcmp(const Instr &i) {
        compare(i.op, i.src1, i.src1w, i.src2, i.src2w, resultWord);
        i.jump->real = sljit_emit_cmp(c_, SLJIT_NOT_EQUAL, SLJIT_MEM1(SLJIT_SP), temp(resultWord), SLJIT_IMM, 0);
    }

    void icall(const Instr &i, bool fastArguments = false) {
        SoftF64::Dispatcher dispatcher;
        if (!SoftF64::dispatcher(i.sig, dispatcher)) {
            fail("call with a floating point signature no dispatcher covers");
            return;
        }
        const int pointers = dispatcher.doubles + (dispatcher.returnsDouble ? 1 : 0);
        const int calleeRegister = dispatcher.integers + pointers;
        if (calleeRegister >= scratch_) {
            fail("too few scratch registers for a floating point call");
            return;
        }
        if (fastArguments) {
            for (int n = 0; n < dispatcher.doubles; n++) {
                sljit_s32 mem[2];
                sljit_sw offset[2];
                slotHalves(n, mem, offset);
                storeFloat(SLJIT_FR(n), mem, offset);
            }
        }
        const bool immediate = (i.src1 & IMM) != 0;
        if (!immediate) sljit_emit_op1(c_, SLJIT_MOV, SLJIT_MEM1(SLJIT_SP), temp(calleeWord), operand(i.src1), i.src1w);
        for (int n = 0; n < dispatcher.doubles; n++)
            sljit_get_local_base(c_, SLJIT_R(dispatcher.integers + n), 0, frameBase_ + 8 * n);
        if (dispatcher.returnsDouble) sljit_get_local_base(c_, SLJIT_R(dispatcher.integers + dispatcher.doubles), 0, frameBase_);
        if (immediate) sljit_emit_op1(c_, SLJIT_MOV, SLJIT_R(calleeRegister), 0, SLJIT_IMM, i.src1w);
        else sljit_emit_op1(c_, SLJIT_MOV, SLJIT_R(calleeRegister), 0, SLJIT_MEM1(SLJIT_SP), temp(calleeWord));
        sljit_emit_icall(c_, condition(i.op), signature(dispatcher.lowered), SLJIT_IMM, reinterpret_cast<sljit_sw>(dispatcher.function));
        if (fastArguments && dispatcher.returnsDouble) {
            sljit_s32 mem[2];
            sljit_sw offset[2];
            slotHalves(0, mem, offset);
            loadFloat(SLJIT_FR(0), mem, offset);
        }
    }

    static sljit_sw imm(uint32_t value) { return static_cast<sljit_sw>(static_cast<int32_t>(value)); }
    static bool isFloatRegister(Opnd o) { return isRegister(o) && o >= FR0; }
    static sljit_s32 floatRegister(Opnd o) { return SLJIT_FR(o - FR0); }
    sljit_s32 temporary(int n) const { return SLJIT_FR(floats_ + n); }
    sljit_sw conv(int n) const { return convBase_ + n * word; }

    void op2(sljit_s32 op, sljit_s32 dst, sljit_s32 a, sljit_sw b) { sljit_emit_op2(c_, op, dst, 0, a, 0, SLJIT_IMM, b); }
    void op2r(sljit_s32 op, sljit_s32 dst, sljit_s32 a, sljit_s32 b) { sljit_emit_op2(c_, op, dst, 0, a, 0, b, 0); }

    void saveConversionRegisters() {
        for (int n = 0; n < 4; n++)
            sljit_emit_op1(c_, SLJIT_MOV, SLJIT_MEM1(SLJIT_SP), conv(n), SLJIT_R(n), 0);
    }

    void restoreConversionRegisters() {
        for (int n = 0; n < 4; n++)
            sljit_emit_op1(c_, SLJIT_MOV, SLJIT_R(n), 0, SLJIT_MEM1(SLJIT_SP), conv(n));
    }

    bool halves(Opnd o, Word w, sljit_s32 *mem, sljit_sw *offset) {
        for (int half = 0; half < 2; half++)
            if (!memoryOf(o, w, half, mem[half], offset[half])) return false;
        return true;
    }

    void loadFloat(sljit_s32 target, const sljit_s32 *mem, const sljit_sw *offset) {
        for (int half = 0; half < 2; half++)
            sljit_emit_op1(c_, SLJIT_MOV, SLJIT_MEM1(SLJIT_SP), conv(4 + half), mem[half], offset[half]);
        saveConversionRegisters();
        const sljit_s32 H = SLJIT_R0, L = SLJIT_R1, E = SLJIT_R2, M = SLJIT_R3;
        sljit_emit_op1(c_, SLJIT_MOV, H, 0, SLJIT_MEM1(SLJIT_SP), conv(4 + hiHalf));
        sljit_emit_op1(c_, SLJIT_MOV, L, 0, SLJIT_MEM1(SLJIT_SP), conv(5 - hiHalf));
        op2(SLJIT_LSHR, E, H, 20);
        op2(SLJIT_AND, E, E, 0x7ff);
        op2(SLJIT_SUB, E, E, 896); // the exponent of the float
        op2(SLJIT_SUB, M, E, 1);
        sljit_jump *unusual = sljit_emit_cmp(c_, SLJIT_GREATER_EQUAL, M, 0, SLJIT_IMM, 254); // unsigned: not a normal float
        op2(SLJIT_AND, M, H, 0xfffff);
        op2(SLJIT_SHL, M, M, 3);
        op2(SLJIT_SHL, E, E, 23);
        op2r(SLJIT_ADD, M, M, E);
        op2(SLJIT_LSHR, E, L, 29);
        op2r(SLJIT_OR, M, M, E);
        op2(SLJIT_LSHR, E, L, 28); // round half up; a carry runs into the exponent, as it should
        op2(SLJIT_AND, E, E, 1);
        op2r(SLJIT_ADD, M, M, E);
        op2(SLJIT_AND, H, H, imm(0x80000000u));
        op2r(SLJIT_OR, M, M, H);
        std::vector<sljit_jump *> done;
        done.push_back(sljit_emit_jump(c_, SLJIT_JUMP));

        sljit_set_label(unusual, sljit_emit_label(c_));
        op2(SLJIT_AND, M, H, imm(0x80000000u)); // the sign is all a zero or a denormal keeps
        done.push_back(sljit_emit_cmp(c_, SLJIT_SIG_LESS_EQUAL, E, 0, SLJIT_IMM, 0));
        sljit_jump *infinity = sljit_emit_cmp(c_, SLJIT_NOT_EQUAL, E, 0, SLJIT_IMM, 0x7ff - 896); // too big, but a number
        op2(SLJIT_AND, H, H, 0xfffff);
        op2r(SLJIT_OR, H, H, L);
        sljit_jump *infinityToo = sljit_emit_cmp(c_, SLJIT_EQUAL, H, 0, SLJIT_IMM, 0);
        op2(SLJIT_OR, M, M, 0x7fc00000); // not a number
        done.push_back(sljit_emit_jump(c_, SLJIT_JUMP));
        sljit_label *infinite = sljit_emit_label(c_);
        sljit_set_label(infinity, infinite);
        sljit_set_label(infinityToo, infinite);
        op2(SLJIT_OR, M, M, 0x7f800000);

        sljit_label *end = sljit_emit_label(c_);
        for (sljit_jump *jump : done)
            sljit_set_label(jump, end);
        sljit_emit_fcopy(c_, SLJIT_COPY32_TO_F32, target, M);
        restoreConversionRegisters();
    }

    void storeFloat(sljit_s32 source, const sljit_s32 *mem, const sljit_sw *offset) {
        saveConversionRegisters();
        const sljit_s32 B = SLJIT_R0, S = SLJIT_R1, E = SLJIT_R2, M = SLJIT_R3;
        sljit_emit_fcopy(c_, SLJIT_COPY32_FROM_F32, source, B);
        op2(SLJIT_AND, S, B, imm(0x80000000u));
        op2(SLJIT_LSHR, E, B, 23);
        op2(SLJIT_AND, E, E, 0xff);
        op2(SLJIT_AND, M, B, 0x7fffff);
        sljit_jump *zero = sljit_emit_cmp(c_, SLJIT_EQUAL, E, 0, SLJIT_IMM, 0);
        sljit_jump *special = sljit_emit_cmp(c_, SLJIT_EQUAL, E, 0, SLJIT_IMM, 255);
        op2(SLJIT_ADD, E, E, 896);
        op2(SLJIT_SHL, E, E, 20);
        op2r(SLJIT_OR, S, S, E);
        op2(SLJIT_LSHR, B, M, 3);
        op2r(SLJIT_OR, S, S, B);
        op2(SLJIT_SHL, M, M, 29);
        std::vector<sljit_jump *> done;
        done.push_back(sljit_emit_jump(c_, SLJIT_JUMP));
        sljit_set_label(special, sljit_emit_label(c_));
        op2(SLJIT_OR, S, S, 0x7ff00000);
        sljit_jump *infinite = sljit_emit_cmp(c_, SLJIT_EQUAL, M, 0, SLJIT_IMM, 0);
        op2(SLJIT_OR, S, S, 0x00080000);
        sljit_label *zeroLow = sljit_emit_label(c_);
        sljit_set_label(zero, zeroLow);
        sljit_set_label(infinite, zeroLow);
        sljit_emit_op1(c_, SLJIT_MOV, M, 0, SLJIT_IMM, 0);
        sljit_label *end = sljit_emit_label(c_);
        for (sljit_jump *jump : done)
            sljit_set_label(jump, end);
        sljit_emit_op1(c_, SLJIT_MOV, SLJIT_MEM1(SLJIT_SP), conv(4 + hiHalf), S, 0);
        sljit_emit_op1(c_, SLJIT_MOV, SLJIT_MEM1(SLJIT_SP), conv(5 - hiHalf), M, 0);
        restoreConversionRegisters();
        for (int half = 0; half < 2; half++)
            sljit_emit_op1(c_, SLJIT_MOV, mem[half], offset[half], SLJIT_MEM1(SLJIT_SP), conv(4 + half));
    }

    void slotHalves(int slot, sljit_s32 *mem, sljit_sw *offset) const {
        for (int half = 0; half < 2; half++) {
            mem[half] = SLJIT_MEM1(SLJIT_SP);
            offset[half] = frameBase_ + 8 * slot + 4 * half;
        }
    }

    sljit_s32 useFloat(Opnd o, Word w, int temporaryIndex) {
        if (isFloatRegister(o)) return floatRegister(o);
        sljit_s32 mem[2];
        sljit_sw offset[2];
        if (!halves(o, w, mem, offset)) return temporary(temporaryIndex);
        loadFloat(temporary(temporaryIndex), mem, offset);
        return temporary(temporaryIndex);
    }

    sljit_s32 resultRegister(Opnd o) { return isFloatRegister(o) ? floatRegister(o) : temporary(0); }

    void finishResult(Opnd o, Word w) {
        if (isFloatRegister(o)) return;
        sljit_s32 mem[2];
        sljit_sw offset[2];
        if (halves(o, w, mem, offset)) storeFloat(temporary(0), mem, offset);
    }

    bool lowerFast(const Instr &i) {
        switch (i.kind) {
        case Kind::FOp1:
            fop1Fast(i);
            return true;
        case Kind::FOp2: {
            const sljit_s32 a = useFloat(i.src1, i.src1w, 0), b = useFloat(i.src2, i.src2w, 1), d = resultRegister(i.dst);
            sljit_emit_fop2(c_, baseOperation(i.op) | SLJIT_32, d, 0, a, 0, b, 0);
            finishResult(i.dst, i.dstw);
            return true;
        }
        case Kind::FSet64: {
            const sljit_s32 d = resultRegister(i.dst);
            sljit_emit_fset32(c_, d, static_cast<float>(i.value));
            finishResult(i.dst, 0);
            return true;
        }
        case Kind::FCmp: {
            const sljit_s32 a = useFloat(i.src1, i.src1w, 0), b = useFloat(i.src2, i.src2w, 1);
            i.jump->real = sljit_emit_fcmp(c_, condition(i.op) | SLJIT_32, a, 0, b, 0);
            return true;
        }
        case Kind::ICall:
            if (!hasDouble(i.sig)) return false;
            icall(i, true);
            return true;
        default:
            return false;
        }
    }

    void fop1Fast(const Instr &i) {
        switch (baseOp(i.op)) {
        case MOV_F64: {
            const bool toRegister = isFloatRegister(i.dst), fromRegister = isFloatRegister(i.src1);
            sljit_s32 dstMem[2], srcMem[2];
            sljit_sw dstOffset[2], srcOffset[2];
            if (toRegister && fromRegister) {
                if (i.dst != i.src1) sljit_emit_fop1(c_, SLJIT_MOV_F32, floatRegister(i.dst), 0, floatRegister(i.src1), 0);
            } else if (toRegister) {
                if (halves(i.src1, i.src1w, srcMem, srcOffset)) loadFloat(floatRegister(i.dst), srcMem, srcOffset);
            } else if (fromRegister) {
                if (halves(i.dst, i.dstw, dstMem, dstOffset)) storeFloat(floatRegister(i.src1), dstMem, dstOffset);
            } else {
                copy(i.dst, i.dstw, i.src1, i.src1w, false);
            }
            return;
        }
        case ABS_F64: {
            if (!isFloatRegister(i.dst) && !isFloatRegister(i.src1)) {
                copy(i.dst, i.dstw, i.src1, i.src1w, true);
                return;
            }
            const sljit_s32 s = useFloat(i.src1, i.src1w, 0), d = resultRegister(i.dst);
            sljit_emit_fop1(c_, SLJIT_ABS_F32, d, 0, s, 0);
            finishResult(i.dst, i.dstw);
            return;
        }
        case CMP_F64: {
            const sljit_s32 a = useFloat(i.dst, i.dstw, 0), b = useFloat(i.src1, i.src1w, 1);
            sljit_emit_fop1(c_, operation(i.op) | SLJIT_32, a, 0, b, 0);
            return;
        }
        case CONV_F64_FROM_SW:
        case CONV_F64_FROM_S32: {
            const sljit_s32 d = resultRegister(i.dst);
            sljit_emit_fop1(c_, baseOperation(i.op) | SLJIT_32, d, 0, operand(i.src1), i.src1w);
            finishResult(i.dst, i.dstw);
            return;
        }
        case CONV_SW_FROM_F64:
        case CONV_S32_FROM_F64: {
            const sljit_s32 s = useFloat(i.src1, i.src1w, 0);
            sljit_emit_fop1(c_, baseOperation(i.op) | SLJIT_32, operand(i.dst), i.dstw, s, 0);
            return;
        }
        default:
            fail("floating point operation");
            return;
        }
    }
};

#endif

} // namespace

void *sljitGenerate(Builder &b) {
    sljit_compiler *c = sljit_create_compiler(nullptr);
    if (c == nullptr) return nullptr;
    b.backend = c;
#ifdef SE_SLJIT_SOFT_F64
    SoftLowering soft(c);
#endif
    for (const Instr &i : b.code) {
#ifdef SE_SLJIT_SOFT_F64
        if (i.kind == Kind::Enter) {
            soft.enter(i);
            continue;
        }
        if (soft.lower(i)) continue;
#endif
        switch (i.kind) {
        case Kind::Enter:
            sljit_emit_enter(c, 0, signature(i.sig), i.counts[0] | SLJIT_ENTER_FLOAT(i.counts[2]), i.counts[1], i.counts[3]);
            break;
        case Kind::Return:
            sljit_emit_return(c, operation(i.op), operand(i.src1), i.src1w);
            break;
        case Kind::Op0:
            sljit_emit_op0(c, operation(i.op));
            break;
        case Kind::Op1:
            sljit_emit_op1(c, operation(i.op), operand(i.dst), i.dstw, operand(i.src1), i.src1w);
            break;
        case Kind::Op2:
            sljit_emit_op2(c, operation(i.op), operand(i.dst), i.dstw, operand(i.src1), i.src1w, operand(i.src2), i.src2w);
            break;
        case Kind::Op2U:
            sljit_emit_op2u(c, operation(i.op), operand(i.src1), i.src1w, operand(i.src2), i.src2w);
            break;
        case Kind::OpFlags:
            sljit_emit_op_flags(c, operation(i.op), operand(i.dst), i.dstw, condition(i.counts[0]));
            break;
        case Kind::FOp1:
            if (baseOp(i.op) == SQRT_F64) emitSqrt(c, i);
            else sljit_emit_fop1(c, operation(i.op), operand(i.dst), i.dstw, operand(i.src1), i.src1w);
            break;
        case Kind::FOp2:
            sljit_emit_fop2(c, operation(i.op), operand(i.dst), i.dstw, operand(i.src1), i.src1w, operand(i.src2), i.src2w);
            break;
        case Kind::FSet64:
            sljit_emit_fset64(c, operand(i.dst), i.value);
            break;
        case Kind::IJump:
            sljit_emit_ijump(c, condition(i.op), operand(i.src1), i.src1w);
            break;
        case Kind::ICall:
            sljit_emit_icall(c, condition(i.op), signature(i.sig), operand(i.src1), i.src1w);
            break;
        case Kind::JumpOp:
            i.jump->real = sljit_emit_jump(c, condition(i.op));
            break;
        case Kind::Cmp:
            i.jump->real = sljit_emit_cmp(c, condition(i.op), operand(i.src1), i.src1w, operand(i.src2), i.src2w);
            break;
        case Kind::FCmp:
            i.jump->real = sljit_emit_fcmp(c, condition(i.op), operand(i.src1), i.src1w, operand(i.src2), i.src2w);
            break;
        case Kind::LabelOp:
            i.label->real = sljit_emit_label(c);
            break;
        case Kind::SetLabel:
            sljit_set_label(static_cast<sljit_jump *>(i.jump->real), static_cast<sljit_label *>(i.label->real));
            break;
        }
    }
#ifdef SE_SLJIT_SOFT_F64
    if (soft.failed()) {
        Log::log("[jit] not compiled: " + soft.why() + " is not supported without double precision hardware");
        return nullptr;
    }
#endif
    void *machine = sljit_generate_code(c, 0, nullptr);
    if (machine != nullptr) b.machineSize = sljit_get_generated_code_size(c);
    return machine;
}

void sljitFreeMachine(void *machine) { sljit_free_code(machine, nullptr); }

void sljitRelease(Builder &b) {
    if (b.backend != nullptr) sljit_free_compiler(static_cast<sljit_compiler *>(b.backend));
    b.backend = nullptr;
}

UWord sljitLabelAddress(Label *label) { return sljit_get_label_addr(static_cast<sljit_label *>(label->real)); }

bool sljitUsable() { return BytecodeJitInternal::sljitProbe(); }

const BackendOps sljitOps = {"sljit", &sljitUsable, &sljitGenerate, &sljitRelease, &sljitFreeMachine, &sljitLabelAddress, true};

} // namespace BytecodeJitLir

#endif
