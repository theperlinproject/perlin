target_sources(Perlin PRIVATE ${PERLIN_PROTOCOL_JSON})
if(MSVC)
    set_source_files_properties(${PERLIN_PROTOCOL_JSON} PROPERTIES COMPILE_OPTIONS "/w;/bigobj")
else()
    set_source_files_properties(${PERLIN_PROTOCOL_JSON} PROPERTIES COMPILE_OPTIONS "-w")
endif()

target_include_directories(Perlin PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
    ${PERLIN_API_INCLUDE_DIRS}
    "${stb_SOURCE_DIR}"
    "${concurrentqueue_SOURCE_DIR}"
    "${glm_SOURCE_DIR}"
)
if(NOT EMSCRIPTEN)
    target_include_directories(Perlin PRIVATE "${httplib_SOURCE_DIR}" "${libdatachannel_SOURCE_DIR}/include")
endif()

target_compile_definitions(Perlin PRIVATE PERLIN_SOURCE_DIR="${CMAKE_SOURCE_DIR}" PERLIN_VERSION="${PROJECT_VERSION}"
    GLM_FORCE_DEPTH_ZERO_TO_ONE
    OPENSSL_SUPPRESS_DEPRECATED
)
if(NOT EMSCRIPTEN)
    target_compile_definitions(Perlin PRIVATE CPPHTTPLIB_OPENSSL_SUPPORT)
endif()
# Bedrock's HTTP stack never sends "Expect: 100-continue". Some signaling
# servers answer such a request early and close it, which cpp-httplib then
# reports as a read failure instead of the server's response.
target_compile_definitions(Perlin PRIVATE CPPHTTPLIB_EXPECT_100_THRESHOLD=0)

if(WIN32)
    target_compile_definitions(Perlin PRIVATE _WIN32_WINNT=0x0A00)
endif()

target_link_libraries(Perlin PRIVATE
    perlin_glslang perlin_spirv_cross
    ${PERLIN_WASM_ENGINE}
    perlin_protocol
    glaze::glaze
    miniz
    OpenSSL::Crypto
    Threads::Threads
    SDL3::SDL3
    perlin_gpu
)
add_dependencies(Perlin perlin_shader_pack)
if(NOT EMSCRIPTEN)
    target_link_libraries(Perlin PRIVATE datachannel-static OpenSSL::SSL)
endif()

if(EMSCRIPTEN)
    set(PERLIN_WEB_DIR "${CMAKE_CURRENT_SOURCE_DIR}/platforms/web")
    set_target_properties(Perlin PROPERTIES OUTPUT_NAME index SUFFIX ".html")
    target_link_options(Perlin PRIVATE
        -sWASMFS=1
        -sFORCE_FILESYSTEM=1
        -sMAX_WEBGL_VERSION=2
        -sMIN_WEBGL_VERSION=2
        -sFULL_ES3=1
        -sALLOW_MEMORY_GROWTH=1
        -sINITIAL_MEMORY=1024MB
        -sMAXIMUM_MEMORY=4GB
        -sSTACK_SIZE=8MB
        -sDEFAULT_PTHREAD_STACK_SIZE=2MB
        -sPTHREAD_POOL_SIZE=20
        -sPTHREAD_POOL_SIZE_STRICT=0
        -sFETCH=1
        -sEXIT_RUNTIME=0
        -sASSERTIONS=0
        -sENVIRONMENT=web,worker
        -sTEXTDECODER=1
        "-sEXPORTED_FUNCTIONS=_main,_malloc,_free,_perlin_nn_on_message,_perlin_nn_on_closed,_perlin_web_file_picked,_perlin_web_version,_perlin_web_has_tint"
        "-sEXPORTED_RUNTIME_METHODS=FS,callMain,ccall,cwrap,UTF8ToString,stringToUTF8,lengthBytesUTF8"
        "--js-library=${PERLIN_WEB_DIR}/library_nethernet.js"
        "--shell-file=${PERLIN_WEB_DIR}/shell.html")
    # Compile Java packs directly in C++/WASM with Tint, without a sidecar.
    option(PERLIN_WEB_JAVA_SHADERS "Build the browser Java-to-WGSL compiler" ${CONDUIT_WEBGPU})
    option(PERLIN_WEB_TINT_SELFTEST "Build the Emscripten Tint translator test CLI" OFF)
    if(PERLIN_WEB_JAVA_SHADERS AND CONDUIT_WEBGPU)
        include(cmake/PerlinWebTint.cmake)
        perlin_add_web_tint()
        target_link_libraries(perlin_gpu PRIVATE perlin_web_tint)
        target_compile_definitions(perlin_gpu PRIVATE PERLIN_HAS_TINT_TRANSLATOR=1)
        if(PERLIN_WEB_TINT_SELFTEST)
            add_executable(perlin_tint_selftest tests/web_java_shader_translator_cli.cpp)
            set_target_properties(perlin_tint_selftest PROPERTIES SUFFIX ".js")
            target_link_libraries(perlin_tint_selftest PRIVATE perlin_web_tint)
            target_link_options(perlin_tint_selftest PRIVATE -sENVIRONMENT=node -sNODERAWFS=1
                -sEXIT_RUNTIME=1 -sALLOW_MEMORY_GROWTH=1 -sSTACK_SIZE=8MB)
        endif()
    endif()
    option(PERLIN_WEB_PROFILING "Keep function names and enable runtime checks in the web build" OFF)
    if(PERLIN_WEB_PROFILING)
        target_link_options(Perlin PRIVATE --profiling-funcs -sASSERTIONS=1 -sSTACK_OVERFLOW_CHECK=2)
    endif()
    # Keep JS/CSS in the package synchronized with the linked engine, even
    # when only the static web bridge changed in an incremental build.
    file(GLOB_RECURSE PERLIN_WEB_STATIC_FILES CONFIGURE_DEPENDS "${PERLIN_WEB_DIR}/static/*")
    set_property(TARGET Perlin APPEND PROPERTY LINK_DEPENDS "${PERLIN_WEB_DIR}/library_nethernet.js" "${PERLIN_WEB_DIR}/shell.html" ${PERLIN_WEB_STATIC_FILES})
    add_custom_command(TARGET Perlin POST_BUILD
        COMMAND "${CMAKE_COMMAND}" -E copy_directory "${PERLIN_WEB_DIR}/static" "$<TARGET_FILE_DIR:Perlin>")
