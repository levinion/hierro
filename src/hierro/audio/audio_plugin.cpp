#include "hierro/audio/audio_plugin.hpp"
#include "hierro/core/ecs/app.hpp"
#include "hierro/core/asset/asset_server.hpp"
#include "hierro/core/base/debug_panel.hpp"
#include "hierro/core/ecs/world.hpp"

#define MINIAUDIO_IMPLEMENTATION
#include <miniaudio.h>

#include <algorithm>
#include <cmath>
#include <mutex>
#include <utility>
#include <vector>

namespace hierro {
namespace {
  size_t audio_bus_index(AudioBus bus) {
    const auto index = static_cast<size_t>(bus);
    return index < kAudioBusCount ? index : static_cast<size_t>(AudioBus::Sfx);
  }

  hierro::Status
  validate_pcm(std::span<const float> samples, uint32_t sample_rate, uint32_t channels) {
    if (samples.empty()) {
      return hierro::InvalidArgument("AudioEngine: empty sample buffer");
    }
    if (sample_rate < 8000u || sample_rate > 384000u) {
      return hierro::InvalidArgument("AudioEngine: invalid sample rate");
    }
    if (channels == 0u || channels > 8u) {
      return hierro::InvalidArgument("AudioEngine: invalid channel count");
    }
    if (samples.size() % channels != 0u) {
      return hierro::InvalidArgument("AudioEngine: interleaved sample count is not frame aligned");
    }
    return hierro::Ok();
  }

  hierro::Status validate_spatial(float min_distance, float max_distance) {
    if (min_distance < 0.f || max_distance <= min_distance) {
      return hierro::InvalidArgument("AudioEngine: spatial distances require 0 <= min < max");
    }
    return hierro::Ok();
  }
} // namespace

struct AudioEngine::Impl {
  struct OneShot {
    std::unique_ptr<ma_sound> sound;
    AudioBus bus = AudioBus::Sfx;
    float base_volume = 1.f;
  };

  struct PcmSound {
    ma_audio_buffer buffer {};
    ma_sound sound {};
    bool buffer_initialized = false;
    bool sound_initialized = false;
    AudioBus bus = AudioBus::Sfx;
    float base_volume = 1.f;

    ~PcmSound() {
      if (this->sound_initialized) {
        ma_sound_uninit(&this->sound);
        this->sound_initialized = false;
      }
      if (this->buffer_initialized) {
        ma_audio_buffer_uninit(&this->buffer);
        this->buffer_initialized = false;
      }
    }
  };

  ma_engine engine {};
  ma_sound music {};
  mutable std::mutex music_mutex;
  bool engine_initialized = false;
  bool music_initialized = false;
  bool music_paused = false;
  float music_base_volume = 0.8f;
  float music_pitch = 1.f;
  std::vector<OneShot> one_shots;
  std::vector<std::unique_ptr<PcmSound>> pcm_sounds;
  std::array<float, kAudioBusCount> bus_volumes { 1.f, 1.f, 1.f, 1.f };
  float master_volume = 1.f;
  bool muted = false;
  glm::vec3 listener_position { 0.f };
  glm::vec3 listener_forward { 0.f, 0.f, -1.f };
  glm::vec3 listener_up { 0.f, 1.f, 0.f };

  float bus_gain(AudioBus bus) const {
    return this->bus_volumes[audio_bus_index(bus)];
  }

  float sound_gain(AudioBus bus, float volume) const {
    return std::clamp(volume, 0.f, 1.f) * this->bus_gain(bus);
  }

  void apply_engine_volume() {
    if (this->engine_initialized) {
      ma_engine_set_volume(&this->engine, this->muted ? 0.f : this->master_volume);
    }
  }

  void apply_sound_volumes() {
    for (auto& entry : this->one_shots) {
      if (entry.sound) {
        ma_sound_set_volume(entry.sound.get(), this->sound_gain(entry.bus, entry.base_volume));
      }
    }
    for (auto& pcm : this->pcm_sounds) {
      if (pcm->sound_initialized) {
        ma_sound_set_volume(&pcm->sound, this->sound_gain(pcm->bus, pcm->base_volume));
      }
    }
    {
      std::lock_guard lock(this->music_mutex);
      if (this->music_initialized) {
        ma_sound_set_volume(
          &this->music,
          this->sound_gain(AudioBus::Music, this->music_base_volume)
        );
      }
    }
  }

