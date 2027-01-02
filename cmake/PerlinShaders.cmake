option(PERLIN_BUILD_SOFTWARE_RT "Build experimental software ray shader variants" ON)
option(PERLIN_BUILD_INDEXED_ATLAS "Build native descriptor-indexed terrain variants" ON)
option(PERLIN_BUILD_DEPTH_GATHER "Build Vulkan and Direct3D depth gather variants" ON)
set(PERLIN_SLANG_VERSION "2026.20" CACHE STRING "Slang release used to compile the shaders")
set(PERLIN_DXC_RELEASE "v1.8.2502" CACHE STRING "DirectX Shader Compiler release (DXIL output)")
set(PERLIN_DXC_STAMP "2025_02_20" CACHE STRING "Date stamp in the DXC release file names")
set(PERLIN_SLANGC "" CACHE FILEPATH "slangc to compile shaders with; fetched for the build machine when empty")
set(PERLIN_SHADER_JOBS "0" CACHE STRING "Maximum concurrent shader compiler processes (0 = automatic)")
set(PERLIN_DXC_LIBS "" CACHE PATH "directory with dxcompiler and dxil for DXIL output; fetched when empty")
# A build directory from a cache can name tools that the dependency cache does not hold. Fetch those again.
foreach(_tool PERLIN_SLANGC PERLIN_DXC_LIBS)
    if(IS_ABSOLUTE "${${_tool}}" AND NOT EXISTS "${${_tool}}")
        message(STATUS "Perlin: ${_tool} names ${${_tool}}, which is gone")
        unset(${_tool} CACHE)
        unset(${_tool})
    endif()
endforeach()

set(PERLIN_SHADER_PACK_PREBUILT "" CACHE FILEPATH "perlin_shaders.pack built elsewhere for the same graphics backends")
if(PERLIN_SHADER_PACK_PREBUILT)
    set(PERLIN_SHADER_PACK "${CMAKE_CURRENT_BINARY_DIR}/shaders/perlin_shaders.pack")
    add_custom_command(OUTPUT "${PERLIN_SHADER_PACK}"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different "${PERLIN_SHADER_PACK_PREBUILT}" "${PERLIN_SHADER_PACK}"
        DEPENDS "${PERLIN_SHADER_PACK_PREBUILT}" COMMENT "Using the prebuilt shader pack" VERBATIM)
    add_custom_target(perlin_shader_pack DEPENDS "${PERLIN_SHADER_PACK}")
    return()
endif()

if(NOT PERLIN_SLANGC AND CMAKE_HOST_SYSTEM_NAME MATCHES "^(FreeBSD|OpenBSD|NetBSD)$")
    message(FATAL_ERROR "No official Slang compiler for this BSD host. Set PERLIN_SHADER_PACK_PREBUILT to the Vulkan/GLES pack built on Linux, or provide a native PERLIN_SLANGC.")
endif()

if(NOT PERLIN_SLANGC)
    if(CMAKE_HOST_WIN32)
        set(_slang_os windows)
        set(_slang_ext zip)
    elseif(CMAKE_HOST_APPLE)
        set(_slang_os macos)
        set(_slang_ext zip)
    else()
        set(_slang_os linux)
        set(_slang_ext tar.gz)
    endif()
    if(CMAKE_HOST_SYSTEM_PROCESSOR MATCHES "^(arm64|aarch64|ARM64)$")
        set(_slang_arch aarch64)
    else()
        set(_slang_arch x86_64)
    endif()
    CPMAddPackage(NAME slang
        URL "https://github.com/shader-slang/slang/releases/download/v${PERLIN_SLANG_VERSION}/slang-${PERLIN_SLANG_VERSION}-${_slang_os}-${_slang_arch}.${_slang_ext}"
        DOWNLOAD_ONLY YES)
    if(CMAKE_HOST_WIN32)
        set(PERLIN_SLANGC "${slang_SOURCE_DIR}/bin/slangc.exe" CACHE FILEPATH "" FORCE)
    else()
        set(PERLIN_SLANGC "${slang_SOURCE_DIR}/bin/slangc" CACHE FILEPATH "" FORCE)
    endif()
endif()

set(PERLIN_SHADER_TARGETS)
if(CONDUIT_VULKAN OR CONDUIT_GLES)
    list(APPEND PERLIN_SHADER_TARGETS spirv)
endif()
if(CONDUIT_D3D11)
    list(APPEND PERLIN_SHADER_TARGETS hlsl)
endif()
if(CONDUIT_METAL)
    list(APPEND PERLIN_SHADER_TARGETS msl)
endif()
if(CONDUIT_WEBGPU)
    list(APPEND PERLIN_SHADER_TARGETS wgsl)
