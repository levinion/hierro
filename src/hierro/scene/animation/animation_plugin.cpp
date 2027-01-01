#include "hierro/scene/animation/animation_plugin.hpp"
#include "hierro/core/ecs/app.hpp"
#include "hierro/core/base/debug_panel.hpp"
#include "hierro/core/base/parallel.hpp"
#include "hierro/core/spatial/time.hpp"
#include "hierro/core/ecs/world.hpp"
#include "hierro/core/spatial/transform_plugin.hpp"
#include <algorithm>
#include <cmath>
#include <glm/gtc/matrix_inverse.hpp>
#include <glm/gtc/quaternion.hpp>
#include <unordered_map>
#include <utility>

namespace hierro {
namespace {
  struct Pose {
    glm::vec3 translation { 0.f };
    glm::quat rotation { 1.f, 0.f, 0.f, 0.f };
    glm::vec3 scale { 1.f };
  };

  glm::quat normalized(glm::quat value) {
    const float length = glm::length(value);
    return length > 1e-8f ? value / length : glm::quat(1.f, 0.f, 0.f, 0.f);
  }

  glm::vec4 sample_values(
    const AnimationChannel& channel,
    AnimationClip::Interpolation interpolation,
    float time,
    bool rotation
  ) {
    if (channel.times.empty() || channel.values.empty()) {
      return glm::vec4(0.f);
    }
    const float duration = channel.times.back();
    const float t = duration > 0.f ? std::clamp(time, 0.f, duration) : 0.f;
    auto next = std::upper_bound(channel.times.begin(), channel.times.end(), t);
    size_t index = next == channel.times.begin()
      ? 0
      : static_cast<size_t>(std::distance(channel.times.begin(), next) - 1);
    index = std::min(index, channel.times.size() - 1);
    if (index + 1 >= channel.times.size()) {
      const bool cubic = interpolation == AnimationClip::Interpolation::CubicSpline
        && channel.values.size() >= channel.times.size() * 3;
      const size_t value_index = cubic ? index * 3 + 1 : index;
      return channel.values[std::min(value_index, channel.values.size() - 1)];
    }
    const float span = channel.times[index + 1] - channel.times[index];
    const float alpha = span > 1e-8f ? (t - channel.times[index]) / span : 0.f;
    if (interpolation == AnimationClip::Interpolation::Step) {
      return channel.values[index];
    }
    if (
      interpolation == AnimationClip::Interpolation::CubicSpline
      && channel.values.size() >= channel.times.size() * 3
    ) {
      const auto base = index * 3;
      const glm::vec4 v0 = channel.values[base + 1];
      const glm::vec4 v1 = channel.values[base + 4];
      const glm::vec4 out_tangent = channel.values[base + 2];
      const glm::vec4 in_tangent = channel.values[base + 3];
      const float a2 = alpha * alpha;
      const float a3 = a2 * alpha;
      const float h00 = 2.f * a3 - 3.f * a2 + 1.f;
      const float h10 = a3 - 2.f * a2 + alpha;
      const float h01 = -2.f * a3 + 3.f * a2;
      const float h11 = a3 - a2;
      return h00 * v0 + h10 * span * out_tangent + h01 * v1 + h11 * span * in_tangent;
    }
    if (rotation) {
      auto first = glm::quat(
        channel.values[index].w,
        channel.values[index].x,
        channel.values[index].y,
        channel.values[index].z
      );
      auto second = glm::quat(
        channel.values[index + 1].w,
        channel.values[index + 1].x,
        channel.values[index + 1].y,
        channel.values[index + 1].z
      );
      if (glm::dot(first, second) < 0.f) {
        second = -second;
      }
      const auto value = glm::slerp(normalized(first), normalized(second), alpha);
      return glm::vec4(value.x, value.y, value.z, value.w);
    }
    return glm::mix(channel.values[index], channel.values[index + 1], alpha);
  }

