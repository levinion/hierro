# Shared Slang shader compilation for the engine, tests and examples.
#
# Every shader that uses the common bindless descriptors is built twice:
#   <name>.spv           -> VK_EXT_descriptor_heap (untyped pointers)
#   <name>.bindless.spv  -> standard Vulkan 1.2/1.3 descriptor set
# The runtime picks the matching file from Device::binding_model.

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

# hierro_compile_slang(<name>
#   SOURCE <file>
#   ENTRIES <entry>...
#   [TARGET <consumer-target>]
#   [NO_BINDLESS] [NO_DESCRIPTOR_HEAP] [NO_EMBED] [PROFILE <spirv profile>]
#   [DEPENDS <file>...]
#   [EXTRA_FLAGS <flag>...])
#
# Outputs both variants into ${CMAKE_CURRENT_BINARY_DIR}/shaders and mirrors
# them into ${CMAKE_BINARY_DIR}/shaders and <repo>/dist/shaders. Sets
# <name>_SPV_OUTPUTS, <name>_HEAP_SPV and <name>_BINDLESS_SPV in the parent
# scope so callers can add the generated files as dependencies.
function(hierro_compile_slang name)
  set(options NO_BINDLESS NO_DESCRIPTOR_HEAP NO_EMBED)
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

  set(profile "spirv_1_6")
  if(ARG_PROFILE)
    set(profile "${ARG_PROFILE}")
  endif()

  # Heap variant: descriptor heap + untyped pointers, targeting SPIR-V 1.6.
  set(heap_flags
    -target spirv
    -profile ${profile}
    -g
    -warnings-disable 41012
    -I "${HIERRO_SHADER_INCLUDE_DIR}"
  )
  if(ARG_NO_DESCRIPTOR_HEAP)
    list(APPEND heap_flags -capability SPV_KHR_physical_storage_buffer)
  else()
    list(APPEND heap_flags
      -capability spvDescriptorHeapEXT
      -capability SPV_KHR_untyped_pointers
      -capability SPV_KHR_physical_storage_buffer
    )
  endif()
  list(APPEND heap_flags -emit-spirv-directly -fvk-use-entrypoint-name ${ARG_EXTRA_FLAGS})
  foreach(entry IN LISTS ARG_ENTRIES)
    list(APPEND heap_flags -entry ${entry})
  endforeach()

  # Bindless variant: plain Vulkan 1.2/1.3 descriptor set (SPIR-V 1.5).
  set(bindless_flags
    -target spirv
    -profile spirv_1_5
    -g
    -warnings-disable 41012
    -I "${HIERRO_SHADER_INCLUDE_DIR}"
    -DHIERRO_BINDLESS_SET=1
    -capability SPV_KHR_physical_storage_buffer
    -emit-spirv-directly
    -fvk-use-entrypoint-name
    ${ARG_EXTRA_FLAGS}
  )
  foreach(entry IN LISTS ARG_ENTRIES)
    list(APPEND bindless_flags -entry ${entry})
  endforeach()

  set(heap_out "${output_dir}/${name}.spv")
  set(outputs "${heap_out}")
  set(bindless_out "")
  if(NOT ARG_NO_BINDLESS)
    set(bindless_out "${output_dir}/${name}.bindless.spv")
    list(APPEND outputs "${bindless_out}")
  endif()

  set(embed_outputs "")
  set(embed_functions "")
  set(embed_commands "")
  if(ARG_TARGET AND NOT ARG_NO_EMBED)
    set(heap_embed "${output_dir}/${name}.embedded.spv.cpp")
    set(heap_function "hierro_embedded_${name}_heap")
    list(APPEND embed_outputs "${heap_embed}")
    list(APPEND embed_functions "${heap_function}")
    list(APPEND embed_commands
      COMMAND ${CMAKE_COMMAND}
        -DMODE=shader
        -DINPUT_FILE=${heap_out}
        -DOUTPUT_FILE=${heap_embed}
        -DFUNCTION=${heap_function}
        -DLOGICAL_PATH=shaders/${name}.spv
        -P ${HIERRO_ROOT_DIR}/cmake/EmbedBinary.cmake)
    if(NOT ARG_NO_BINDLESS)
      set(bindless_embed "${output_dir}/${name}.embedded.bindless.spv.cpp")
      set(bindless_function "hierro_embedded_${name}_bindless")
      list(APPEND embed_outputs "${bindless_embed}")
      list(APPEND embed_functions "${bindless_function}")
      list(APPEND embed_commands
        COMMAND ${CMAKE_COMMAND}
          -DMODE=shader
          -DINPUT_FILE=${bindless_out}
          -DOUTPUT_FILE=${bindless_embed}
          -DFUNCTION=${bindless_function}
          -DLOGICAL_PATH=shaders/${name}.bindless.spv
          -P ${HIERRO_ROOT_DIR}/cmake/EmbedBinary.cmake)
    endif()
    list(APPEND outputs ${embed_outputs})
    foreach(function_name IN LISTS embed_functions)
      set_property(GLOBAL APPEND PROPERTY HIERRO_EMBED_FUNCTIONS_${ARG_TARGET} "${function_name}")
    endforeach()
  endif()

  set(commands
    COMMAND ${CMAKE_COMMAND} -E make_directory "${output_dir}"
    COMMAND ${SLANGC} "${source}" ${heap_flags} -o "${heap_out}"
  )
  if(NOT ARG_NO_BINDLESS)
    list(APPEND commands COMMAND ${SLANGC} "${source}" ${bindless_flags} -o "${bindless_out}")
  endif()
  list(APPEND commands ${embed_commands})
  foreach(dir IN LISTS mirror_dirs)
    list(APPEND commands COMMAND ${CMAKE_COMMAND} -E make_directory "${dir}")
    if(ARG_NO_BINDLESS)
      list(APPEND commands COMMAND ${CMAKE_COMMAND} -E copy_if_different "${heap_out}" "${dir}/")
    else()
      list(APPEND commands
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
          "${heap_out}" "${bindless_out}" "${dir}/")
    endif()
  endforeach()

  add_custom_command(
    OUTPUT ${outputs}
    DEPENDS
      "${source}"
      "${HIERRO_SHADER_INCLUDE_DIR}/bindless.slang"
      "${HIERRO_ROOT_DIR}/cmake/EmbedBinary.cmake"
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
  set(${name}_HEAP_SPV "${heap_out}" PARENT_SCOPE)
  set(${name}_BINDLESS_SPV "${bindless_out}" PARENT_SCOPE)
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
  file(WRITE "${anchor}" "${content}")
  # Fragment blobs live in the module archive. The tiny interface anchor is
  # compiled into each consumer so its references pull those archive members
  # and its static initializer registers them before main().
  target_sources(${target} INTERFACE "${anchor}")
endfunction()