  void stop_music_locked() {
    if (!this->music_initialized) {
      return;
    }
    ma_sound_stop(&this->music);
    ma_sound_uninit(&this->music);
    this->music_initialized = false;
    this->music_paused = false;
  }

  void cleanup_finished_one_shots() {
    for (auto it = this->one_shots.begin(); it != this->one_shots.end();) {
      if (it->sound && !ma_sound_is_playing(it->sound.get())) {
        ma_sound_uninit(it->sound.get());
        it = this->one_shots.erase(it);
      } else {
        ++it;
      }
    }
  }

  void cleanup_finished_pcm() {
    for (auto it = this->pcm_sounds.begin(); it != this->pcm_sounds.end();) {
      if ((*it)->sound_initialized && !ma_sound_is_playing(&(*it)->sound)) {
        it = this->pcm_sounds.erase(it);
      } else {
        ++it;
      }
    }
  }

  void apply_listener() {
    if (!this->engine_initialized) {
      return;
    }
    ma_engine_listener_set_position(
      &this->engine,
      0,
      this->listener_position.x,
      this->listener_position.y,
      this->listener_position.z
    );
    ma_engine_listener_set_direction(
      &this->engine,
      0,
      this->listener_forward.x,
      this->listener_forward.y,
      this->listener_forward.z
    );
    ma_engine_listener_set_world_up(
      &this->engine,
      0,
      this->listener_up.x,
      this->listener_up.y,
      this->listener_up.z
    );
  }

