# Shared Slang shader compilation for the engine, tests and examples.
#
# Every shader that uses the common descriptors is compiled once. The
# descriptor heap backend maps the same set-0 bindings at pipeline creation.

include_guard(GLOBAL)

# Re-run CMake when shader flags change.
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${CMAKE_CURRENT_LIST_FILE}")

get_filename_component(HIERRO_ROOT_DIR "${CMAKE_CURRENT_LIST_DIR}/.." ABSOLUTE)
set(HIERRO_ROOT_DIR "${HIERRO_ROOT_DIR}" CACHE INTERNAL "Hierro repository root")
set(
  HIERRO_SHADER_INCLUDE_DIR
  "${HIERRO_ROOT_DIR}/src/hierro/render/shaders"
  CACHE INTERNAL "Hierro shader include directory"
)

# hierro_find_slangc(<out-var>)
# Finds slangc in the usual Linux/Homebrew/LunarG SDK locations.
function(hierro_find_slangc out_var)
  if(NOT HIERRO_SLANGC_EXECUTABLE)
    set(_hierro_slang_hints
      /opt/shader-slang-bin/bin
      /opt/homebrew/bin
      /usr/local/bin
    )
    if(DEFINED ENV{VULKAN_SDK} AND NOT "$ENV{VULKAN_SDK}" STREQUAL "")
      list(APPEND _hierro_slang_hints "$ENV{VULKAN_SDK}/bin")
    endif()
    find_program(
      HIERRO_SLANGC_EXECUTABLE
      NAMES slangc
      HINTS ${_hierro_slang_hints}
    )
  endif()
  if(NOT HIERRO_SLANGC_EXECUTABLE)
    message(FATAL_ERROR "slangc not found (required to build Slang shaders)")
  endif()
  set(HIERRO_SLANGC_EXECUTABLE "${HIERRO_SLANGC_EXECUTABLE}" CACHE FILEPATH
      "slangc executable used to compile Hierro shaders")
  set(${out_var} "${HIERRO_SLANGC_EXECUTABLE}" PARENT_SCOPE)
endfunction()

# hierro_generate_embedded_shader_source(<output> <function> <logical-path> <spv-file>)
#
# Writes a tiny registration TU that uses #embed to include the compiled
# SPIR-V directly. Rewrites only when content changes.
function(hierro_generate_embedded_shader_source output_file function_name logical_path spv_file)
  set(_spv_literal "${spv_file}")
  string(REPLACE "\\" "\\\\" _spv_literal "${_spv_literal}")
  string(REPLACE "\"" "\\\"" _spv_literal "${_spv_literal}")

  set(_content "#include \"hierro/render/rhi/embedded_shaders.hpp\"\n")
  string(APPEND _content "#include <cstdint>\n")
  string(APPEND _content "#include <span>\n\n")
  string(APPEND _content "namespace hierro::detail {\n")
  string(APPEND _content "void ${function_name}() {\n")
  string(APPEND _content "  static constexpr uint8_t kEmbeddedShader[] = {\n")
  string(APPEND _content "#embed \"${_spv_literal}\"\n")
  string(APPEND _content "  };\n")
  string(APPEND _content "  hierro::register_embedded_shader(\n")
  string(APPEND _content "    \"${logical_path}\",\n")
  string(APPEND _content "    std::span<const uint8_t>(kEmbeddedShader, sizeof(kEmbeddedShader))\n")
  string(APPEND _content "  );\n")
  string(APPEND _content "}\n")
  string(APPEND _content "} // namespace hierro::detail\n")

  get_filename_component(_dir "${output_file}" DIRECTORY)
  file(MAKE_DIRECTORY "${_dir}")
  set(_existing "")
  if(EXISTS "${output_file}")
    file(READ "${output_file}" _existing)
  endif()
  if(NOT "${_existing}" STREQUAL "${_content}")
    file(WRITE "${output_file}" "${_content}")
  endif()
endfunction()

