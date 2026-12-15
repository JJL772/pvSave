/**
 * ----------------------------------------------------------------------------
 * Company    : SLAC National Accelerator Laboratory
 * ----------------------------------------------------------------------------
 * Description: Common utility code.
 * ----------------------------------------------------------------------------
 * This file is part of 'pvSave'. It is subject to the license terms in the
 * LICENSE.txt file found in the top-level directory of this distribution,
 * and at:
 *    https://confluence.slac.stanford.edu/display/ppareg/LICENSE.html.
 * No part of 'pvSave', including this file, may be copied, modified,
 * propagated, or distributed except according to the terms contained in the
 * LICENSE.txt file.
 * ----------------------------------------------------------------------------
 **/

#pragma once

#include <cstddef>
#include <numeric>

namespace pvsave {

/* min() implementation provided to avoid <algorithm> */
template <typename A>
inline constexpr A min(const A& a, const A& b) {
    return (a < b) ? a : b;
}

/* max() implementation provided to avoid <algorithm> */
template <typename A>
inline constexpr A max(const A& a, const A& b) {
    return (a > b) ? a : b;
}

/**
 * \brief Returns the size of the largest type in the sequence.
 */
template <typename...T>
constexpr size_t size_max() {
    size_t SIZES[sizeof...(T)] = {sizeof(T)...};
    size_t M = 0;
    for (auto s : SIZES)
        M = max(s, M);
    return M;
}

/**
 * \brief Returns the maximum common alignment of the types in the sequence.
 */
template <typename...T>
constexpr size_t align_max() {
    size_t ALIGNS[sizeof...(T)] = {alignof(T)...};
    size_t A = 1;
    for (auto a : ALIGNS)
        A = std::lcm(A, a);
    return A;
}

/* C++11 compat for C++17 features */
#undef IF_CONSTEXPR
#if __cplusplus >= 201703L
#define IF_CONSTEXPR constexpr
#else
#define IF_CONSTEXPR
#endif

}