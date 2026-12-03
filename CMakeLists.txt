set(NAME "hierro")
set(VERSION 0.1.0)
cmake_minimum_required(VERSION 3.10)
project(${NAME} VERSION ${VERSION} LANGUAGES CXX)

option(HIERRO_BUILD_TESTS "Build unit tests" ON)
option(HIERRO_BUILD_SCENE "Build optional EnTT-backed scene module" ON)

set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

if(CMAKE_BUILD_TYPE STREQUAL "Release")
  set(CMAKE_INTERPROCEDURAL_OPTIMIZATION TRUE)
endif()

# CONFIGURE_DEPENDS: new .cpp files are picked up on the next build
# without a manual re-cmake.
file(GLOB_RECURSE LIB_SRC CONFIGURE_DEPENDS src/backend/vulkan/*.cpp)
list(FILTER LIB_SRC EXCLUDE REGEX ".*main\\.cpp$")
add_library(${NAME} STATIC ${LIB_SRC})
target_include_directories(${NAME} PUBLIC include/)
# Shared by the library and tests; examples are consumer code and opt in
# on their own. Kept compiler-gated so a non-GCC toolchain still builds.
set(HIERRO_WARNINGS
  $<$<CXX_COMPILER_ID:GNU,Clang,AppleClang>:-Wall;-Wextra;-Wno-unused-parameter;-Wno-array-bounds>
  $<$<CXX_COMPILER_ID:MSVC>:/W4>
)
target_compile_options(${NAME} PRIVATE
  ${HIERRO_WARNINGS}
  $<$<CXX_COMPILER_ID:GNU,Clang,AppleClang>:-fno-exceptions>
)
string(TOUPPER "${NAME}" UPPER_NAME)
string(REPLACE "-" "_" UPPER_NAME ${UPPER_NAME})
set(VERSION_MACRO_NAME "${UPPER_NAME}_PROJECT_VERSION")
target_compile_definitions(${NAME} PUBLIC
  ${VERSION_MACRO_NAME}="${VERSION}"
  GLM_FORCE_DEPTH_ZERO_TO_ONE
  GLM_ENABLE_EXPERIMENTAL
)
target_compile_definitions(${NAME} PRIVATE
  VULKAN_HPP_NO_EXCEPTIONS
  VK_ENABLE_BETA_EXTENSIONS
  GLFW_INCLUDE_VULKAN
  SPDLOG_NO_EXCEPTIONS
)
find_package(PkgConfig QUIET)

# Vulkan: prefer the SDK's CMake package. LunarG's macOS SDK ships no
# vulkan.pc, while pkg-config remains the fallback for distro packages.
# Headers must provide VK_EXT_descriptor_heap and
# VK_KHR_shader_untyped_pointers (Vulkan-Headers 1.4.369 or newer).
find_package(Vulkan QUIET)
if(Vulkan_FOUND)
  if(TARGET Vulkan::Vulkan)
    target_link_libraries(${NAME} PRIVATE Vulkan::Vulkan)
  else()
    target_link_libraries(${NAME} PRIVATE ${Vulkan_LIBRARIES})
    target_include_directories(${NAME} PRIVATE ${Vulkan_INCLUDE_DIRS})
  endif()
elseif(PkgConfig_FOUND)
  pkg_check_modules(vulkan REQUIRED IMPORTED_TARGET vulkan)
  target_link_libraries(${NAME} PRIVATE PkgConfig::vulkan)
else()
  message(FATAL_ERROR "Vulkan not found (install the LunarG SDK or Vulkan development files)")
endif()
# Explicit opt-in escape hatch for advanced consumers (ray queries, custom
# pipelines) that need native handles.
add_library(hierro_vulkan_native INTERFACE)
add_library(hierro::vulkan_native ALIAS hierro_vulkan_native)
target_include_directories(hierro_vulkan_native INTERFACE ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_compile_definitions(hierro_vulkan_native INTERFACE VULKAN_HPP_NO_EXCEPTIONS)
if(TARGET Vulkan::Vulkan)
  target_link_libraries(hierro_vulkan_native INTERFACE Vulkan::Vulkan)
elseif(TARGET PkgConfig::vulkan)
  target_link_libraries(hierro_vulkan_native INTERFACE PkgConfig::vulkan)
else()
  target_link_libraries(hierro_vulkan_native INTERFACE ${Vulkan_LIBRARIES})
  target_include_directories(hierro_vulkan_native INTERFACE ${Vulkan_INCLUDE_DIRS})
endif()

# no absl: errors are std::expected-based (see hierro/status.hpp),
# maps are std::unordered_map
# PRIVATE: spdlog is engine-src only; status.hpp (consumer-facing)
# logs via fprintf so consumers never need spdlog headers.
if(PkgConfig_FOUND)
  pkg_check_modules(spdlog IMPORTED_TARGET spdlog)
endif()
if(PkgConfig_FOUND AND spdlog_FOUND)
  target_link_libraries(${NAME} PRIVATE PkgConfig::spdlog)
else()
  find_package(spdlog CONFIG REQUIRED)
  target_link_libraries(${NAME} PRIVATE spdlog::spdlog)
endif()
# PRIVATE: all backend headers live under src/backend/vulkan and are included
# as "backend/vulkan/...", never through the public include/ tree.
target_include_directories(${NAME} PRIVATE src)
# Windowed canvas is engine-internal (GLFW-backed implementation).
if(PkgConfig_FOUND)
  pkg_check_modules(glfw3 IMPORTED_TARGET glfw3)
endif()
if(PkgConfig_FOUND AND glfw3_FOUND)
  target_link_libraries(${NAME} PRIVATE PkgConfig::glfw3)
else()
  find_package(glfw3 CONFIG REQUIRED)
  if(TARGET glfw)
    target_link_libraries(${NAME} PRIVATE glfw)
  else()
    target_link_libraries(${NAME} PRIVATE glfw3::glfw3)
  endif()
endif()
list(APPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_LIST_DIR}/cmake")
find_package(glm REQUIRED)
target_link_libraries(${NAME} PUBLIC glm::glm)
# absolute: must also work when this file is pulled in via add_subdirectory
# from a standalone example build (relative include would be fragile here)
include(${CMAKE_CURRENT_LIST_DIR}/cmake/CPM.cmake)
CPMAddPackage("gh:skypjack/entt#v3.14.0")
CPMAddPackage("gh:levinion/stb_image#main")
# PRIVATE: model parsing and allocation internals are backend-only.
target_link_libraries(${NAME} PRIVATE stb_image)
CPMAddPackage("gh:tinyobjloader/tinyobjloader#release")
target_link_libraries(${NAME} PRIVATE tinyobjloader)
CPMAddPackage("gh:GPUOpen-LibrariesAndSDKs/VulkanMemoryAllocator#b3cbbb43ea")
target_link_libraries(${NAME} PRIVATE VulkanMemoryAllocator)
target_include_directories(${NAME} PRIVATE ${VulkanMemoryAllocator_SOURCE_DIR}/include)

# Renderer-free ECS core: EnTT + glm only.
file(GLOB_RECURSE CORE_SRC CONFIGURE_DEPENDS src/core/*.cpp)
add_library(hierro_core STATIC ${CORE_SRC})
add_library(hierro::core ALIAS hierro_core)
target_include_directories(hierro_core PUBLIC include/)
target_link_libraries(hierro_core PUBLIC EnTT::EnTT glm::glm)
target_compile_options(hierro_core PRIVATE
  ${HIERRO_WARNINGS}
  $<$<CXX_COMPILER_ID:GNU,Clang,AppleClang>:-fno-exceptions>
)
target_link_libraries(${NAME} PUBLIC hierro::core)

if(HIERRO_BUILD_SCENE)
  file(GLOB_RECURSE SCENE_SRC CONFIGURE_DEPENDS src/scene/*.cpp)
  add_library(hierro_scene STATIC ${SCENE_SRC})
  add_library(hierro::scene ALIAS hierro_scene)
  target_include_directories(hierro_scene PUBLIC include/)
  target_link_libraries(hierro_scene PUBLIC hierro::core hierro)
  target_compile_options(hierro_scene PRIVATE
    ${HIERRO_WARNINGS}
    $<$<CXX_COMPILER_ID:GNU,Clang,AppleClang>:-fno-exceptions>
  )
  include(${CMAKE_CURRENT_LIST_DIR}/cmake/HierroSlang.cmake)
  hierro_compile_slang(hierro_scene_mesh
    SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/include/hierro/scene/shaders/hierro_scene_mesh.slang
    ENTRIES vertMain fragMain
    TARGET hierro_scene)
endif()

# Application (main loop + owned canvas) compiles straight into libhierro;
# GLFW and all native backend code stay private to src/backend/vulkan.
# Tests only when this repo is the top-level project: example builds pull
# this file in via add_subdirectory() and must not inherit our tests.
if(HIERRO_BUILD_TESTS AND CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
  enable_testing()
  add_subdirectory(tests)
endif()
