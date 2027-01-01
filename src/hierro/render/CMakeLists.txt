file(GLOB_RECURSE RENDER_SRC CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/vulkan/*.cpp)
list(APPEND RENDER_SRC
  ${CMAKE_CURRENT_SOURCE_DIR}/app/present_mode.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/app/render_resolution.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/app/render_remote.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/app/canvas_2d.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/app/shader_hot_reload_plugin.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/app/texture_asset.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/app/mesh_asset.cpp)
add_library(hierro STATIC ${RENDER_SRC})
add_library(hierro::render ALIAS hierro)
target_include_directories(hierro PUBLIC ${HIERRO_ROOT_DIR}/src)
target_compile_options(hierro PRIVATE
  ${HIERRO_WARNINGS}
  $<$<CXX_COMPILER_ID:GNU,Clang,AppleClang>:-fno-exceptions>
)
string(TOUPPER "hierro" UPPER_NAME)
set(VERSION_MACRO_NAME "${UPPER_NAME}_PROJECT_VERSION")
target_compile_definitions(hierro PUBLIC
  ${VERSION_MACRO_NAME}="${HIERRO_VERSION}"
  GLM_FORCE_DEPTH_ZERO_TO_ONE
  GLM_ENABLE_EXPERIMENTAL
)
target_compile_definitions(hierro PRIVATE
  VULKAN_HPP_NO_EXCEPTIONS
  VK_ENABLE_BETA_EXTENSIONS
)
if(HIERRO_ENABLE_PCH)
  target_precompile_headers(hierro PRIVATE
    "<vulkan/vulkan.hpp>"
    "<glm/glm.hpp>"
    "<vector>"
    "<string>"
  )
endif()

find_package(Vulkan QUIET)
if(Vulkan_FOUND)
  if(TARGET Vulkan::Vulkan)
    target_link_libraries(hierro PRIVATE Vulkan::Vulkan)
  else()
    target_link_libraries(hierro PRIVATE ${Vulkan_LIBRARIES})
    target_include_directories(hierro PRIVATE ${Vulkan_INCLUDE_DIRS})
  endif()
elseif(PkgConfig_FOUND)
  pkg_check_modules(vulkan REQUIRED IMPORTED_TARGET vulkan)
  target_link_libraries(hierro PRIVATE PkgConfig::vulkan)
else()
  message(FATAL_ERROR "Vulkan not found (install the LunarG SDK or Vulkan development files)")
endif()

target_link_libraries(hierro PUBLIC hierro::core glm::glm)
target_link_libraries(hierro PRIVATE stb_image VulkanMemoryAllocator)
if(TARGET hierro::ipc)
  target_link_libraries(hierro PRIVATE hierro::ipc)
  target_compile_definitions(hierro PRIVATE HIERRO_HAS_IPC=1)
  if(DEFINED stb_truetype_SOURCE_DIR)
    target_include_directories(hierro PRIVATE ${stb_truetype_SOURCE_DIR})
  endif()
endif()
target_include_directories(hierro PRIVATE ${VulkanMemoryAllocator_SOURCE_DIR}/include)

# Keep a real build target for SDK/minimal-build checks while exposing the
# same header-only usage surface to consumers. The anchor TU adds no runtime
# behavior.
set(HIERRO_VULKAN_NATIVE_ANCHOR "${CMAKE_CURRENT_BINARY_DIR}/hierro_vulkan_native_anchor.cpp")
set(_vulkan_native_anchor_content "namespace hierro::detail { void vulkan_native_anchor() {} }\n")
set(_existing_vulkan_native_anchor "")
if(EXISTS "${HIERRO_VULKAN_NATIVE_ANCHOR}")
  file(READ "${HIERRO_VULKAN_NATIVE_ANCHOR}" _existing_vulkan_native_anchor)
endif()
if(NOT "${_existing_vulkan_native_anchor}" STREQUAL "${_vulkan_native_anchor_content}")
  file(WRITE "${HIERRO_VULKAN_NATIVE_ANCHOR}" "${_vulkan_native_anchor_content}")
endif()

add_library(hierro_vulkan_native STATIC "${HIERRO_VULKAN_NATIVE_ANCHOR}")
add_library(hierro::vulkan_native ALIAS hierro_vulkan_native)
target_include_directories(hierro_vulkan_native PUBLIC ${HIERRO_ROOT_DIR}/src)
target_compile_definitions(hierro_vulkan_native PUBLIC VULKAN_HPP_NO_EXCEPTIONS)
target_compile_options(hierro_vulkan_native PRIVATE
  ${HIERRO_WARNINGS}
  $<$<CXX_COMPILER_ID:GNU,Clang,AppleClang>:-fno-exceptions>
)
if(TARGET Vulkan::Vulkan)
  target_link_libraries(hierro_vulkan_native PUBLIC Vulkan::Vulkan)
elseif(TARGET PkgConfig::vulkan)
  target_link_libraries(hierro_vulkan_native PUBLIC PkgConfig::vulkan)
else()
  target_link_libraries(hierro_vulkan_native PUBLIC ${Vulkan_LIBRARIES})
  target_include_directories(hierro_vulkan_native PUBLIC ${Vulkan_INCLUDE_DIRS})
endif()
