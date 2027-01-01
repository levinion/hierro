set(NAME "hierro")
set(VERSION 0.1.0)
cmake_minimum_required(VERSION 3.20)
project(${NAME} VERSION ${VERSION} LANGUAGES C CXX)

include(GNUInstallDirs)

option(HIERRO_BUILD_TESTS "Build unit tests" ON)
option(HIERRO_BUILD_WINDOW "Build windowing module" ON)
option(HIERRO_BUILD_UI "Build UI module" ON)
option(HIERRO_BUILD_UI_CORE "Build CPU UI core (layout, DSL, tree, draw queue)" ON)
option(HIERRO_BUILD_SCENE2D "Build 2D scene module" ON)
option(HIERRO_BUILD_SCENE "Build optional EnTT-backed scene module" ON)
option(HIERRO_BUILD_EXAMPLES "Build example executables" ON)
option(HIERRO_BUILD_DEBUG_UI "Build native debug overlay module" ON)
option(HIERRO_BUILD_AUDIO "Build miniaudio audio module" ON)
option(HIERRO_BUILD_IPC "Build optional Unix-socket JSON-RPC IPC module" ON)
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
  $<$<CXX_COMPILER_ID:Clang,AppleClang>:-Wno-c23-extensions>
  $<$<CXX_COMPILER_ID:MSVC>:/W4>
)

list(APPEND CMAKE_MODULE_PATH "${HIERRO_ROOT_DIR}/cmake")
find_package(PkgConfig QUIET)
find_package(glm REQUIRED)
include(${HIERRO_ROOT_DIR}/cmake/CPM.cmake)
CPMAddPackage("gh:skypjack/entt#v3.14.0")
CPMAddPackage("gh:levinion/stb_image#main")
if(HIERRO_BUILD_UI OR HIERRO_BUILD_UI_CORE OR HIERRO_BUILD_IPC)
  CPMAddPackage(
    NAME stb_truetype
    GITHUB_REPOSITORY nothings/stb
    GIT_TAG master
    DOWNLOAD_ONLY YES
  )
endif()
CPMAddPackage("gh:GPUOpen-LibrariesAndSDKs/VulkanMemoryAllocator#b3cbbb43ea")
CPMAddPackage(
  NAME tomlc17
  GITHUB_REPOSITORY cktan/tomlc17
  GIT_TAG R261116
  DOWNLOAD_ONLY YES
)
if(HIERRO_BUILD_SCENE)
  CPMAddPackage(
    NAME cgltf
    GITHUB_REPOSITORY jkuhlmann/cgltf
    GIT_TAG v1.14
    DOWNLOAD_ONLY YES
  )
endif()
if(HIERRO_BUILD_PHYSICS2D AND HIERRO_BUILD_SCENE2D)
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
find_package(glaze CONFIG QUIET)
if(TARGET glaze::glaze)
  set(HIERRO_GLAZE_TARGET glaze::glaze)
else()
  find_path(GLAZE_INCLUDE_DIR glaze/glaze.hpp)
  if(NOT GLAZE_INCLUDE_DIR)
    CPMAddPackage(
      NAME glaze
      GITHUB_REPOSITORY stephenberry/glaze
      GIT_TAG v9.1.0
      GIT_SHALLOW TRUE
      DOWNLOAD_ONLY YES
    )
    set(GLAZE_INCLUDE_DIR "${glaze_SOURCE_DIR}/include")
  endif()
  add_library(glaze::glaze INTERFACE IMPORTED GLOBAL)
  set_target_properties(glaze::glaze PROPERTIES
    INTERFACE_INCLUDE_DIRECTORIES "${GLAZE_INCLUDE_DIR}"
  )
  set(HIERRO_GLAZE_TARGET glaze::glaze)
endif()

add_subdirectory(${HIERRO_ROOT_DIR}/src/hierro/core)
if(HIERRO_BUILD_AUDIO)
  add_subdirectory(${HIERRO_ROOT_DIR}/src/hierro/audio)
endif()
if(HIERRO_BUILD_IPC)
  add_subdirectory(${HIERRO_ROOT_DIR}/src/hierro/ipc)
