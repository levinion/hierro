#include "hierro/scene/render_quality.hpp"
#include "hierro/scene/internal/screen_space_effect.hpp"
#include "hierro/scene/post/contact_shadows_plugin.hpp"
#include "hierro/scene/post/gtao_plugin.hpp"
#include "hierro/scene/post/ssgi_plugin.hpp"
#include "hierro/scene/post/ssr_plugin.hpp"
#include "hierro/scene/pbr/shadow_cascades.hpp"

namespace hierro {
namespace {
  bool ascii_iequals(std::string_view text, std::string_view expected) {
    if (text.size() != expected.size()) {
      return false;
    }
    for (size_t i = 0; i < text.size(); ++i) {
      char c = text[i];
      if (c >= 'A' && c <= 'Z') {
        c = static_cast<char>(c - 'A' + 'a');
      }
      if (c != expected[i]) {
        return false;
      }
    }
    return true;
  }
} // namespace

std::string_view render_quality_name(RenderQuality quality) {
  switch (quality) {
    case RenderQuality::Low:
      return "low";
    case RenderQuality::Medium:
      return "medium";
    case RenderQuality::High:
      return "high";
  }
  return "high";
}

std::optional<RenderQuality> parse_render_quality(std::string_view text) {
  if (ascii_iequals(text, "low")) {
    return RenderQuality::Low;
  }
  if (ascii_iequals(text, "medium")) {
    return RenderQuality::Medium;
  }
  if (ascii_iequals(text, "high")) {
    return RenderQuality::High;
  }
  return std::nullopt;
}

void apply_render_quality(World& world, RenderQuality quality) {
  world.ensure_resource<RenderQualityState>().preset = quality;
  if (auto* shadows = world.try_resource<CascadedShadowSettings>(); shadows) {
    apply_preset(
      *shadows,
      quality == RenderQuality::Low ? ShadowPreset::Low
        : quality == RenderQuality::Medium ? ShadowPreset::Medium
                                           : ShadowPreset::High
    );
  }
  const auto camera = scene_internal::find_primary_camera_entity(world);
  if (camera == entt::null) {
    return;
  }
  auto& registry = world.registry();
  if (auto* ao = registry.try_get<AmbientOcclusion>(camera); ao) {
    ao->enabled = true;
    ao->slice_count = quality == RenderQuality::Low ? 1u
      : quality == RenderQuality::Medium            ? 2u
                                                    : 3u;
    ao->steps_per_slice = quality == RenderQuality::High ? 4u : 3u;
    ao->bilateral_blur = true;
  }
  if (auto* shadows = registry.try_get<ContactShadows>(camera); shadows) {
    if (quality == RenderQuality::Low) {
      shadows->enabled = false;
    } else {
      shadows->enabled = true;
      shadows->max_steps = quality == RenderQuality::High ? 16u : 8u;
    }
  }
  if (auto* ssr = registry.try_get<ScreenSpaceReflections>(camera); ssr) {
    ssr->enabled = true;
    ssr->max_steps = quality == RenderQuality::Low ? 8u
      : quality == RenderQuality::Medium           ? 12u
                                                   : 16u;
    ssr->max_roughness = quality == RenderQuality::Low ? 0.30f
      : quality == RenderQuality::Medium               ? 0.40f
                                                       : 0.55f;
  }
  if (auto* ssgi = registry.try_get<ScreenSpaceGi>(camera); ssgi) {
    if (quality == RenderQuality::Low) {
      ssgi->enabled = false;
    } else {
      ssgi->enabled = true;
      ssgi->max_steps = quality == RenderQuality::High ? 12u : 8u;
    }
  }
}

} // namespace hierro
