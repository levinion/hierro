#include "hierro/hierro.hpp"
#include "hierro/core/surface_provider.hpp"
#include "hierro/native/vulkan.hpp"
#include "hierro/render/vulkan/vulkan_internal.hpp"
#include <array>
#include <cmath>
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

class FakeSurfaceProvider final: public hierro::SurfaceProvider {
public:
  hierro::Extent2D extent() const override {
    return { 320, 200 };
  }

  bool consume_resized() override {
    return false;
  }

  bool is_minimized() const override {
    return false;
  }

  hierro::StatusOr<std::vector<const char*>> vulkan_instance_extensions() const override {
    return std::vector<const char*> {};
  }

  hierro::Status create_vulkan_surface(void* instance, uint64_t* out_surface) const override {
    (void)instance;
    if (!out_surface) {
      return hierro::InvalidArgument("null surface output");
    }
    ++surface_calls;
    *out_surface = 0x1234u;
    return hierro::Ok();
  }

  mutable uint32_t surface_calls = 0;
};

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
  ASSIGN_OR_RETURN(auto renderer, hierro::Renderer::init_headless({ 8, 8 }));
  auto& resources = renderer->resources();

  ASSIGN_OR_RETURN(auto texture, make_texture(*renderer));
  ASSIGN_OR_RETURN(auto handle, resources.add_texture("lifetime", std::move(texture)));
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
  ASSIGN_OR_RETURN(auto handle_b, resources.add_texture("deferred", std::move(texture_b)));
  auto* registered_b = resources.get(handle_b);
  ASSIGN_OR_RETURN(auto descriptor_handles_b, registered_b->handles());
  test::check(
    descriptor_handles_b.texture != descriptor_handles.texture,
    "destroyed descriptor slot is not reused before the frame fence passes"
  );

  RETURN_IF_ERROR(renderer->render_frame());
  ASSIGN_OR_RETURN(auto texture_c, make_texture(*renderer));
  ASSIGN_OR_RETURN(auto handle_c, resources.add_texture("reused", std::move(texture_c)));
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
  ASSIGN_OR_RETURN(auto renderer, hierro::Renderer::init_headless({ 8, 8 }));
  auto& resources = renderer->resources();

  constexpr uint32_t kIterations = 2200;
  hierro::TextureHandle previous {};
  bool same_index = true;
  bool increasing_generation = true;
  bool stale_handles_invalid = true;
  bool descriptors_valid = true;

  for (uint32_t i = 0; i < kIterations; ++i) {
    ASSIGN_OR_RETURN(auto texture, make_texture(*renderer));
    ASSIGN_OR_RETURN(auto handle, resources.add_texture("slot", std::move(texture)));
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
  ASSIGN_OR_RETURN(auto renderer, hierro::Renderer::init_headless({ 8, 8 }));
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

  ASSIGN_OR_RETURN(auto mesh_handle, resources.add_mesh("mesh", make_mesh()));
  test::check(resources.get(mesh_handle) != nullptr, "mesh handle resolves");
  RETURN_IF_ERROR(resources.destroy(mesh_handle));
  test::check(resources.get(mesh_handle) == nullptr, "destroyed mesh handle resolves to null");
  auto repeated_mesh = resources.destroy(mesh_handle);
  test::check(
    !repeated_mesh && repeated_mesh.error().code == hierro::Code::NotFound,
    "destroying a stale mesh handle returns NotFound"
  );

  ASSIGN_OR_RETURN(auto mesh_handle2, resources.add_mesh("mesh", make_mesh()));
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

hierro::Status run_surface_provider_defaults() {
  FakeSurfaceProvider provider;
  test::check(provider.backend_name() == "unknown", "SurfaceProvider has a neutral backend name");
  test::check(provider.content_scale() == 1.f, "SurfaceProvider has unit default content scale");
  const auto outputs = provider.outputs();
  test::check(
    outputs.size() == 1 && outputs[0].primary && outputs[0].extent.width == 320u
      && outputs[0].extent.height == 200u,
    "SurfaceProvider default outputs describe the primary extent"
  );
  test::check(
    !provider.needs_physical_device_for_surface(),
    "SurfaceProvider defaults to instance-only surface creation"
  );
  uint64_t surface = 0;
  RETURN_IF_ERROR(provider.create_vulkan_surface_for_device(nullptr, nullptr, &surface));
  test::check(
    provider.surface_calls == 1 && surface == 0x1234u,
    "SurfaceProvider default deferred surface call forwards to create_vulkan_surface"
  );
  return hierro::Ok();
}

hierro::Status run_external_image_import() {
  ASSIGN_OR_RETURN(auto renderer, hierro::Renderer::init_headless({ 8, 8 }));
  auto& resources = renderer->resources();
  ASSIGN_OR_RETURN(auto source, make_texture(*renderer));
  auto& source_impl = hierro::TextureInternal::get(*source);
  const auto image = source_impl.image->image;
  const auto view = source_impl.image->view_handle();
  hierro::native::vulkan::ExternalImageViewDesc desc {
    .image = image,
    .image_view = view,
    .format = vk::Format::eR8G8B8A8Unorm,
    .extent = { 1, 1 },
    .sampler = hierro::Sampler::eLinearClamp,
  };
  ASSIGN_OR_RETURN(
    auto imported,
    hierro::native::vulkan::import_external_image(*renderer, resources, "external", desc)
  );
  auto* imported_texture = resources.get(imported);
  test::check(imported_texture != nullptr, "external image import registers a TextureHandle");
  ASSIGN_OR_RETURN(auto handles, imported_texture->handles());
  test::check(
    handles.texture != UINT32_MAX && handles.sampler != UINT32_MAX,
    "external image allocates bindless descriptor slots"
  );
  RETURN_IF_ERROR(
    hierro::native::vulkan::update_external_image(*renderer, resources, imported, desc)
  );
  RETURN_IF_ERROR(resources.destroy(imported));
  test::check(
    resources.get(imported) == nullptr && image != nullptr && view != nullptr,
    "destroying an imported TextureHandle does not destroy the host image/view"
  );
  RETURN_IF_ERROR(renderer->render_frame());
  return hierro::Ok();
}

hierro::Status run_mesh_bounds() {
  ASSIGN_OR_RETURN(auto renderer, hierro::Renderer::init_headless({ 8, 8 }));
  auto& resources = renderer->resources();

  ASSIGN_OR_RETURN(auto handle, resources.add_mesh("bounds", make_mesh()));
  ASSIGN_OR_RETURN(auto bounds, resources.mesh_bounds(handle));
  test::check(bounds.valid, "mesh bounds are marked valid");
  test::check(
    bounds.aabb_min == glm::vec3(-1.f, -1.f, 0.f) && bounds.aabb_max == glm::vec3(1.f, 1.f, 0.f),
    "mesh bounds contain the exact local AABB"
  );
  test::check(
    bounds.sphere_center == glm::vec3(0.f)
      && std::abs(bounds.sphere_radius - std::sqrt(2.f)) < 1e-4f,
    "mesh bounds sphere covers every vertex"
  );

  ASSIGN_OR_RETURN(auto uploaded, resources.upload_mesh(make_mesh()));
  ASSIGN_OR_RETURN(auto uploaded_bounds, resources.mesh_bounds(uploaded));
  test::check(
    uploaded_bounds.valid && uploaded_bounds.sphere_radius == bounds.sphere_radius,
    "auto-named upload_mesh stores bounds"
  );

  hierro::MeshHandle invalid {};
  auto missing = resources.mesh_bounds(invalid);
  test::check(
    !missing && missing.error().code == hierro::Code::NotFound,
    "mesh_bounds rejects invalid handles"
  );
  return hierro::Ok();
}

} // namespace

int main() {
  EXIT_IF_ERROR(run_texture_lifetime());
  EXIT_IF_ERROR(run_slot_reuse());
  EXIT_IF_ERROR(run_buffer_and_mesh_lifetime());
  EXIT_IF_ERROR(run_mesh_bounds());
  EXIT_IF_ERROR(run_surface_provider_defaults());
  EXIT_IF_ERROR(run_external_image_import());
  return test::report();
}
