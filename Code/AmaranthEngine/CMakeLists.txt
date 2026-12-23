cmake_minimum_required(VERSION 4.0)

# Default build type for single-config generators (must be before project()).
if (NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE "Debug" CACHE STRING "Build type" FORCE)
endif ()

if (MSVC)
    set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>DLL" CACHE STRING "MSVC runtime library")
endif ()

# NDA so like uhh figure it out
option(OrbisOS_build "Playstation" OFF)
option(HorizonOS_build "Nintendo Switch" OFF)

option(AM_GAME_REQUIRES_CAMERA_AND_SENSOR_ACCESS "Allow SDL to init Camera and Sensor" OFF)
option(AM_INPUT_ADDONS "Enable input addons" OFF)

option(AM_BUILD_SHARED "Build AmaranthEngine as a shared library" ON)

project(AmaranthEngine LANGUAGES CXX C)

set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
set(CMAKE_CXX_STANDARD 26)
set(CMAKE_C_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_VERBOSE_MAKEFILE OFF)
set(SLANG_VERSION "2026.14.1")

if (WIN32)
    set(CMAKE_WINDOWS_EXPORT_ALL_SYMBOLS ON)
endif ()

include(FetchContent)

#
# Dependencies (Conan)
# sort these like in conanfile.py
find_package(miniaudio CONFIG REQUIRED)
find_package(assimp CONFIG REQUIRED)
find_package(freetype CONFIG REQUIRED)
find_package(SDL3 CONFIG REQUIRED)
find_package(glm CONFIG REQUIRED)
find_package(libxml2 CONFIG REQUIRED)
find_package(libsodium CONFIG REQUIRED)
find_package(spirv-cross CONFIG REQUIRED)
find_package(SPIRV-Tools CONFIG REQUIRED)
find_package(volk CONFIG REQUIRED)
find_package(VulkanHeaders CONFIG REQUIRED)
find_package(VulkanMemoryAllocator CONFIG REQUIRED)
find_package(fmt CONFIG REQUIRED)
find_package(ZLIB REQUIRED)
find_package(spdlog CONFIG REQUIRED)
find_package(spirv-reflect-static CONFIG REQUIRED)
find_package(utf8cpp CONFIG QUIET) # header-only, may not generate a config file
find_package(plutosvg CONFIG REQUIRED)
find_package(libsvtav1 REQUIRED)
find_package(dav1d REQUIRED)
find_package(libvpx REQUIRED)
find_package(webm REQUIRED)
find_package(OpenAPV REQUIRED)
find_package(openh264 REQUIRED)
find_package(mimalloc REQUIRED)
find_package(Angelscript REQUIRED)
find_package(Tracy REQUIRED)
find_package(lz4 REQUIRED)
find_package(zstd REQUIRED)
find_package(yaml-cpp REQUIRED)
find_package(OpenImageIO REQUIRED CONFIG)
find_package(OpenColorIO CONFIG REQUIRED)
find_package(Opus CONFIG REQUIRED)

#
# Sources
#
file(GLOB_RECURSE ENGINE_SOURCES CONFIGURE_DEPENDS
        "${CMAKE_CURRENT_SOURCE_DIR}/*.c"
        "${CMAKE_CURRENT_SOURCE_DIR}/*.cc"
        "${CMAKE_CURRENT_SOURCE_DIR}/*.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/*.cxx"
        "${CMAKE_CURRENT_SOURCE_DIR}/*.h"
        "${CMAKE_CURRENT_SOURCE_DIR}/*.hpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/*.hxx"
)

if (ANDROID)
    file(GLOB_RECURSE ANDROID_SOURCES CONFIGURE_DEPENDS
            "${CMAKE_CURRENT_SOURCE_DIR}/../AmAndroid/*.c"
            "${CMAKE_CURRENT_SOURCE_DIR}/../AmAndroid/*.cc"
            "${CMAKE_CURRENT_SOURCE_DIR}/../AmAndroid/*.cpp"
            "${CMAKE_CURRENT_SOURCE_DIR}/../AmAndroid/*.cxx"
            "${CMAKE_CURRENT_SOURCE_DIR}/../AmAndroid/*.h"
            "${CMAKE_CURRENT_SOURCE_DIR}/../AmAndroid/*.hpp"
            "${CMAKE_CURRENT_SOURCE_DIR}/../AmAndroid/*.hxx"
    )
endif ()

