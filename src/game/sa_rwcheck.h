// [sa] RenderWare instance guard (sa_rwcheck.cpp): the streaming's instance list must not delete an RwObject that is
// being handed from one entity to another (a dummy and its object), and RenderWare's dirty frame list must not loop.
#pragma once

class PS2Runtime;

namespace gtasa::rwcheck
{
    // Main thread, after the ELF is loaded. SA_RW_SHARED_GUARD=0 / SA_RW_LOOP_GUARD=0: the game's own code;
    // SA_RW_CHECK=1: dangling RwObjects logged (slow). `rwguard` control command: counters.
    void install(PS2Runtime &runtime);
}
