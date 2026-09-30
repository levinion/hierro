#include "hierro/renderer/renderer.hpp"
#include "hierro/renderer/texture.hpp"
#include "hierro/status.hpp"
#include <array>
#include <cstdint>
#include <vector>

#include "check.hpp"

namespace {

hierro::Status run() {
  ASSIGN_OR_RETURN(auto canvas, hierro::Canvas::create(hierro::CanvasSpec::headless(8, 8)));
  ASSIGN_OR_RETURN(auto renderer, hierro::Renderer::init(*canvas));
  const std::array<uint8_t, 4> white { 255, 255, 255, 255 };
  ASSIGN_OR_RETURN(
    auto small,
    hierro::Texture::create(*renderer, { 1, 1, hierro::Format::eR8G8B8A8Unorm, white.data() })
  );
  // Warm the small upload cache before measuring VMA's live allocation sizes.
  VmaTotalStatistics before {};
  vmaCalculateStatistics(renderer->allocator->allocator, &before);

  // Just over the 16 MiB cache limit; both initialization and replacement
  // must use temporary buffers, freed after their own fence has completed.
  constexpr uint32_t W = 2049, H = 2048;
  std::vector<uint8_t> pixels(size_t(W) * H * 4, 255);
  ASSIGN_OR_RETURN(
    auto large,
    hierro::Texture::create(*renderer, { W, H, hierro::Format::eR8G8B8A8Unorm, pixels.data() })
  );
  const std::array uploads { hierro::TextureUpload { large.get(), pixels.data() } };
  RETURN_IF_ERROR(renderer->upload_textures(uploads));
  large.reset();

  VmaTotalStatistics after {};
  vmaCalculateStatistics(renderer->allocator->allocator, &after);
  test::check(
    after.total.statistics.allocationBytes == before.total.statistics.allocationBytes
      && after.total.statistics.allocationCount == before.total.statistics.allocationCount,
    "large initialization and re-upload do not retain peak staging allocations"
  );
  // A later small upload still reuses the warmed cache.
  const std::array small_uploads { hierro::TextureUpload { small.get(), white.data() } };
  RETURN_IF_ERROR(renderer->upload_textures(small_uploads));
  vmaCalculateStatistics(renderer->allocator->allocator, &after);
  test::check(
    after.total.statistics.allocationBytes == before.total.statistics.allocationBytes,
    "small upload cache survives a large temporary upload"
  );
  auto invalid = hierro::Texture::create(
    *renderer, { 1, 1, hierro::Format::eUndefined, white.data() }
  );
  test::check(
    !invalid && invalid.error().code == hierro::Code::InvalidArgument,
    "image initialization rejects unsupported formats before allocation"
  );
  return hierro::Ok();
}

} // namespace

int main() {
  EXIT_IF_ERROR(run());
  return test::report();
}
