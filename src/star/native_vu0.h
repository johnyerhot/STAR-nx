#pragma once

class PS2Runtime;

namespace star
{
    // libvu0's rotations, MulMatrix and ApplyMatrix done natively, bit for bit (star/native_vu0.cpp). On unless
    // STAR_NATIVE_VU0=0. True when installed.
    bool installNativeVu0(PS2Runtime &runtime);
}
