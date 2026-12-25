// abs() of the wider whole numbers, which ESBMC 8.9 has for int alone. That of the lowest one is
// undefined, and asked for.
#pragma once
#ifndef __IKOS__ // whose <cstdlib> is the machine's, with all of it
#include "base.h"

namespace RMP_STD {
constexpr long abs(long value) {
    RMP_STD_NEEDS(value != -__LONG_MAX__ - 1, "abs() of the lowest number");
    return value < 0 ? -value : value;
}
constexpr long long abs(long long value) {
    RMP_STD_NEEDS(value != -__LONG_LONG_MAX__ - 1, "abs() of the lowest number");
    return value < 0 ? -value : value;
}
} // namespace RMP_STD
#endif
