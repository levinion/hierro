file(GLOB_RECURSE IPC_SRC CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/*.cpp)
add_library(hierro_ipc STATIC ${IPC_SRC})
add_library(hierro::ipc ALIAS hierro_ipc)
target_include_directories(hierro_ipc PUBLIC ${HIERRO_ROOT_DIR}/src)
target_link_libraries(hierro_ipc PUBLIC hierro::core)
target_compile_definitions(hierro_ipc PRIVATE HIERRO_PROJECT_VERSION="${HIERRO_VERSION}")
target_compile_options(hierro_ipc PRIVATE
  ${HIERRO_WARNINGS}
  $<$<CXX_COMPILER_ID:GNU,Clang,AppleClang>:-fno-exceptions>
)