endif()
if(CONDUIT_D3D12 AND NOT PERLIN_DXC_LIBS)
    if(CMAKE_HOST_WIN32)
        CPMAddPackage(NAME dxc
            URL "https://github.com/microsoft/DirectXShaderCompiler/releases/download/${PERLIN_DXC_RELEASE}/dxc_${PERLIN_DXC_STAMP}.zip"
            DOWNLOAD_ONLY YES)
        set(PERLIN_DXC_LIBS "${dxc_SOURCE_DIR}/bin/x64" CACHE PATH "" FORCE)
    elseif(CMAKE_HOST_SYSTEM_PROCESSOR MATCHES "^(x86_64|AMD64)$" AND NOT CMAKE_HOST_APPLE)
        CPMAddPackage(NAME dxc
            URL "https://github.com/microsoft/DirectXShaderCompiler/releases/download/${PERLIN_DXC_RELEASE}/linux_dxc_${PERLIN_DXC_STAMP}.x86_64.tar.gz"
            DOWNLOAD_ONLY YES)
        set(PERLIN_DXC_LIBS "${dxc_SOURCE_DIR}/lib" CACHE PATH "" FORCE)
    endif()
endif()
set(_dxc_args)
if(CONDUIT_D3D12)
    if(PERLIN_DXC_LIBS)
        list(APPEND PERLIN_SHADER_TARGETS dxil)
        set(_dxc_args --library-path "${PERLIN_DXC_LIBS}")
    else()
        message(STATUS "Perlin: no DXC for this machine, the shader pack will not carry DXIL (Direct3D 12 needs it)")
    endif()
endif()
if(NOT PERLIN_SHADER_TARGETS)
    message(FATAL_ERROR "Perlin: no graphics backend enabled (CONDUIT_VULKAN / D3D12 / D3D11 / METAL / WEBGPU / GLES)")
endif()
list(JOIN PERLIN_SHADER_TARGETS "," _targets)
set(_depth_variants)
if(PERLIN_BUILD_DEPTH_GATHER AND (CONDUIT_VULKAN OR CONDUIT_D3D12 OR CONDUIT_D3D11))
    foreach(_program hiz_build post taa)
        list(APPEND _depth_variants --optional-variant "${_program}:_depth_gather:PERLIN_DEPTH_GATHER:spirv,dxil,hlsl")
    endforeach()
endif()
set(_skin_variants)
if(CONDUIT_VULKAN OR CONDUIT_D3D12 OR CONDUIT_D3D11 OR CONDUIT_GLES)
    list(APPEND _skin_variants --optional-variant "entity_skin:_quads:PERLIN_SKIN_QUADS:spirv,dxil,hlsl")
endif()
if(CONDUIT_VULKAN OR CONDUIT_D3D12)
    list(APPEND _skin_variants --optional-variant "entity_skin_batch:_quads:PERLIN_SKIN_QUADS:spirv,dxil")
endif()
set(_atlas_variants)
foreach(_program terrain_solid terrain_cutout terrain_translucent)
    list(APPEND _atlas_variants --optional-variant "${_program}:_hardware_lod:PERLIN_TERRAIN_HARDWARE_LOD:${_targets}")
    list(APPEND _atlas_variants --optional-variant "${_program}:_hardware_lod_cells:PERLIN_TERRAIN_HARDWARE_LOD_CELLS:${_targets}")
    list(APPEND _atlas_variants --optional-variant "${_program}:_paged_lod:PERLIN_TERRAIN_PAGED_LOD:${_targets}")
endforeach()
if(CONDUIT_VULKAN)
    # The corners of these stay packed until the pixel shader (gen_renderdragon_shaders.py).
    foreach(_program terrain_solid_packed terrain_cutout_packed terrain_translucent_packed)
        list(APPEND _atlas_variants
            --optional-variant "${_program}:_hardware_lod:PERLIN_TERRAIN_HARDWARE_LOD:spirv"
            --optional-variant "${_program}:_hardware_lod_cells:PERLIN_TERRAIN_HARDWARE_LOD_CELLS:spirv"
            --optional-variant "${_program}:_paged_lod:PERLIN_TERRAIN_PAGED_LOD:spirv")
        if(PERLIN_BUILD_INDEXED_ATLAS)
            list(APPEND _atlas_variants
                --optional-variant "${_program}:_indexed_atlas:PERLIN_INDEXED_ATLAS:spirv"
                --optional-variant "${_program}:_hardware_lod_indexed_atlas:PERLIN_TERRAIN_INDEXED_HARDWARE_LOD:spirv")
        endif()
    endforeach()
endif()
if(CONDUIT_METAL OR "dxil" IN_LIST PERLIN_SHADER_TARGETS)
    foreach(_program terrain_solid terrain_cutout terrain_translucent)
        list(APPEND _atlas_variants --optional-variant "${_program}:_implicit_lod:PERLIN_TERRAIN_IMPLICIT_LOD:msl,dxil")
    endforeach()
