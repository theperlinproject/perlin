if(PERLIN_WASM3)
CPMAddPackage(NAME wasm3 GITHUB_REPOSITORY wasm3/wasm3 GIT_TAG 28ecb9af6d2040e474a70f7cb7f43666740141fb DOWNLOAD_ONLY YES)
set(WASM3_CORE_SOURCES m3_bind.c m3_code.c m3_compile.c m3_core.c m3_env.c m3_exec.c m3_function.c m3_info.c m3_module.c m3_parse.c m3_validate.c)
list(TRANSFORM WASM3_CORE_SOURCES PREPEND "${wasm3_SOURCE_DIR}/source/")
add_library(wasm3_core STATIC ${WASM3_CORE_SOURCES})
target_include_directories(wasm3_core PUBLIC "${wasm3_SOURCE_DIR}/source")
target_compile_definitions(wasm3_core PRIVATE d_m3HasTracer=0)
if(PERLIN_NEW_BSD)
    target_compile_definitions(wasm3_core PRIVATE d_m3GuardedMemory=0
        d_m3HasThreadStackProbe=1 d_m3MaxNativeStack=262144)
    find_package(Threads REQUIRED)
    target_link_libraries(wasm3_core PUBLIC Threads::Threads)
    if(PERLIN_OPENBSD)
        # OpenBSD has pthread_stackseg_np, not pthread_getattr_np. The include is
        # scoped to the one upstream TU using these calls, and never remaps a stack.
        set_property(SOURCE "${wasm3_SOURCE_DIR}/source/m3_core.c" APPEND PROPERTY COMPILE_OPTIONS
            -include "${CMAKE_CURRENT_LIST_DIR}/wasm3/OpenBsdStack.h")
    endif()
endif()
# GCC before 15 cannot promise mandatory tail calls. Use the checked dispatch
# fallback on NetBSD with that compiler, as on Android ARM32.
set(_perlin_wasm_checked_dispatch OFF)
if(PERLIN_ANDROID_ARM32 OR (PERLIN_NETBSD AND CMAKE_C_COMPILER_ID STREQUAL "GNU" AND CMAKE_C_COMPILER_VERSION VERSION_LESS 15))
    set(_perlin_wasm_checked_dispatch ON)
endif()
if(PERLIN_ANDROID_ARM32)
    # Avoid a multi-GiB reservation on an ILP32 process. These are per-memory
    # limits; loading many plugins can still exhaust the process address space.
    target_compile_definitions(wasm3_core PRIVATE d_m3GuardedMemory=0
        d_m3MaxLinearMemoryPages=4096 d_m3MaxNativeStack=524288)
endif()
if(PERLIN_IOS)
    # A guarded memory reserves 8 GiB of addresses. An iOS process only has a few, and the GPU needs them.
    target_compile_definitions(wasm3_core PRIVATE d_m3GuardedMemory=0)
endif()
if(_perlin_wasm_checked_dispatch)
    target_compile_definitions(wasm3_core PRIVATE M3_HAS_TAIL_CALL=0 d_m3CanTailCall=0 d_m3PreloadNextOp=0)
    # LLVM/NDK ARMv7 cannot lower all of wasm3's mandatory tail calls.
    # Preserve ordinary sibling-call optimisation, but check the native stack
    # at opcode dispatch and iterate constant expressions with no runtime.
    # No edits to the fetched dependency and no change to other architectures.
    target_sources(wasm3_core PRIVATE "${CMAKE_CURRENT_LIST_DIR}/wasm3/Arm32Dispatch.c")
    # Include only in the opcode/entry translation units. Forcing it into
    # m3_core.c would precede that file's libc feature-test macros.
    set_property(SOURCE "${wasm3_SOURCE_DIR}/source/m3_compile.c"
        "${wasm3_SOURCE_DIR}/source/m3_env.c" APPEND PROPERTY COMPILE_OPTIONS
        -include "${CMAKE_CURRENT_LIST_DIR}/wasm3/Arm32Dispatch.h")