# hierro_compile_slang(<name>
#   SOURCE <file>
#   ENTRIES <entry>...
#   [TARGET <consumer-target>]
#   [NO_EMBED] [PROFILE <spirv profile>]
#   [DEPENDS <file>...]
#   [EXTRA_FLAGS <flag>...])
#
# Compiles a single <name>.spv using the unified descriptor-set layout. The
# runtime binds the same SPIR-V through either descriptor indexing or
# VK_EXT_descriptor_heap. Mirrors output into ${CMAKE_BINARY_DIR}/shaders and
# <repo>/dist/shaders. Sets <name>_SPV_OUTPUTS in the parent scope.
function(hierro_compile_slang name)
  set(options NO_EMBED)
  set(one_value_args SOURCE TARGET PROFILE)
  set(multi_value_args ENTRIES DEPENDS EXTRA_FLAGS)
  cmake_parse_arguments(ARG "${options}" "${one_value_args}" "${multi_value_args}" ${ARGN})

  if(NOT ARG_SOURCE)
    message(FATAL_ERROR "hierro_compile_slang(${name}): SOURCE is required")
  endif()
  if(NOT ARG_ENTRIES)
    message(FATAL_ERROR "hierro_compile_slang(${name}): ENTRIES is required")
  endif()

  hierro_find_slangc(SLANGC)

  set(source "${ARG_SOURCE}")
  if(NOT IS_ABSOLUTE "${source}")
    set(source "${CMAKE_CURRENT_SOURCE_DIR}/${source}")
  endif()
  if(NOT EXISTS "${source}")
    message(FATAL_ERROR "hierro_compile_slang(${name}): missing source ${source}")
  endif()

  set(output_dir "${CMAKE_CURRENT_BINARY_DIR}/shaders")
  set(mirror_dirs "${HIERRO_ROOT_DIR}/dist/shaders")
  if(NOT "${CMAKE_BINARY_DIR}/shaders" STREQUAL "${output_dir}")
    list(APPEND mirror_dirs "${CMAKE_BINARY_DIR}/shaders")
  endif()

  set(profile "spirv_1_5")
  if(ARG_PROFILE)
    set(profile "${ARG_PROFILE}")
  endif()

  set(flags
    -target spirv
    -profile ${profile}
    -g
    -warnings-disable 41012
    -warnings-disable 39001
    -I "${HIERRO_SHADER_INCLUDE_DIR}"
    -capability SPV_KHR_physical_storage_buffer
    -emit-spirv-directly
    -fvk-use-entrypoint-name
    ${ARG_EXTRA_FLAGS}
  )
  foreach(entry IN LISTS ARG_ENTRIES)
    list(APPEND flags -entry ${entry})
  endforeach()

  set(output "${output_dir}/${name}.spv")
  set(outputs "${output}")

  set(embed_outputs "")
  set(embed_functions "")
  if(ARG_TARGET AND NOT ARG_NO_EMBED)
    set(embed "${output_dir}/${name}.embedded.spv.cpp")
    set(function_name "hierro_embedded_${name}")
    hierro_generate_embedded_shader_source(
      "${embed}"
      "${function_name}"
      "shaders/${name}.spv"
      "${output}"
    )
    set_source_files_properties("${embed}" PROPERTIES OBJECT_DEPENDS "${output}")
    list(APPEND embed_outputs "${embed}")
    list(APPEND embed_functions "${function_name}")
    foreach(function_name IN LISTS embed_functions)
      set_property(GLOBAL APPEND PROPERTY HIERRO_EMBED_FUNCTIONS_${ARG_TARGET} "${function_name}")
    endforeach()
  endif()

  set(commands
    COMMAND ${CMAKE_COMMAND} -E make_directory "${output_dir}"
    COMMAND ${SLANGC} "${source}" ${flags} -o "${output}"
  )
  foreach(dir IN LISTS mirror_dirs)
    list(APPEND commands COMMAND ${CMAKE_COMMAND} -E make_directory "${dir}")
    list(APPEND commands COMMAND ${CMAKE_COMMAND} -E copy_if_different "${output}" "${dir}/")
  endforeach()

  add_custom_command(
    OUTPUT ${outputs}
    DEPENDS
      "${source}"
      "${HIERRO_SHADER_INCLUDE_DIR}/bindless.slang"
      "${HIERRO_SHADER_INCLUDE_DIR}/bindless_rt.slang"
      ${ARG_DEPENDS}
    ${commands}
    COMMENT "Compiling ${name} shader"
    VERBATIM
  )

  add_custom_target(hierro_shader_${name} DEPENDS ${outputs})
  if(ARG_TARGET)
    add_dependencies(${ARG_TARGET} hierro_shader_${name})
    if(embed_outputs)
      target_sources(${ARG_TARGET} PRIVATE ${embed_outputs})
    endif()
  endif()

  set(${name}_SPV_OUTPUTS "${outputs}" PARENT_SCOPE)
endfunction()


# hierro_finalize_embedded_shaders(<target>)
#
# Emits one anchor translation unit that references each generated shader
# registration function. The anchor is called by the module's public plugin so
# the static archive members are pulled into the final executable.
function(hierro_finalize_embedded_shaders target)
  if(NOT TARGET ${target})
    return()
  endif()
  get_property(already_finalized GLOBAL PROPERTY HIERRO_EMBED_FINALIZED_${target})
  if(already_finalized)
    return()
  endif()
  set_property(GLOBAL PROPERTY HIERRO_EMBED_FINALIZED_${target} TRUE)

  get_property(functions GLOBAL PROPERTY HIERRO_EMBED_FUNCTIONS_${target})
  if(NOT functions)
    set(functions "")
  endif()
  set(anchor "${CMAKE_CURRENT_BINARY_DIR}/${target}_embedded_shaders.cpp")
  set(content "namespace hierro::detail {\n")
  foreach(function_name IN LISTS functions)
    string(APPEND content "void ${function_name}();\n")
  endforeach()
  string(APPEND content "void hierro_embedded_shaders_${target}() {\n")
  foreach(function_name IN LISTS functions)
    string(APPEND content "  ${function_name}();\n")
  endforeach()
  string(APPEND content "}\n} // namespace hierro::detail\n")
  string(APPEND content [=[
namespace {
struct HierroEmbeddedShaderRegistrar {
  HierroEmbeddedShaderRegistrar() {
    hierro::detail::hierro_embedded_shaders_]=])
  string(APPEND content "${target}")
  string(APPEND content [=[();
  }
};
const HierroEmbeddedShaderRegistrar kHierroEmbeddedShaderRegistrar;
} // namespace
]=])
  set(_existing "")
  if(EXISTS "${anchor}")
    file(READ "${anchor}" _existing)
  endif()
  if(NOT "${_existing}" STREQUAL "${content}")
    file(WRITE "${anchor}" "${content}")
  endif()
  # Fragment blobs live in the module archive. The tiny interface anchor is
  # compiled into each consumer so its references pull those archive members
  # and its static initializer registers them before main().
  target_sources(${target} INTERFACE "${anchor}")
endfunction()
