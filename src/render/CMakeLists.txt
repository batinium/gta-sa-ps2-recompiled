# Renderer pieces on top of the RHI: the window presenter and the HW GS renderer's shaders (docs/NATIVE_RENDERER.md).
# One HLSL source per shader, compiled at build time into headers for each backend that is built:
#   D3D11: DXBC from D3DCompile (tools/hlsl_dxbc.py) -> shaders/dxbc/<header>, array <name>
#   Vulkan: SPIR-V from glslang (tools/hlsl_spirv.py) -> shaders/spirv/<header>, array <name>_spv
#   Metal: MSL text from glslang + SPIRV-Cross (tools/hlsl_msl.py) -> shaders/msl/<header>, array <name>_msl
set(SA_SHADER_OUT "${CMAKE_CURRENT_BINARY_DIR}/shaders")
file(MAKE_DIRECTORY "${SA_SHADER_OUT}/dxbc" "${SA_SHADER_OUT}/spirv" "${SA_SHADER_OUT}/msl")

find_package(Python3 REQUIRED COMPONENTS Interpreter)
# D3D11: Windows' own d3dcompiler_47.dll through tools/hlsl_dxbc.py, the same DXBC as the SDK's fxc (checked
# byte for byte, 2026-11-03) - no Windows SDK. SA_DXBC_CHECK_FXC=<fxc.exe> compares every shader with
# that fxc's output and fails on a difference.
set(SA_DXBC_CHECK_FXC "" CACHE FILEPATH "fxc.exe to compare tools/hlsl_dxbc.py's DXBC with (empty: no check)")
if(SA_RHI_VULKAN)
    find_program(SA_GLSLANG NAMES glslangValidator glslang HINTS "$ENV{VULKAN_SDK}/bin")
    if(NOT SA_GLSLANG)
        message(FATAL_ERROR "glslangValidator not found (Vulkan shaders): install glslang-tools (Debian / Ubuntu), "
                            "glslang (Fedora / Arch) or the Vulkan SDK - docs/LINUX.md")
    endif()
endif()
# macOS: glslang and SPIRV-Cross built from pinned sources by tools/shader_tools.py (toolchain.configure passes them)
if(SA_RHI_METAL)
    if(NOT SA_GLSLANG)
        find_program(SA_GLSLANG NAMES glslang glslangValidator)
    endif()
    find_program(SA_SPIRV_CROSS NAMES spirv-cross)
    if(NOT SA_GLSLANG OR NOT SA_SPIRV_CROSS)
        message(FATAL_ERROR "glslang / spirv-cross not found (Metal shaders): python3 tools/shader_tools.py builds them "
                            "(python3 tools/build.py does it for you) - docs/MACOS.md")
    endif()
endif()

set(SA_SHADER_HEADERS "")
# sa_shader(<file.hlsl> <entry> <profile> <array name> <output header> [NAME=VALUE defines...])
function(sa_shader source entry profile name header)
    set(src "${CMAKE_CURRENT_SOURCE_DIR}/${source}")
    if(SA_RHI_D3D11)
        set(out "${SA_SHADER_OUT}/dxbc/${header}")
        set(defines "")
        foreach(d IN LISTS ARGN)
            list(APPEND defines -D ${d})
        endforeach()
        set(check "")
        if(SA_DXBC_CHECK_FXC)
            set(check --check-fxc "${SA_DXBC_CHECK_FXC}")
        endif()
        add_custom_command(
            OUTPUT "${out}"
            COMMAND "${Python3_EXECUTABLE}" -I -X utf8 "${CMAKE_SOURCE_DIR}/tools/hlsl_dxbc.py" --profile ${profile}
                    --entry ${entry} --name ${name} --out "${out}" ${defines} ${check} "${src}"
            DEPENDS "${src}" "${CMAKE_SOURCE_DIR}/tools/hlsl_dxbc.py"
            COMMENT "hlsl_dxbc ${source} ${entry}"
            VERBATIM)
        list(APPEND SA_SHADER_HEADERS "${out}")
    endif()
    if(SA_RHI_VULKAN)
        set(out "${SA_SHADER_OUT}/spirv/${header}")
        set(legacy --legacy) # also for the path below Vulkan 1.3 (rhi/vulkan/shader_pair.h)
        if(ANDROID) # no such path there: the headers hold what they always did
            set(legacy "")
        endif()
        string(SUBSTRING "${profile}" 0 2 kind)
        if(kind STREQUAL "vs")
            set(stage vert)
        else()
            set(stage frag)
        endif()
        set(defines "")
        foreach(d IN LISTS ARGN)
            list(APPEND defines -D ${d})
        endforeach()
        add_custom_command(
            OUTPUT "${out}"
            COMMAND "${Python3_EXECUTABLE}" -I -X utf8 "${CMAKE_SOURCE_DIR}/tools/hlsl_spirv.py" --glslang "${SA_GLSLANG}"
                    --stage ${stage} --entry ${entry} --name ${name}_spv ${legacy} --out "${out}" ${defines} "${src}"
            DEPENDS "${src}" "${CMAKE_SOURCE_DIR}/tools/hlsl_spirv.py"
            COMMENT "glslang ${source} ${entry}"
            VERBATIM)
        list(APPEND SA_SHADER_HEADERS "${out}")
    endif()
    if(SA_RHI_METAL)
        set(out "${SA_SHADER_OUT}/msl/${header}")
        string(SUBSTRING "${profile}" 0 2 kind)
        if(kind STREQUAL "vs")
            set(stage vert)
        else()
            set(stage frag)
        endif()
        set(defines "")
        foreach(d IN LISTS ARGN)
            list(APPEND defines -D ${d})
        endforeach()
        add_custom_command(
            OUTPUT "${out}"
            COMMAND "${Python3_EXECUTABLE}" -I -X utf8 "${CMAKE_SOURCE_DIR}/tools/hlsl_msl.py" --glslang "${SA_GLSLANG}"
                    --spirv-cross "${SA_SPIRV_CROSS}" --stage ${stage} --entry ${entry} --name ${name}_msl --out "${out}"
                    ${defines} "${src}"
            DEPENDS "${src}" "${CMAKE_SOURCE_DIR}/tools/hlsl_msl.py" "${CMAKE_SOURCE_DIR}/tools/hlsl_spirv.py"
            COMMENT "msl ${source} ${entry}"
            VERBATIM)
        list(APPEND SA_SHADER_HEADERS "${out}")
    endif()
    set(SA_SHADER_HEADERS ${SA_SHADER_HEADERS} PARENT_SCOPE)
