file(GLOB_RECURSE AUDIO_SRC CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/*.cpp)
add_library(hierro_audio STATIC ${AUDIO_SRC})
add_library(hierro::audio ALIAS hierro_audio)
target_include_directories(hierro_audio PUBLIC ${HIERRO_ROOT_DIR}/src)
target_link_libraries(hierro_audio PUBLIC hierro::core)
target_include_directories(hierro_audio PRIVATE ${miniaudio_SOURCE_DIR})
target_compile_options(hierro_audio PRIVATE
  ${HIERRO_WARNINGS}
  $<$<CXX_COMPILER_ID:GNU,Clang,AppleClang>:-fno-exceptions>
)
if(APPLE)
  target_link_libraries(hierro_audio PRIVATE
    "-framework CoreAudio"
    "-framework AudioToolbox"
    "-framework CoreFoundation"
    "-framework AVFoundation"
    "-framework Security"
    "-framework IOKit"
  )
elseif(UNIX)
  target_link_libraries(hierro_audio PRIVATE dl pthread m)
endif()
