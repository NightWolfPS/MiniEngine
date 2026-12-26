#include "Audio.hpp"

#include "Vfs.hpp"

#include <algorithm>
#include <cstdio>
#include <cmath>
#include <unordered_map>
#include <vector>

#define STB_VORBIS_HEADER_ONLY
#include <stb_vorbis.c>
#define MINIAUDIO_IMPLEMENTATION
#include <miniaudio.h>
#undef STB_VORBIS_HEADER_ONLY
#include <stb_vorbis.c>

namespace {
static float clampVolume(float value) {
    if (!std::isfinite(value)) return 1.f;
    return std::clamp(value, 0.f, 1.f);
}

static size_t busIndex(AudioBus bus) {
    switch (bus) {
    case AudioBus::Environment: return 0;
    case AudioBus::Effects: return 1;
    case AudioBus::Music: return 2;
    }
    return 1;
}
}

struct AudioSystem::Impl {
    struct Voice {
        uint64_t id = 0;
        std::vector<unsigned char> encoded;
        ma_decoder decoder{};
        ma_sound sound{};
        bool decoderReady = false;
        bool soundReady = false;

        ~Voice() {
            if (soundReady) ma_sound_uninit(&sound);
            if (decoderReady) ma_decoder_uninit(&decoder);
        }
    };

    ma_engine engine{};
    bool ready = false;
    ma_sound_group buses[3]{};
    bool busReady[3]{false, false, false};
    float master = 1.f;
    float volumes[3]{1.f, 1.f, 1.f};
    uint64_t nextVoiceId = 1;
    std::unordered_map<uint64_t, std::unique_ptr<Voice>> voices;

    void clearVoices() {
        voices.clear();
    }
};

AudioSystem::AudioSystem() : impl(std::make_unique<Impl>()) {}
AudioSystem::~AudioSystem() { shutdown(); }

bool AudioSystem::initialize() {
    if (impl->ready) return true;

    ma_engine_config config = ma_engine_config_init();
    config.channels = 2;
    config.sampleRate = 48000;
    const ma_result result = ma_engine_init(&config, &impl->engine);
    if (result != MA_SUCCESS) {
        std::fprintf(stderr, "[audio] Failed to initialize audio engine (%d).\n", (int)result);
        return false;
    }

    for (size_t i = 0; i < 3; ++i) {
        const ma_result busResult = ma_sound_group_init(
            &impl->engine, 0, nullptr, &impl->buses[i]);
        if (busResult != MA_SUCCESS) {
            std::fprintf(stderr, "[audio] Failed to initialize mixer bus %zu (%d).\n",
                         i, (int)busResult);
            for (size_t j = 0; j < i; ++j) {
                ma_sound_group_uninit(&impl->buses[j]);
                impl->busReady[j] = false;
            }
            ma_engine_uninit(&impl->engine);
            return false;
        }
        impl->busReady[i] = true;
        ma_sound_group_set_volume(&impl->buses[i], impl->volumes[i]);
    }

    ma_engine_set_volume(&impl->engine, impl->master);
    impl->ready = true;
    std::fprintf(stdout, "[audio] Audio engine initialized (48 kHz, stereo).\n");
    return true;
}

void AudioSystem::shutdown() {
    if (!impl || !impl->ready) return;

    impl->clearVoices();
    for (size_t i = 0; i < 3; ++i) {
        if (impl->busReady[i]) {
            ma_sound_group_uninit(&impl->buses[i]);
            impl->busReady[i] = false;
        }
    }
    ma_engine_uninit(&impl->engine);
    impl->ready = false;
}

bool AudioSystem::isReady() const {
    return impl && impl->ready;
}

uint64_t AudioSystem::play(const std::string& assetPath, AudioBus bus,
                           float volume, bool looping) {
    if (!isReady() || assetPath.empty()) return 0;

    auto voice = std::make_unique<Impl::Voice>();
    std::string bytes;
    if (!vfs::read(assetPath, bytes) || bytes.empty()) {
        std::fprintf(stderr, "[audio] Cannot read audio asset: %s\n", assetPath.c_str());
        return 0;
    }
    voice->encoded.assign(bytes.begin(), bytes.end());

    ma_decoder_config decoderConfig = ma_decoder_config_init(
        ma_format_f32, 0, 0);
    ma_result result = ma_decoder_init_memory(
        voice->encoded.data(), voice->encoded.size(),
        &decoderConfig, &voice->decoder);
    if (result != MA_SUCCESS) {
        std::fprintf(stderr, "[audio] Cannot decode OGG/Vorbis asset '%s' (%d).\n",
                     assetPath.c_str(), (int)result);
        return 0;
    }
    voice->decoderReady = true;

    const size_t index = busIndex(bus);
    result = ma_sound_init_from_data_source(
        &impl->engine, &voice->decoder, MA_SOUND_FLAG_NO_SPATIALIZATION,
        &impl->buses[index], &voice->sound);
    if (result != MA_SUCCESS) {
        std::fprintf(stderr, "[audio] Cannot create voice for '%s' (%d).\n",
                     assetPath.c_str(), (int)result);
        return 0;
    }
    voice->soundReady = true;
    ma_sound_set_volume(&voice->sound, clampVolume(volume));
    ma_sound_set_looping(&voice->sound, looping ? MA_TRUE : MA_FALSE);

    const uint64_t id = impl->nextVoiceId++;
    voice->id = id;
    result = ma_sound_start(&voice->sound);
    if (result != MA_SUCCESS) {
        std::fprintf(stderr, "[audio] Cannot start '%s' (%d).\n",
                     assetPath.c_str(), (int)result);
        return 0;
    }

    impl->voices.emplace(id, std::move(voice));
    return id;
}

void AudioSystem::stop(uint64_t voiceId) {
    auto it = impl->voices.find(voiceId);
    if (it == impl->voices.end()) return;
    if (it->second->soundReady) ma_sound_stop(&it->second->sound);
    impl->voices.erase(it);
}

void AudioSystem::stopAll() {
    if (impl) impl->clearVoices();
}

void AudioSystem::setMasterVolume(float volume) {
    impl->master = clampVolume(volume);
    if (impl->ready) ma_engine_set_volume(&impl->engine, impl->master);
}

void AudioSystem::setBusVolume(AudioBus bus, float volume) {
    const size_t index = busIndex(bus);
    impl->volumes[index] = clampVolume(volume);
    if (impl->ready && impl->busReady[index])
        ma_sound_group_set_volume(&impl->buses[index], impl->volumes[index]);
}

float AudioSystem::masterVolume() const { return impl->master; }

float AudioSystem::busVolume(AudioBus bus) const {
    return impl->volumes[busIndex(bus)];
}

void AudioSystem::update() {
    if (!isReady()) return;
    for (auto it = impl->voices.begin(); it != impl->voices.end();) {
        const auto& voice = it->second;
        if (!voice->soundReady || !ma_sound_is_playing(&voice->sound))
            it = impl->voices.erase(it);
        else
            ++it;
    }
}
