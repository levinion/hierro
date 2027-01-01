file(GLOB_RECURSE CORE_SRC CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/*.cpp)
list(APPEND CORE_SRC ${tomlc17_SOURCE_DIR}/src/tomlc17.c)
add_library(hierro_core STATIC ${CORE_SRC})
add_library(hierro::core ALIAS hierro_core)
target_include_directories(hierro_core PUBLIC ${HIERRO_ROOT_DIR}/src)
target_include_directories(hierro_core PRIVATE ${tomlc17_SOURCE_DIR}/src)
target_link_libraries(hierro_core PUBLIC EnTT::EnTT glm::glm ${HIERRO_GLAZE_TARGET})
target_compile_definitions(hierro_core PRIVATE SPDLOG_NO_EXCEPTIONS)
if(PkgConfig_FOUND)
  pkg_check_modules(spdlog IMPORTED_TARGET spdlog)
endif()
if(PkgConfig_FOUND AND spdlog_FOUND)
  target_link_libraries(hierro_core PRIVATE PkgConfig::spdlog)
else()
  find_package(spdlog CONFIG REQUIRED)
  target_link_libraries(hierro_core PRIVATE spdlog::spdlog)
endif()
target_compile_options(hierro_core PRIVATE
  ${HIERRO_WARNINGS}
  $<$<AND:$<COMPILE_LANGUAGE:CXX>,$<CXX_COMPILER_ID:GNU,Clang,AppleClang>>:-fno-exceptions>
)
target_compile_definitions(hierro_core PUBLIC
  HIERRO_ENABLE_DEBUG_TOOLS=${HIERRO_ENABLE_DEBUG_TOOLS_EXPR}
  HIERRO_ENABLE_VALIDATION=${HIERRO_ENABLE_VALIDATION_EXPR}
  HIERRO_ENABLE_HOT_RELOAD=${HIERRO_ENABLE_HOT_RELOAD_EXPR}
)
if(HIERRO_ENABLE_PCH)
  target_precompile_headers(hierro_core PRIVATE
    "$<$<COMPILE_LANGUAGE:CXX>:entt/entt.hpp>"
    "$<$<COMPILE_LANGUAGE:CXX>:glm/glm.hpp>"
    "$<$<COMPILE_LANGUAGE:CXX>:filesystem>"
    "$<$<COMPILE_LANGUAGE:CXX>:vector>"
    "$<$<COMPILE_LANGUAGE:CXX>:string>"
    "$<$<COMPILE_LANGUAGE:CXX>:memory>"
  )
endif()
set_property(TARGET hierro_core PROPERTY C_STANDARD 17)
