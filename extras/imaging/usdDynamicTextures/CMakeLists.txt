cmake_minimum_required(VERSION 3.23)

project(usdDynamicTextures VERSION 0.1.0 LANGUAGES C CXX)

if(APPLE)
    enable_language(OBJCXX)
endif()

# ---------------------------------------------------------------------------
# Live OpenUSD install / build configuration
# ---------------------------------------------------------------------------
set(USD_ROOT "/Users/domenico/usd-261029"
    CACHE PATH "Installed OpenUSD root containing pxrConfig.cmake")
if(DEFINED ENV{USD_ROOT} AND NOT "$ENV{USD_ROOT}" STREQUAL "")
    set(USD_ROOT "$ENV{USD_ROOT}" CACHE PATH "Installed OpenUSD root containing pxrConfig.cmake" FORCE)
endif()

list(PREPEND CMAKE_PREFIX_PATH "${USD_ROOT}")
# Installed pxrTargets.cmake references imported OpenGL::GL (via garch).
find_package(OpenGL REQUIRED)
find_package(pxr CONFIG REQUIRED)

if(NOT PXR_VERSION STREQUAL "2702")
    message(FATAL_ERROR
        "usdDynamicTextures targets OpenUSD 0.27.2 (PXR_VERSION 2702); "
        "found PXR_VERSION=${PXR_VERSION} under USD_ROOT=${USD_ROOT}")
endif()

set(DYNTEX_PLUGIN_NAME "hdStDynamicTextures" CACHE STRING "Plugin package name")
# Match the feature defines used to compile the installed hdSt library so
# class layouts in headers (e.g. HdStResourceRegistry) are ABI-compatible.
set(DYNTEX_USD_COMPILE_DEFINITIONS
    PXR_GL_SUPPORT_ENABLED
    PXR_MATERIALX_SUPPORT_ENABLED
    PXR_METAL_SUPPORT_ENABLED
    PXR_OIIO_PLUGIN_ENABLED
)
# Keep the build/dev staging layout separate from the install staging tree so
# CMake's install_name_tool RPATH rewrite does not modify a file in place.
set(DYNTEX_PLUGIN_OUTPUT_DIR "${CMAKE_BINARY_DIR}/plugin/usd")

if(NOT DEFINED CMAKE_INSTALL_PREFIX OR CMAKE_INSTALL_PREFIX_INITIALIZED_TO_DEFAULT)
    set(CMAKE_INSTALL_PREFIX "${CMAKE_BINARY_DIR}/stage" CACHE PATH "Install prefix" FORCE)
endif()

