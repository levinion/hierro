#include "hierro/hierro.hpp"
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

  // Just over the 16 MiB staging cache limit.
  constexpr uint32_t W = 2049, H = 2048;
  std::vector<uint8_t> pixels(size_t(W) * H * 4, 255);
  ASSIGN_OR_RETURN(
    auto large,
    hierro::Texture::create(*renderer, { W, H, hierro::Format::eR8G8B8A8Unorm, pixels.data() })
  );
  const std::array uploads { hierro::TextureUpload { large.get(), pixels.data() } };
  RETURN_IF_ERROR(renderer->upload_textures(uploads));
  large.reset();

  // A later small upload still reuses the cache path.
  const std::array small_uploads { hierro::TextureUpload { small.get(), white.data() } };
  RETURN_IF_ERROR(renderer->upload_textures(small_uploads));

  auto invalid =
    hierro::Texture::create(*renderer, { 1, 1, hierro::Format::eUndefined, white.data() });
  test::check(
    !invalid && invalid.error().code == hierro::Code::InvalidArgument,
    "image initialization rejects unsupported formats before allocation"
  );
  test::check(
    small->handles()->texture != UINT32_MAX,
    "small texture upload keeps descriptor handles valid"
  );
  return hierro::Ok();
}

} // namespace

int main() {
  EXIT_IF_ERROR(run());
  return test::report();
}