endfunction()
sa_shader(shaders/present.hlsl vs_main vs_5_0 kPresentVS present_vs.h)
sa_shader(shaders/present.hlsl ps_main ps_5_0 kPresentPS present_ps.h)
sa_shader(shaders/gs_draw.hlsl vs_main vs_5_0 kGsDrawVS gs_draw_vs.h)
# [android] the same with a point size output, for point draws on Vulkan (gs_draw.hlsl SA_POINT_VARIANT)
sa_shader(shaders/gs_draw.hlsl vs_main vs_5_0 kGsDrawPointVS gs_draw_point_vs.h SA_POINT_VARIANT=1)
sa_shader(shaders/gs_draw.hlsl vs_world vs_5_0 kGsWorldVS gs_world_vs.h)
sa_shader(shaders/gs_draw.hlsl vs_lit vs_5_0 kGsLitVS gs_lit_vs.h)
sa_shader(shaders/gs_draw.hlsl vs_world_mesh vs_5_0 kGsWorldMeshVS gs_world_mesh_vs.h)
# the GS pixel shader per texture read (SAMPLE_MODE 0..6, gs_draw.hlsl) and with / without the dual-source output
foreach(mode RANGE 0 6)
    sa_shader(shaders/gs_draw.hlsl ps_main ps_5_0 kGsDrawPS${mode} gs_draw_ps${mode}.h DUAL_SOURCE=0 SAMPLE_MODE=${mode})
    sa_shader(shaders/gs_draw.hlsl ps_main ps_5_0 kGsDrawPS${mode}Dual gs_draw_ps${mode}_dual.h DUAL_SOURCE=1 SAMPLE_MODE=${mode})
    # ... and without writing the depth (SHADER_DEPTH=0: early depth rejection; upstream performance notes)
    sa_shader(shaders/gs_draw.hlsl ps_main ps_5_0 kGsDrawPS${mode}NoZ gs_draw_ps${mode}_noz.h DUAL_SOURCE=0 SAMPLE_MODE=${mode} SHADER_DEPTH=0)
    sa_shader(shaders/gs_draw.hlsl ps_main ps_5_0 kGsDrawPS${mode}DualNoZ gs_draw_ps${mode}_dual_noz.h DUAL_SOURCE=1 SAMPLE_MODE=${mode} SHADER_DEPTH=0)
    # [android] ... and with the blend factor C in the colour's alpha (no dual-source blending: Mali; gs_hw.cpp toSingleSource)
    sa_shader(shaders/gs_draw.hlsl ps_main ps_5_0 kGsDrawPS${mode}CA gs_draw_ps${mode}_ca.h DUAL_SOURCE=2 SAMPLE_MODE=${mode})
    sa_shader(shaders/gs_draw.hlsl ps_main ps_5_0 kGsDrawPS${mode}CANoZ gs_draw_ps${mode}_ca_noz.h DUAL_SOURCE=2 SAMPLE_MODE=${mode} SHADER_DEPTH=0)
    # [sa] ... and for opaque draws: no blend factor, no discard (gs_hw.cpp solidPixels)
    sa_shader(shaders/gs_draw.hlsl ps_main ps_5_0 kGsDrawPS${mode}Solid gs_draw_ps${mode}_solid.h DUAL_SOURCE=0 SAMPLE_MODE=${mode} SHADER_DEPTH=0 SOLID=1)
