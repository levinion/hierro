if(HIERRO_BUILD_SCENE AND TARGET hierro::app)
  add_subdirectory(scene)
endif()

add_custom_target(hierro_examples)
if(TARGET scene)
  add_dependencies(hierro_examples scene)
endif()