elseif(PERLIN_UWP)
    target_link_libraries(Perlin PRIVATE windowsapp runtimeobject d3d12 dxgi d3dcompiler ws2_32 crypt32 bcrypt iphlpapi winhttp xaudio2)
    target_link_options(Perlin PRIVATE /APPCONTAINER)
    # Stage the exact game binary and its CMake-known runtime dependencies.
    add_custom_target(perlin_uwp_stage
        COMMAND ${CMAKE_COMMAND} -E rm -rf "${CMAKE_BINARY_DIR}/uwp-stage"
        COMMAND ${CMAKE_COMMAND} -E make_directory "${CMAKE_BINARY_DIR}/uwp-stage"
        COMMAND ${CMAKE_COMMAND} -E copy "$<TARGET_FILE:Perlin>" "${CMAKE_BINARY_DIR}/uwp-stage/Perlin.exe"
        COMMAND ${CMAKE_COMMAND} -E copy $<TARGET_RUNTIME_DLLS:Perlin> "${CMAKE_BINARY_DIR}/uwp-stage"
        DEPENDS Perlin perlin_uwp_api_check COMMAND_EXPAND_LISTS VERBATIM)
elseif(WIN32)
    target_link_libraries(Perlin PRIVATE ws2_32 crypt32 dbghelp advapi32 user32 gdi32 bcrypt iphlpapi winhttp)
elseif(PERLIN_IOS)

    set(PERLIN_IOS_OBJC "${CMAKE_CURRENT_SOURCE_DIR}/src/client/platform/ios/DocumentPicker.mm")
    target_sources(Perlin PRIVATE "${PERLIN_IOS_OBJC}")
    set_source_files_properties("${PERLIN_IOS_OBJC}" PROPERTIES LANGUAGE CXX COMPILE_OPTIONS "-x;objective-c++;-fobjc-arc")
    target_link_libraries(Perlin PRIVATE "-framework Security" "-framework CoreFoundation" "-framework Foundation"
        "-framework UIKit" "-framework QuartzCore" "-framework Metal" "-framework GameController" "-framework AVFoundation"
        "-framework UniformTypeIdentifiers")
elseif(APPLE)
    target_link_libraries(Perlin PRIVATE "-framework Security" "-framework CoreFoundation")
    target_compile_definitions(Perlin PRIVATE CPPHTTPLIB_USE_CERTS_FROM_MACOSX_KEYCHAIN)
elseif(ANDROID)
    target_link_libraries(Perlin PRIVATE log android)
    if(PERLIN_ANDROID_ARM32)
        # Some 64-bit atomic operations on ILP32 require the NDK atomic runtime.
        target_link_libraries(Perlin PRIVATE atomic)
    endif()
    target_link_options(Perlin PRIVATE -Wl,--build-id=none -Wl,-z,max-page-size=16384)
elseif(NOT EMSCRIPTEN)
    target_link_libraries(Perlin PRIVATE ${CMAKE_DL_LIBS})
    if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
        target_link_options(Perlin PRIVATE -static-libstdc++ -static-libgcc)
    endif()
endif()
