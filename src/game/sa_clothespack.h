// [sa] Room to pack a CJ in PC clothes. After joining the worn pieces the game writes the finished model into its streaming buffer and
// reads it back in the packed form (CLOTHES.NM 0x88F900). The disc's pieces always fit there (434 KB); PC pieces with many more
// triangles may not, and RenderWare would then move the streaming buffer itself. When the model is bigger than the buffer, a block of
// the game's heap is used for that one trip instead. SA_CLOTHES_MESHES=0: not installed.
#pragma once

class PS2Runtime;

namespace sa::clothes
{
    void installPacker(PS2Runtime &runtime); // main thread, after the ELF is loaded
}
