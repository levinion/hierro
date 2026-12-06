file(GLOB_RECURSE CORE_SRC CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/*.cpp)
list(APPEND CORE_SRC ${tomlc17_SOURCE_DIR}/src/tomlc17.c)
add_library(hierro_core STATIC ${CORE_SRC})
add_library(hierro::core ALIAS hierro_core)
target_include_directories(hierro_core PUBLIC ${HIERRO_ROOT_DIR}/src)
target_include_directories(hierro_core PRIVATE ${tomlc17_SOURCE_DIR}/src)
target_link_libraries(hierro_core PUBLIC EnTT::EnTT glm::glm)
target_compile_options(hierro_core PRIVATE
  ${HIERRO_WARNINGS}
  $<$<AND:$<COMPILE_LANGUAGE:CXX>,$<CXX_COMPILER_ID:GNU,Clang,AppleClang>>:-fno-exceptions>
)
set_property(TARGET hierro_core PROPERTY C_STANDARD 17)