endif()
if(PERLIN_BUILD_INDEXED_ATLAS AND (CONDUIT_VULKAN OR CONDUIT_D3D12))
    foreach(_program terrain_solid terrain_cutout terrain_translucent vv_terrain_solid vv_terrain_cutout vv_terrain_translucent
                     vv_shadow vv_shadow_cutout vv_shadow_glass)
        list(APPEND _atlas_variants --variant "${_program}:_indexed_atlas:PERLIN_INDEXED_ATLAS:spirv,dxil")
    endforeach()
    # Named after the single page programs that they stand in for when the atlas has more pages.
    foreach(_program terrain_solid terrain_cutout terrain_translucent)
        list(APPEND _atlas_variants
            --optional-variant "${_program}:_implicit_lod_indexed_atlas:PERLIN_TERRAIN_INDEXED_IMPLICIT_LOD:dxil"
            --optional-variant "${_program}:_hardware_lod_indexed_atlas:PERLIN_TERRAIN_INDEXED_HARDWARE_LOD:spirv")
    endforeach()
    if(PERLIN_BUILD_SOFTWARE_RT)
        foreach(_program pt_terrain_solid pt_terrain_cutout pt_terrain_translucent pt_shadow_cutout pt_shadow_glass)
            list(APPEND _atlas_variants --optional-variant "${_program}:_indexed_atlas:PERLIN_INDEXED_ATLAS:spirv,dxil")
        endforeach()
    endif()
endif()

# The path tracer has standalone programs, independent from Vibrant Visuals.
# Conduit treats them as optional so unsupported shader targets never break vanilla.
set(PERLIN_SLANG_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/src/shaders/slang")
# atlas_scatter writes an rgba8 storage texture, which WGSL cannot do read-write.
# It carries a `conduit:targets spirv,dxil` line; a packer that does not read
# that line would still compile it for wgsl, so then leave it out of packs that
# include wgsl (the renderer falls back to copies when the program is missing).
set(_pack_args "${PERLIN_SLANG_ROOT}/programs")
if("wgsl" IN_LIST PERLIN_SHADER_TARGETS)
    file(READ "${CONDUIT_PACK_SHADERS}" _packer_source)
    string(FIND "${_packer_source}" "conduit:targets" _packer_directives)
    if(_packer_directives EQUAL -1)
        file(GLOB _pack_args CONFIGURE_DEPENDS "${PERLIN_SLANG_ROOT}/programs/*.slang")
        list(FILTER _pack_args EXCLUDE REGEX "/atlas_scatter\\.slang$")
    endif()
endif()
if(NOT PERLIN_BUILD_SOFTWARE_RT)
    file(GLOB _pack_args CONFIGURE_DEPENDS "${PERLIN_SLANG_ROOT}/programs/*.slang")
    list(FILTER _pack_args EXCLUDE REGEX "/pt_.*\\.slang$")
    if("wgsl" IN_LIST PERLIN_SHADER_TARGETS AND _packer_directives EQUAL -1)
        list(FILTER _pack_args EXCLUDE REGEX "/atlas_scatter\\.slang$")
    endif()
endif()
file(GLOB PERLIN_SLANG_SOURCES CONFIGURE_DEPENDS "${PERLIN_SLANG_ROOT}/*.slang" "${PERLIN_SLANG_ROOT}/programs/*.slang"
     "${PERLIN_RD_SHADER_DIR}/*.slang")
set(_shader_jobs)
if(NOT PERLIN_SHADER_JOBS STREQUAL "0")
    if(NOT PERLIN_SHADER_JOBS MATCHES "^[1-9][0-9]*$")
        message(FATAL_ERROR "PERLIN_SHADER_JOBS must be zero or a positive integer")
    endif()
    file(READ "${CONDUIT_PACK_SHADERS}" _shader_packer)
    if(_shader_packer MATCHES "--jobs")
        set(_shader_jobs --jobs "${PERLIN_SHADER_JOBS}")
    else()
        message(WARNING "PERLIN_SHADER_JOBS requires the updated Conduit shader packer")
    endif()
endif()
set(_shader_compiler_dependency)
if(EXISTS "${PERLIN_SLANGC}")
    set(_shader_compiler_dependency "${PERLIN_SLANGC}")
endif()
set(PERLIN_SHADER_PACK "${CMAKE_CURRENT_BINARY_DIR}/shaders/perlin_shaders.pack")
add_custom_command(
    OUTPUT "${PERLIN_SHADER_PACK}"
    COMMAND ${CMAKE_COMMAND} -E make_directory "${CMAKE_CURRENT_BINARY_DIR}/shaders"
    COMMAND "${Python3_EXECUTABLE}" "${CONDUIT_PACK_SHADERS}"
            --slangc "${PERLIN_SLANGC}" -I "${PERLIN_SLANG_ROOT}" -I "${PERLIN_RD_SHADER_DIR}" ${_dxc_args}
            --slots "${PERLIN_SLANG_ROOT}/texture_slots.json" --targets "${_targets}"
            ${_atlas_variants} ${_depth_variants} ${_skin_variants} ${_shader_jobs}
            --cache "${CMAKE_CURRENT_BINARY_DIR}/shaders/cache"
            -o "${PERLIN_SHADER_PACK}" ${_pack_args} "${PERLIN_RD_SHADER_DIR}"
    DEPENDS ${PERLIN_SLANG_SOURCES} "${PERLIN_SLANG_ROOT}/texture_slots.json" "${CONDUIT_PACK_SHADERS}" ${_shader_compiler_dependency}
    COMMENT "Compiling slang shaders (${_targets})"
    VERBATIM)
add_custom_target(perlin_shader_pack DEPENDS "${PERLIN_SHADER_PACK}")
