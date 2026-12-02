cmake_minimum_required(VERSION 3.24)
project(MadeiraOpenXRRuntime LANGUAGES CXX)

include(FetchContent)
FetchContent_Declare(
    openxr_sdk
    GIT_REPOSITORY https://github.com/KhronosGroup/OpenXR-SDK.git
    GIT_TAG release-1.1.65
    GIT_SHALLOW TRUE
)
FetchContent_GetProperties(openxr_sdk)
if(NOT openxr_sdk_POPULATED)
    FetchContent_Populate(openxr_sdk)
endif()

# OpenXR-SDK 1.1.65 assumes every non-Apple Clang target uses an ELF
# version script. llvm-mingw is Clang targeting PE/COFF, where lld rejects
# --version-script. Keep the export map only for actual UNIX targets.
if(WIN32)
    set(_madeira_loader_cmake "${openxr_sdk_SOURCE_DIR}/src/loader/CMakeLists.txt")
    file(READ "${_madeira_loader_cmake}" _madeira_loader_contents)
    set(_madeira_loader_elf_block [=[
    else()
        set_target_properties(
            openxr_loader
            PROPERTIES
                LINK_FLAGS
                "-Wl,--version-script=\"${CMAKE_CURRENT_SOURCE_DIR}/openxr-loader.map\""
        )
        target_sources(
            openxr_loader
            PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/openxr-loader.map"
        )
    endif()
]=])
    set(_madeira_loader_unix_block [=[
    elseif(UNIX)
        set_target_properties(
            openxr_loader
            PROPERTIES
                LINK_FLAGS
                "-Wl,--version-script=\"${CMAKE_CURRENT_SOURCE_DIR}/openxr-loader.map\""
        )
        target_sources(
            openxr_loader
            PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/openxr-loader.map"
        )
    endif()
]=])
    string(FIND "${_madeira_loader_contents}" "${_madeira_loader_elf_block}" _madeira_loader_block_pos)
    if(_madeira_loader_block_pos EQUAL -1)
        message(FATAL_ERROR "Could not locate the pinned OpenXR Loader ELF version-script block; refusing an unsafe patch")
    endif()
    string(REPLACE "${_madeira_loader_elf_block}" "${_madeira_loader_unix_block}" _madeira_loader_contents "${_madeira_loader_contents}")
    file(WRITE "${_madeira_loader_cmake}" "${_madeira_loader_contents}")
endif()

if(WIN32)
    set(BUILD_LOADER ON CACHE BOOL "Build the OpenXR loader" FORCE)
    set(DYNAMIC_LOADER ON CACHE BOOL "Build the OpenXR loader as a DLL" FORCE)
    set(BUILD_API_LAYERS OFF CACHE BOOL "Disable unused OpenXR API layers" FORCE)
    set(BUILD_TESTS OFF CACHE BOOL "Disable upstream OpenXR loader tests" FORCE)
    set(BUILD_CONFORMANCE_TESTS OFF CACHE BOOL "Disable the upstream conformance suite" FORCE)
    set(BUILD_SDK_TESTS OFF CACHE BOOL "Disable upstream SDK samples" FORCE)
    set(BUILD_WITH_SYSTEM_JSONCPP OFF CACHE BOOL "Use the pinned vendored JSONCPP sources" FORCE)
    add_subdirectory("${openxr_sdk_SOURCE_DIR}" "${CMAKE_CURRENT_BINARY_DIR}/openxr-sdk" EXCLUDE_FROM_ALL)
    set_target_properties(openxr_loader PROPERTIES
        PREFIX ""
        RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}"
        LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}"
    )
endif()

add_library(MadeiraOpenXRRuntime SHARED src/runtime.cpp)
target_include_directories(MadeiraOpenXRRuntime PRIVATE
    "${openxr_sdk_SOURCE_DIR}/include"
)
target_compile_features(MadeiraOpenXRRuntime PRIVATE cxx_std_17)
set_target_properties(MadeiraOpenXRRuntime PROPERTIES
    CXX_VISIBILITY_PRESET hidden
    VISIBILITY_INLINES_HIDDEN YES
    OUTPUT_NAME MadeiraOpenXRRuntime
)

if(WIN32)
    target_compile_definitions(MadeiraOpenXRRuntime PRIVATE XRAPI_DLL_EXPORT)
    target_link_libraries(MadeiraOpenXRRuntime PRIVATE d3d11 dxgi)
    set_target_properties(MadeiraOpenXRRuntime PROPERTIES PREFIX "")
endif()

if(WIN32)
    # Standalone x64 OpenXR workload used to validate the full app-facing
    # loader/runtime/D3D11 projection path. The ARM64EC packaging build keeps
    # BUILD_TESTING=OFF and compiles its probe with the dedicated llvm-mingw
    # toolchain in build/openxr-runtime/build.sh.
    add_executable(MadeiraOpenXRProbe EXCLUDE_FROM_ALL ../tests/openxr-smoke-game/main.cpp)
    target_include_directories(MadeiraOpenXRProbe PRIVATE
        "${openxr_sdk_SOURCE_DIR}/include"
    )
    target_compile_features(MadeiraOpenXRProbe PRIVATE cxx_std_17)
    target_link_libraries(MadeiraOpenXRProbe PRIVATE d3d11 dxgi)
    set_target_properties(MadeiraOpenXRProbe PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}"
    )
endif()

configure_file(runtime_manifest.json runtime_manifest.json COPYONLY)

include(CTest)
if(BUILD_TESTING AND WIN32)
    # Test-only fake Metal handles let the Windows smoke test exercise the
    # real OpenXR projection packet and ACK path without an Apple GPU.
    target_compile_definitions(MadeiraOpenXRRuntime PRIVATE MADEIRA_OPENXR_TESTING=1)
endif()
if(BUILD_TESTING)
    add_executable(MadeiraOpenXRRuntimeSmoke tests/runtime_smoke.cpp)
    target_include_directories(MadeiraOpenXRRuntimeSmoke PRIVATE
        "${openxr_sdk_SOURCE_DIR}/include"
    )
    target_compile_features(MadeiraOpenXRRuntimeSmoke PRIVATE cxx_std_17)
    target_link_libraries(MadeiraOpenXRRuntimeSmoke PRIVATE MadeiraOpenXRRuntime)
    if(WIN32)
        target_compile_definitions(MadeiraOpenXRRuntimeSmoke PRIVATE
            XR_USE_PLATFORM_WIN32 XR_USE_GRAPHICS_API_D3D11)
        target_link_libraries(MadeiraOpenXRRuntimeSmoke PRIVATE d3d11 dxgi)
    endif()
    add_test(NAME MadeiraOpenXRRuntimeSmoke COMMAND MadeiraOpenXRRuntimeSmoke)
endif()