endforeach()
# [sa] the ground grass (gs_hw.cpp grassDraw)
foreach(mode RANGE 4 5)
    sa_shader(shaders/gs_draw.hlsl ps_grass ps_5_0 kGsGrassPS${mode} gs_grass_ps${mode}.h DUAL_SOURCE=1 SAMPLE_MODE=${mode} SHADER_DEPTH=0)
    sa_shader(shaders/gs_draw.hlsl ps_grass ps_5_0 kGsGrassPS${mode}CA gs_grass_ps${mode}_ca.h DUAL_SOURCE=2 SAMPLE_MODE=${mode} SHADER_DEPTH=0)
endforeach()
sa_shader(shaders/gs_util.hlsl vs_main vs_5_0 kGsQuadVS gs_quad_vs.h)
sa_shader(shaders/gs_util.hlsl ps_blit ps_5_0 kGsBlitPS gs_blit_ps.h)
sa_shader(shaders/gs_util.hlsl ps_fill_color ps_5_0 kGsFillColorPS gs_fill_color_ps.h)
sa_shader(shaders/gs_util.hlsl ps_fill_depth ps_5_0 kGsFillDepthPS gs_fill_depth_ps.h)
sa_shader(shaders/gs_util.hlsl ps_dw_backdrop ps_5_0 kGsDwBackdropPS gs_dw_backdrop_ps.h)
sa_shader(shaders/gs_util.hlsl ps_dw_fog_slice ps_5_0 kGsDwFogSlicePS gs_dw_fog_slice_ps.h)
sa_shader(shaders/gs_util.hlsl ps_dw_unfog ps_5_0 kGsDwUnfogPS gs_dw_unfog_ps.h)
# [sa] motion vectors for a temporal upscaler (docs/UPSCALING.md "Motion vectors")
sa_shader(shaders/gs_draw.hlsl vs_world_motion vs_5_0 kGsWorldMotionVS gs_world_motion_vs.h)
sa_shader(shaders/gs_draw.hlsl vs_world_mesh_motion vs_5_0 kGsWorldMeshMotionVS gs_world_mesh_motion_vs.h)
sa_shader(shaders/gs_draw.hlsl vs_lit_motion vs_5_0 kGsLitMotionVS gs_lit_motion_vs.h)
sa_shader(shaders/gs_draw.hlsl ps_motion ps_5_0 kGsMotionPS gs_motion_ps.h DUAL_SOURCE=0 SAMPLE_MODE=0 SHADER_DEPTH=0)
sa_shader(shaders/gs_util.hlsl ps_motion_camera ps_5_0 kGsMotionCameraPS gs_motion_camera_ps.h)
sa_shader(shaders/gs_util.hlsl ps_motion_view ps_5_0 kGsMotionViewPS gs_motion_view_ps.h)
# [sa] a depth buffer copied into the picture's alpha (gs_hw.cpp depthAsAlpha)
sa_shader(shaders/gs_util.hlsl ps_depth_alpha ps_5_0 kGsDepthAlphaPS gs_depth_alpha_ps.h)
# [sa] smoke and fire at half size (gs_hw.cpp beginHalfEffects)
sa_shader(shaders/gs_util.hlsl ps_fx_down ps_5_0 kGsFxDownPS gs_fx_down_ps.h)
sa_shader(shaders/gs_util.hlsl ps_fx_up ps_5_0 kGsFxUpPS gs_fx_up_ps.h)
# [bully] a picture's green through a palette (gs_hw.cpp greenPalette)
sa_shader(shaders/gs_util.hlsl ps_green_palette ps_5_0 kGsGreenPalettePS gs_green_palette_ps.h)
# [sa] the spatial upscaler (render/upscaler.cpp, docs/UPSCALING.md)
# [sa] the vertex shaders without clip distances (gs_draw.hlsl NO_CLIP_DISTANCE; Arm Mali has none): Vulkan, and Metal so
# the path can be tried on a Mac (PS2X_NO_CLIP_DISTANCE=1). The pixel shaders are the same ones
if(SA_RHI_VULKAN OR SA_RHI_METAL)
    sa_shader(shaders/gs_draw.hlsl vs_main vs_5_0 kGsDrawVSNoClip gs_draw_vs_noclip.h NO_CLIP_DISTANCE=1)
    sa_shader(shaders/gs_draw.hlsl vs_main vs_5_0 kGsDrawPointVSNoClip gs_draw_point_vs_noclip.h SA_POINT_VARIANT=1 NO_CLIP_DISTANCE=1)
    sa_shader(shaders/gs_draw.hlsl vs_world vs_5_0 kGsWorldVSNoClip gs_world_vs_noclip.h NO_CLIP_DISTANCE=1)
    sa_shader(shaders/gs_draw.hlsl vs_lit vs_5_0 kGsLitVSNoClip gs_lit_vs_noclip.h NO_CLIP_DISTANCE=1)
    sa_shader(shaders/gs_draw.hlsl vs_world_mesh vs_5_0 kGsWorldMeshVSNoClip gs_world_mesh_vs_noclip.h NO_CLIP_DISTANCE=1)
    sa_shader(shaders/gs_draw.hlsl vs_world_motion vs_5_0 kGsWorldMotionVSNoClip gs_world_motion_vs_noclip.h NO_CLIP_DISTANCE=1)
    sa_shader(shaders/gs_draw.hlsl vs_world_mesh_motion vs_5_0 kGsWorldMeshMotionVSNoClip gs_world_mesh_motion_vs_noclip.h NO_CLIP_DISTANCE=1)
    sa_shader(shaders/gs_draw.hlsl vs_lit_motion vs_5_0 kGsLitMotionVSNoClip gs_lit_motion_vs_noclip.h NO_CLIP_DISTANCE=1)
