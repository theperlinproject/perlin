cmake_minimum_required(VERSION 3.28)
if(NOT TARGET perlin_gpu)
    if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
        project(perlin_gpu LANGUAGES C CXX)
        set(CMAKE_CXX_STANDARD 23)
        set(CMAKE_CXX_STANDARD_REQUIRED ON)
        set(CMAKE_CXX_EXTENSIONS OFF)
        add_compile_definitions(GLM_FORCE_DEPTH_ZERO_TO_ONE)
        include("${CMAKE_CURRENT_SOURCE_DIR}/../../../../../cmake/PerlinJsonUi.cmake")
        set(PERLIN_GLM_DIR "" CACHE PATH "glm checkout for standalone builds")
        set(PERLIN_GLSLANG_DIR "" CACHE PATH "glslang checkout (java shader packs)")
        set(PERLIN_SPIRV_CROSS_DIR "" CACHE PATH "SPIRV-Cross checkout (java shader packs)")
        set(PERLIN_MINIZ_DIR "" CACHE PATH "miniz checkout (zipped java shader packs)")
        set(PERLIN_STB_DIR "" CACHE PATH "stb checkout (pack textures)")
        add_subdirectory("${CMAKE_CURRENT_SOURCE_DIR}/../../../../rhi" rhi)
        add_subdirectory("${CMAKE_CURRENT_SOURCE_DIR}/../../../../render" render)
        set(glslang_SOURCE_DIR "${PERLIN_GLSLANG_DIR}")
        set(SPIRV-Cross_SOURCE_DIR "${PERLIN_SPIRV_CROSS_DIR}")
        set(stb_SOURCE_DIR "${PERLIN_STB_DIR}")
        include("${CMAKE_CURRENT_SOURCE_DIR}/../../../../../cmake/PerlinJavaShaders.cmake")

        file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/miniz_gen/miniz_export.h" "#pragma once\n#define MINIZ_EXPORT\n")
        add_library(miniz STATIC "${PERLIN_MINIZ_DIR}/miniz.c" "${PERLIN_MINIZ_DIR}/miniz_tdef.c" "${PERLIN_MINIZ_DIR}/miniz_tinfl.c"
                    "${PERLIN_MINIZ_DIR}/miniz_zip.c")
        target_include_directories(miniz PUBLIC "${PERLIN_MINIZ_DIR}" "${CMAKE_CURRENT_BINARY_DIR}/miniz_gen")
    endif()

    file(GLOB PERLIN_JSHADER_SOURCES CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/../../javashaders/*.cpp")
    add_library(perlin_gpu STATIC
        ${PERLIN_JSHADER_SOURCES}
        pack/JavaPack.cpp
        pack/Textures.cpp
        pack/Programs.cpp
        pack/Bindings.cpp
        pack/JavaPackAtlas.cpp
        pack/JavaPackFrame.cpp
        pack/Geometry.cpp
        pack/ExternalDraws.cpp
        pack/JavaProgramCache.cpp
        pack/PackConvert.cpp
        pack/PackSkyMesh.cpp
        pack/GeometryProbe.cpp
        passes/PostEffectPlan.cpp
        passes/ShadowMath.cpp
        device/GpuCore.cpp
        device/GpuFrame.cpp
        transfer/Staging.cpp
        transfer/Uploads.cpp
        transfer/ScatterAndReadback.cpp
        mods/ModGpuHub.cpp
        mods/ModGpu.cpp
        mods/ModGpuRun.cpp
        mods/ModGpuBindings.cpp
        mods/ModGpuPass.cpp
        mods/ModGpuCommands.cpp
        terrain/ChunkMeshStore.cpp
        terrain/ChunkUploads.cpp
        terrain/ChunkSelection.cpp
        terrain/GpuTerrain.cpp
        terrain/TerrainFaces.cpp
        terrain/Culling.cpp
        terrain/GpuChunkCull.cpp
        device/GpuFeatures.cpp
        device/SafeMode.cpp
        context/RenderContextRhi.cpp
        passes/Resources.cpp
        passes/DrawCommands.cpp
        passes/Frame.cpp
        context/RenderContextRhiJava.cpp
        context/RenderContextRhiPack.cpp
        context/RenderContextRhiPost.cpp
        passes/PostTargets.cpp
        passes/PostEffects.cpp
        passes/FrameGeneration.cpp
        passes/StageRecording.cpp
        context/RenderContextRhiShadow.cpp
        context/RenderContextRhiUi.cpp
        context/RenderContextRhiSkin.cpp
        context/RenderContextRhiWorld.cpp
        passes/Atlas.cpp
        passes/Sky.cpp
        ../../../../util/GraphicsDebugger.cpp)
    if(PERLIN_SHADER_PACK_PREBUILT)
        target_compile_definitions(perlin_gpu PRIVATE PERLIN_PREBUILT_PARTICLE_LAYOUT=1)
    endif()
    target_include_directories(perlin_gpu PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/../../../..")

    set(_wg_hlsl "${CMAKE_CURRENT_SOURCE_DIR}/../../../../shaders/hlsl/terrain_cull_graph.hlsl")
    set(_wg_cpp "${CMAKE_CURRENT_BINARY_DIR}/generated/TerrainGraphDxil.cpp")
    set(_wg_dxc "")
    if(CONDUIT_D3D12 AND PERLIN_DXC_LIBS)
        foreach(_candidate "${PERLIN_DXC_LIBS}/dxc.exe" "${PERLIN_DXC_LIBS}/../bin/dxc" "${PERLIN_DXC_LIBS}/dxc")
            if(EXISTS "${_candidate}" AND NOT _wg_dxc)
                set(_wg_dxc "${_candidate}")
            endif()
        endforeach()
    endif()
    if(_wg_dxc)
        set(_wg_dxil "${CMAKE_CURRENT_BINARY_DIR}/generated/terrain_cull_graph.dxil")
        add_custom_command(OUTPUT "${_wg_cpp}"
            COMMAND ${CMAKE_COMMAND} -E make_directory "${CMAKE_CURRENT_BINARY_DIR}/generated"
            COMMAND ${CMAKE_COMMAND} -E env "LD_LIBRARY_PATH=${PERLIN_DXC_LIBS}" "${_wg_dxc}" -T lib_6_8 -HV 2021 -O3
                    -Fo "${_wg_dxil}" "${_wg_hlsl}"
            COMMAND ${CMAKE_COMMAND} -DINPUT=${_wg_dxil} -DOUTPUT=${_wg_cpp} -DSYMBOL=kTerrainGraphDxil
                    -DNAMESPACE=perlin::gpu -P "${CMAKE_CURRENT_SOURCE_DIR}/../../../../../cmake/EmbedBinary.cmake"
            DEPENDS "${_wg_hlsl}" "${CMAKE_CURRENT_SOURCE_DIR}/../../../../../cmake/EmbedBinary.cmake"
            COMMENT "Compiling the terrain work graph (lib_6_8)"
            VERBATIM)
    else()
        file(WRITE "${_wg_cpp}.in" "#include <cstddef>\nnamespace perlin::gpu {\n    extern const unsigned char kTerrainGraphDxil[] = {0};\n    extern const size_t kTerrainGraphDxilSize = 0;\n}\n")
        configure_file("${_wg_cpp}.in" "${_wg_cpp}" COPYONLY)
    endif()
    target_sources(perlin_gpu PRIVATE "${_wg_cpp}")
    if(PERLIN_API_INCLUDE_DIRS)
        target_include_directories(perlin_gpu PUBLIC ${PERLIN_API_INCLUDE_DIRS})
    elseif(PERLIN_API_DIR)
        target_include_directories(perlin_gpu PUBLIC "${PERLIN_API_DIR}/sdk")
    endif()

    find_package(Threads REQUIRED)
    target_link_libraries(perlin_gpu PUBLIC jsonui::jsonui conduit::conduit perlin_glslang perlin_spirv_cross miniz Threads::Threads ${CMAKE_DL_LIBS})
    if(CMAKE_SYSTEM_NAME MATCHES "BSD")

        target_compile_options(perlin_gpu PUBLIC -pthread)
        target_link_options(perlin_gpu INTERFACE -pthread)
    endif()
    if(stb_SOURCE_DIR)
        target_include_directories(perlin_gpu PRIVATE "${stb_SOURCE_DIR}")
    endif()
    if(PERLIN_GLM_DIR)
        target_include_directories(perlin_gpu PUBLIC "${PERLIN_GLM_DIR}")
    endif()
    target_sources(perlin_gpu PRIVATE device/FrameLatency.cpp)
    if(WIN32 AND MSVC AND CMAKE_SIZEOF_VOID_P EQUAL 8 AND NOT PERLIN_UWP AND NOT PERLIN_TARGET_ARM64 AND NOT CMAKE_SYSTEM_NAME STREQUAL "WindowsStore")
        set(PERLIN_NVAPI_DIR "" CACHE PATH "NVAPI SDK root containing nvapi.h")
        set(PERLIN_AFTERMATH_DIR "" CACHE PATH "Nsight Aftermath SDK root containing include and lib")
        if(PERLIN_NVAPI_DIR)
            find_library(PERLIN_NVAPI_IMPORT NAMES nvapi64 PATHS "${PERLIN_NVAPI_DIR}/amd64" NO_DEFAULT_PATH REQUIRED)
            target_include_directories(perlin_gpu SYSTEM PRIVATE "${PERLIN_NVAPI_DIR}")
            target_compile_definitions(perlin_gpu PRIVATE PERLIN_HAS_NVAPI=1)
            target_link_libraries(perlin_gpu PRIVATE "${PERLIN_NVAPI_IMPORT}")
        endif()
        if(PERLIN_AFTERMATH_DIR)
            find_library(PERLIN_AFTERMATH_IMPORT NAMES GFSDK_Aftermath_Lib.x64 PATHS "${PERLIN_AFTERMATH_DIR}/lib/x64" NO_DEFAULT_PATH REQUIRED)
            target_include_directories(perlin_gpu SYSTEM PRIVATE "${PERLIN_AFTERMATH_DIR}/include")
            target_compile_definitions(perlin_gpu PRIVATE PERLIN_HAS_AFTERMATH=1)
            target_link_libraries(perlin_gpu PRIVATE "${PERLIN_AFTERMATH_IMPORT}")
        endif()
        set(PERLIN_AGS_DIR "" CACHE PATH "AMD AGS SDK root containing ags_lib")
        set(PERLIN_XESS_DIR "" CACHE PATH "Intel XeSS SDK root containing inc/xell and lib")
        if(PERLIN_AGS_DIR)
            find_library(PERLIN_AGS_IMPORT NAMES amd_ags_x64 PATHS "${PERLIN_AGS_DIR}/ags_lib/lib" NO_DEFAULT_PATH REQUIRED)
            target_include_directories(perlin_gpu SYSTEM PRIVATE "${PERLIN_AGS_DIR}/ags_lib/inc")
            target_compile_definitions(perlin_gpu PRIVATE PERLIN_HAS_AGS=1)
            target_link_libraries(perlin_gpu PRIVATE "${PERLIN_AGS_IMPORT}")
        endif()
        if(PERLIN_XESS_DIR)
            find_library(PERLIN_XELL_IMPORT NAMES libxell PATHS "${PERLIN_XESS_DIR}/lib" NO_DEFAULT_PATH REQUIRED)
            target_include_directories(perlin_gpu SYSTEM PRIVATE "${PERLIN_XESS_DIR}/inc")
            target_compile_definitions(perlin_gpu PRIVATE PERLIN_HAS_XELL=1)
            target_link_libraries(perlin_gpu PRIVATE "${PERLIN_XELL_IMPORT}")
        endif()
    endif()
endif()
