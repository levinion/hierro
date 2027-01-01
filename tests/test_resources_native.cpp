#include "hierro/hierro.hpp"
#include "hierro/native/vulkan.hpp"
#include "hierro/render/vulkan/device/device.hpp"
#include "hierro/render/vulkan/graph/renderer_internal.hpp"
#include "hierro/render/vulkan/device/vulkan_internal.hpp"
#include <array>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <glm/glm.hpp>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include "check.hpp"

namespace {

constexpr std::array<uint8_t, 4> kPixel { 255, 255, 255, 255 };

hierro::StatusOr<std::unique_ptr<hierro::Texture>> make_texture(hierro::Renderer& renderer) {
  return hierro::Texture::create(renderer, { 1, 1, hierro::Format::eR8G8B8A8Unorm, kPixel.data() });
}

hierro::Status run_external_image_import() {
  HIERRO_ASSIGN_OR_RETURN(auto renderer, hierro::Renderer::init_headless({ 8, 8 }));
  auto& resources = renderer->resources();
  HIERRO_ASSIGN_OR_RETURN(auto source, make_texture(*renderer));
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
  HIERRO_ASSIGN_OR_RETURN(
    auto imported,
    hierro::native::vulkan::import_external_image(*renderer, resources, "external", desc)
  );
  auto* imported_texture = resources.get(imported);
  test::check(imported_texture != nullptr, "external image import registers a TextureHandle");
  HIERRO_ASSIGN_OR_RETURN(auto handles, imported_texture->handles());
  test::check(
    handles.texture != UINT32_MAX && handles.sampler != UINT32_MAX,
    "external image allocates bindless descriptor slots"
  );
  HIERRO_RETURN_IF_ERROR(
    hierro::native::vulkan::update_external_image(*renderer, resources, imported, desc)
  );
  HIERRO_RETURN_IF_ERROR(resources.destroy(imported));
  test::check(
    resources.get(imported) == nullptr && image != nullptr && view != nullptr,
    "destroying an imported TextureHandle does not destroy the host image/view"
  );
  HIERRO_RETURN_IF_ERROR(renderer->render_frame());
  return hierro::Ok();
}

struct CubemapPush {
  uint32_t cube_tex = UINT32_MAX;
  uint32_t cube_samp = UINT32_MAX;
  uint32_t output_image = UINT32_MAX;
  uint32_t pad0 = 0;
};

static_assert(sizeof(CubemapPush) == 16);

hierro::Status run_cubemap_backend(const char* model, bool& executed) {
#ifdef _WIN32
  if (_putenv_s("HIERRO_BINDING_MODEL", model) != 0) {
    return hierro::Internal("failed to set HIERRO_BINDING_MODEL");
  }
#else
  if (setenv("HIERRO_BINDING_MODEL", model, 1) != 0) {
    return hierro::Internal("failed to set HIERRO_BINDING_MODEL");
  }
#endif
  auto renderer_result = hierro::Renderer::init_headless({ 8, 8 });
  if (!renderer_result) {
    if (renderer_result.error().code == hierro::Code::Unsupported) {
      printf("[SKIP] cubemap %s backend unavailable: %s\n", model, renderer_result.error().message.c_str());
      return hierro::Ok();
    }
    return std::unexpected(renderer_result.error());
  }
  auto renderer = std::move(*renderer_result);
  const auto& device = *hierro::RendererInternal::get(*renderer).gpu->device;
  const bool expect_heap = std::strcmp(model, "heap") == 0;
  test::check(
    device.binding_model
      == (expect_heap ? hierro::BindingModel::eDescriptorHeap : hierro::BindingModel::eBindlessSet),
    "cubemap test selects the requested descriptor backend"
  );

  constexpr uint32_t kFaceSize = 4;
  constexpr uint32_t kMipLevels = 2;
  constexpr std::array<std::array<uint8_t, 4>, 6> kMip0Colors {{
    { 255, 0, 0, 255 },
    { 0, 255, 0, 255 },
    { 0, 0, 255, 255 },
    { 255, 255, 0, 255 },
    { 255, 0, 255, 255 },
    { 0, 255, 255, 255 },
  }};
  constexpr std::array<std::array<uint8_t, 4>, 6> kMip1Colors {{
    { 128, 0, 0, 255 },
    { 0, 128, 0, 255 },
    { 0, 0, 128, 255 },
    { 128, 128, 0, 255 },
    { 128, 0, 128, 255 },
    { 0, 128, 128, 255 },
  }};

  std::array<std::array<uint8_t, kFaceSize * kFaceSize * 4>, 6> mip0 {};
  std::array<std::array<uint8_t, (kFaceSize / 2) * (kFaceSize / 2) * 4>, 6> mip1 {};
  for (uint32_t face = 0; face < 6; ++face) {
    for (size_t texel = 0; texel < mip0[face].size(); texel += 4) {
      for (size_t channel = 0; channel < 4; ++channel) {
        mip0[face][texel + channel] = kMip0Colors[face][channel];
      }
    }
    for (size_t texel = 0; texel < mip1[face].size(); texel += 4) {
      for (size_t channel = 0; channel < 4; ++channel) {
        mip1[face][texel + channel] = kMip1Colors[face][channel];
      }
    }
  }

  std::array<std::span<const uint8_t>, 12> mip_face_data {};
  for (uint32_t face = 0; face < 6; ++face) {
    mip_face_data[face] = std::span<const uint8_t>(mip0[face].data(), mip0[face].size());
    mip_face_data[6 + face] = std::span<const uint8_t>(mip1[face].data(), mip1[face].size());
  }

  hierro::CubemapDesc desc;
  desc.face_size = kFaceSize;
  desc.mip_levels = kMipLevels;
  desc.format = hierro::Format::eR8G8B8A8Unorm;
  desc.filter = hierro::TextureFilter::eLinear;
  desc.mip_face_data = mip_face_data;
  HIERRO_ASSIGN_OR_RETURN(auto cube, hierro::Texture::create_cubemap(*renderer, desc));
  test::check(
    cube->info().is_cubemap && cube->info().mip_levels == kMipLevels,
    "cubemap texture records six faces and mip levels"
  );
  HIERRO_ASSIGN_OR_RETURN(auto handles, cube->handles());
  test::check(
    handles.texture != UINT32_MAX && handles.sampler != UINT32_MAX,
    "cubemap texture allocates sampled-image descriptor slots"
  );

  const auto output =
    renderer->graph().add_storage_target(hierro::Format::eR32G32B32A32F, { 6, 2 });
  auto& pass = renderer->graph().add_pass("cubemap_sample");
  pass.write(output);
  HIERRO_RETURN_IF_ERROR(pass.attach_compute_pipeline("shaders/cubemap_test.spv"));
  pass.on_execute([handles, output](hierro::RenderContext& ctx) -> hierro::Status {
    HIERRO_ASSIGN_OR_RETURN(auto output_image, ctx.storage(output));
    ctx.push_data(CubemapPush { handles.texture, handles.sampler, output_image, 0 });
    return ctx.dispatch_2d(6, 2, 1, 1);
  });

  HIERRO_RETURN_IF_ERROR(renderer->render_frame());
  HIERRO_ASSIGN_OR_RETURN(auto pixels, renderer->readback<float>(output));
  if (pixels.size() != 6 * 2 * 4) {
    return hierro::Internal("cubemap readback size mismatch");
  }

  bool matched = true;
  for (uint32_t mip = 0; mip < kMipLevels; ++mip) {
    for (uint32_t face = 0; face < 6; ++face) {
      const auto& expected = mip == 0 ? kMip0Colors[face] : kMip1Colors[face];
      const size_t base = (size_t(mip) * 6 + face) * 4;
      for (size_t channel = 0; channel < 4; ++channel) {
        const float want = float(expected[channel]) / 255.f;
        if (std::abs(pixels[base + channel] - want) > 0.02f) {
          printf(
            "  cubemap mismatch mip %u face %u channel %zu: got %f want %f\n",
            mip,
            face,
            channel,
            pixels[base + channel],
            want
          );
          matched = false;
        }
      }
    }
  }
  test::check(matched, "cubemap samples all faces at mip 0 and mip 1");
  executed = true;
  return hierro::Ok();
}

hierro::Status run_cubemaps() {
  const char* previous = std::getenv("HIERRO_BINDING_MODEL");
  const std::string saved = previous ? previous : "";
  const auto restore = [&]() {
#ifdef _WIN32
    _putenv_s("HIERRO_BINDING_MODEL", saved.c_str());
#else
    if (previous) {
      setenv("HIERRO_BINDING_MODEL", saved.c_str(), 1);
    } else {
      unsetenv("HIERRO_BINDING_MODEL");
    }
#endif
  };

  bool bindless_ran = false;
  bool heap_ran = false;
  auto status = run_cubemap_backend("bindless", bindless_ran);
  if (!status) {
    restore();
    return status;
  }
  status = run_cubemap_backend("heap", heap_ran);
  restore();
  if (!status) {
    return status;
  }
  test::check(
    bindless_ran || heap_ran,
    "cubemap create/sample runs on at least one descriptor backend"
  );
  return hierro::Ok();
}

} // namespace

int suite_external_image_import() {
  HIERRO_EXIT_IF_ERROR(run_external_image_import());
  return 0;
}

int suite_cubemap_sampling() {
  HIERRO_EXIT_IF_ERROR(run_cubemaps());
  return 0;
}
