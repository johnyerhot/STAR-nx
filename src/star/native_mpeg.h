#pragma once

class PS2Runtime;

namespace star
{
    // STAR_NATIVE_MPEG=1: the movies' video decoded natively (star/native_mpeg.cpp). True when installed.
    bool installNativeMpeg(PS2Runtime &runtime);
}