  static void
  configure_spatial(ma_sound* sound, glm::vec3 position, float min_distance, float max_distance) {
    ma_sound_set_spatialization_enabled(sound, MA_TRUE);
    ma_sound_set_position(sound, position.x, position.y, position.z);
    ma_sound_set_attenuation_model(sound, ma_attenuation_model_inverse);
    ma_sound_set_min_distance(sound, min_distance);
    ma_sound_set_max_distance(sound, max_distance);
  }
};

AudioEngine::AudioEngine() : impl_(std::make_unique<Impl>()) {
  if (ma_engine_init(nullptr, &this->impl_->engine) == MA_SUCCESS) {
    this->impl_->engine_initialized = true;
    this->impl_->apply_engine_volume();
    this->impl_->apply_listener();
  }
}

AudioEngine::~AudioEngine() {
  this->stop_music();
  this->impl_->pcm_sounds.clear();
  for (auto& entry : this->impl_->one_shots) {
    if (entry.sound) {
      ma_sound_uninit(entry.sound.get());
    }
  }
  this->impl_->one_shots.clear();
  if (this->impl_->engine_initialized) {
    ma_engine_uninit(&this->impl_->engine);
    this->impl_->engine_initialized = false;
  }
}

bool AudioEngine::device_ready() const {
  return this->impl_ && this->impl_->engine_initialized;
}

float AudioEngine::master_volume() const {
  return this->impl_ ? this->impl_->master_volume : 1.f;
}

bool AudioEngine::muted() const {
  return this->impl_ && this->impl_->muted;
}

float AudioEngine::bus_volume(AudioBus bus) const {
  return this->impl_ ? this->impl_->bus_gain(bus) : 1.f;
}

void AudioEngine::set_master_volume(float volume) {
  if (!this->impl_) {
    return;
  }
  this->impl_->master_volume = std::clamp(volume, 0.f, 1.f);
  this->impl_->apply_engine_volume();
}

void AudioEngine::set_muted(bool muted) {
  if (!this->impl_) {
    return;
  }
  this->impl_->muted = muted;
  this->impl_->apply_engine_volume();
}

void AudioEngine::set_bus_volume(AudioBus bus, float volume) {
  if (!this->impl_) {
    return;
  }
  this->impl_->bus_volumes[audio_bus_index(bus)] = std::clamp(volume, 0.f, 1.f);
  this->impl_->apply_sound_volumes();
}

void AudioEngine::set_listener(glm::vec3 position, glm::vec3 forward, glm::vec3 up) {
  if (!this->impl_) {
    return;
  }
  this->impl_->listener_position = position;
  this->impl_->listener_forward = forward;
  this->impl_->listener_up = up;
  this->impl_->apply_listener();
}

hierro::Status AudioEngine::play_one_shot(
  const std::filesystem::path& path,
  float volume,
  float pitch,
  AudioBus bus
) {
  if (path.empty()) {
    return hierro::InvalidArgument("AudioEngine::play_one_shot: empty path");
  }
  if (!this->impl_ || !this->impl_->engine_initialized) {
    return hierro::Ok();
  }
  this->impl_->cleanup_finished_one_shots();
  auto sound = std::make_unique<ma_sound>();
  const auto result = ma_sound_init_from_file(
    &this->impl_->engine,
    path.string().c_str(),
    0,
    nullptr,
    nullptr,
    sound.get()
  );
  if (result != MA_SUCCESS) {
    return hierro::IoError("AudioEngine: failed to load " + path.string());
  }
  ma_sound_set_volume(sound.get(), this->impl_->sound_gain(bus, volume));
  ma_sound_set_pitch(sound.get(), std::max(pitch, 0.01f));
  if (ma_sound_start(sound.get()) != MA_SUCCESS) {
    ma_sound_uninit(sound.get());
    return hierro::DeviceError("AudioEngine::play_one_shot: failed to start sound");
  }
  this->impl_->one_shots.push_back(Impl::OneShot { std::move(sound), bus, volume });
  return hierro::Ok();
}

hierro::Status AudioEngine::play_pcm(
  std::span<const float> samples,
  uint32_t sample_rate,
  uint32_t channels,
  float volume,
  AudioBus bus
) {
  HIERRO_RETURN_IF_ERROR(validate_pcm(samples, sample_rate, channels));
  if (!this->impl_ || !this->impl_->engine_initialized) {
    return hierro::Ok();
  }
  this->impl_->cleanup_finished_pcm();
  this->impl_->cleanup_finished_one_shots();

  auto pcm = std::make_unique<Impl::PcmSound>();
  pcm->bus = bus;
  pcm->base_volume = volume;
  const uint64_t frames = static_cast<uint64_t>(samples.size() / channels);
  const auto config =
    ma_audio_buffer_config_init(ma_format_f32, channels, frames, samples.data(), nullptr);
  if (ma_audio_buffer_init_copy(&config, &pcm->buffer) != MA_SUCCESS) {
    return hierro::DeviceError("AudioEngine::play_pcm: failed to allocate PCM buffer");
  }
  pcm->buffer_initialized = true;
  if (
    ma_sound_init_from_data_source(
      &this->impl_->engine,
      static_cast<ma_data_source*>(&pcm->buffer.ref.ds),
      0,
      nullptr,
      &pcm->sound
    )
    != MA_SUCCESS
  ) {
    return hierro::DeviceError("AudioEngine::play_pcm: failed to create sound");
  }
  pcm->sound_initialized = true;
  ma_sound_set_volume(&pcm->sound, this->impl_->sound_gain(bus, volume));
  if (ma_sound_start(&pcm->sound) != MA_SUCCESS) {
    return hierro::DeviceError("AudioEngine::play_pcm: failed to start sound");
  }
  this->impl_->pcm_sounds.push_back(std::move(pcm));
  return hierro::Ok();
}

hierro::Status AudioEngine::play_spatial(
  const std::filesystem::path& path,
  glm::vec3 position,
  float volume,
  float min_distance,
  float max_distance,
  AudioBus bus
) {
  if (path.empty()) {
    return hierro::InvalidArgument("AudioEngine::play_spatial: empty path");
  }
  HIERRO_RETURN_IF_ERROR(validate_spatial(min_distance, max_distance));
  if (!this->impl_ || !this->impl_->engine_initialized) {
    return hierro::Ok();
  }
  this->impl_->cleanup_finished_one_shots();
  auto sound = std::make_unique<ma_sound>();
  if (
    ma_sound_init_from_file(
      &this->impl_->engine,
      path.string().c_str(),
      0,
      nullptr,
      nullptr,
      sound.get()
    )
    != MA_SUCCESS
  ) {
    return hierro::IoError("AudioEngine::play_spatial: failed to load " + path.string());
  }
  Impl::configure_spatial(sound.get(), position, min_distance, max_distance);
  ma_sound_set_volume(sound.get(), this->impl_->sound_gain(bus, volume));
  if (ma_sound_start(sound.get()) != MA_SUCCESS) {
    ma_sound_uninit(sound.get());
    return hierro::DeviceError("AudioEngine::play_spatial: failed to start sound");
  }
  this->impl_->one_shots.push_back(Impl::OneShot { std::move(sound), bus, volume });
  return hierro::Ok();
}

hierro::Status AudioEngine::play_spatial_pcm(
  std::span<const float> samples,
  glm::vec3 position,
  uint32_t sample_rate,
  uint32_t channels,
  float volume,
  float min_distance,
  float max_distance,
  AudioBus bus
) {
  HIERRO_RETURN_IF_ERROR(validate_pcm(samples, sample_rate, channels));
  HIERRO_RETURN_IF_ERROR(validate_spatial(min_distance, max_distance));
  if (!this->impl_ || !this->impl_->engine_initialized) {
    return hierro::Ok();
  }
  this->impl_->cleanup_finished_pcm();
  this->impl_->cleanup_finished_one_shots();

  auto pcm = std::make_unique<Impl::PcmSound>();
  pcm->bus = bus;
  pcm->base_volume = volume;
  const uint64_t frames = static_cast<uint64_t>(samples.size() / channels);
  const auto config =
    ma_audio_buffer_config_init(ma_format_f32, channels, frames, samples.data(), nullptr);
  if (ma_audio_buffer_init_copy(&config, &pcm->buffer) != MA_SUCCESS) {
    return hierro::DeviceError("AudioEngine::play_spatial_pcm: failed to allocate PCM buffer");
  }
  pcm->buffer_initialized = true;
  if (
    ma_sound_init_from_data_source(
      &this->impl_->engine,
      static_cast<ma_data_source*>(&pcm->buffer.ref.ds),
      0,
      nullptr,
      &pcm->sound
    )
    != MA_SUCCESS
  ) {
    return hierro::DeviceError("AudioEngine::play_spatial_pcm: failed to create sound");
  }
  pcm->sound_initialized = true;
  Impl::configure_spatial(&pcm->sound, position, min_distance, max_distance);
  ma_sound_set_volume(&pcm->sound, this->impl_->sound_gain(bus, volume));
  if (ma_sound_start(&pcm->sound) != MA_SUCCESS) {
    return hierro::DeviceError("AudioEngine::play_spatial_pcm: failed to start sound");
  }
  this->impl_->pcm_sounds.push_back(std::move(pcm));
  return hierro::Ok();
}

hierro::Status AudioEngine::play_music(const std::filesystem::path& path, float volume, bool loop) {
  if (path.empty()) {
    return hierro::InvalidArgument("AudioEngine::play_music: empty path");
  }
  if (!this->impl_ || !this->impl_->engine_initialized) {
    return hierro::Ok();
  }
  std::lock_guard lock(this->impl_->music_mutex);
  this->impl_->stop_music_locked();
  const auto result = ma_sound_init_from_file(
    &this->impl_->engine,
    path.string().c_str(),
    MA_SOUND_FLAG_STREAM,
    nullptr,
    nullptr,
    &this->impl_->music
  );
  if (result != MA_SUCCESS) {
    return hierro::IoError("AudioEngine: failed to load " + path.string());
  }
  this->impl_->music_initialized = true;
  this->impl_->music_paused = false;
  this->impl_->music_base_volume = std::clamp(volume, 0.f, 1.f);
  this->impl_->music_pitch = 1.f;
  ma_sound_set_looping(&this->impl_->music, loop ? MA_TRUE : MA_FALSE);
  ma_sound_set_pitch(&this->impl_->music, 1.f);
  ma_sound_set_volume(
    &this->impl_->music,
    this->impl_->sound_gain(AudioBus::Music, this->impl_->music_base_volume)
  );
  if (ma_sound_start(&this->impl_->music) != MA_SUCCESS) {
    ma_sound_uninit(&this->impl_->music);
    this->impl_->music_initialized = false;
    return hierro::DeviceError("AudioEngine::play_music: failed to start sound");
  }
  return hierro::Ok();
}

void AudioEngine::stop_music() {
  if (!this->impl_) {
    return;
  }
  std::lock_guard lock(this->impl_->music_mutex);
  this->impl_->stop_music_locked();
}

bool AudioEngine::music_playing() const {
  if (!this->impl_) {
    return false;
  }
  std::lock_guard lock(this->impl_->music_mutex);
  return this->impl_->music_initialized && !this->impl_->music_paused
    && ma_sound_is_playing(&this->impl_->music);
}

bool AudioEngine::music_paused() const {
  if (!this->impl_) {
    return false;
  }
  std::lock_guard lock(this->impl_->music_mutex);
  return this->impl_->music_paused;
}

double AudioEngine::music_cursor_seconds() const {
  if (!this->impl_) {
    return 0.0;
  }
  std::lock_guard lock(this->impl_->music_mutex);
  if (!this->impl_->music_initialized) {
    return 0.0;
  }
  float cursor = 0.f;
  if (ma_sound_get_cursor_in_seconds(&this->impl_->music, &cursor) != MA_SUCCESS) {
    return 0.0;
  }
  return static_cast<double>(cursor);
}

void AudioEngine::set_music_pitch(float pitch) {
  if (!this->impl_) {
    return;
  }
  std::lock_guard lock(this->impl_->music_mutex);
  this->impl_->music_pitch = std::clamp(pitch, 0.1f, 4.f);
  if (this->impl_->music_initialized) {
    ma_sound_set_pitch(&this->impl_->music, this->impl_->music_pitch);
  }
}

float AudioEngine::music_pitch() const {
  if (!this->impl_) {
    return 1.f;
  }
  std::lock_guard lock(this->impl_->music_mutex);
  return this->impl_->music_pitch;
}

void AudioEngine::set_music_paused(bool paused) {
  if (!this->impl_) {
    return;
  }
  std::lock_guard lock(this->impl_->music_mutex);
  if (!this->impl_->music_initialized) {
    this->impl_->music_paused = paused;
    return;
  }
  if (paused) {
    ma_sound_stop(&this->impl_->music);
  } else {
    ma_sound_start(&this->impl_->music);
  }
  this->impl_->music_paused = paused;
}

void AudioEngine::update() {
  if (!this->impl_) {
    return;
  }
  this->impl_->cleanup_finished_pcm();
  this->impl_->cleanup_finished_one_shots();
}

std::string_view AudioPlugin::name() const {
  return "audio";
}

hierro::Status AudioPlugin::build(App& app) {
  auto& world = app.world();
  auto& settings = world.ensure_resource<AudioSettings>();
  auto& engine = world.ensure_resource<AudioEngine>();
  world.ensure_resource<Assets<AudioClip>>();
  engine.set_master_volume(settings.master_volume);
  engine.set_muted(settings.muted);
  for (size_t i = 0; i < kAudioBusCount; ++i) {
    engine.set_bus_volume(static_cast<AudioBus>(i), settings.bus_volumes[i]);
  }
  app.add_system(Stage::Update, [](World& world) {
    if (auto* engine = world.try_resource<AudioEngine>(); engine) {
      engine->update();
    }
  });
  if (auto* server = world.try_resource<AssetServer>(); server) {
    server->register_loader<AudioClip>(
      { ".wav", ".mp3", ".ogg", ".flac" },
      [](const std::filesystem::path& path) -> AudioClip { return AudioClip { path }; }
    );
  }
  app.add_system(Stage::Startup, [](World& world) {
    register_debug_panel_if_present(world, "Audio", 220, false, [](World& w, DebugUi& ui) {
      auto* settings = w.try_resource<AudioSettings>();
      auto* engine = w.try_resource<AudioEngine>();
      if (!settings || !engine) {
        return;
      }
      ui.text(
        engine->device_ready() ? "Output device: ready" : "Output device: headless/no device"
      );
      float volume = settings->master_volume;
      if (ui.slider_float("Master Volume", volume, 0.f, 1.f)) {
        settings->master_volume = volume;
        engine->set_master_volume(volume);
      }
      const auto bus_slider = [&](std::string_view label, AudioBus bus) {
        const auto index = static_cast<size_t>(bus);
        float value = settings->bus_volumes[index];
        if (ui.slider_float(label, value, 0.f, 1.f)) {
          settings->bus_volumes[index] = value;
          engine->set_bus_volume(bus, value);
        }
      };
      bus_slider("Music Volume", AudioBus::Music);
      bus_slider("SFX Volume", AudioBus::Sfx);
      bus_slider("UI Volume", AudioBus::Ui);
      bool muted = settings->muted;
      if (ui.checkbox("Muted", muted)) {
        settings->muted = muted;
        engine->set_muted(muted);
      }
    });
  });
  return hierro::Ok();
}

} // namespace hierro
