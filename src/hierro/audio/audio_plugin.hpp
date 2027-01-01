#pragma once

#include "hierro/core/ecs/plugin.hpp"
#include "hierro/core/base/status.hpp"
#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <glm/glm.hpp>
#include <span>
#include <string_view>

namespace hierro {

struct AudioClip {
  std::filesystem::path path;
};

enum class AudioBus : uint8_t {
  Master = 0,
  Music = 1,
  Sfx = 2,
  Ui = 3,
};

inline constexpr size_t kAudioBusCount = 4;

struct AudioSettings {
  float master_volume = 1.f;
  bool muted = false;
  std::array<float, kAudioBusCount> bus_volumes { 1.f, 1.f, 1.f, 1.f };
};

class AudioEngine {
public:
  AudioEngine();
  ~AudioEngine();

  AudioEngine(const AudioEngine&) = delete;
  AudioEngine& operator=(const AudioEngine&) = delete;

  bool device_ready() const;
  float master_volume() const;
  bool muted() const;
  void set_master_volume(float volume);
  void set_muted(bool muted);
  float bus_volume(AudioBus bus) const;
  void set_bus_volume(AudioBus bus, float volume);
  void set_listener(glm::vec3 position, glm::vec3 forward, glm::vec3 up = { 0.f, 1.f, 0.f });
  hierro::Status play_one_shot(
    const std::filesystem::path& path,
    float volume = 1.f,
    float pitch = 1.f,
    AudioBus bus = AudioBus::Sfx
  );
  // Plays interleaved float PCM synthesized in memory. The samples are copied
  // before returning, so the caller may release the span immediately.
  hierro::Status play_pcm(
    std::span<const float> samples,
    uint32_t sample_rate = 48000,
    uint32_t channels = 1,
    float volume = 1.f,
    AudioBus bus = AudioBus::Sfx
  );
  hierro::Status play_spatial(
    const std::filesystem::path& path,
    glm::vec3 position,
    float volume = 1.f,
    float min_distance = 1.f,
    float max_distance = 40.f,
    AudioBus bus = AudioBus::Sfx
  );
  hierro::Status play_spatial_pcm(
    std::span<const float> samples,
    glm::vec3 position,
    uint32_t sample_rate = 48000,
    uint32_t channels = 1,
    float volume = 1.f,
    float min_distance = 1.f,
    float max_distance = 40.f,
    AudioBus bus = AudioBus::Sfx
  );
  hierro::Status
  play_music(const std::filesystem::path& path, float volume = 0.8f, bool loop = true);
  // Music always uses AudioBus::Music; Master/Music bus changes apply live.
  void stop_music();
  bool music_playing() const;
  bool music_paused() const;
  // Playback cursor in seconds. Returns 0.0 when no music is loaded, making it
  // safe to poll from rhythm-game sync code before the first track starts.
  double music_cursor_seconds() const;
  // Clamped to [0.1, 4.0]. The pitch is reset to 1.0 whenever a new track is
  // loaded, so callers only need to set it for bullet-time effects.
  void set_music_pitch(float pitch);
  float music_pitch() const;
  // Stops without rewinding the cursor; unpausing resumes from the same frame.
  void set_music_paused(bool paused);
  // Releases finished PCM buffers; AudioPlugin calls this every frame.
  void update();

  struct Impl;

private:
  std::unique_ptr<Impl> impl_;
};

class AudioPlugin final: public Plugin {
public:
  std::string_view name() const override;
  hierro::Status build(App& app) override;
};

} // namespace hierro