# ---------------------------------------------------------------------------
# Optional FFmpeg-backed file-video provider (Homebrew FFmpeg on macOS).
# Detection is explicit at configure time; set DYNTEX_REQUIRE_FFMPEG=ON to
# fail instead of skipping when FFmpeg is unavailable.
# ---------------------------------------------------------------------------
option(DYNTEX_ENABLE_FFMPEG "Build FFmpeg-backed file-video provider" ON)
option(DYNTEX_REQUIRE_FFMPEG "Fail configure if FFmpeg is not found" OFF)
set(DYNTEX_FFMPEG_FOUND FALSE)
if(DYNTEX_ENABLE_FFMPEG)
    set(_dyntex_ffmpeg_hints "")
    if(DYNTEX_FFMPEG_ROOT)
        list(APPEND _dyntex_ffmpeg_hints
            "${DYNTEX_FFMPEG_ROOT}"
            "${DYNTEX_FFMPEG_ROOT}/include"
            "${DYNTEX_FFMPEG_ROOT}/lib")
    endif()
    find_program(_DYNTEX_BREW_EXECUTABLE brew)
    if(_DYNTEX_BREW_EXECUTABLE)
        execute_process(
            COMMAND "${_DYNTEX_BREW_EXECUTABLE}" --prefix ffmpeg
            OUTPUT_VARIABLE _dyntex_ffmpeg_brew_prefix
            OUTPUT_STRIP_TRAILING_WHITESPACE
            ERROR_QUIET
            RESULT_VARIABLE _dyntex_ffmpeg_brew_result)
        if(_dyntex_ffmpeg_brew_result EQUAL 0 AND _dyntex_ffmpeg_brew_prefix)
            list(APPEND _dyntex_ffmpeg_hints "${_dyntex_ffmpeg_brew_prefix}")
        endif()
    endif()
    list(APPEND _dyntex_ffmpeg_hints
        /opt/homebrew/opt/ffmpeg
        /opt/homebrew
        /usr/local/opt/ffmpeg
        /usr/local)

    find_path(DYNTEX_FFMPEG_INCLUDE_DIR libavformat/avformat.h
        HINTS ${_dyntex_ffmpeg_hints}
        PATH_SUFFIXES include)
    find_library(DYNTEX_FFMPEG_AVFORMAT_LIBRARY avformat
        HINTS ${_dyntex_ffmpeg_hints} PATH_SUFFIXES lib)
    find_library(DYNTEX_FFMPEG_AVCODEC_LIBRARY avcodec
        HINTS ${_dyntex_ffmpeg_hints} PATH_SUFFIXES lib)
    find_library(DYNTEX_FFMPEG_AVUTIL_LIBRARY avutil
        HINTS ${_dyntex_ffmpeg_hints} PATH_SUFFIXES lib)
    find_library(DYNTEX_FFMPEG_SWSCALE_LIBRARY swscale
        HINTS ${_dyntex_ffmpeg_hints} PATH_SUFFIXES lib)

    if(DYNTEX_FFMPEG_INCLUDE_DIR AND
       DYNTEX_FFMPEG_AVFORMAT_LIBRARY AND
       DYNTEX_FFMPEG_AVCODEC_LIBRARY AND
       DYNTEX_FFMPEG_AVUTIL_LIBRARY AND
       DYNTEX_FFMPEG_SWSCALE_LIBRARY)
        set(DYNTEX_FFMPEG_FOUND TRUE)
        set(DYNTEX_FFMPEG_LIBRARIES
            ${DYNTEX_FFMPEG_AVFORMAT_LIBRARY}
            ${DYNTEX_FFMPEG_AVCODEC_LIBRARY}
            ${DYNTEX_FFMPEG_AVUTIL_LIBRARY}
            ${DYNTEX_FFMPEG_SWSCALE_LIBRARY})
        message(STATUS "usdDynamicTextures: FFmpeg provider enabled "
            "(include=${DYNTEX_FFMPEG_INCLUDE_DIR}, "
            "avformat=${DYNTEX_FFMPEG_AVFORMAT_LIBRARY})")
    else()
        if(DYNTEX_REQUIRE_FFMPEG)
            message(FATAL_ERROR
                "usdDynamicTextures: FFmpeg provider requested "
                "(DYNTEX_REQUIRE_FFMPEG=ON) but libavformat/libavcodec/"
                "libavutil/libswscale were not found. Install Homebrew "
                "ffmpeg or set DYNTEX_FFMPEG_ROOT.")
        else()
            message(STATUS
                "usdDynamicTextures: FFmpeg not found; skipping optional "
                "FFmpeg video provider/tests (install Homebrew ffmpeg or set "
                "DYNTEX_FFMPEG_ROOT; use -DDYNTEX_REQUIRE_FFMPEG=ON to fail)")
        endif()
    endif()
endif()
if(NOT DYNTEX_ENABLE_FFMPEG)
    message(STATUS "usdDynamicTextures: FFmpeg provider disabled (DYNTEX_ENABLE_FFMPEG=OFF)")
endif()

# ---------------------------------------------------------------------------
# Plugin library
# ---------------------------------------------------------------------------
set(DYNTEX_PLUGIN_SOURCES
    src/plugin/ProbeSceneIndexPlugin.cpp
    src/plugin/DynamicTextureHost.cpp
    src/plugin/DynamicTextureHostSceneIndexPlugin.cpp
    src/plugin/PluginExports.cpp
    src/contract/DynamicTextureRegistry.cpp
    src/contract/DynamicTextureScheduler.cpp
    src/contract/SyntheticProviders.cpp
    src/contract/CompositeTextureSource.cpp
    src/plugin/HdStDynamicTextureAdapter.cpp
)

