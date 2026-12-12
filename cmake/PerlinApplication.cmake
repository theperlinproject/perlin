file(GLOB_RECURSE PERLIN_SOURCES CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/src/*.cpp")
list(FILTER PERLIN_SOURCES EXCLUDE REGEX "/src/network/Nbt\\.cpp")
list(FILTER PERLIN_SOURCES EXCLUDE REGEX "/src/client/features/singleplayer/EmbeddedServer\\.cpp$")
list(FILTER PERLIN_SOURCES EXCLUDE REGEX "/src/rhi/")
if(NOT ANDROID AND NOT PERLIN_IOS)
    list(FILTER PERLIN_SOURCES EXCLUDE REGEX "/src/client/platform/sdl/MobileImport[.]cpp$")
endif()
list(FILTER PERLIN_SOURCES EXCLUDE REGEX "/src/client/systems/renderer/shader/")
list(FILTER PERLIN_SOURCES EXCLUDE REGEX "/src/client/systems/renderer/gpu/")
list(FILTER PERLIN_SOURCES EXCLUDE REGEX "/src/util/GraphicsDebugger\\.cpp$")
list(FILTER PERLIN_SOURCES EXCLUDE REGEX "/src/render/")
list(FILTER PERLIN_SOURCES EXCLUDE REGEX "/src/client/systems/javashaders/")
list(FILTER PERLIN_SOURCES EXCLUDE REGEX "/src/mods/")
list(FILTER PERLIN_SOURCES EXCLUDE REGEX "/src/(src|tests)/")
if(PERLIN_WASM3)
    list(APPEND PERLIN_SOURCES ${PERLIN_API_HOST_CORE_SOURCES} ${PERLIN_API_HOST_WASM3_SOURCES})
else()
    list(APPEND PERLIN_SOURCES ${PERLIN_API_HOST_CORE_SOURCES} ${PERLIN_API_HOST_WASMEDGE_SOURCES})
endif()
if(EMSCRIPTEN)
    list(FILTER PERLIN_SOURCES EXCLUDE REGEX "/src/network/(NetherNet|Http)\\.cpp")
else()
    list(FILTER PERLIN_SOURCES EXCLUDE REGEX "_web\\.cpp$")
endif()

if(ANDROID)
    add_library(Perlin SHARED ${PERLIN_SOURCES} ${PERLIN_EMBED_SOURCE} ${PERLIN_EMBED_NAMES_SOURCE})
    set_target_properties(Perlin PROPERTIES OUTPUT_NAME main)
elseif(PERLIN_UWP)
    enable_language(RC)
    # SDL WinRT uses resource 5000 for a transparent cursor: a null CoreCursor
    # can prevent pointer events on Xbox when relative mouse mode is enabled.
    set(PERLIN_UWP_CURSOR_RC "${CMAKE_CURRENT_BINARY_DIR}/perlin_uwp_cursor.rc")
    file(WRITE "${PERLIN_UWP_CURSOR_RC}" "5000 CURSOR \"${CMAKE_CURRENT_SOURCE_DIR}/platforms/xbox/blank.cur\"\n")
    set_source_files_properties("${PERLIN_UWP_CURSOR_RC}" PROPERTIES OBJECT_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/platforms/xbox/blank.cur")
    add_executable(Perlin WIN32 ${PERLIN_SOURCES} ${PERLIN_EMBED_SOURCE} ${PERLIN_EMBED_NAMES_SOURCE} "${PERLIN_UWP_CURSOR_RC}")
elseif(WIN32)
    enable_language(RC)
    set(PERLIN_ICON_RC "${CMAKE_CURRENT_BINARY_DIR}/perlin_icon.rc")
    file(WRITE "${PERLIN_ICON_RC}" "101 ICON \"${CMAKE_CURRENT_SOURCE_DIR}/platforms/windows/perlin.ico\"\n")
    set_source_files_properties("${PERLIN_ICON_RC}" PROPERTIES OBJECT_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/platforms/windows/perlin.ico")
    add_executable(Perlin WIN32 ${PERLIN_SOURCES} ${PERLIN_EMBED_SOURCE} ${PERLIN_EMBED_NAMES_SOURCE} "${PERLIN_ICON_RC}")
elseif(PERLIN_IOS)
    add_executable(Perlin MACOSX_BUNDLE ${PERLIN_SOURCES} ${PERLIN_EMBED_SOURCE} ${PERLIN_EMBED_NAMES_SOURCE})
    set_target_properties(Perlin PROPERTIES
        MACOSX_BUNDLE_INFO_PLIST "${CMAKE_CURRENT_SOURCE_DIR}/platforms/ios/Info.plist.in"
        MACOSX_BUNDLE_BUNDLE_NAME "Perlin"
        MACOSX_BUNDLE_GUI_IDENTIFIER "io.perlin.client"
        MACOSX_BUNDLE_SHORT_VERSION_STRING "${PERLIN_BUNDLE_VERSION}"
        MACOSX_BUNDLE_BUNDLE_VERSION "${PERLIN_BUNDLE_VERSION}")

    file(GLOB PERLIN_IOS_ICONS "${CMAKE_CURRENT_SOURCE_DIR}/platforms/ios/AppIcon*.png")
    set(PERLIN_IOS_BUNDLE_FILES ${PERLIN_IOS_ICONS})

    set(PERLIN_IOS_CA_BUNDLE "/etc/ssl/cert.pem" CACHE FILEPATH "PEM bundle of trusted root certificates shipped in the app")
    if(EXISTS "${PERLIN_IOS_CA_BUNDLE}")
        configure_file("${PERLIN_IOS_CA_BUNDLE}" "${CMAKE_CURRENT_BINARY_DIR}/ios/cacert.pem" COPYONLY)
        list(APPEND PERLIN_IOS_BUNDLE_FILES "${CMAKE_CURRENT_BINARY_DIR}/ios/cacert.pem")
    else()
        message(WARNING "PERLIN_IOS_CA_BUNDLE not found: HTTPS (sign-in, downloads) will fail certificate checks")
    endif()

    set(PERLIN_ASSET_MANIFEST "" CACHE FILEPATH "assets-manifest.json to ship in the app")
    if(PERLIN_ASSET_MANIFEST AND EXISTS "${PERLIN_ASSET_MANIFEST}")
        list(APPEND PERLIN_IOS_BUNDLE_FILES "${PERLIN_ASSET_MANIFEST}")
    endif()
    add_custom_command(TARGET Perlin POST_BUILD
        COMMAND "${CMAKE_COMMAND}" -E copy_if_different ${PERLIN_IOS_BUNDLE_FILES} "$<TARGET_BUNDLE_DIR:Perlin>"
        VERBATIM)
elseif(APPLE)
    set(PERLIN_ICNS "${CMAKE_CURRENT_SOURCE_DIR}/platforms/macos/Perlin.icns")
    set_source_files_properties("${PERLIN_ICNS}" PROPERTIES MACOSX_PACKAGE_LOCATION Resources)
    add_executable(Perlin MACOSX_BUNDLE ${PERLIN_SOURCES} ${PERLIN_EMBED_SOURCE} ${PERLIN_EMBED_NAMES_SOURCE} "${PERLIN_ICNS}")
    set_target_properties(Perlin PROPERTIES
        MACOSX_BUNDLE_INFO_PLIST "${CMAKE_CURRENT_SOURCE_DIR}/platforms/macos/Info.plist.in"
        MACOSX_BUNDLE_BUNDLE_NAME "Perlin"
        MACOSX_BUNDLE_GUI_IDENTIFIER "io.perlin.client"
        MACOSX_BUNDLE_ICON_FILE "Perlin.icns"
        MACOSX_BUNDLE_SHORT_VERSION_STRING "${PERLIN_BUNDLE_VERSION}"
        MACOSX_BUNDLE_BUNDLE_VERSION "${PERLIN_BUNDLE_VERSION}")
else()
    add_executable(Perlin ${PERLIN_SOURCES} ${PERLIN_EMBED_SOURCE} ${PERLIN_EMBED_NAMES_SOURCE})
endif()

target_compile_features(Perlin PRIVATE cxx_std_23)
# Java Edition server addresses resolve _minecraft._tcp SRV records, as ServerAddress does.
if(WIN32 AND NOT PERLIN_UWP)
    target_link_libraries(Perlin PRIVATE dnsapi)
    target_compile_definitions(Perlin PRIVATE PERLIN_JAVA_SRV=1)
elseif(UNIX AND NOT ANDROID AND NOT EMSCRIPTEN AND NOT PERLIN_IOS)
    find_library(PERLIN_RESOLV_LIBRARY resolv)
    if(PERLIN_RESOLV_LIBRARY)
        target_link_libraries(Perlin PRIVATE "${PERLIN_RESOLV_LIBRARY}")
    endif()
    target_compile_definitions(Perlin PRIVATE PERLIN_JAVA_SRV=1)
endif()
