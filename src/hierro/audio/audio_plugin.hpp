#pragma once

#include "hierro/core/plugin.hpp"
#include "hierro/core/status.hpp"
#include <filesystem>
#include <memory>
#include <string_view>

namespace hierro {

struct AudioClip {
  std::filesystem::path path;
};

struct AudioSettings {
  float master_volume = 1.f;
  bool muted = false;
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
  hierro::Status
  play_one_shot(const std::filesystem::path& path, float volume = 1.f, float pitch = 1.f);
  hierro::Status
  play_music(const std::filesystem::path& path, float volume = 0.8f, bool loop = true);
  void stop_music();
  bool music_playing() const;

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