endif()
if(HIERRO_BUILD_WINDOW)
  add_subdirectory(${HIERRO_ROOT_DIR}/src/hierro/window)
endif()
add_subdirectory(${HIERRO_ROOT_DIR}/src/hierro/render)
if(HIERRO_BUILD_UI OR HIERRO_BUILD_UI_CORE)
  add_subdirectory(${HIERRO_ROOT_DIR}/src/hierro/ui)
endif()
if(HIERRO_BUILD_SCENE2D)
  add_subdirectory(${HIERRO_ROOT_DIR}/src/hierro/scene2d)
endif()
if(HIERRO_BUILD_PHYSICS2D AND HIERRO_BUILD_SCENE2D)
  add_subdirectory(${HIERRO_ROOT_DIR}/src/hierro/physics2d)
endif()
if(HIERRO_BUILD_SCENE)
  add_subdirectory(${HIERRO_ROOT_DIR}/src/hierro/scene)
endif()
if(HIERRO_BUILD_DEBUG_UI AND HIERRO_BUILD_UI AND NOT HIERRO_DEBUG_TOOLS_SKIP)
  add_subdirectory(${HIERRO_ROOT_DIR}/src/hierro/debug)
endif()

if(HIERRO_BUILD_SCENE AND HIERRO_BUILD_WINDOW AND HIERRO_BUILD_UI)
  add_subdirectory(${HIERRO_ROOT_DIR}/src/hierro/app)
endif()

if(HIERRO_BUILD_EXAMPLES AND CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
  add_subdirectory(examples)
endif()

if(HIERRO_BUILD_IPC AND CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
  add_executable(hierro-ctl tools/hierro_ctl.cpp)
  target_link_libraries(hierro-ctl PRIVATE hierro::ipc)
  target_compile_options(hierro-ctl PRIVATE
    ${HIERRO_WARNINGS}
    $<$<CXX_COMPILER_ID:GNU,Clang,AppleClang>:-fno-exceptions>
  )
endif()

# Tests only when this repo is the top-level project: example builds pull
# this file in via add_subdirectory() and must not inherit our tests.
if(HIERRO_BUILD_TESTS AND CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
  enable_testing()
  add_subdirectory(tests)
endif()

# ---- install / pkg-config -------------------------------------------------
set(HIERRO_INSTALL_TARGETS
  hierro_core
  hierro
  hierro_vulkan_native
)
foreach(_target
  hierro_scene
  hierro_scene2d
  hierro_ui_core
  hierro_ui
  hierro_audio
  hierro_window
  hierro_debug
  hierro_app
  hierro_physics2d
  hierro_ipc
  stb_image
  box2d
  VulkanMemoryAllocator
)
  if(TARGET ${_target})
    list(APPEND HIERRO_INSTALL_TARGETS ${_target})
  endif()
endforeach()

foreach(_target IN LISTS HIERRO_INSTALL_TARGETS)
  if(TARGET ${_target})
    get_target_property(_imported ${_target} IMPORTED)
    if(NOT _imported)
      install(TARGETS ${_target}
        ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR}
        LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR}
        RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
      )
    endif()
  endif()
endforeach()

install(
  DIRECTORY ${HIERRO_ROOT_DIR}/src/hierro
  DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}
  FILES_MATCHING PATTERN "*.hpp"
  PATTERN "internal" EXCLUDE
  PATTERN "render/vulkan" EXCLUDE
)

if(DEFINED CPM_PACKAGE_entt_SOURCE_DIR)
  install(
    DIRECTORY ${CPM_PACKAGE_entt_SOURCE_DIR}/src/entt
    DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}
  )
endif()

if(HIERRO_BUILD_SCENE OR HIERRO_BUILD_UI OR HIERRO_BUILD_SCENE2D)
  install(
    DIRECTORY ${CMAKE_BINARY_DIR}/shaders/
    DESTINATION ${CMAKE_INSTALL_DATADIR}/hierro/shaders
    OPTIONAL
    FILES_MATCHING PATTERN "*.spv"
  )
endif()

set(HIERRO_PC_PREFIX "\${pcfiledir}/../..")
set(HIERRO_PC_CFLAGS "-DGLM_ENABLE_EXPERIMENTAL -DGLM_FORCE_DEPTH_ZERO_TO_ONE")

