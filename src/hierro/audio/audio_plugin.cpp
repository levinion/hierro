#include "hierro/audio/audio_plugin.hpp"
#include "hierro/core/app.hpp"
#include "hierro/core/asset_server.hpp"
#include "hierro/core/debug_panel.hpp"
#include "hierro/core/world.hpp"

#define MINIAUDIO_IMPLEMENTATION
#include <miniaudio.h>

#include <algorithm>
#include <utility>
#include <vector>

namespace hierro {

struct AudioEngine::Impl {
  struct PcmSound {
    ma_audio_buffer buffer {};
    ma_sound sound {};
    bool buffer_initialized = false;
    bool sound_initialized = false;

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
  bool engine_initialized = false;
  bool music_initialized = false;
  std::vector<std::unique_ptr<ma_sound>> one_shots;
  std::vector<std::unique_ptr<PcmSound>> pcm_sounds;
  float master_volume = 1.f;
  bool muted = false;

  void cleanup_finished_pcm() {
    for (auto it = this->pcm_sounds.begin(); it != this->pcm_sounds.end();) {
      if ((*it)->sound_initialized && !ma_sound_is_playing(&(*it)->sound)) {
        it = this->pcm_sounds.erase(it);
      } else {
        ++it;
      }
    }
  }

  void apply_volume() {
    if (this->engine_initialized) {
      ma_engine_set_volume(&this->engine, this->muted ? 0.f : this->master_volume);
    }
  }
};

AudioEngine::AudioEngine() : impl_(std::make_unique<Impl>()) {
  if (ma_engine_init(nullptr, &this->impl_->engine) == MA_SUCCESS) {
    this->impl_->engine_initialized = true;
    this->impl_->apply_volume();
  }
}

AudioEngine::~AudioEngine() {
  this->stop_music();
  this->impl_->pcm_sounds.clear();
  for (auto& sound : this->impl_->one_shots) {
    ma_sound_uninit(sound.get());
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

void AudioEngine::set_master_volume(float volume) {
  if (!this->impl_) {
    return;
  }
  this->impl_->master_volume = std::clamp(volume, 0.f, 1.f);
  this->impl_->apply_volume();
}

void AudioEngine::set_muted(bool muted) {
  if (!this->impl_) {
    return;
  }
  this->impl_->muted = muted;
  this->impl_->apply_volume();
}

hierro::Status
AudioEngine::play_one_shot(const std::filesystem::path& path, float volume, float pitch) {
  if (!this->impl_ || !this->impl_->engine_initialized) {
    return hierro::Ok();
  }
  if (path.empty()) {
    return hierro::InvalidArgument("AudioEngine::play_one_shot: empty path");
  }
  for (auto it = this->impl_->one_shots.begin(); it != this->impl_->one_shots.end();) {
    if (!ma_sound_is_playing(it->get())) {
      ma_sound_uninit(it->get());
      it = this->impl_->one_shots.erase(it);
    } else {
      ++it;
    }
  }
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
  ma_sound_set_volume(sound.get(), std::clamp(volume, 0.f, 1.f));
  ma_sound_set_pitch(sound.get(), std::max(pitch, 0.01f));
  ma_sound_start(sound.get());
  this->impl_->one_shots.push_back(std::move(sound));
  return hierro::Ok();
}

hierro::Status AudioEngine::play_pcm(
  std::span<const float> samples,
  uint32_t sample_rate,
  uint32_t channels,
  float volume
) {
  if (samples.empty()) {
    return hierro::InvalidArgument("AudioEngine::play_pcm: empty sample buffer");
  }
  if (sample_rate < 8000u || sample_rate > 384000u) {
    return hierro::InvalidArgument("AudioEngine::play_pcm: invalid sample rate");
  }
  if (channels == 0u || channels > 8u) {
    return hierro::InvalidArgument("AudioEngine::play_pcm: invalid channel count");
  }
  if (samples.size() % channels != 0u) {
    return hierro::InvalidArgument(
      "AudioEngine::play_pcm: interleaved sample count is not frame aligned"
    );
  }
  if (!this->impl_ || !this->impl_->engine_initialized) {
    return hierro::Ok();
  }
  this->impl_->cleanup_finished_pcm();

  auto pcm = std::make_unique<Impl::PcmSound>();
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
  ma_sound_set_volume(&pcm->sound, std::clamp(volume, 0.f, 1.f));
  if (ma_sound_start(&pcm->sound) != MA_SUCCESS) {
    return hierro::DeviceError("AudioEngine::play_pcm: failed to start sound");
  }
  this->impl_->pcm_sounds.push_back(std::move(pcm));
  return hierro::Ok();
}

hierro::Status AudioEngine::play_music(const std::filesystem::path& path, float volume, bool loop) {
  if (!this->impl_ || !this->impl_->engine_initialized) {
    return hierro::Ok();
  }
  if (path.empty()) {
    return hierro::InvalidArgument("AudioEngine::play_music: empty path");
  }
  this->stop_music();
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
  ma_sound_set_looping(&this->impl_->music, loop ? MA_TRUE : MA_FALSE);
  ma_sound_set_volume(&this->impl_->music, std::clamp(volume, 0.f, 1.f));
  ma_sound_start(&this->impl_->music);
  return hierro::Ok();
}

void AudioEngine::stop_music() {
  if (!this->impl_ || !this->impl_->music_initialized) {
    return;
  }
  ma_sound_stop(&this->impl_->music);
  ma_sound_uninit(&this->impl_->music);
  this->impl_->music_initialized = false;
}

bool AudioEngine::music_playing() const {
  return this->impl_ && this->impl_->music_initialized && ma_sound_is_playing(&this->impl_->music);
}

void AudioEngine::update() {
  if (this->impl_) {
    this->impl_->cleanup_finished_pcm();
  }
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
