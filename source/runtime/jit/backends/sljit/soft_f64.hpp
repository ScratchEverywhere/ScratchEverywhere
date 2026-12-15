#pragma once

#include "../../ir/lir_isa.hpp"

#ifdef SE_SLJIT_SOFT_F64

namespace BytecodeJitLir::SoftF64 {

bool accurate();
void setFastUsable(bool usable);
void forceMode(bool accurate, bool forced);

void add(double *dst, const double *a, const double *b);
void sub(double *dst, const double *a, const double *b);
void mul(double *dst, const double *a, const double *b);
void div(double *dst, const double *a, const double *b);
void fromWord(double *dst, Word value);
void fromS32(double *dst, Word value);
Word toWord(const double *value);
Word toS32(const double *value);

using Compare = Word (*)(const double *a, const double *b);
Compare comparison(Cond condition);

struct Dispatcher {
    void *function = nullptr;
    Sig lowered = 0;
    int integers = 0, doubles = 0;
    bool returnsDouble = false;
};
bool dispatcher(Sig signature, Dispatcher &out);

} // namespace BytecodeJitLir::SoftF64

#endif