if(APPLE)
    list(APPEND DYNTEX_PLUGIN_SOURCES
        src/video/FileVideoProvider.mm
        src/plugin/HdStVideoTextureBridge.mm
    )
    set_source_files_properties(
        src/video/FileVideoProvider.mm
        src/plugin/HdStVideoTextureBridge.mm
        PROPERTIES COMPILE_FLAGS "-fobjc-arc"
    )
endif()
if(DYNTEX_FFMPEG_FOUND)
    list(APPEND DYNTEX_PLUGIN_SOURCES
        src/video/FFmpegVideoProvider.cpp
    )
endif()

add_library(${DYNTEX_PLUGIN_NAME} SHARED ${DYNTEX_PLUGIN_SOURCES})

set_target_properties(${DYNTEX_PLUGIN_NAME} PROPERTIES
    PREFIX ""
    OUTPUT_NAME "${DYNTEX_PLUGIN_NAME}"
    LIBRARY_OUTPUT_DIRECTORY "${DYNTEX_PLUGIN_OUTPUT_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${DYNTEX_PLUGIN_OUTPUT_DIR}"
    CXX_STANDARD 17
    CXX_STANDARD_REQUIRED ON
    CXX_EXTENSIONS OFF
    BUILD_RPATH "${USD_ROOT}/lib"
    INSTALL_RPATH "@loader_path/../../lib"
    INSTALL_NAME_DIR "@rpath"
)

target_include_directories(${DYNTEX_PLUGIN_NAME}
    PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/include"
        "${CMAKE_CURRENT_SOURCE_DIR}/src"
)
if(DYNTEX_FFMPEG_FOUND)
    target_include_directories(${DYNTEX_PLUGIN_NAME} PRIVATE
        "${DYNTEX_FFMPEG_INCLUDE_DIR}")
endif()

# Public OpenUSD libraries needed by the contract/plugin. Keep this list
# intentionally generic; Apple video frameworks are linked when available so
# later provider sources can be added without changing the build scaffold.
target_link_libraries(${DYNTEX_PLUGIN_NAME} PRIVATE
    hd
    hdSt
    hdsi
    hgi
    hgiMetal
    sdr
    plug
    tf
    vt
    gf
    ar
    arch
    sdf
    work
)

if(APPLE)
    target_link_libraries(${DYNTEX_PLUGIN_NAME} PRIVATE
        "-framework AVFoundation"
        "-framework CoreMedia"
        "-framework CoreVideo"
        "-framework IOSurface"
        "-framework Metal"
        "-framework VideoToolbox"
    )
endif()
if(DYNTEX_FFMPEG_FOUND)
    target_link_libraries(${DYNTEX_PLUGIN_NAME} PRIVATE
        ${DYNTEX_FFMPEG_LIBRARIES})
    target_compile_definitions(${DYNTEX_PLUGIN_NAME} PRIVATE
        DYNTEX_ENABLE_FFMPEG=1)
endif()

target_compile_definitions(${DYNTEX_PLUGIN_NAME} PRIVATE
    DYNTEX_PLUGIN_NAME="${DYNTEX_PLUGIN_NAME}"
    DYNTEX_PLUGIN_VERSION="${PROJECT_VERSION}"
    DYNTEX_VIDEO_SHADER_SOURCE_PATH="${CMAKE_CURRENT_SOURCE_DIR}/plugin/resources/videoTexture.glslfx"
    ${DYNTEX_USD_COMPILE_DEFINITIONS}
)

# ---------------------------------------------------------------------------
# Plugin resources (mirror installed OpenUSD plugin layout)
# ---------------------------------------------------------------------------
set(DYNTEX_PLUGIN_STAGE_DIR "${DYNTEX_PLUGIN_OUTPUT_DIR}/${DYNTEX_PLUGIN_NAME}")
set(DYNTEX_PLUGIN_RESOURCE_DIR "${DYNTEX_PLUGIN_STAGE_DIR}/resources")

configure_file(
    "${CMAKE_CURRENT_SOURCE_DIR}/plugin/plugInfo.json.in"
    "${DYNTEX_PLUGIN_RESOURCE_DIR}/plugInfo.json"
    @ONLY
)
if(APPLE)
    configure_file(
        "${CMAKE_CURRENT_SOURCE_DIR}/plugin/resources/videoTexture.glslfx"
        "${DYNTEX_PLUGIN_RESOURCE_DIR}/videoTexture.glslfx"
        COPYONLY
    )
