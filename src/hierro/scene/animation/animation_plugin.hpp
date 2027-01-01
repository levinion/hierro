#pragma once

#include "hierro/core/asset/assets.hpp"
#include "hierro/core/ecs/plugin.hpp"
#include "hierro/scene/components.hpp"
#include <cstdint>
#include <entt/entity/fwd.hpp>
#include <glm/glm.hpp>
#include <string>
#include <string_view>
#include <vector>

namespace hierro {

enum class AnimationInterpolation : uint8_t { Linear = 0, Step = 1, CubicSpline = 2 };

// CPU-side keyframe track. Cubic spline values store in-tangent, value and
// out-tangent per key (three vec4 slots), matching glTF sampler layout.
struct AnimationChannel {
  enum class ChannelTarget : uint8_t { Translation = 0, Rotation = 1, Scale = 2 };
  using Target = ChannelTarget;

  uint32_t target_node = 0;
  ChannelTarget target = ChannelTarget::Translation;
  AnimationInterpolation interpolation = AnimationInterpolation::Linear;
  std::vector<float> times;
  std::vector<glm::vec4> values;
};

struct AnimationClip {
  using Interpolation = AnimationInterpolation;
  using ChannelTarget = AnimationChannel::ChannelTarget;

  std::string name;
  float duration = 0.f;
  Interpolation interpolation = Interpolation::Linear;
  std::vector<AnimationChannel> channels;
};

struct SkinnedMesh {
  std::vector<entt::entity> joints;
  std::vector<glm::mat4> inverse_bind_matrices;
  std::vector<glm::mat4> joint_matrices;
};

struct AnimationPlayer {
  std::vector<Handle<AnimationClip>> clips;
  std::vector<std::string> clip_names;
  std::vector<entt::entity> nodes; // glTF node index -> ECS entity
  Handle<AnimationClip> active_clip {};
  uint32_t active_clip_index = UINT32_MAX;
  float time = 0.f;
  float speed = 1.f;
  bool playing = true;
  bool looping = true;

  Handle<AnimationClip> previous_clip {};
  float previous_time = 0.f;
  float crossfade_duration = 0.f;
  float crossfade_elapsed = 0.f;

  void play(Handle<AnimationClip> clip, bool loop = true);
  void play(std::string_view name, bool loop = true);
  void play(std::string_view name, const Assets<AnimationClip>& clips, bool loop = true);
  void play(uint32_t clip_index, bool loop = true);
  void crossfade(Handle<AnimationClip> clip, float duration, bool loop = true);
  void crossfade(std::string_view name, float duration, bool loop = true);
  void crossfade(std::string_view name, const Assets<AnimationClip>& clips, float duration);
  void stop();
};

class AnimationPlugin final: public Plugin {
public:
  std::string_view name() const override;
  std::vector<PluginId> requires_plugins() const override;
  hierro::Status build(App& app) override;
};

} // namespace hierro
