#include "check.hpp"
#include "hierro/core/ecs/app.hpp"
#include "hierro/core/asset/asset_server.hpp"
#include "hierro/core/asset/config.hpp"
#include "hierro/render/app/render_plugin.hpp"
#include "hierro/render/app/texture_asset.hpp"
#include "hierro/ui/font.hpp"
#include "hierro/ui/ui_render_plugin.hpp"
#include <array>
#include <cmath>
#include <chrono>
#include <cstdlib>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <string>
#include <thread>

namespace {

constexpr std::array<uint8_t, 75> kTinyPng {
  137, 80,  78, 71,  13,  10,  26,  10,  0,   0,   0,   13,  73,  72, 68,  82, 0,  0,   0,
  2,   0,   0,  0,   2,   8,   6,   0,   0,   0,   114, 182, 13,  36, 0,   0,  0,  18,  73,
  68,  65,  84, 120, 218, 99,  248, 207, 192, 240, 31,  12,  129, 52, 24,  0,  0,  73,  200,
  9,   247, 3,  217, 100, 241, 0,   0,   0,   0,   73,  69,  78,  68, 174, 66, 96, 130,
};

template<typename T>
hierro::Status
wait_loaded(hierro::AssetServer& server, hierro::World& world, hierro::Handle<T> handle) {
  for (int attempt = 0; attempt < 500; ++attempt) {
    server.poll(world);
    if (server.load_state(handle) == hierro::LoadState::Loaded) {
      return hierro::Ok();
    }
    if (server.load_state(handle) == hierro::LoadState::Failed) {
      return hierro::IoError(server.last_error(handle));
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(2));
  }
  return hierro::IoError("asset load timed out");
}

hierro::Status run_config_hot_reload(hierro::AssetServer& server, hierro::World& world) {
  const auto unique = std::chrono::steady_clock::now().time_since_epoch().count();
  const auto path = std::filesystem::temp_directory_path()
    / ("hierro_asset_config_" + std::to_string(unique) + ".toml");
  std::error_code error;
  {
    std::ofstream output(path);
    output << "[audio]\nmaster = 0.25\nmuted = false\n";
  }

  auto handle = server.load<hierro::ConfigFile>(world, path);
  test::check(handle.valid(), "ConfigFile AssetServer load returns a valid handle");
  test::check(
    server.load<hierro::ConfigFile>(world, path) == handle,
    "ConfigFile AssetServer deduplicates normalized paths"
  );
  HIERRO_RETURN_IF_ERROR(wait_loaded(server, world, handle));
  const auto* config = world.resource<hierro::Assets<hierro::ConfigFile>>().get(handle);
  test::check(
    config && std::abs(config->get_float("audio", "master") - 0.25f) < 0.0001f
      && !config->get_bool("audio", "muted"),
    "ConfigFile async loader commits parsed TOML values"
  );

#if HIERRO_ENABLE_HOT_RELOAD
  auto& events = world.ensure_resource<hierro::Events<hierro::AssetEvent<hierro::ConfigFile>>>();
  events.update();
  server.set_hot_reload(true, 0.0f);
  {
    std::ofstream output(path, std::ios::trunc);
    output << "[audio]\nmaster = 0.75\nmuted = true\n";
  }
  const auto future = std::filesystem::last_write_time(path, error) + std::chrono::seconds(2);
  std::filesystem::last_write_time(path, future, error);
  HIERRO_RETURN_IF_ERROR(wait_loaded(server, world, handle));
  config = world.resource<hierro::Assets<hierro::ConfigFile>>().get(handle);
  test::check(
    config && std::abs(config->get_float("audio", "master") - 0.75f) < 0.0001f
      && config->get_bool("audio", "muted"),
    "ConfigFile hot reload updates the asset in place"
  );
  bool modified = false;
  events.for_each([&](const hierro::AssetEvent<hierro::ConfigFile>& event) {
    modified = modified || event.kind == hierro::AssetEventKind::Modified;
  });
  test::check(modified, "ConfigFile hot reload emits AssetEvent::Modified");
  server.set_hot_reload(false, 0.0f);
#endif

  std::filesystem::remove(path, error);
  return hierro::Ok();
}

hierro::Status run_texture_assets(hierro::AssetServer& server, hierro::World& world) {
  const auto unique = std::chrono::steady_clock::now().time_since_epoch().count();
  const auto png_path = std::filesystem::temp_directory_path()
    / ("hierro_asset_texture_" + std::to_string(unique) + ".png");
  const auto hdr_path = std::filesystem::temp_directory_path()
    / ("hierro_asset_texture_" + std::to_string(unique) + ".hdr");
  std::error_code error;
  {
    std::ofstream png(png_path, std::ios::binary);
    png.write(reinterpret_cast<const char*>(kTinyPng.data()), kTinyPng.size());
  }
  {
    std::ofstream hdr(hdr_path, std::ios::binary);
    hdr << "#?RADIANCE\nFORMAT=32-bit_rle_rgbe\n\n-Y 2 +X 2\n";
    const std::array<uint8_t, 16> pixels {
      0x80, 0x40, 0x20, 0x81, 0x33, 0x66, 0xcc, 0x80,
      0x00, 0x80, 0x00, 0x81, 0x80, 0x80, 0x80, 0x80,
    };
    hdr.write(reinterpret_cast<const char*>(pixels.data()), pixels.size());
  }

  const auto png = server.load<hierro::TextureAsset>(world, png_path);
  test::check(png.valid(), "TextureAsset PNG load returns a valid handle");
  test::check(
    server.load<hierro::TextureAsset>(world, png_path) == png,
    "TextureAsset deduplicates PNG paths"
  );
  HIERRO_RETURN_IF_ERROR(wait_loaded(server, world, png));
  const auto* png_asset = world.resource<hierro::Assets<hierro::TextureAsset>>().get(png);
  test::check(
    png_asset && png_asset->width == 2 && png_asset->height == 2
      && png_asset->format == hierro::Format::eR8G8B8A8Srgb && png_asset->handle.valid(),
    "TextureAsset async loader decodes and uploads PNG"
  );
#if HIERRO_ENABLE_HOT_RELOAD
  const auto previous_handle = png_asset->handle;
  auto& events = world.ensure_resource<hierro::Events<hierro::AssetEvent<hierro::TextureAsset>>>();
  events.update();
  server.set_hot_reload(true, 0.0f);
  {
    std::ofstream png(png_path, std::ios::binary | std::ios::trunc);
    png.write(reinterpret_cast<const char*>(kTinyPng.data()), kTinyPng.size());
  }
  const auto future = std::filesystem::last_write_time(png_path, error) + std::chrono::seconds(2);
  std::filesystem::last_write_time(png_path, future, error);
  HIERRO_RETURN_IF_ERROR(wait_loaded(server, world, png));
  png_asset = world.resource<hierro::Assets<hierro::TextureAsset>>().get(png);
  bool modified = false;
  events.for_each([&](const hierro::AssetEvent<hierro::TextureAsset>& event) {
    modified = modified || event.kind == hierro::AssetEventKind::Modified;
  });
  test::check(
    png_asset && png_asset->handle == previous_handle && modified,
    "TextureAsset hot reload updates the texture in place and emits Modified"
  );
  server.set_hot_reload(false, 0.0f);
#endif

  const auto hdr = server.load<hierro::TextureAsset>(world, hdr_path);
  test::check(hdr.valid(), "TextureAsset HDR load returns a valid handle");
  HIERRO_RETURN_IF_ERROR(wait_loaded(server, world, hdr));
  const auto* hdr_asset = world.resource<hierro::Assets<hierro::TextureAsset>>().get(hdr);
  test::check(
    hdr_asset && hdr_asset->width == 2 && hdr_asset->height == 2
      && hdr_asset->format == hierro::Format::eR32G32B32A32F && hdr_asset->handle.valid(),
    "TextureAsset async loader decodes HDR to float RGBA"
  );

  std::filesystem::remove(png_path, error);
  std::filesystem::remove(hdr_path, error);
  return hierro::Ok();
}

hierro::Status run_asset_roots(hierro::AssetServer& server, hierro::World& world) {
  const auto unique = std::chrono::steady_clock::now().time_since_epoch().count();
  const auto base = std::filesystem::temp_directory_path()
    / ("hierro_asset_roots_" + std::to_string(unique));
  const auto root_a = base / "a";
  const auto root_b = base / "b";
  const auto env_root = base / "env";
  std::error_code error;
  std::filesystem::create_directories(root_a, error);
  std::filesystem::create_directories(root_b, error);
  std::filesystem::create_directories(env_root, error);
  const auto write_config = [&](const std::filesystem::path& path, const char* value) {
    std::ofstream output(path);
    output << "[asset]\nvalue = " << value << "\n";
  };
  write_config(root_a / "shared.toml", "0.25");
  write_config(root_b / "shared.toml", "0.75");
  write_config(env_root / "shared.toml", "0.5");
  write_config(root_b / "fallback.toml", "1.0");

  hierro::App configured_app;
  configured_app.add_plugin<hierro::AssetPlugin>(
    hierro::AssetConfig { .roots = { root_a }, .hot_reload = false }
  );
  HIERRO_RETURN_IF_ERROR(configured_app.finish());
  auto& configured_server = configured_app.world().resource<hierro::AssetServer>();
  test::check(
    configured_server.roots().size() == 1 && configured_server.roots().front() == root_a,
    "AssetPlugin(AssetConfig) installs configured roots on AssetServer"
  );
  test::check(
    configured_server.resolve_path("shared.toml")
      == std::filesystem::weakly_canonical(root_a / "shared.toml"),
    "AssetPlugin roots resolve relative loader paths"
  );

  server.add_root(root_a);
  server.add_root(root_b);
  test::check(server.roots().size() >= 2, "AssetServer stores configured roots");
  test::check(
    server.resolve_path("shared.toml")
      == std::filesystem::weakly_canonical(root_a / "shared.toml"),
    "resolve_path honors the configured root priority"
  );
  test::check(
    server.resolve_path("fallback.toml")
      == std::filesystem::weakly_canonical(root_b / "fallback.toml"),
    "resolve_path falls through to later roots"
  );

  const auto relative = server.load<hierro::ConfigFile>(world, "shared.toml");
  const auto absolute = server.load<hierro::ConfigFile>(world, root_a / "shared.toml");
  test::check(
    relative.valid() && relative == absolute,
    "relative and absolute paths deduplicate after root resolution"
  );
  HIERRO_RETURN_IF_ERROR(wait_loaded(server, world, relative));
  const auto* config = world.resource<hierro::Assets<hierro::ConfigFile>>().get(relative);
  test::check(
    config && std::abs(config->get_float("asset", "value") - 0.25f) < 0.0001f,
    "AssetServer loads the file from the highest-priority root"
  );

  setenv("HIERRO_ASSET_ROOT", env_root.string().c_str(), 1);
  test::check(
    server.resolve_path("shared.toml")
      == std::filesystem::weakly_canonical(env_root / "shared.toml"),
    "HIERRO_ASSET_ROOT takes precedence over configured roots"
  );
  unsetenv("HIERRO_ASSET_ROOT");
  test::check(
    server.resolve_path("missing.toml") == std::filesystem::path("missing.toml"),
    "resolve_path preserves unresolved paths for a clear loader error"
  );

  std::filesystem::remove_all(base, error);
  return hierro::Ok();
}

hierro::Status run_programmatic_texture_assets(hierro::World& world) {
  auto* render = world.try_resource<hierro::RenderDevice>();
  if (!render) {
    return hierro::FailedPrecondition("programmatic texture test requires RenderDevice");
  }
  constexpr std::array<uint8_t, 4> pixel { 255, 128, 32, 255 };
  HIERRO_ASSIGN_OR_RETURN(
    auto asset,
    hierro::add_texture(
      world,
      hierro::TextureDesc { 1, 1, hierro::Format::eR8G8B8A8Unorm, pixel.data() }
    )
  );
  const auto handle = hierro::resolve_texture_handle(world, asset);
  test::check(
    asset.valid() && handle.valid() && render->resources().get(handle) != nullptr,
    "add_texture registers a programmatic GPU texture as a TextureAsset"
  );
  const auto* value = world.resource<hierro::Assets<hierro::TextureAsset>>().get(asset);
  test::check(
    value && value->width == 1 && value->height == 1
      && value->format == hierro::Format::eR8G8B8A8Unorm,
    "add_texture records texture metadata in Assets<TextureAsset>"
  );

  HIERRO_ASSIGN_OR_RETURN(
    auto raw,
    render->resources().create_texture(
      "wrapped_programmatic_texture",
      hierro::TextureDesc { 1, 1, hierro::Format::eR8G8B8A8Unorm, pixel.data() }
    )
  );
  const auto wrapped = hierro::register_texture_asset(
    world,
    raw,
    1,
    1,
    hierro::Format::eR8G8B8A8Unorm
  );
  test::check(
    wrapped.valid() && hierro::resolve_texture_handle(world, wrapped) == raw,
    "register_texture_asset wraps an existing low-level TextureHandle"
  );
  test::check(
    hierro::register_texture_asset(world, raw) == wrapped
      && render->resources().ref_count(raw) == 1,
    "register_texture_asset deduplicates a TextureHandle without extra retains"
  );

  const auto loading = world.resource<hierro::Assets<hierro::TextureAsset>>().reserve();
  test::check(
    !hierro::resolve_texture_handle(world, loading).valid()
      && !hierro::resolve_texture_handle(world, hierro::Handle<hierro::TextureAsset> {}).valid(),
    "resolve_texture_handle safely returns empty for loading and invalid assets"
  );
  return hierro::Ok();
}

hierro::Status run_font_asset(hierro::AssetServer& server, hierro::World& world) {
  const auto font_path = std::filesystem::path(__FILE__).parent_path().parent_path()
    / "src/hierro/ui/fonts/FiraMono-subset.ttf";
  if (!std::filesystem::is_regular_file(font_path)) {
    return hierro::IoError("font asset test is missing " + font_path.string());
  }
  const auto handle = server.load<hierro::FontAtlas>(world, font_path);
  test::check(handle.valid(), "FontAtlas AssetServer load returns a valid handle");
  test::check(
    server.load<hierro::FontAtlas>(world, font_path) == handle,
    "FontAtlas deduplicates font paths"
  );
  HIERRO_RETURN_IF_ERROR(wait_loaded(server, world, handle));
  const auto* atlas = world.resource<hierro::Assets<hierro::FontAtlas>>().get(handle);
  test::check(
    atlas && atlas->valid() && atlas->glyph('A') != nullptr && atlas->atlas_extent().width > 0
      && atlas->atlas_extent().height > 0,
    "FontAtlas async loader uploads a usable atlas and glyph table"
  );
  return hierro::Ok();
}

} // namespace

int suite_asset_loaders() {
  hierro::App app;
  app.add_plugin<hierro::AssetPlugin>();
  app.add_plugin<hierro::RenderPlugin>(hierro::RenderConfig { 64, 64 });
  app.add_plugin<hierro::UiRenderPlugin>();
  HIERRO_EXIT_IF_ERROR(app.finish());

  auto& server = app.world().resource<hierro::AssetServer>();
  HIERRO_EXIT_IF_ERROR(run_config_hot_reload(server, app.world()));
  HIERRO_EXIT_IF_ERROR(run_asset_roots(server, app.world()));
  HIERRO_EXIT_IF_ERROR(run_texture_assets(server, app.world()));
  HIERRO_EXIT_IF_ERROR(run_programmatic_texture_assets(app.world()));
  HIERRO_EXIT_IF_ERROR(run_font_asset(server, app.world()));
  return 0;
}
