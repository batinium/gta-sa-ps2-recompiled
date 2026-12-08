// [sa] Sun / moon discs in a wider or taller picture, see sa_skysprites.cpp.
#pragma once

class PS2Runtime;

namespace gtasa::skysprites
{
    void install(PS2Runtime &runtime); // SA_SKY_SPRITES=0: off; `skysprites 0|1` live
    bool enabled();
}
