set(NAME "hierro")
set(VERSION 0.1.0)
cmake_minimum_required(VERSION 3.20)
project(${NAME} VERSION ${VERSION} LANGUAGES C CXX)

option(HIERRO_BUILD_TESTS "Build unit tests" ON)
option(HIERRO_BUILD_SCENE "Build optional EnTT-backed scene module" ON)
option(HIERRO_BUILD_EXAMPLES "Build example executables" ON)
option(HIERRO_BUILD_DEBUG_UI "Build native debug overlay module" ON)
option(HIERRO_BUILD_AUDIO "Build miniaudio audio module" ON)
option(HIERRO_BUILD_PHYSICS2D "Build optional Box2D v3 2D physics module" ON)
option(HIERRO_ENABLE_LTO "Enable Link-Time Optimization (IPO/LTO)" OFF)

set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(HIERRO_ROOT_DIR "${CMAKE_CURRENT_SOURCE_DIR}")
set(HIERRO_VERSION "${PROJECT_VERSION}")

include(${HIERRO_ROOT_DIR}/cmake/HierroBuildSpeed.cmake)
if(HIERRO_ENABLE_LTO)
  set(CMAKE_INTERPROCEDURAL_OPTIMIZATION TRUE)
endif()

set(HIERRO_WARNINGS
  $<$<CXX_COMPILER_ID:GNU,Clang,AppleClang>:-Wall;-Wextra;-Wno-unused-parameter;-Wno-array-bounds>
  $<$<CXX_COMPILER_ID:MSVC>:/W4>
)

list(APPEND CMAKE_MODULE_PATH "${HIERRO_ROOT_DIR}/cmake")
find_package(PkgConfig QUIET)
find_package(glm REQUIRED)
include(${HIERRO_ROOT_DIR}/cmake/CPM.cmake)
CPMAddPackage("gh:skypjack/entt#v3.14.0")
CPMAddPackage("gh:levinion/stb_image#main")
CPMAddPackage(
  NAME stb_truetype
  GITHUB_REPOSITORY nothings/stb
  GIT_TAG master
  DOWNLOAD_ONLY YES
)
CPMAddPackage("gh:GPUOpen-LibrariesAndSDKs/VulkanMemoryAllocator#b3cbbb43ea")
CPMAddPackage(
  NAME tomlc17
  GITHUB_REPOSITORY cktan/tomlc17
  GIT_TAG R261116
  DOWNLOAD_ONLY YES
)
CPMAddPackage(
  NAME cgltf
  GITHUB_REPOSITORY jkuhlmann/cgltf
  GIT_TAG v1.14
  DOWNLOAD_ONLY YES
)
if(HIERRO_BUILD_PHYSICS2D)
  CPMAddPackage(
    NAME box2d
    GITHUB_REPOSITORY erincatto/box2d
    GIT_TAG v3.1.1
    OPTIONS
      "BOX2D_SAMPLES OFF"
      "BOX2D_BENCHMARKS OFF"
      "BOX2D_DOCS OFF"
      "BOX2D_UNIT_TESTS OFF"
      "BOX2D_PROFILE OFF"
  )
endif()
if(HIERRO_BUILD_AUDIO)
  CPMAddPackage(
    NAME miniaudio
    GITHUB_REPOSITORY mackron/miniaudio
    GIT_TAG 0.11.26
    DOWNLOAD_ONLY YES
  )
endif()

add_subdirectory(${HIERRO_ROOT_DIR}/src/hierro/core)
if(HIERRO_BUILD_AUDIO)
  add_subdirectory(${HIERRO_ROOT_DIR}/src/hierro/audio)
endif()
add_subdirectory(${HIERRO_ROOT_DIR}/src/hierro/window)
add_subdirectory(${HIERRO_ROOT_DIR}/src/hierro/render)
add_subdirectory(${HIERRO_ROOT_DIR}/src/hierro/ui)
add_subdirectory(${HIERRO_ROOT_DIR}/src/hierro/scene2d)
if(HIERRO_BUILD_PHYSICS2D)
  add_subdirectory(${HIERRO_ROOT_DIR}/src/hierro/physics2d)
endif()
if(HIERRO_BUILD_SCENE)
  add_subdirectory(${HIERRO_ROOT_DIR}/src/hierro/scene)
endif()
if(HIERRO_BUILD_DEBUG_UI AND NOT HIERRO_DEBUG_TOOLS_SKIP)
  add_subdirectory(${HIERRO_ROOT_DIR}/src/hierro/debug)
endif()

if(HIERRO_BUILD_SCENE)
  add_subdirectory(${HIERRO_ROOT_DIR}/src/hierro/app)
endif()

if(HIERRO_BUILD_EXAMPLES AND CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
  add_subdirectory(examples)
endif()

# Tests only when this repo is the top-level project: example builds pull
# this file in via add_subdirectory() and must not inherit our tests.
if(HIERRO_BUILD_TESTS AND CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
  enable_testing()
  add_subdirectory(tests)
endif()
