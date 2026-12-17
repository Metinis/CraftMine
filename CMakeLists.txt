cmake_minimum_required(VERSION 3.22...4.1)
set(CMAKE_POLICY_VERSION_MINIMUM 3.5)

if(APPLE)
    # macOS 15 for Metal residency sets. The MetalFX temporal denoiser (path tracer) needs macOS 26
    # and is only used when it is there: older systems path trace without it.
    set(CMAKE_OSX_DEPLOYMENT_TARGET "15.0" CACHE STRING "Minimum macOS version")
endif()

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE RelWithDebInfo CACHE STRING "Build type" FORCE)
endif()

project(CraftMine LANGUAGES C CXX)
include(FetchContent)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
if(APPLE)
    enable_language(OBJC OBJCXX)
    set(CMAKE_OBJCXX_STANDARD 17)
    set(CMAKE_OBJCXX_STANDARD_REQUIRED ON)
endif()

set(CMAKE_BUILD_PARALLEL_LEVEL 4)
find_package(Threads REQUIRED)

# Renderers. Vulkan runs on macOS too, through MoltenVK, which comes with the Vulkan SDK.
set(CRAFTMINE_METAL ${APPLE})
set(VULKAN_DEFAULT ON)
if(APPLE)
    # The dylib, not MoltenVK.xcframework next to it (frameworks are searched first on Apple).
    set(CMAKE_FIND_FRAMEWORK LAST)
    find_library(MOLTENVK_LIBRARY NAMES MoltenVK HINTS $ENV{VULKAN_SDK}/lib)
    set(CMAKE_FIND_FRAMEWORK FIRST)
    if(NOT MOLTENVK_LIBRARY)
        set(VULKAN_DEFAULT OFF)
    endif()
endif()
option(CRAFTMINE_VULKAN "Build the Vulkan renderer" ${VULKAN_DEFAULT})
if(NOT CRAFTMINE_METAL AND NOT CRAFTMINE_VULKAN)
    message(FATAL_ERROR "CraftMine needs the Vulkan renderer on this system.")
endif()
option(CRAFTMINE_TESTS "Build the tests" OFF)

# ---------------------------------------------------------------------------
# Libraries
# ---------------------------------------------------------------------------
FetchContent_Declare(
        zlib
        URL https://github.com/madler/zlib/releases/download/v1.3.1/zlib-1.3.1.tar.gz
)
FetchContent_MakeAvailable(zlib)

