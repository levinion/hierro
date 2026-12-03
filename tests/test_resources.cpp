#include "hierro/hierro.hpp"
#include <array>
#include <cstdint>
#include <glm/glm.hpp>
#include <utility>
#include <vector>

#include "check.hpp"

namespace {

constexpr std::array<uint8_t, 4> kPixel { 255, 255, 255, 255 };

hierro::StatusOr<std::unique_ptr<hierro::Texture>> make_texture(hierro::Renderer& renderer) {
  return hierro::Texture::create(renderer, { 1, 1, hierro::Format::eR8G8B8A8Unorm, kPixel.data() });
}

hierro::MeshData make_mesh() {
  hierro::MeshData mesh;
  mesh.vertices = {
    { glm::vec3(-1.f, -1.f, 0.f), glm::vec3(1.f), glm::vec2(0.f, 0.f) },
    { glm::vec3(1.f, -1.f, 0.f), glm::vec3(1.f), glm::vec2(1.f, 0.f) },
    { glm::vec3(0.f, 1.f, 0.f), glm::vec3(1.f), glm::vec2(0.5f, 1.f) },
  };
  mesh.indices = { 0, 1, 2 };
  return mesh;
}

hierro::Status run_texture_lifetime() {
  ASSIGN_OR_RETURN(auto canvas, hierro::Canvas::create(hierro::CanvasSpec::headless(8, 8)));
  ASSIGN_OR_RETURN(auto renderer, hierro::Renderer::init(*canvas));
  auto& resources = renderer->resources();

  ASSIGN_OR_RETURN(auto texture, make_texture(*renderer));
  ASSIGN_OR_RETURN(auto handle, resources.add_texture_handle("lifetime", std::move(texture)));
  test::check(handle.valid(), "texture handle is valid after registration");
  test::check(resources.get(handle) != nullptr, "texture handle resolves");
  auto* registered = resources.get(handle);
  ASSIGN_OR_RETURN(auto descriptor_handles, registered->handles());
  test::check(
    descriptor_handles.texture != UINT32_MAX && descriptor_handles.sampler != UINT32_MAX,
    "texture descriptor slots are allocated"
  );

  RETURN_IF_ERROR(resources.destroy(handle));
  test::check(resources.get(handle) == nullptr, "destroyed texture handle resolves to null");
  auto repeated = resources.destroy(handle);
  test::check(
    !repeated && repeated.error().code == hierro::Code::NotFound,
    "destroying a stale texture handle returns NotFound"
  );

  ASSIGN_OR_RETURN(auto texture_b, make_texture(*renderer));
  ASSIGN_OR_RETURN(auto handle_b, resources.add_texture_handle("deferred", std::move(texture_b)));
  auto* registered_b = resources.get(handle_b);
  ASSIGN_OR_RETURN(auto descriptor_handles_b, registered_b->handles());
  test::check(
    descriptor_handles_b.texture != descriptor_handles.texture,
    "destroyed descriptor slot is not reused before the frame fence passes"
  );

  RETURN_IF_ERROR(renderer->render_frame());
  ASSIGN_OR_RETURN(auto texture_c, make_texture(*renderer));
  ASSIGN_OR_RETURN(auto handle_c, resources.add_texture_handle("reused", std::move(texture_c)));
  auto* registered_c = resources.get(handle_c);
  ASSIGN_OR_RETURN(auto descriptor_handles_c, registered_c->handles());
  test::check(
    descriptor_handles_c.texture == descriptor_handles.texture,
    "descriptor slot is reused after the frame fence passes"
  );
  RETURN_IF_ERROR(resources.destroy(handle_b));
  RETURN_IF_ERROR(resources.destroy(handle_c));
  RETURN_IF_ERROR(renderer->render_frame());
  return hierro::Ok();
}

hierro::Status run_slot_reuse() {
  ASSIGN_OR_RETURN(auto canvas, hierro::Canvas::create(hierro::CanvasSpec::headless(8, 8)));
  ASSIGN_OR_RETURN(auto renderer, hierro::Renderer::init(*canvas));
  auto& resources = renderer->resources();

  constexpr uint32_t kIterations = 2200;
  hierro::TextureHandle previous {};
  bool same_index = true;
  bool increasing_generation = true;
  bool stale_handles_invalid = true;
  bool descriptors_valid = true;

  for (uint32_t i = 0; i < kIterations; ++i) {
    ASSIGN_OR_RETURN(auto texture, make_texture(*renderer));
    ASSIGN_OR_RETURN(auto handle, resources.add_texture_handle("slot", std::move(texture)));
    auto* registered = resources.get(handle);
    if (!registered) {
      return hierro::Internal("texture handle did not resolve");
    }
    ASSIGN_OR_RETURN(auto descriptors, registered->handles());
    descriptors_valid =
      descriptors_valid && descriptors.texture != UINT32_MAX && descriptors.sampler != UINT32_MAX;

    if (i != 0) {
      same_index = same_index && handle.index == previous.index;
      increasing_generation = increasing_generation && handle.generation > previous.generation;
      stale_handles_invalid = stale_handles_invalid && resources.get(previous) == nullptr;
    }

    RETURN_IF_ERROR(resources.destroy(handle));
    stale_handles_invalid = stale_handles_invalid && resources.get(handle) == nullptr;
    previous = handle;
    RETURN_IF_ERROR(renderer->render_frame());
  }

  test::check(descriptors_valid, "descriptor slots keep being allocated across generations");
  test::check(same_index, "destroyed texture slots are reused");
  test::check(increasing_generation, "reused texture slots increment generation");
  test::check(stale_handles_invalid, "stale texture handles remain invalid");
  return hierro::Ok();
}

hierro::Status run_buffer_and_mesh_lifetime() {
  ASSIGN_OR_RETURN(auto canvas, hierro::Canvas::create(hierro::CanvasSpec::headless(8, 8)));
  ASSIGN_OR_RETURN(auto renderer, hierro::Renderer::init(*canvas));
  auto& resources = renderer->resources();

  hierro::BufferDesc buffer_desc;
  buffer_desc.size = 64;
  buffer_desc.usage = hierro::BufferUsage::eStorage | hierro::BufferUsage::eDeviceAddress;
  ASSIGN_OR_RETURN(auto buffer_handle, resources.create_buffer("buffer", buffer_desc));
  test::check(resources.get(buffer_handle) != nullptr, "buffer handle resolves");
  auto* buffer = resources.get(buffer_handle);
  const uint32_t value = 0x12345678u;
  RETURN_IF_ERROR(buffer->write(&value, sizeof(value)));

  RETURN_IF_ERROR(resources.destroy(buffer_handle));
  test::check(resources.get(buffer_handle) == nullptr, "destroyed buffer handle resolves to null");
  auto repeated_buffer = resources.destroy(buffer_handle);
  test::check(
    !repeated_buffer && repeated_buffer.error().code == hierro::Code::NotFound,
    "destroying a stale buffer handle returns NotFound"
  );

  ASSIGN_OR_RETURN(auto buffer_handle2, resources.create_buffer("buffer", buffer_desc));
  test::check(
    buffer_handle2.index == buffer_handle.index
      && buffer_handle2.generation > buffer_handle.generation,
    "destroyed buffer slots are reused with a fresh generation"
  );
  test::check(resources.get(buffer_handle) == nullptr, "stale buffer handles remain invalid");
  RETURN_IF_ERROR(resources.destroy(buffer_handle2));

  ASSIGN_OR_RETURN(auto mesh_handle, resources.add_mesh_handle("mesh", make_mesh()));
  test::check(resources.get(mesh_handle) != nullptr, "mesh handle resolves");
  RETURN_IF_ERROR(resources.destroy(mesh_handle));
  test::check(resources.get(mesh_handle) == nullptr, "destroyed mesh handle resolves to null");
  auto repeated_mesh = resources.destroy(mesh_handle);
  test::check(
    !repeated_mesh && repeated_mesh.error().code == hierro::Code::NotFound,
    "destroying a stale mesh handle returns NotFound"
  );

  ASSIGN_OR_RETURN(auto mesh_handle2, resources.add_mesh_handle("mesh", make_mesh()));
  test::check(
    mesh_handle2.index == mesh_handle.index && mesh_handle2.generation > mesh_handle.generation,
    "destroyed mesh slots are reused with a fresh generation"
  );
  test::check(resources.get(mesh_handle) == nullptr, "stale mesh handles remain invalid");
  RETURN_IF_ERROR(resources.destroy(mesh_handle2));

  for (int i = 0; i < hierro::MAX_FRAMES_IN_FLIGHT; ++i) {
    RETURN_IF_ERROR(renderer->render_frame());
  }
  return hierro::Ok();
}

} // namespace

int main() {
  EXIT_IF_ERROR(run_texture_lifetime());
  EXIT_IF_ERROR(run_slot_reuse());
  EXIT_IF_ERROR(run_buffer_and_mesh_lifetime());
  return test::report();
}