endif()

if(CMAKE_SYSTEM_NAME STREQUAL "FreeBSD")
    target_compile_definitions(wasm3_core PRIVATE MAP_NORESERVE=0)
endif()
if(EMSCRIPTEN)
    target_compile_options(wasm3_core PRIVATE -w -mtail-call)
elseif(NOT MSVC)
    target_compile_options(wasm3_core PRIVATE -w)
endif()
set_target_properties(wasm3_core PROPERTIES POSITION_INDEPENDENT_CODE ON C_STANDARD 11)
set(PERLIN_WASM_ENGINE wasm3_core)
else()
set(_wasmtime_version 48.0.12)
if(PERLIN_TARGET_ARM64)
    set(_wasmtime_arch aarch64)
else()
    set(_wasmtime_arch x86_64)
endif()
if(WIN32)
    set(_wasmtime_os windows)
elseif(APPLE)
    set(_wasmtime_os macos)
elseif(ANDROID)
    set(_wasmtime_os android)
else()
    set(_wasmtime_os linux)
endif()
set(_wasmtime_sha256_aarch64_android cc841be89fc32febeba7efa341309ace281fa17180040455a84bca41795bde46)
set(_wasmtime_sha256_aarch64_linux 2c2407ed739838156898a7b07f66ff79785a50ecf05340e942b3ea5f29057423)
set(_wasmtime_sha256_aarch64_macos 68d78134443917d4b57c32c5c899f48a78d0c0916c82f12e448ee52ada45876d)
set(_wasmtime_sha256_aarch64_windows 8c16880f75e37093aea412f34b2464ff968a712bef676f07ac1b02e6ce6a9ab6)
set(_wasmtime_sha256_x86_64_android 5a1cbd85ae427464c049b91701772e3b95270b93dd0f600df62636627a9aa11d)
set(_wasmtime_sha256_x86_64_linux 90dc896b79480ac4725cad43cb2a3b9173eaf7501e3bdae919dc1c285723455c)
set(_wasmtime_sha256_x86_64_macos 6003b71bfc41a1bc9ca327e14c45236206438ff8f2124c0b8a9d5ad8bbbfa3ee)
set(_wasmtime_sha256_x86_64_windows 80895ddec6efef0d59efb3ea0cb5faac0d726d3c48f7e7fe800d0820bfbbfbdd)
if(WIN32)
    set(_wasmtime_archive zip)
else()
    set(_wasmtime_archive tar.xz)
endif()
set(_wasmtime_name "wasmtime-v${_wasmtime_version}-${_wasmtime_arch}-${_wasmtime_os}-c-api")
CPMAddPackage(NAME wasmtime VERSION ${_wasmtime_version}
    URL "https://github.com/bytecodealliance/wasmtime/releases/download/v${_wasmtime_version}/${_wasmtime_name}.${_wasmtime_archive}"
    URL_HASH SHA256=${_wasmtime_sha256_${_wasmtime_arch}_${_wasmtime_os}}
    DOWNLOAD_ONLY YES)
add_library(perlin_wasmtime INTERFACE)
target_include_directories(perlin_wasmtime SYSTEM INTERFACE "${wasmtime_SOURCE_DIR}/include")
if(WIN32)
    target_compile_definitions(perlin_wasmtime INTERFACE LIBWASM_STATIC WASI_API_EXTERN=)
    target_link_libraries(perlin_wasmtime INTERFACE "${wasmtime_SOURCE_DIR}/lib/wasmtime.lib"
        ws2_32 advapi32 userenv ntdll shell32 ole32 bcrypt)
else()
    target_link_libraries(perlin_wasmtime INTERFACE "${wasmtime_SOURCE_DIR}/lib/libwasmtime.a"
        Threads::Threads ${CMAKE_DL_LIBS} m)
endif()
set(PERLIN_WASM_ENGINE perlin_wasmtime)
endif()