  void apply_clip(
    const AnimationClip& clip,
    float time,
    const std::vector<entt::entity>& nodes,
    std::unordered_map<entt::entity, Pose>& poses
  ) {
    for (const auto& channel : clip.channels) {
      if (channel.target_node >= nodes.size()) {
        continue;
      }
      const auto entity = nodes[channel.target_node];
      if (entity == entt::null) {
        continue;
      }
      const auto value = sample_values(
        channel,
        channel.interpolation,
        time,
        channel.target == AnimationChannel::ChannelTarget::Rotation
      );
      auto& pose = poses[entity];
      switch (channel.target) {
        case AnimationChannel::ChannelTarget::Translation:
          pose.translation = glm::vec3(value);
          break;
        case AnimationChannel::ChannelTarget::Rotation:
          pose.rotation = normalized(glm::quat(value.w, value.x, value.y, value.z));
          break;
        case AnimationChannel::ChannelTarget::Scale:
          pose.scale = glm::vec3(value);
          break;
      }
    }
  }

  glm::quat slerp_shortest(glm::quat a, glm::quat b, float t) {
    if (glm::dot(a, b) < 0.f) {
      b = -b;
    }
    return normalized(glm::slerp(a, b, t));
  }

  void wrap_time(float& time, float duration, bool looping) {
    if (!looping || duration <= 0.f) {
      return;
    }
    time = std::fmod(time, duration);
    if (time < 0.f) {
      time += duration;
    }
  }

  void update_players(World& world, const Assets<AnimationClip>& clips) {
    const auto* time = world.try_resource<Time>();
    const float delta = time ? time->delta_seconds : 0.f;
    auto& registry = world.registry();
    auto view = registry.view<AnimationPlayer>();
    for (const auto entity : view) {
      auto& player = view.get<AnimationPlayer>(entity);
      if (!player.active_clip.valid()) {
        continue;
      }
      const auto* active = clips.get(player.active_clip);
      if (!active) {
        continue;
      }
      if (player.playing && delta > 0.f) {
        const float scaled = delta * player.speed;
        player.time += scaled;
        wrap_time(player.time, active->duration, player.looping);
        if (player.crossfade_duration > 0.f) {
          player.previous_time += scaled;
          if (const auto* previous = clips.get(player.previous_clip); previous) {
            wrap_time(player.previous_time, previous->duration, player.looping);
          }
          player.crossfade_elapsed += std::abs(scaled);
        }
      }

      std::unordered_map<entt::entity, Pose> active_poses;
      for (const auto joint : player.nodes) {
        if (joint != entt::null && registry.valid(joint)) {
          if (const auto* transform = registry.try_get<Transform>(joint); transform) {
            active_poses.emplace(
              joint,
              Pose { transform->position, transform->rotation, transform->scale }
            );
          }
        }
      }
      apply_clip(*active, player.time, player.nodes, active_poses);

      float blend = 1.f;
      if (
        player.crossfade_duration > 0.f && player.crossfade_elapsed < player.crossfade_duration
        && player.previous_clip.valid()
      ) {
        const auto* previous = clips.get(player.previous_clip);
        if (previous) {
          std::unordered_map<entt::entity, Pose> previous_poses;
          for (const auto joint : player.nodes) {
            if (joint != entt::null && registry.valid(joint)) {
              if (const auto* transform = registry.try_get<Transform>(joint); transform) {
                previous_poses.emplace(
                  joint,
                  Pose { transform->position, transform->rotation, transform->scale }
                );
              }
            }
          }
          apply_clip(*previous, player.previous_time, player.nodes, previous_poses);
          blend = std::clamp(player.crossfade_elapsed / player.crossfade_duration, 0.f, 1.f);
          for (auto& [bone, pose] : active_poses) {
            const auto found = previous_poses.find(bone);
            if (found == previous_poses.end()) {
              continue;
            }
            pose.translation = glm::mix(found->second.translation, pose.translation, blend);
            pose.rotation = slerp_shortest(found->second.rotation, pose.rotation, blend);
            pose.scale = glm::mix(found->second.scale, pose.scale, blend);
          }
        }
      }
      for (auto& [bone, pose] : active_poses) {
        if (!registry.valid(bone)) {
          continue;
        }
        auto* transform = registry.try_get<Transform>(bone);
        if (!transform) {
          continue;
        }
        transform->position = pose.translation;
        transform->rotation = normalized(pose.rotation);
        transform->scale = pose.scale;
        world.mark_changed<Transform>(bone);
      }
      if (
        player.crossfade_duration > 0.f && player.crossfade_elapsed >= player.crossfade_duration
      ) {
        player.previous_clip = {};
        player.crossfade_duration = 0.f;
        player.crossfade_elapsed = 0.f;
      }
    }
  }

