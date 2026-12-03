file(GLOB_RECURSE RENDER_SRC CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/vulkan/*.cpp)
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
  GLFW_INCLUDE_VULKAN
  SPDLOG_NO_EXCEPTIONS
)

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

if(PkgConfig_FOUND)
  pkg_check_modules(spdlog IMPORTED_TARGET spdlog)
endif()
if(PkgConfig_FOUND AND spdlog_FOUND)
  target_link_libraries(hierro PRIVATE PkgConfig::spdlog)
else()
  find_package(spdlog CONFIG REQUIRED)
  target_link_libraries(hierro PRIVATE spdlog::spdlog)
endif()

if(PkgConfig_FOUND)
  pkg_check_modules(glfw3 IMPORTED_TARGET glfw3)
endif()
if(PkgConfig_FOUND AND glfw3_FOUND)
  target_link_libraries(hierro PRIVATE PkgConfig::glfw3)
else()
  find_package(glfw3 CONFIG REQUIRED)
  if(TARGET glfw)
    target_link_libraries(hierro PRIVATE glfw)
  else()
    target_link_libraries(hierro PRIVATE glfw3::glfw3)
  endif()
endif()

target_link_libraries(hierro PUBLIC hierro::core glm::glm)
target_link_libraries(hierro PRIVATE stb_image tinyobjloader VulkanMemoryAllocator)
target_include_directories(hierro PRIVATE ${VulkanMemoryAllocator_SOURCE_DIR}/include)

add_library(hierro_vulkan_native INTERFACE)
add_library(hierro::vulkan_native ALIAS hierro_vulkan_native)
target_include_directories(hierro_vulkan_native INTERFACE ${HIERRO_ROOT_DIR}/src)
target_compile_definitions(hierro_vulkan_native INTERFACE VULKAN_HPP_NO_EXCEPTIONS)
if(TARGET Vulkan::Vulkan)
  target_link_libraries(hierro_vulkan_native INTERFACE Vulkan::Vulkan)
elseif(TARGET PkgConfig::vulkan)
  target_link_libraries(hierro_vulkan_native INTERFACE PkgConfig::vulkan)
else()
  target_link_libraries(hierro_vulkan_native INTERFACE ${Vulkan_LIBRARIES})
  target_include_directories(hierro_vulkan_native INTERFACE ${Vulkan_INCLUDE_DIRS})
endif()