set(GLFW_BUILD_DOCS OFF CACHE BOOL "" FORCE)
set(GLFW_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(GLFW_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
add_subdirectory(include/glfw)

# ---------------------------------------------------------------------------
# Steam (playing with friends)
# ---------------------------------------------------------------------------
set(STEAM_DEFAULT ON)
if(MINGW)
    set(STEAM_DEFAULT OFF) # the C++ interface of the SDK only works with Microsoft's compiler
endif()
option(CRAFTMINE_STEAM "Host and join games through Steam" ${STEAM_DEFAULT})
# 480 is Valve's public test app "Spacewar". A released game needs its own ID.
set(CRAFTMINE_STEAM_APP_ID "480" CACHE STRING "Steam app ID")
set(STEAM_SDK_DIR "" CACHE PATH "Steamworks SDK (contains public/ and redistributable_bin/); downloaded if empty")

if(CRAFTMINE_STEAM)
    if(STEAM_SDK_DIR)
        set(STEAM_SDK ${STEAM_SDK_DIR})
    else()
        # Valve only offers the SDK to partners; steamworks-rs carries an unmodified copy.
        FetchContent_Declare(
                steamworks
                URL https://github.com/Noxime/steamworks-rs/archive/e3d60586908b7b8caa19e6bdfa35618d74fe5974.tar.gz
                URL_HASH SHA256=8edaf9b9d94eadbba9221a92b8783f6269931417700ec69208c62931e9ddb7aa
        )
        FetchContent_MakeAvailable(steamworks)
        set(STEAM_SDK ${steamworks_SOURCE_DIR}/steamworks-sys/lib/steam)
    endif()
    # STEAM_LIB is linked, STEAM_RUNTIME has to be next to the game.
    if(APPLE)
        set(STEAM_LIB ${STEAM_SDK}/redistributable_bin/osx/libsteam_api.dylib)
        set(STEAM_RUNTIME ${STEAM_LIB})
    elseif(WIN32)
        set(STEAM_LIB ${STEAM_SDK}/redistributable_bin/win64/steam_api64.lib)
        set(STEAM_RUNTIME ${STEAM_SDK}/redistributable_bin/win64/steam_api64.dll)
    elseif(CMAKE_SYSTEM_PROCESSOR MATCHES "aarch64|arm64")
        set(STEAM_LIB ${STEAM_SDK}/redistributable_bin/linuxarm64/libsteam_api.so)
        set(STEAM_RUNTIME ${STEAM_LIB})
    else()
        set(STEAM_LIB ${STEAM_SDK}/redistributable_bin/linux64/libsteam_api.so)
        set(STEAM_RUNTIME ${STEAM_LIB})
    endif()
endif()

# ---------------------------------------------------------------------------
# Metal shaders -> shaders.metallib (compiled at build time)
# ---------------------------------------------------------------------------
if(CRAFTMINE_METAL)
    file(GLOB METAL_SOURCES CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/resources/metal/*.metal)
    file(GLOB METAL_HEADERS CONFIGURE_DEPENDS
            ${CMAKE_CURRENT_SOURCE_DIR}/resources/metal/*.h
            ${CMAKE_CURRENT_SOURCE_DIR}/src/Render/ShaderTypes.h
            ${CMAKE_CURRENT_SOURCE_DIR}/src/Render/MobModels.h)

    set(METAL_AIR_FILES "")
    foreach(METAL_SRC ${METAL_SOURCES})
        get_filename_component(METAL_NAME ${METAL_SRC} NAME_WE)
        set(METAL_AIR ${CMAKE_CURRENT_BINARY_DIR}/metal/${METAL_NAME}.air)
        add_custom_command(
                OUTPUT ${METAL_AIR}
                COMMAND ${CMAKE_COMMAND} -E make_directory ${CMAKE_CURRENT_BINARY_DIR}/metal
                COMMAND xcrun -sdk macosx metal -std=metal3.1 -mmacosx-version-min=${CMAKE_OSX_DEPLOYMENT_TARGET}
                        -I ${CMAKE_CURRENT_SOURCE_DIR}/src/Render
                        -I ${CMAKE_CURRENT_SOURCE_DIR}/resources/metal
                        -c ${METAL_SRC} -o ${METAL_AIR}
                DEPENDS ${METAL_SRC} ${METAL_HEADERS}
                COMMENT "Compiling Metal shader ${METAL_NAME}.metal"
                VERBATIM)
        list(APPEND METAL_AIR_FILES ${METAL_AIR})
    endforeach()

    set(METAL_LIB ${CMAKE_CURRENT_BINARY_DIR}/shaders.metallib)
    add_custom_command(
            OUTPUT ${METAL_LIB}
            COMMAND xcrun -sdk macosx metallib ${METAL_AIR_FILES} -o ${METAL_LIB}
            DEPENDS ${METAL_AIR_FILES}
            COMMENT "Linking shaders.metallib"
            VERBATIM)
    add_custom_target(CraftMineShaders DEPENDS ${METAL_LIB})
endif()

# ---------------------------------------------------------------------------
# Vulkan: headers, loader, memory allocator and shaders -> shaders/*.spv
# ---------------------------------------------------------------------------
if(CRAFTMINE_VULKAN)
    FetchContent_Declare(
            vulkan_headers
            URL https://github.com/KhronosGroup/Vulkan-Headers/archive/refs/tags/vulkan-sdk-1.4.341.0.tar.gz
            URL_HASH SHA256=d73bc5036b6556b741f6985ff600ca720308c5f2850e4a43ceb498bd3de069e7
            SOURCE_SUBDIR unused # only the files
    )
    FetchContent_Declare(
            volk
            URL https://github.com/zeux/volk/archive/refs/tags/vulkan-sdk-1.4.341.0.tar.gz
            URL_HASH SHA256=42df539c70ffdaea259e317aef73524512f4093f6f4dafb36fa6cf2680c823b9
            SOURCE_SUBDIR unused
    )
    FetchContent_Declare(
            vma
            URL https://github.com/GPUOpen-LibrariesAndSDKs/VulkanMemoryAllocator/archive/refs/tags/v3.3.0.tar.gz
            URL_HASH SHA256=c4f6bbe6b5a45c2eb610ca9d231158e313086d5b1a40c9922cb42b597419b14e
            SOURCE_SUBDIR unused
    )
    FetchContent_MakeAvailable(vulkan_headers volk vma)

    find_program(GLSLANG NAMES glslangValidator glslang HINTS $ENV{VULKAN_SDK}/bin $ENV{VULKAN_SDK}/Bin)
    if(NOT GLSLANG)
        message(STATUS "No glslangValidator found, building it")
        FetchContent_Declare(
                glslang
                URL https://github.com/KhronosGroup/glslang/archive/refs/tags/vulkan-sdk-1.4.341.0.tar.gz
                URL_HASH SHA256=18cdf7d40a39001dde842c6a1338b2c9321ac5e487139b9d52b4b9c666da3c86
        )
        set(ENABLE_OPT OFF CACHE BOOL "" FORCE)
        set(ENABLE_HLSL OFF CACHE BOOL "" FORCE)
        set(GLSLANG_TESTS OFF CACHE BOOL "" FORCE)
        set(GLSLANG_ENABLE_INSTALL OFF CACHE BOOL "" FORCE)
        FetchContent_MakeAvailable(glslang)
        set(GLSLANG $<TARGET_FILE:glslang-standalone>)
    endif()

    set(VULKAN_SHADER_DIR ${CMAKE_CURRENT_BINARY_DIR}/shaders)
    file(MAKE_DIRECTORY ${VULKAN_SHADER_DIR})
    set(GLSL_DIR ${CMAKE_CURRENT_SOURCE_DIR}/resources/vulkan)
    file(GLOB GLSL_HEADERS CONFIGURE_DEPENDS ${GLSL_DIR}/*.glsl)
    list(APPEND GLSL_HEADERS ${CMAKE_CURRENT_SOURCE_DIR}/src/Render/ShaderTypes.h ${CMAKE_CURRENT_SOURCE_DIR}/src/Render/OctreeTypes.h
         ${CMAKE_CURRENT_SOURCE_DIR}/src/Render/MobModels.h)
    set(SPIRV_FILES "")
    function(compile_glsl OUTPUT SOURCE)
        set(SPIRV ${VULKAN_SHADER_DIR}/${OUTPUT}.spv)
        add_custom_command(
                OUTPUT ${SPIRV}
                COMMAND ${GLSLANG} -V --target-env vulkan1.3 --quiet ${ARGN}
                        -I${CMAKE_CURRENT_SOURCE_DIR}/src/Render -I${GLSL_DIR}
                        ${GLSL_DIR}/${SOURCE} -o ${SPIRV}
                DEPENDS ${GLSL_DIR}/${SOURCE} ${GLSL_HEADERS}
                COMMENT "Compiling Vulkan shader ${OUTPUT}"
                VERBATIM)
        set(SPIRV_FILES ${SPIRV_FILES} ${SPIRV} PARENT_SCOPE)
    endfunction()
    file(GLOB GLSL_SOURCES CONFIGURE_DEPENDS ${GLSL_DIR}/*.vert ${GLSL_DIR}/*.frag ${GLSL_DIR}/*.comp)
    foreach(GLSL_SRC ${GLSL_SOURCES})
        get_filename_component(GLSL_NAME ${GLSL_SRC} NAME)
        compile_glsl(${GLSL_NAME} ${GLSL_NAME})
    endforeach()
    # Variants
    compile_glsl(water.vert chunk.vert -DWATER)
    compile_glsl(gbuffer_cutout.frag gbuffer.frag -DCUTOUT)
    compile_glsl(shadow_cutout.frag shadow.frag -DCUTOUT)
    compile_glsl(water_hidden.frag water.frag -DHIDDEN)
    compile_glsl(waves_fft_columns.comp waves_fft.comp -DCOLUMNS)
    compile_glsl(text.frag ui.frag -DTEXT)
    add_custom_target(CraftMineVulkanShaders DEPENDS ${SPIRV_FILES})
endif()

# ---------------------------------------------------------------------------
# Game executable
# ---------------------------------------------------------------------------
file(GLOB_RECURSE CRAFTMINE_SRC CONFIGURE_DEPENDS
        src/*.cpp
        include/FastNoise/FastNoise.cpp
)
if(CRAFTMINE_METAL)
    file(GLOB_RECURSE CRAFTMINE_METAL_SRC CONFIGURE_DEPENDS src/*.mm)
    list(APPEND CRAFTMINE_SRC ${CRAFTMINE_METAL_SRC})
endif()
if(NOT CRAFTMINE_VULKAN)
    list(FILTER CRAFTMINE_SRC EXCLUDE REGEX "/src/Render/Vulkan/")
endif()

add_executable(CraftMine ${CRAFTMINE_SRC})

target_include_directories(CraftMine PRIVATE
        include
        include/glfw/include
        include/stb
        include/FastNoise
        src
)

target_link_libraries(CraftMine PRIVATE glfw zlibstatic Threads::Threads)
target_compile_definitions(CraftMine PRIVATE GLFW_INCLUDE_NONE)

# Builds for players (see .github/workflows/release.yml): a version tag, saves in the user's data
# folder, and updates from the GitHub releases of the repository.
set(CRAFTMINE_VERSION "dev" CACHE STRING "Version of the build: a release tag like v1.2, or dev")
option(CRAFTMINE_RELEASE "Build for players: saves in the user's data folder, updates from GitHub" OFF)
target_compile_definitions(CraftMine PRIVATE CRAFTMINE_VERSION="${CRAFTMINE_VERSION}")
if(CRAFTMINE_RELEASE)
    target_compile_definitions(CraftMine PRIVATE CRAFTMINE_RELEASE)
endif()

# Resource paths are relative ("../resources"), so the game has to be in the build folder itself.
set_target_properties(CraftMine PROPERTIES RUNTIME_OUTPUT_DIRECTORY $<1:${CMAKE_CURRENT_BINARY_DIR}>)

if(WIN32)
    target_link_libraries(CraftMine PRIVATE ws2_32)
    target_compile_definitions(CraftMine PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN _USE_MATH_DEFINES _CRT_SECURE_NO_WARNINGS)
endif()
if(MSVC)
    target_compile_options(CraftMine PRIVATE /utf-8 /bigobj /MP)
endif()
if(MINGW)
    target_link_options(CraftMine PRIVATE -static)
endif()

if(CRAFTMINE_METAL)
    add_dependencies(CraftMine CraftMineShaders)
    target_link_libraries(CraftMine PRIVATE
            "-framework Metal"
            "-weak_framework MetalFX"
            "-framework QuartzCore"
            "-framework Cocoa"
    )
    target_compile_options(CraftMine PRIVATE $<$<COMPILE_LANGUAGE:OBJCXX>:-fobjc-arc>)
    target_compile_definitions(CraftMine PRIVATE CRAFTMINE_METAL SHADER_LIB_PATH="${METAL_LIB}")
endif()

if(CRAFTMINE_VULKAN)
    add_dependencies(CraftMine CraftMineVulkanShaders)
    target_include_directories(CraftMine SYSTEM PRIVATE
            ${vulkan_headers_SOURCE_DIR}/include
            ${volk_SOURCE_DIR}
            ${vma_SOURCE_DIR}/include
    )
    target_link_libraries(CraftMine PRIVATE ${CMAKE_DL_LIBS})
    target_compile_definitions(CraftMine PRIVATE CRAFTMINE_VULKAN VK_NO_PROTOTYPES VULKAN_SHADER_DIR="${VULKAN_SHADER_DIR}")
    if(APPLE AND MOLTENVK_LIBRARY)
        # Found next to the game when no Vulkan loader is installed.
        add_custom_command(TARGET CraftMine POST_BUILD
                COMMAND ${CMAKE_COMMAND} -E copy_if_different ${MOLTENVK_LIBRARY} $<TARGET_FILE_DIR:CraftMine>/libMoltenVK.dylib
                VERBATIM)
    endif()
endif()

if(CRAFTMINE_STEAM)
    target_include_directories(CraftMine SYSTEM PRIVATE ${STEAM_SDK}/public)
    target_link_libraries(CraftMine PRIVATE ${STEAM_LIB})
    target_compile_definitions(CraftMine PRIVATE CRAFTMINE_STEAM CRAFTMINE_STEAM_APP_ID="${CRAFTMINE_STEAM_APP_ID}")
    # The library is loaded from the folder of the executable.
    add_custom_command(TARGET CraftMine POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different ${STEAM_RUNTIME} $<TARGET_FILE_DIR:CraftMine>
            VERBATIM)
    if(UNIX AND NOT APPLE)
        set_target_properties(CraftMine PROPERTIES BUILD_RPATH_USE_ORIGIN ON BUILD_RPATH "$ORIGIN" INSTALL_RPATH "$ORIGIN")
    endif()
endif()

# ---------------------------------------------------------------------------
# Tests: ctest, or run OctreeTest in the build folder
# ---------------------------------------------------------------------------
if(CRAFTMINE_TESTS)
    enable_testing()
    add_executable(OctreeTest
            tests/OctreeTest.cpp
            src/Render/VoxelOctree.cpp
            src/Render/Materials.cpp
            src/WorldGen/Block.cpp
            src/WorldGen/BlockData.cpp
            src/Graphics/TextureData.cpp
    )
    target_include_directories(OctreeTest PRIVATE include include/glfw/include include/stb src)
    target_compile_definitions(OctreeTest PRIVATE GLFW_INCLUDE_NONE _USE_MATH_DEFINES NOMINMAX _CRT_SECURE_NO_WARNINGS)
    target_link_libraries(OctreeTest PRIVATE zlibstatic)
    set_target_properties(OctreeTest PROPERTIES RUNTIME_OUTPUT_DIRECTORY $<1:${CMAKE_CURRENT_BINARY_DIR}>)
    add_test(NAME octree COMMAND OctreeTest WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR})
endif()
