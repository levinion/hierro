#pragma once

#include "hierro/core/plugin.hpp"
#include "hierro/render/pipeline.hpp"
#include "hierro/render/resource_id.hpp"
#include "hierro/scene2d/components_2d.hpp"
#include <cstdint>
#include <filesystem>
#include <glm/glm.hpp>
#include <string>
#include <vector>

namespace hierro {

struct Sprite2dCollectSet {};

struct Particle2dExtractSet {};

struct Sprite2dFinalizeSet {};

struct alignas(16) SpriteInstanceGpu {
  glm::vec4 pos_size { 0.f };
  glm::vec4 uv_rect { 0.f, 0.f, 1.f, 1.f };
  glm::vec4 color { 1.f };
  glm::vec4 params { 0.f };
  glm::vec4 stroke_color { 0.f };
  glm::vec4 shape_params { 0.f };
  glm::vec4 shape_params2 { 0.f };
  uint32_t tex_index = UINT32_MAX;
  uint32_t samp_index = UINT32_MAX;
  uint32_t shape_kind = 0;
  uint32_t pad0 = 0;
};

static_assert(sizeof(SpriteInstanceGpu) == 128);

struct Sprite2dRenderTarget {
  ImageId target = INVALID_IMAGE_ID;
};

struct Scene2dBackgroundLayer {
  bool present = false;
  bool has_writer = false;
};

struct Sprite2dSubmission {
  SpriteInstanceGpu instance {};
  BlendMode blend = BlendMode::eAlpha;
  float z_order = 0.f;
  bool particle = false;
};

struct Sprite2dParticleQueue {
  std::vector<Sprite2dSubmission> submissions;
};

struct Sprite2dConfig {
  ImageId target = SWAPCHAIN_ID;
  std::filesystem::path shader_path = "shaders/hierro_sprite_2d.spv";
  glm::vec4 clear_color { 0.05f, 0.06f, 0.09f, 1.f };
  bool hdr_target = false;
  std::string hdr_image_name = "scene2d.hdr";
};

class Sprite2dPlugin final: public Plugin {
public:
  explicit Sprite2dPlugin(Sprite2dConfig config = {});
  ~Sprite2dPlugin() override;

  std::string_view name() const override;
  std::vector<PluginId> requires_plugins() const override;
  hierro::Status build(App& app) override;

private:
  Sprite2dConfig config_;
  struct State;
  std::unique_ptr<State> state_;
};

} // namespace hierro
