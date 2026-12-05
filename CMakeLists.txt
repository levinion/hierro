set(NAME "hierro")
set(VERSION 0.1.0)
cmake_minimum_required(VERSION 3.10)
project(${NAME} VERSION ${VERSION} LANGUAGES CXX)

option(HIERRO_BUILD_TESTS "Build unit tests" ON)
option(HIERRO_BUILD_SCENE "Build optional EnTT-backed scene module" ON)
option(HIERRO_BUILD_EXAMPLES "Build example executables" ON)
option(HIERRO_BUILD_DEBUG_UI "Build Dear ImGui debug UI module" ON)

set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(HIERRO_ROOT_DIR "${CMAKE_CURRENT_SOURCE_DIR}")
set(HIERRO_VERSION "${PROJECT_VERSION}")

if(CMAKE_BUILD_TYPE STREQUAL "Release")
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
  NAME cgltf
  GITHUB_REPOSITORY jkuhlmann/cgltf
  GIT_TAG v1.14
  DOWNLOAD_ONLY YES
)

add_subdirectory(${HIERRO_ROOT_DIR}/src/hierro/core)
add_subdirectory(${HIERRO_ROOT_DIR}/src/hierro/window)
add_subdirectory(${HIERRO_ROOT_DIR}/src/hierro/render)
add_subdirectory(${HIERRO_ROOT_DIR}/src/hierro/ui)
if(HIERRO_BUILD_SCENE)
  add_subdirectory(${HIERRO_ROOT_DIR}/src/hierro/scene)
endif()
if(HIERRO_BUILD_DEBUG_UI)
  include(FetchContent)
  FetchContent_Declare(
    imgui
    GIT_REPOSITORY https://github.com/ocornut/imgui.git
    GIT_TAG v1.91.9b
    GIT_SHALLOW TRUE
  )
  FetchContent_GetProperties(imgui)
  if(NOT imgui_POPULATED)
    if(POLICY CMP0169)
      cmake_policy(SET CMP0169 OLD)
    endif()
    FetchContent_Populate(imgui)
  endif()
  add_library(hierro_imgui STATIC
    ${imgui_SOURCE_DIR}/imgui.cpp
    ${imgui_SOURCE_DIR}/imgui_draw.cpp
    ${imgui_SOURCE_DIR}/imgui_tables.cpp
    ${imgui_SOURCE_DIR}/imgui_widgets.cpp
  )
  target_include_directories(hierro_imgui PUBLIC ${imgui_SOURCE_DIR})
  target_compile_features(hierro_imgui PRIVATE cxx_std_23)
  if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang|AppleClang")
    target_compile_options(hierro_imgui PRIVATE -w -fno-exceptions)
  endif()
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