  void update_joint_matrices(World& world, TaskPool* pool) {
    auto& registry = world.registry();
    auto view = registry.view<GlobalTransform, SkinnedMesh>();
    for (const auto entity : view) {
      const auto& mesh_world = view.get<GlobalTransform>(entity).matrix;
      auto& mesh = view.get<SkinnedMesh>(entity);
      if (mesh.joints.empty()) {
        mesh.joint_matrices.clear();
        continue;
      }
      if (mesh.joint_matrices.size() != mesh.joints.size()) {
        mesh.joint_matrices.resize(mesh.joints.size(), glm::mat4(1.f));
      }
      const glm::mat4 inverse_mesh = glm::inverse(mesh_world);
      const auto update_joint = [&](size_t index) {
        const auto joint = mesh.joints[index];
        const auto* joint_world = joint != entt::null && registry.valid(joint)
          ? registry.try_get<GlobalTransform>(joint)
          : nullptr;
        const glm::mat4 bind = index < mesh.inverse_bind_matrices.size()
          ? mesh.inverse_bind_matrices[index]
          : glm::mat4(1.f);
        mesh.joint_matrices[index] =
          inverse_mesh * (joint_world ? joint_world->matrix : glm::mat4(1.f)) * bind;
      };
      constexpr size_t kParallelThreshold = 64;
      if (pool && mesh.joints.size() >= kParallelThreshold) {
        pool->parallel_for(mesh.joints.size(), 16, [&](size_t begin, size_t end) {
          for (size_t i = begin; i < end; ++i) {
            update_joint(i);
          }
        });
      } else {
        for (size_t i = 0; i < mesh.joints.size(); ++i) {
          update_joint(i);
        }
      }
    }
  }
} // namespace

void AnimationPlayer::play(Handle<AnimationClip> clip, bool loop) {
  this->active_clip = clip;
  this->time = 0.f;
  this->looping = loop;
  this->playing = true;
  this->active_clip_index = UINT32_MAX;
  this->previous_clip = {};
  this->crossfade_duration = 0.f;
  this->crossfade_elapsed = 0.f;
}

void AnimationPlayer::play(uint32_t clip_index, bool loop) {
  if (clip_index >= this->clips.size()) {
    return;
  }
  this->play(this->clips[clip_index], loop);
  this->active_clip_index = clip_index;
}

void AnimationPlayer::play(std::string_view name, bool loop) {
  const size_t count = std::min(this->clip_names.size(), this->clips.size());
  for (size_t index = 0; index < count; ++index) {
    if (this->clip_names[index] == name) {
      this->play(static_cast<uint32_t>(index), loop);
      return;
    }
  }
}

void AnimationPlayer::play(std::string_view name, const Assets<AnimationClip>& clips, bool loop) {
  for (const auto handle : this->clips) {
    const auto* clip = clips.get(handle);
    if (clip && clip->name == name) {
      this->play(handle, loop);
      return;
    }
  }
}

void AnimationPlayer::crossfade(Handle<AnimationClip> clip, float duration, bool loop) {
  if (duration <= 0.f || !this->active_clip.valid() || clip == this->active_clip) {
    this->play(clip, loop);
    return;
  }
  this->previous_clip = this->active_clip;
  this->previous_time = this->time;
  this->active_clip = clip;
  this->time = 0.f;
  this->looping = loop;
  this->playing = true;
  this->crossfade_duration = duration;
  this->crossfade_elapsed = 0.f;
}

void AnimationPlayer::crossfade(std::string_view name, float duration, bool loop) {
  const size_t count = std::min(this->clip_names.size(), this->clips.size());
  for (size_t index = 0; index < count; ++index) {
    if (this->clip_names[index] == name) {
      this->crossfade(this->clips[index], duration, loop);
      return;
    }
  }
}

void AnimationPlayer::crossfade(
  std::string_view name,
  const Assets<AnimationClip>& clips,
  float duration
) {
  for (const auto handle : this->clips) {
    const auto* clip = clips.get(handle);
    if (clip && clip->name == name) {
      this->crossfade(handle, duration, true);
      return;
    }
  }
}

void AnimationPlayer::stop() {
  this->playing = false;
}

std::string_view AnimationPlugin::name() const {
  return "animation";
}

std::vector<PluginId> AnimationPlugin::requires_plugins() const {
  return { plugin_id<TransformPlugin>() };
}

hierro::Status AnimationPlugin::build(App& app) {
  app.world().ensure_resource<Assets<AnimationClip>>();
  TaskPool* pool = &app.task_pool();

  app.add_system(Stage::Startup, [](World& world) {
    register_debug_panel_if_present(world, "Animation", 195, false, [](World& w, DebugUi& ui) {
      auto& registry = w.registry();
      auto view = registry.view<AnimationPlayer>();
      if (view.empty()) {
        return;
      }
      const auto entity = *view.begin();
      if (!registry.valid(entity)) {
        return;
      }
      auto& player = view.get<AnimationPlayer>(entity);
      const auto* clips = w.try_resource<Assets<AnimationClip>>();
      if (!clips || player.clips.empty()) {
        ui.text_muted("No animation clips");
        return;
      }

      int current = player.active_clip_index < player.clips.size()
        ? static_cast<int>(player.active_clip_index)
        : 0;
      std::vector<std::string_view> names;
      names.reserve(player.clips.size());
      for (size_t i = 0; i < player.clips.size(); ++i) {
        if (const auto* clip = clips->get(player.clips[i]); clip) {
          names.push_back(clip->name);
        } else {
          names.push_back("<missing>");
        }
      }
      if (ui.combo("Clip", current, names)) {
        player.play(static_cast<uint32_t>(current));
      }
      ui.checkbox("Playing", player.playing);
      ui.slider_float("Speed", player.speed, 0.f, 3.f);
      ui.checkbox("Loop", player.looping);
      if (const auto* clip = clips->get(player.active_clip); clip) {
        ui.text("Time: " + std::to_string(player.time) + " / " + std::to_string(clip->duration));
      }
      if (player.clips.size() > 1 && ui.button("Crossfade Next")) {
        const size_t next = (size_t(current) + 1u) % player.clips.size();
        player.crossfade(player.clips[next], 0.3f, player.looping);
      }
      if (ui.button("Restart")) {
        player.time = 0.f;
        player.previous_clip = {};
        player.crossfade_duration = 0.f;
        player.playing = true;
      }
    });
  });

  app
    .add_system(
      Stage::Update,
      [](World& world) {
        if (const auto* clips = world.try_resource<Assets<AnimationClip>>(); clips) {
          update_players(world, *clips);
        }
      }
    )
    .after<TransformPropagateSet>();

  app
    .add_system(
      Stage::TransformPropagate,
      [pool](World& world) { update_joint_matrices(world, pool); }
    )
    .in_set<TransformPropagateSet>()
    .after<TransformPropagateSet>();

  return hierro::Ok();
}

} // namespace hierro
