// [sa] Sun / moon discs in a wider or taller picture, the sky's colour out to the edges of a wider one, see sa_skysprites.cpp.
#pragma once

class PS2Runtime;

namespace gtasa::skysprites
{
    void install(PS2Runtime &runtime); // SA_SKY_SPRITES=0: off; `skysprites 0|1` live. SA_SKY_WIDE=0: the sky as wide as the PS2 makes it; `skysprites wide 0|1`
    bool enabled();
}
