#pragma once

class PS2Runtime;

namespace star
{
    // libvu0's rotations, MulMatrix and ApplyMatrix done natively, bit for bit (star/native_vu0.cpp). On unless
    // STAR_NATIVE_VU0=0. True when installed.
    bool installNativeVu0(PS2Runtime &runtime);
    // libgcc's __fixunssfdi done natively (star/native_vu0.cpp). On unless STAR_NATIVE_SOFTFLOAT=0.
    bool installNativeSoftFloat(PS2Runtime &runtime);
}