set_source_files_properties(
        AmaranthEngine/Gui/ImGui/ocornut/imgui_impl_vulkan.cpp
        AmaranthEngine/Gui/ImGui/ocornut/imgui.cpp
        AmaranthEngine/Gui/ImGui/ocornut/imgui_tables.cpp
        AmaranthEngine/Gui/ImGui/ocornut/imgui_widgets.cpp
        PROPERTIES COMPILE_OPTIONS "-Wno-sign-compare"
)

# Keep build output and generated files out of the glob.
list(FILTER ENGINE_SOURCES EXCLUDE REGEX "/(build|cmake-build[^/]*|CMakeFiles)/")

# ARP build identity. Part of the .rsc key derivation, so it is a CACHE value: stable across reconfigures (no full
# rebuilds), and the packer reads the same number through CurrentBuildInfo(). Delete it from the cache to roll it.
# Production builds additionally need -DAMARANTH_RSC_PRODUCTION and -DARP_PUBLIC_KEY_HEX="<64 hex>" (see ArpBoot.hpp).
if (NOT DEFINED CACHE{ARP_BUILD_TIMESTAMP})
    string(TIMESTAMP _arp_ts "%s" UTC)
    set(ARP_BUILD_TIMESTAMP "${_arp_ts}" CACHE STRING "ARP build timestamp (unix seconds)")
endif ()
set_source_files_properties(
        "${CMAKE_CURRENT_SOURCE_DIR}/Assets/ResourceFiles/ArpBoot.cpp"
        PROPERTIES COMPILE_DEFINITIONS "ARP_BUILD_TIMESTAMP=${ARP_BUILD_TIMESTAMP}ull"
)

if (AM_BUILD_SHARED)
    add_library(AmaranthEngine SHARED ${ENGINE_SOURCES})
    target_compile_definitions(AmaranthEngine
            PRIVATE AM_ENGINE_BUILDING          # we are compiling the DLL itself
            PUBLIC AM_ENGINE_SHARED)           # consumers import instead
else ()
    add_library(AmaranthEngine STATIC ${ENGINE_SOURCES})
endif ()

set_target_properties(AmaranthEngine PROPERTIES POSITION_INDEPENDENT_CODE ON)

if (ANDROID)
    target_sources(AmaranthEngine PRIVATE ${ANDROID_SOURCES})
endif ()

if (NOT ANDROID)                                           # desktop testing only
    find_package(JNI REQUIRED)
    target_include_directories(AmaranthEngine PRIVATE ${JNI_INCLUDE_DIRS})
endif ()

set_target_properties(AmaranthEngine PROPERTIES
        OUTPUT_NAME "AmaranthEngine"
        LINKER_LANGUAGE CXX
)

# Feature flags (independent of the platform selection below).
if (AM_GAME_REQUIRES_CAMERA_AND_SENSOR_ACCESS)
    target_compile_definitions(AmaranthEngine PUBLIC AM_GAME_REQUIRES_CAMERA_AND_SENSOR_ACCESS)
endif ()
if (AM_INPUT_ADDONS)
    target_compile_definitions(AmaranthEngine PUBLIC AM_INPUT_ADDONS)
endif ()

# NOTE: if AmaranthEngine ever becomes SHARED, re-add WINDOWS_EXPORT_ALL_SYMBOLS /
# visibility presets and the AmaranthEngine define.

target_compile_features(AmaranthEngine PUBLIC cxx_std_26)

target_compile_definitions(AmaranthEngine PUBLIC
        GLM_FORCE_RADIANS
        GLM_FORCE_DEPTH_ZERO_TO_ONE
        GLM_ENABLE_EXPERIMENTAL
        SPDLOG_COMPILED_LIB
        VK_NO_PROTOTYPES
)

#
# Platform selection (console builds first, they may also set UNIX)
#
if (OrbisOS_build)
    target_compile_definitions(AmaranthEngine PUBLIC _PLATFORM_PLAYSTATION)
elseif (HorizonOS_build)
    target_compile_definitions(AmaranthEngine PUBLIC _PLATFORM_NINTENDO_SWITCH)
elseif (WIN32)
    target_compile_definitions(AmaranthEngine PUBLIC
            _PLATFORM_WINDOWS
            VK_USE_PLATFORM_WIN32_KHR
            NOMINMAX
            _CRT_SECURE_NO_WARNINGS
            WIN32_LEAN_AND_MEAN
    )
    if (MSVC)
        target_compile_options(AmaranthEngine PRIVATE /utf-8)
    endif ()
    target_link_libraries(AmaranthEngine PUBLIC
            kernel32 user32 gdi32 winspool shell32 ole32 oleaut32
            uuid comdlg32 advapi32
    )
