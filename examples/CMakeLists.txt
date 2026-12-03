add_subdirectory(render_graph)
add_subdirectory(ray_query)
if(HIERRO_BUILD_SCENE)
  add_subdirectory(scene)
endif()

get_filename_component(EXAMPLES_ROOT ${CMAKE_CURRENT_SOURCE_DIR}/.. ABSOLUTE)
add_custom_target(hierro_example_assets ALL
  COMMAND ${CMAKE_COMMAND} -E make_directory ${EXAMPLES_ROOT}/dist/textures
  COMMAND ${CMAKE_COMMAND} -E copy_directory ${CMAKE_CURRENT_SOURCE_DIR}/assets/textures ${EXAMPLES_ROOT}/dist/textures
  COMMAND ${CMAKE_COMMAND} -E make_directory ${CMAKE_BINARY_DIR}/textures
  COMMAND ${CMAKE_COMMAND} -E copy_directory ${CMAKE_CURRENT_SOURCE_DIR}/assets/textures ${CMAKE_BINARY_DIR}/textures
)
foreach(example render_graph ray_query)
  add_dependencies(${example} hierro_example_assets)
endforeach()
if(TARGET scene)
  add_dependencies(scene hierro_example_assets)
endif()

add_custom_target(hierro_examples)
add_dependencies(hierro_examples render_graph ray_query)
if(HIERRO_BUILD_SCENE)
  add_dependencies(hierro_examples scene)
endif()
