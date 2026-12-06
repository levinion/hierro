file(GLOB_RECURSE APP_SRC CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/*.cpp)
add_library(hierro_app STATIC ${APP_SRC})
add_library(hierro::app ALIAS hierro_app)
target_include_directories(hierro_app PUBLIC ${HIERRO_ROOT_DIR}/src)
target_link_libraries(hierro_app PUBLIC hierro::scene hierro::window hierro::ui)
if(TARGET hierro::audio)
  target_link_libraries(hierro_app PUBLIC hierro::audio)
  target_compile_definitions(hierro_app PRIVATE HIERRO_AUDIO=1)
endif()
if(TARGET hierro::debug)
  target_link_libraries(hierro_app PUBLIC hierro::debug)
  target_compile_definitions(hierro_app PRIVATE HIERRO_DEBUG_UI=1)
endif()
target_compile_options(hierro_app PRIVATE
  ${HIERRO_WARNINGS}
  $<$<CXX_COMPILER_ID:GNU,Clang,AppleClang>:-fno-exceptions>
)