elseif (APPLE)
    target_compile_definitions(AmaranthEngine PUBLIC
            _PLATFORM_MACOS
            VK_USE_PLATFORM_METAL_EXT
    )
elseif (ANDROID)
    target_compile_definitions(AmaranthEngine PUBLIC
            _PLATFORM_ANDROID
            VK_USE_PLATFORM_ANDROID_KHR
    )
    target_link_libraries(AmaranthEngine PUBLIC android log)
elseif (UNIX)
    target_compile_definitions(AmaranthEngine PUBLIC
            _PLATFORM_LINUX
            VK_USE_PLATFORM_XLIB_KHR
    )
    target_link_libraries(AmaranthEngine PUBLIC X11 pthread dl)
endif ()

#
# box3d
#
# Disable extras before MakeAvailable (option names depend on box3d; harmless if absent).
set(BOX3D_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(BOX3D_BUILD_SAMPLES OFF CACHE BOOL "" FORCE)
FetchContent_Declare(box3d
        GIT_REPOSITORY https://github.com/erincatto/box3d.git
        GIT_TAG v0.1.0)
FetchContent_MakeAvailable(box3d)

#
# Slang (prebuilt)
#
if (CMAKE_SYSTEM_PROCESSOR MATCHES "^(arm64|ARM64|aarch64)$")
    set(SLANG_ARCH "aarch64")
else ()
    set(SLANG_ARCH "x86_64")
endif ()

# Android sets UNIX too, but the Linux archive is useless there, so SF_HAS_SLANG stays OFF.
if (WIN32)
    if (SLANG_ARCH STREQUAL "aarch64")
        set(SLANG_ARCHIVE_NAME "slang-${SLANG_VERSION}-windows-aarch64.zip")
        set(SLANG_ARCHIVE_HASH "SHA256=5067047bb35ae5675b06a3467d0b302d9816727450a803cb3770660bef684f37")
    else ()
        set(SLANG_ARCHIVE_NAME "slang-${SLANG_VERSION}-windows-x86_64.zip")
        set(SLANG_ARCHIVE_HASH "SHA256=5ed0a59d650a0af0aca45d5db4e083b3d8fb5cea05748747dd95dfbe9c580658")
    endif ()
elseif (APPLE)
    if (SLANG_ARCH STREQUAL "aarch64")
        set(SLANG_ARCHIVE_NAME "slang-${SLANG_VERSION}-macos-aarch64.zip")
        set(SLANG_ARCHIVE_HASH "SHA256=2976c3a9a6f4d77b5734d00b5d841d1ff087d9965d9006b9b4d73edd0062cb7d")
    else ()
        set(SLANG_ARCHIVE_NAME "slang-${SLANG_VERSION}-macos-x86_64.zip")
        set(SLANG_ARCHIVE_HASH "SHA256=a3da109bfb732ab3f09beb6999f9831d9be440fa9a1843006b7ea56498f545d6")
    endif ()
elseif (UNIX AND NOT ANDROID)
    if (SLANG_ARCH STREQUAL "aarch64")
        set(SLANG_ARCHIVE_NAME "slang-${SLANG_VERSION}-linux-aarch64.tar.gz")
        set(SLANG_ARCHIVE_HASH "SHA256=438325c6529ba658f571614d9d551cdff09e730836d29c26c290afc8ed996985")
    else ()
        set(SLANG_ARCHIVE_NAME "slang-${SLANG_VERSION}-linux-x86_64.tar.gz")
        set(SLANG_ARCHIVE_HASH "SHA256=21f2d7847385a770e569fb61b1507a7794d742d97850bce0432bff0032ca005f")
    endif ()
endif ()

set(SF_HAS_SLANG OFF)
if (DEFINED SLANG_ARCHIVE_NAME AND NOT OrbisOS_build AND NOT HorizonOS_build)
    set(SF_HAS_SLANG ON)
    message(STATUS "Slang: fetching ${SLANG_ARCHIVE_NAME}")

    FetchContent_Declare(slang_prebuilt
            URL "https://github.com/shader-slang/slang/releases/download/v${SLANG_VERSION}/${SLANG_ARCHIVE_NAME}"
            URL_HASH ${SLANG_ARCHIVE_HASH}
    )
    FetchContent_MakeAvailable(slang_prebuilt)

    add_library(slang::slang SHARED IMPORTED GLOBAL)
    if (WIN32)
        set_target_properties(slang::slang PROPERTIES
                IMPORTED_IMPLIB "${slang_prebuilt_SOURCE_DIR}/lib/slang.lib"
                IMPORTED_LOCATION "${slang_prebuilt_SOURCE_DIR}/bin/slang.dll"
                INTERFACE_INCLUDE_DIRECTORIES "${slang_prebuilt_SOURCE_DIR}/include"
        )
    elseif (APPLE)
        set_target_properties(slang::slang PROPERTIES
                IMPORTED_LOCATION "${slang_prebuilt_SOURCE_DIR}/lib/libslang.dylib"
                INTERFACE_INCLUDE_DIRECTORIES "${slang_prebuilt_SOURCE_DIR}/include"
        )
    else ()
        set_target_properties(slang::slang PROPERTIES
                IMPORTED_LOCATION "${slang_prebuilt_SOURCE_DIR}/lib/libslang.so"
                INTERFACE_INCLUDE_DIRECTORIES "${slang_prebuilt_SOURCE_DIR}/include"
        )
    endif ()
endif ()

#
# Linking (imported targets propagate their own include dirs)
#
target_link_libraries(AmaranthEngine PUBLIC
        miniaudio::miniaudio
        assimp::assimp
        Freetype::Freetype
        glm::glm
        LibXml2::LibXml2
        libsodium::libsodium
        spirv-cross::spirv-cross
        SPIRV-Tools
        volk::volk
        GPUOpen::VulkanMemoryAllocator
        fmt::fmt
        ZLIB::ZLIB
        spdlog::spdlog
        spirv-reflect-static
        box3d::box3d
        plutosvg::plutosvg
        libsvtav1::encoder
        libvpx::libvpx
        dav1d::dav1d
        webm::webm
        openapv::openapv
        openh264::openh264
        mimalloc-static
        Angelscript::angelscript
        Tracy::TracyClient
        LZ4::lz4_static
        zstd::libzstd_static
        OpenImageIO::OpenImageIO
        yaml-cpp::yaml-cpp
        OpenColorIO::OpenColorIO
        Opus::opus
)

if (TARGET SDL3::SDL3-shared)
    set(SF_SDL_TARGET SDL3::SDL3-shared)
elseif (TARGET SDL3::SDL3-static)
    set(SF_SDL_TARGET SDL3::SDL3-static)
else ()
    set(SF_SDL_TARGET SDL3::SDL3)
endif ()

target_link_libraries(AmaranthEngine PUBLIC
        ${SF_SDL_TARGET}
)

# sudo apt install libdecor-0-dev      # Debian/Ubuntu
# sudo pacman -S libdecor              # Arch
# sudo dnf install libdecor-devel      # Fedora
if (UNIX AND NOT APPLE AND NOT ANDROID)
    find_package(PkgConfig REQUIRED)
    pkg_check_modules(LIBDECOR REQUIRED IMPORTED_TARGET libdecor-0)
    target_link_libraries(AmaranthEngine PUBLIC PkgConfig::LIBDECOR)
endif ()


if (TARGET utf8cpp::utf8cpp)
    target_link_libraries(AmaranthEngine PUBLIC utf8cpp::utf8cpp)
endif ()

if (SF_HAS_SLANG)
    target_link_libraries(AmaranthEngine PUBLIC slang::slang)
endif ()

if (WIN32)

elseif (UNIX AND NOT APPLE AND NOT ANDROID)
    target_link_libraries(AmaranthEngine PRIVATE evdev udev)
endif ()

target_include_directories(AmaranthEngine PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}>
)

target_link_options(AmaranthEngine PRIVATE -Wl,--no-undefined)

# --- RHI layering guard -------------------------------------------------------------------------------
# The files directly under Rendering/RHI/ are the backend-neutral contract (Vulkan, D3D12, ...). They must not
# include Vulkan/volk/VMA headers; backend code lives under Rendering/RHI/Vulkan/ (and later D3D12/).
# Device.cpp is the factory and may reference backends, but only through the backend's own header.
file(GLOB SF_RHI_NEUTRAL CONFIGURE_DEPENDS
        "${CMAKE_CURRENT_SOURCE_DIR}/Rendering/RHI/*.hpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/Rendering/RHI/*.cpp")
foreach (rhi_file ${SF_RHI_NEUTRAL})
    file(STRINGS "${rhi_file}" rhi_vk_hits REGEX "#[ \t]*include[ \t]*[<\"](volk|vulkan/|vk_mem_alloc)")
    if (rhi_vk_hits)
        message(FATAL_ERROR "RHI layering violation: ${rhi_file} includes a Vulkan header (${rhi_vk_hits}). "
                "Backend-neutral RHI files must not depend on a graphics API.")
    endif ()
endforeach ()