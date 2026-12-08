// [sa] The spatial upscaler's shaders (shaders/upscale.hlsl) for an RHI backend, compiled at build time like the others
// (src/render/CMakeLists.txt). Kept apart from gs_shaders.cpp: only the upscaler (render/upscaler.cpp) uses them.
#include "render/upscaler.h"

#if defined(SA_HAVE_D3D11)
using BYTE = unsigned char;
#include "dxbc/upscale_vs.h"
#include "dxbc/upscale_easu_ps.h"
#include "dxbc/upscale_rcas_ps.h"
#if defined(SA_HAVE_STREAMLINE)
#include "dxbc/upscale_hud_ps.h" // [sa] P3
#endif
#endif
#if defined(SA_HAVE_VULKAN)
#include "spirv/upscale_vs.h"
#include "spirv/upscale_easu_ps.h"
#include "spirv/upscale_rcas_ps.h"
#if defined(SA_HAVE_STREAMLINE)
#include "spirv/upscale_hud_ps.h" // [sa] P3
#endif
#endif
#if defined(SA_HAVE_METAL)
#include "msl/upscale_vs.h"
#include "msl/upscale_easu_ps.h"
#include "msl/upscale_rcas_ps.h"
#include "msl/upscale_hud_ps.h" // [sa] M1
#endif

namespace render::upscale
{
    const Shaders &shaders(rhi::Backend backend)
    {
#if defined(SA_HAVE_D3D11)
#if defined(SA_HAVE_STREAMLINE)
        static const Shaders dxbc{{kUpscaleVS, sizeof(kUpscaleVS)}, {kUpscaleEasuPS, sizeof(kUpscaleEasuPS)}, {kUpscaleRcasPS, sizeof(kUpscaleRcasPS)},
                                  {kUpscaleHudPS, sizeof(kUpscaleHudPS)}};
#else
        static const Shaders dxbc{{kUpscaleVS, sizeof(kUpscaleVS)}, {kUpscaleEasuPS, sizeof(kUpscaleEasuPS)}, {kUpscaleRcasPS, sizeof(kUpscaleRcasPS)}};
#endif
        if (backend == rhi::Backend::D3D11)
            return dxbc;
#endif
#if defined(SA_HAVE_VULKAN)
        static const Shaders spirv{{kUpscaleVS_spv, sizeof(kUpscaleVS_spv)}, {kUpscaleEasuPS_spv, sizeof(kUpscaleEasuPS_spv)},
                                   {kUpscaleRcasPS_spv, sizeof(kUpscaleRcasPS_spv)}
#if defined(SA_HAVE_STREAMLINE)
                                   , {kUpscaleHudPS_spv, sizeof(kUpscaleHudPS_spv)} // [sa] P3
#endif
        };
        if (backend == rhi::Backend::Vulkan)
            return spirv;
#endif
#if defined(SA_HAVE_METAL)
        static const Shaders msl{{kUpscaleVS_msl, sizeof(kUpscaleVS_msl)}, {kUpscaleEasuPS_msl, sizeof(kUpscaleEasuPS_msl)},
                                 {kUpscaleRcasPS_msl, sizeof(kUpscaleRcasPS_msl)}, {kUpscaleHudPS_msl, sizeof(kUpscaleHudPS_msl)}};
        if (backend == rhi::Backend::Metal)
            return msl;
#endif
        (void)backend;
        static const Shaders none{};
        return none;
    }
}