set(HIERRO_PC_NAME "hierro-core")
set(HIERRO_PC_DESCRIPTION "Hierro core runtime and asset server")
set(HIERRO_PC_REQUIRES "")
set(HIERRO_PC_REQUIRES_PRIVATE "")
set(HIERRO_PC_LIBS "-lhierro_core -lglm -lspdlog -lfmt -pthread")
configure_file(cmake/hierro.pc.in ${CMAKE_CURRENT_BINARY_DIR}/hierro-core.pc @ONLY)

# Public hierro::render headers isolate Vulkan, so its compile flags do not
# leak into consumers; Vulkan stays a private link requirement.
set(HIERRO_PC_NAME "hierro-render")
set(HIERRO_PC_DESCRIPTION "Hierro Vulkan renderer")
set(HIERRO_PC_REQUIRES "hierro-core")
set(HIERRO_PC_REQUIRES_PRIVATE "vulkan")
set(HIERRO_PC_LIBS "-lhierro -lstb_image -lglm")
set(HIERRO_PC_CFLAGS "-DGLM_ENABLE_EXPERIMENTAL -DGLM_FORCE_DEPTH_ZERO_TO_ONE")
configure_file(cmake/hierro.pc.in ${CMAKE_CURRENT_BINARY_DIR}/hierro-render.pc @ONLY)

set(HIERRO_PC_NAME "hierro-native")
set(HIERRO_PC_DESCRIPTION "Hierro native Vulkan interop")
set(HIERRO_PC_REQUIRES "hierro-render vulkan")
set(HIERRO_PC_REQUIRES_PRIVATE "")
set(HIERRO_PC_LIBS "-lhierro -lhierro_core -lstb_image -lglm -lspdlog -lfmt -pthread")
set(HIERRO_PC_CFLAGS "-DGLM_ENABLE_EXPERIMENTAL -DGLM_FORCE_DEPTH_ZERO_TO_ONE -DVULKAN_HPP_NO_EXCEPTIONS -DVK_ENABLE_BETA_EXTENSIONS")
configure_file(cmake/hierro.pc.in ${CMAKE_CURRENT_BINARY_DIR}/hierro-native.pc @ONLY)

set(HIERRO_PC_NAME "hierro")
set(HIERRO_PC_DESCRIPTION "Hierro aggregate renderer package")
set(HIERRO_PC_REQUIRES "hierro-render")
set(HIERRO_PC_REQUIRES_PRIVATE "")
set(HIERRO_PC_LIBS "")
configure_file(cmake/hierro.pc.in ${CMAKE_CURRENT_BINARY_DIR}/hierro.pc @ONLY)

if(HIERRO_BUILD_IPC)
  set(HIERRO_PC_NAME "hierro-ipc")
  set(HIERRO_PC_DESCRIPTION "Hierro Unix-socket JSON-RPC IPC module")
  set(HIERRO_PC_REQUIRES "hierro-core")
  set(HIERRO_PC_REQUIRES_PRIVATE "")
  set(HIERRO_PC_LIBS "-lhierro_ipc -lhierro_core")
  set(HIERRO_PC_CFLAGS "-DGLM_ENABLE_EXPERIMENTAL -DGLM_FORCE_DEPTH_ZERO_TO_ONE")
  configure_file(cmake/hierro.pc.in ${CMAKE_CURRENT_BINARY_DIR}/hierro-ipc.pc @ONLY)
endif()

install(
  FILES
    ${CMAKE_CURRENT_BINARY_DIR}/hierro-core.pc
    ${CMAKE_CURRENT_BINARY_DIR}/hierro-render.pc
    ${CMAKE_CURRENT_BINARY_DIR}/hierro-native.pc
    ${CMAKE_CURRENT_BINARY_DIR}/hierro.pc
  DESTINATION ${CMAKE_INSTALL_LIBDIR}/pkgconfig
)
if(HIERRO_BUILD_IPC)
  install(
    FILES ${CMAKE_CURRENT_BINARY_DIR}/hierro-ipc.pc
    DESTINATION ${CMAKE_INSTALL_LIBDIR}/pkgconfig
  )
endif()
