# Project
# -----------------------------------------------------------------------------
set(NAME "hierro")
set(VERSION 0.1.0)
cmake_minimum_required(VERSION 3.10)
project(${NAME} VERSION ${VERSION} LANGUAGES CXX)

# Compiler and Build Options
# -----------------------------------------------------------------------------
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
set(CMAKE_CXX_STANDARD 26)

if(CMAKE_BUILD_TYPE MATCHES 'Release')
  set(CMAKE_INTERPROCEDURAL_OPTIMIZATION TRUE)
endif()

# Library: all src except main.cpp / examples
# -----------------------------------------------------------------------------
file(GLOB_RECURSE LIB_SRC src/*.cpp)
list(FILTER LIB_SRC EXCLUDE REGEX ".*main\\.cpp$")
add_library(${NAME} STATIC ${LIB_SRC})
target_include_directories(${NAME} PUBLIC include/)
target_compile_options(${NAME} PRIVATE -Wall -Wextra -Wno-unused-parameter -Wno-array-bounds -fno-exceptions)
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
  target_include_directories(${target} PRIVATE ${${pkgname}_INCLUDE_DIRS})
endfunction()
target_add_dependence(${NAME} vulkan)
target_add_dependence(${NAME} glfw3)
target_add_dependence(${NAME} absl_status)
target_add_dependence(${NAME} absl_statusor)
target_add_dependence(${NAME} absl_flat_hash_map)
target_add_dependence(${NAME} spdlog)
foreach(dep vulkan glfw3 absl_status absl_statusor absl_flat_hash_map spdlog)
  pkg_check_modules(${dep} REQUIRED ${dep})
  target_include_directories(${NAME} PUBLIC ${${dep}_INCLUDE_DIRS})
endforeach()
find_package(glm REQUIRED)
target_link_libraries(${NAME} PUBLIC glm::glm)
include(cmake/CPM.cmake)
CPMAddPackage("gh:levinion/stb_image#main")
target_link_libraries(${NAME} PUBLIC stb_image)
CPMAddPackage("gh:tinyobjloader/tinyobjloader#release")
target_link_libraries(${NAME} PUBLIC tinyobjloader)
CPMAddPackage("gh:GPUOpen-LibrariesAndSDKs/VulkanMemoryAllocator#b3cbbb43ea")
target_link_libraries(${NAME} PUBLIC VulkanMemoryAllocator)
target_include_directories(${NAME} PUBLIC ${VulkanMemoryAllocator_SOURCE_DIR}/include)

# Examples
option(HIERRO_BUILD_EXAMPLES "Build examples" ON)
if(HIERRO_BUILD_EXAMPLES)
  add_subdirectory(examples)
endif()
