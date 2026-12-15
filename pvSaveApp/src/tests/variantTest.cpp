/**
 * ----------------------------------------------------------------------------
 * Company    : SLAC National Accelerator Laboratory
 * ----------------------------------------------------------------------------
 * Description: Common test code.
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
#include "../pvsave/utility.h"
#include "../pvsave/variant.h"

#include <epicsUnitTest.h>

using namespace pvsave;

template <size_t A>
struct alignas(A) AlignT {};

int main() {
    /* Alignment tests */
    static_assert(
        Variant<AlignT<1>, AlignT<8>>::ALIGNMENT == 8,
        "check failed!"
    );

    static_assert(
        Variant<AlignT<1>, AlignT<4>, AlignT<8>, AlignT<16>>::ALIGNMENT == 16,
        "check failed!"
    );
}