endif()
sa_shader(shaders/upscale.hlsl vs_main vs_5_0 kUpscaleVS upscale_vs.h)
sa_shader(shaders/upscale.hlsl ps_easu ps_5_0 kUpscaleEasuPS upscale_easu_ps.h)
sa_shader(shaders/upscale.hlsl ps_rcas ps_5_0 kUpscaleRcasPS upscale_rcas_ps.h)
# [sa] P3: the HUD over the upscaled HUD-less picture (DLSS: Windows builds with SA_STREAMLINE; MetalFX temporal and frame
# generation: Metal)
if((SA_STREAMLINE AND WIN32) OR SA_RHI_METAL)
    sa_shader(shaders/upscale.hlsl ps_hud ps_5_0 kUpscaleHudPS upscale_hud_ps.h)
endif()
# [sa] the CRT filter (render/crt.cpp)
sa_shader(shaders/crt.hlsl vs_main vs_5_0 kCrtVS crt_vs.h)
sa_shader(shaders/crt.hlsl ps_main ps_5_0 kCrtPS crt_ps.h)
sa_shader(shaders/ui.hlsl vs_main vs_5_0 kUiVS ui_vs.h)
sa_shader(shaders/ui.hlsl ps_main ps_5_0 kUiPS ui_ps.h)

add_library(sa_render STATIC
    presenter.cpp
    second_screen.cpp
    gs_shaders.cpp
    upscaler.cpp
    upscale_shaders.cpp
    crt.cpp
    ui_renderer.cpp
    ${SA_SHADER_HEADERS}
)
target_include_directories(sa_render PUBLIC "${CMAKE_SOURCE_DIR}/src" PRIVATE "${SA_SHADER_OUT}")
target_link_libraries(sa_render PUBLIC sa_rhi sa_platform imgui)

# The Vulkan 1.1 path's headless check (tools/vk_legacy_check.py builds and runs it). Not part of `all`.
# The AppImage and the app bundles leave tests/ out (tools/build.py not_needed): no check.cpp, no target.
if(SA_RHI_VULKAN AND NOT ANDROID AND EXISTS "${CMAKE_SOURCE_DIR}/tests/vk_legacy/check.cpp")
    FetchContent_GetProperties(volk)
    add_executable(vk_legacy_check EXCLUDE_FROM_ALL "${CMAKE_SOURCE_DIR}/tests/vk_legacy/check.cpp" ${SA_SHADER_HEADERS})
    target_include_directories(vk_legacy_check PRIVATE "${SA_SHADER_OUT}/spirv" "${volk_SOURCE_DIR}")
    target_compile_definitions(vk_legacy_check PRIVATE VK_NO_PROTOTYPES)
    target_link_libraries(vk_legacy_check PRIVATE sa_rhi sa_platform Vulkan::Headers)
endif()

# Every shader above (and the launcher's) for every backend this machine can compile, validated (docs/SHADERS.md):
# `cmake --build <dir> --target sa_shaders_check`. Not part of `all`; the merge gate "shaders" runs the same.
add_custom_target(sa_shaders_check
    COMMAND "${Python3_EXECUTABLE}" -I -X utf8 "${CMAKE_SOURCE_DIR}/tools/shaderc.py" --check
    WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}"
    COMMENT "shaderc --check"
    VERBATIM)