endif()

# Make sure a plain `cmake --build` produces a complete loadable layout.
add_custom_target(${DYNTEX_PLUGIN_NAME}_stage ALL
    DEPENDS ${DYNTEX_PLUGIN_NAME}
    COMMENT "Staging ${DYNTEX_PLUGIN_NAME} plugin resources"
)
add_dependencies(${DYNTEX_PLUGIN_NAME}_stage ${DYNTEX_PLUGIN_NAME})

install(TARGETS ${DYNTEX_PLUGIN_NAME}
    LIBRARY DESTINATION "plugin/usd"
    RUNTIME DESTINATION "plugin/usd"
)
install(FILES "${DYNTEX_PLUGIN_RESOURCE_DIR}/plugInfo.json"
    DESTINATION "plugin/usd/${DYNTEX_PLUGIN_NAME}/resources"
)
if(APPLE)
    install(FILES "${DYNTEX_PLUGIN_RESOURCE_DIR}/videoTexture.glslfx"
        DESTINATION "plugin/usd/${DYNTEX_PLUGIN_NAME}/resources"
    )
endif()
install(DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/include/"
    DESTINATION "include"
    OPTIONAL
)

# ---------------------------------------------------------------------------
# Tests / probes
# ---------------------------------------------------------------------------
include(CTest)

