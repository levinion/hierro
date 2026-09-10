set(NAME "hierro")
set(VERSION 0.1.0)
cmake_minimum_required(VERSION 3.10)
project(${NAME} VERSION ${VERSION} LANGUAGES CXX)

option(HIERRO_BUILD_TESTS "Build unit tests" ON)

set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
set(CMAKE_CXX_STANDARD 26)

if(CMAKE_BUILD_TYPE MATCHES 'Release')
  set(CMAKE_INTERPROCEDURAL_OPTIMIZATION TRUE)
endif()

# CONFIGURE_DEPENDS: new .cpp files are picked up on the next build
# without a manual re-cmake.
file(GLOB_RECURSE LIB_SRC CONFIGURE_DEPENDS src/renderer/*.cpp src/app/*.cpp)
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
  VULKAN_HPP_NO_EXCEPTIONS
  GLM_FORCE_DEPTH_ZERO_TO_ONE
  GLM_ENABLE_EXPERIMENTAL
  GLFW_INCLUDE_VULKAN
  SPDLOG_NO_EXCEPTIONS
)
find_package(PkgConfig REQUIRED)
function(target_add_dependence target pkgname)
  pkg_check_modules(${pkgname} REQUIRED ${pkgname})
  target_link_libraries(${target} PRIVATE ${${pkgname}_LIBRARIES})
  target_include_directories(${target} PUBLIC ${${pkgname}_INCLUDE_DIRS})
endfunction()
target_add_dependence(${NAME} vulkan)
# no absl: errors are std::expected-based (see hierro/status.hpp),
# maps are std::unordered_map
# PRIVATE: spdlog is engine-src only; status.hpp (consumer-facing)
# logs via fprintf so consumers never need spdlog headers.
pkg_check_modules(spdlog REQUIRED spdlog)
target_link_libraries(${NAME} PRIVATE ${spdlog_LIBRARIES})
target_include_directories(${NAME} PRIVATE ${spdlog_INCLUDE_DIRS})
# PRIVATE: engine-internal headers (e.g. src/renderer/vk_result.hpp)
# live next to their .cpp, not in the public include/ tree.
target_include_directories(${NAME} PRIVATE src)
# Windowed canvas is engine-internal (GLFW-backed WindowCanvas,
# src/renderer/canvas.cpp), same level as the offscreen path.
target_add_dependence(${NAME} glfw3)
find_package(glm REQUIRED)
target_link_libraries(${NAME} PUBLIC glm::glm)
# absolute: must also work when this file is pulled in via add_subdirectory
# from a standalone example build (relative include would be fragile here)
include(${CMAKE_CURRENT_LIST_DIR}/cmake/CPM.cmake)
CPMAddPackage("gh:levinion/stb_image#main")
# PRIVATE: stb is only used inside texture.cpp; tinyobjloader stays PUBLIC
# because model.hpp exposes tinyobj types in its public struct.
target_link_libraries(${NAME} PRIVATE stb_image)
CPMAddPackage("gh:tinyobjloader/tinyobjloader#release")
target_link_libraries(${NAME} PUBLIC tinyobjloader)
CPMAddPackage("gh:GPUOpen-LibrariesAndSDKs/VulkanMemoryAllocator#b3cbbb43ea")
target_link_libraries(${NAME} PUBLIC VulkanMemoryAllocator)
target_include_directories(${NAME} PUBLIC ${VulkanMemoryAllocator_SOURCE_DIR}/include)

# Application (main loop + owned canvas) compiles straight into libhierro:
# the windowing split that once justified a separate hierro_app target is
# long gone (GLFW lives engine-internal in src/renderer/canvas/).
# Tests only when this repo is the top-level project: example builds pull
# this file in via add_subdirectory() and must not inherit our tests.
if(HIERRO_BUILD_TESTS AND CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
  enable_testing()
  add_subdirectory(tests)
endif()
