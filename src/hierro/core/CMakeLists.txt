file(GLOB_RECURSE CORE_SRC CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/*.cpp)
add_library(hierro_core STATIC ${CORE_SRC})
add_library(hierro::core ALIAS hierro_core)
target_include_directories(hierro_core PUBLIC ${HIERRO_ROOT_DIR}/src)
target_link_libraries(hierro_core PUBLIC EnTT::EnTT glm::glm)
target_compile_options(hierro_core PRIVATE
  ${HIERRO_WARNINGS}
  $<$<CXX_COMPILER_ID:GNU,Clang,AppleClang>:-fno-exceptions>
)