if(BUILD_TESTING)
    # Python 3.13 from the live OpenUSD install (pxrConfig.cmake normally
    # resolves this via Python3_EXECUTABLE; allow an explicit override).
    if(NOT DEFINED DYNTEX_PYTHON_EXECUTABLE)
        if(DEFINED Python3_EXECUTABLE AND EXISTS "${Python3_EXECUTABLE}")
            set(DYNTEX_PYTHON_EXECUTABLE "${Python3_EXECUTABLE}")
        elseif(EXISTS "/Users/domenico/bin/miniconda3/bin/python")
            set(DYNTEX_PYTHON_EXECUTABLE "/Users/domenico/bin/miniconda3/bin/python")
        else()
            find_package(Python3 COMPONENTS Interpreter REQUIRED)
            set(DYNTEX_PYTHON_EXECUTABLE "${Python3_EXECUTABLE}")
        endif()
    endif()

    add_test(
        NAME dyntex_plugin_probe
        COMMAND
            "${DYNTEX_PYTHON_EXECUTABLE}"
            "${CMAKE_CURRENT_SOURCE_DIR}/scripts/probe_plugin.py"
            --usd-root "${USD_ROOT}"
            --plugin-resource-dir "${DYNTEX_PLUGIN_RESOURCE_DIR}"
            --plugin-name "${DYNTEX_PLUGIN_NAME}"
            --probe-type "HdDynamicTextureProbeSceneIndexPlugin"
    )
    set_tests_properties(dyntex_plugin_probe PROPERTIES
        ENVIRONMENT "DYLD_LIBRARY_PATH=${USD_ROOT}/lib"
    )

    # Contract header compilation/public-surface smoke (no hdSt link needed).
    add_executable(dyntex_contract_header_smoke
        src/contract/ContractHeaderSmoke.cpp
    )
    set_target_properties(dyntex_contract_header_smoke PROPERTIES
        CXX_STANDARD 17
        CXX_STANDARD_REQUIRED ON
        CXX_EXTENSIONS OFF
        BUILD_RPATH "${USD_ROOT}/lib"
    )
    target_include_directories(dyntex_contract_header_smoke PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/include"
    )
    target_link_libraries(dyntex_contract_header_smoke PRIVATE
        gf
        tf
        vt
    )
    add_test(
        NAME dyntex_contract_header_smoke
        COMMAND dyntex_contract_header_smoke
    )
    set_tests_properties(dyntex_contract_header_smoke PROPERTIES
        ENVIRONMENT "DYLD_LIBRARY_PATH=${USD_ROOT}/lib"
    )

    # Scaffold smoke: links the plugin/contract library and checks registry
    # factory/provider resolution plus scheduler header types compile.
    add_executable(dyntex_contract_scaffold_smoke
        src/contract/ContractScaffoldSmoke.cpp
    )
    set_target_properties(dyntex_contract_scaffold_smoke PROPERTIES
        CXX_STANDARD 17
        CXX_STANDARD_REQUIRED ON
        CXX_EXTENSIONS OFF
        BUILD_RPATH "${USD_ROOT}/lib;${DYNTEX_PLUGIN_OUTPUT_DIR}"
    )
    target_include_directories(dyntex_contract_scaffold_smoke PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/include"
    )
    target_link_libraries(dyntex_contract_scaffold_smoke PRIVATE
        ${DYNTEX_PLUGIN_NAME}
        gf
        tf
        vt
    )
    add_test(
        NAME dyntex_contract_scaffold_smoke
        COMMAND dyntex_contract_scaffold_smoke
    )
    set_tests_properties(dyntex_contract_scaffold_smoke PROPERTIES
        ENVIRONMENT "DYLD_LIBRARY_PATH=${USD_ROOT}/lib;${DYNTEX_PLUGIN_OUTPUT_DIR}"
    )

    # Scheduler/readiness/generation deterministic smoke tests (no GPU).
    add_executable(dyntex_scheduler_smoke
        src/contract/SchedulerSmokeTests.cpp
    )
    set_target_properties(dyntex_scheduler_smoke PROPERTIES
        CXX_STANDARD 17
        CXX_STANDARD_REQUIRED ON
        CXX_EXTENSIONS OFF
        BUILD_RPATH "${USD_ROOT}/lib;${DYNTEX_PLUGIN_OUTPUT_DIR}"
    )
    target_include_directories(dyntex_scheduler_smoke PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/include"
    )
    target_link_libraries(dyntex_scheduler_smoke PRIVATE
        ${DYNTEX_PLUGIN_NAME}
        gf
        tf
        vt
    )
    add_test(
        NAME dyntex_scheduler_smoke
        COMMAND dyntex_scheduler_smoke
    )
    set_tests_properties(dyntex_scheduler_smoke PROPERTIES
        ENVIRONMENT "DYLD_LIBRARY_PATH=${USD_ROOT}/lib;${DYNTEX_PLUGIN_OUTPUT_DIR}"
    )

    # Synthetic providers smoke (timecode 8x8 font, pattern, image sequence, live camera).
    add_executable(dyntex_synthetic_providers_smoke
        src/contract/SyntheticProvidersSmokeTests.cpp
    )
    set_target_properties(dyntex_synthetic_providers_smoke PROPERTIES
        CXX_STANDARD 17
        CXX_STANDARD_REQUIRED ON
        CXX_EXTENSIONS OFF
        BUILD_RPATH "${USD_ROOT}/lib;${DYNTEX_PLUGIN_OUTPUT_DIR}"
    )
    target_include_directories(dyntex_synthetic_providers_smoke PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/include"
    )
    target_link_libraries(dyntex_synthetic_providers_smoke PRIVATE
        ${DYNTEX_PLUGIN_NAME}
        gf
        tf
        vt
    )
    add_test(
        NAME dyntex_synthetic_providers_smoke
        COMMAND dyntex_synthetic_providers_smoke
    )
    set_tests_properties(dyntex_synthetic_providers_smoke PROPERTIES
        ENVIRONMENT "DYLD_LIBRARY_PATH=${USD_ROOT}/lib;${DYNTEX_PLUGIN_OUTPUT_DIR}"
    )

    if(APPLE)
        # Apple file-video provider smoke (AVFoundation/VideoToolbox decode,
        # zero-copy CVPixelBuffer/IOSurface leases, CPU fallback, scrub).
        add_executable(dyntex_file_video_provider_smoke
            src/contract/FileVideoProviderSmokeTests.cpp
        )
        set_target_properties(dyntex_file_video_provider_smoke PROPERTIES
            CXX_STANDARD 17
            CXX_STANDARD_REQUIRED ON
            CXX_EXTENSIONS OFF
            BUILD_RPATH "${USD_ROOT}/lib;${DYNTEX_PLUGIN_OUTPUT_DIR}"
        )
        target_include_directories(dyntex_file_video_provider_smoke PRIVATE
            "${CMAKE_CURRENT_SOURCE_DIR}/include"
        )
        target_link_libraries(dyntex_file_video_provider_smoke PRIVATE
            ${DYNTEX_PLUGIN_NAME}
            gf
            tf
            vt
            "-framework CoreVideo"
            "-framework IOSurface"
            "-framework CoreFoundation"
        )
        target_compile_definitions(dyntex_file_video_provider_smoke PRIVATE
            DYNTEX_TEST_MEDIA_DIR="${CMAKE_CURRENT_SOURCE_DIR}/testdata"
            ${DYNTEX_USD_COMPILE_DEFINITIONS}
        )
        add_test(
            NAME dyntex_file_video_provider_smoke
            COMMAND dyntex_file_video_provider_smoke
        )
        set_tests_properties(dyntex_file_video_provider_smoke PROPERTIES
            ENVIRONMENT "DYLD_LIBRARY_PATH=${USD_ROOT}/lib:${DYNTEX_PLUGIN_OUTPUT_DIR};PXR_PLUGINPATH_NAME=${USD_ROOT}/plugin/usd"
        )

        add_executable(dyntex_video_storm_smoke
            src/contract/VideoStormSmokeTests.cpp
        )
        set_target_properties(dyntex_video_storm_smoke PROPERTIES
            CXX_STANDARD 17
            CXX_STANDARD_REQUIRED ON
            CXX_EXTENSIONS OFF
            BUILD_RPATH "${USD_ROOT}/lib;${DYNTEX_PLUGIN_OUTPUT_DIR}"
        )
        target_include_directories(dyntex_video_storm_smoke PRIVATE
            "${CMAKE_CURRENT_SOURCE_DIR}/include"
        )
        target_link_libraries(dyntex_video_storm_smoke PRIVATE
            ${DYNTEX_PLUGIN_NAME}
            hdSt
            hd
            hgi
            hgiMetal
            hio
            sdr
            glf
            usdImagingGL
            usdImaging
            usd
            usdGeom
            usdShade
            ar
            arch
            sdf
            gf
            tf
            vt
            "-framework CoreVideo"
            "-framework IOSurface"
            "-framework CoreFoundation"
        )
        target_compile_definitions(dyntex_video_storm_smoke PRIVATE
            DYNTEX_TEST_MEDIA_DIR="${CMAKE_CURRENT_SOURCE_DIR}/testdata"
            ${DYNTEX_USD_COMPILE_DEFINITIONS}
        )
        add_test(
            NAME dyntex_video_storm_smoke
            COMMAND dyntex_video_storm_smoke
        )
        set_tests_properties(dyntex_video_storm_smoke PROPERTIES
            ENVIRONMENT "DYLD_LIBRARY_PATH=${USD_ROOT}/lib:${DYNTEX_PLUGIN_OUTPUT_DIR};PXR_PLUGINPATH_NAME=${USD_ROOT}/plugin/usd"
        )
    endif()

    if(DYNTEX_FFMPEG_FOUND)
        # FFmpeg-backed file-video provider alternative smoke (CPU RGBA
        # payload negotiation, scheduler/scrub/readiness/fallback/leases).
        add_executable(dyntex_ffmpeg_video_provider_smoke
            src/contract/FFmpegVideoProviderSmokeTests.cpp
        )
        set_target_properties(dyntex_ffmpeg_video_provider_smoke PROPERTIES
            CXX_STANDARD 17
            CXX_STANDARD_REQUIRED ON
            CXX_EXTENSIONS OFF
            BUILD_RPATH "${USD_ROOT}/lib;${DYNTEX_PLUGIN_OUTPUT_DIR}"
        )
        target_include_directories(dyntex_ffmpeg_video_provider_smoke PRIVATE
            "${CMAKE_CURRENT_SOURCE_DIR}/include"
        )
        target_link_libraries(dyntex_ffmpeg_video_provider_smoke PRIVATE
            ${DYNTEX_PLUGIN_NAME}
            gf
            tf
            vt
        )
        target_compile_definitions(dyntex_ffmpeg_video_provider_smoke PRIVATE
            DYNTEX_TEST_MEDIA_DIR="${CMAKE_CURRENT_SOURCE_DIR}/testdata"
            ${DYNTEX_USD_COMPILE_DEFINITIONS}
        )
        add_test(
            NAME dyntex_ffmpeg_video_provider_smoke
            COMMAND dyntex_ffmpeg_video_provider_smoke
        )
        set_tests_properties(dyntex_ffmpeg_video_provider_smoke PROPERTIES
            ENVIRONMENT "DYLD_LIBRARY_PATH=${USD_ROOT}/lib:${DYNTEX_PLUGIN_OUTPUT_DIR};PXR_PLUGINPATH_NAME=${USD_ROOT}/plugin/usd"
        )
    endif()

    # hdSt wiring smoke (requires hooked hdSt headers/library in USD_ROOT).
    add_executable(dyntex_hdst_wiring_smoke
        src/contract/HdStWiringSmokeTests.cpp
    )
    set_target_properties(dyntex_hdst_wiring_smoke PROPERTIES
        CXX_STANDARD 17
        CXX_STANDARD_REQUIRED ON
        CXX_EXTENSIONS OFF
        BUILD_RPATH "${USD_ROOT}/lib;${DYNTEX_PLUGIN_OUTPUT_DIR}"
    )
    target_include_directories(dyntex_hdst_wiring_smoke PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/include"
    )
    target_link_libraries(dyntex_hdst_wiring_smoke PRIVATE
        ${DYNTEX_PLUGIN_NAME}
        hdSt
        hgi
        hgiMetal
        gf
        tf
        vt
        sdf
    )
    add_test(
        NAME dyntex_hdst_wiring_smoke
        COMMAND dyntex_hdst_wiring_smoke
    )
    set_tests_properties(dyntex_hdst_wiring_smoke PROPERTIES
        ENVIRONMENT "DYLD_LIBRARY_PATH=${USD_ROOT}/lib:${DYNTEX_PLUGIN_OUTPUT_DIR};PXR_PLUGINPATH_NAME=${USD_ROOT}/plugin/usd"
    )

    add_executable(dyntex_prototype_stress_tests
        src/contract/PrototypeStressTests.cpp
    )
    set_target_properties(dyntex_prototype_stress_tests PROPERTIES
        CXX_STANDARD 17
        CXX_STANDARD_REQUIRED ON
        CXX_EXTENSIONS OFF
        BUILD_RPATH "${USD_ROOT}/lib;${DYNTEX_PLUGIN_OUTPUT_DIR}"
    )
    target_include_directories(dyntex_prototype_stress_tests PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/include"
    )
    target_link_libraries(dyntex_prototype_stress_tests PRIVATE
        ${DYNTEX_PLUGIN_NAME}
        hdSt
        hgi
        hgiMetal
        gf
        tf
        vt
        sdf
    )
    add_test(
        NAME dyntex_prototype_stress_tests
        COMMAND dyntex_prototype_stress_tests
    )
    set_tests_properties(dyntex_prototype_stress_tests PROPERTIES
        ENVIRONMENT "DYLD_LIBRARY_PATH=${USD_ROOT}/lib:${DYNTEX_PLUGIN_OUTPUT_DIR};PXR_PLUGINPATH_NAME=${USD_ROOT}/plugin/usd"
    )

    foreach(_dyntex_test_target
            dyntex_contract_header_smoke
            dyntex_contract_scaffold_smoke
            dyntex_scheduler_smoke
            dyntex_synthetic_providers_smoke
            dyntex_hdst_wiring_smoke
            dyntex_prototype_stress_tests)
        if(TARGET ${_dyntex_test_target})
            target_compile_definitions(${_dyntex_test_target} PRIVATE
                ${DYNTEX_USD_COMPILE_DEFINITIONS}
            )
        endif()
    endforeach()
endif()

message(STATUS "usdDynamicTextures: USD_ROOT=${USD_ROOT}")
message(STATUS "usdDynamicTextures: PXR_VERSION=${PXR_VERSION}")
message(STATUS "usdDynamicTextures: plugin stage=${DYNTEX_PLUGIN_OUTPUT_DIR}/${DYNTEX_PLUGIN_NAME}${CMAKE_SHARED_LIBRARY_SUFFIX}")
