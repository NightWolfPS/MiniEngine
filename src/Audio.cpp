#include "Audio.hpp"

#include "Vfs.hpp"

#include <algorithm>
#include <cstdio>
#include <cmath>
#include <chrono>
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
        ma_delay_node acousticDelay{};
        bool decoderReady = false;
        bool soundReady = false;
        bool acousticDelayReady = false;
        bool spatial = false;
        float acousticWet = 0.f, acousticWetTarget = 0.f;
        float acousticDecay = 0.28f, acousticDecayTarget = 0.28f;
        float currentVolume = 1.f;
        float fadeStartVolume = 1.f;
        float fadeTargetVolume = 1.f;
        std::chrono::steady_clock::time_point fadeStarted{};
        float fadeDuration = 0.f;
        bool fading = false;
        bool stopAfterFade = false;

        ~Voice() {
            if (soundReady) ma_sound_uninit(&sound);
            if (acousticDelayReady) ma_delay_node_uninit(&acousticDelay, nullptr);
            if (decoderReady) ma_decoder_uninit(&decoder);
        }
    };

    ma_engine engine{};
    bool ready = false;
    ma_sound_group buses[3]{};
    bool busReady[3]{false, false, false};
    ma_loshelf_node eqLow{};
    ma_peak_node eqMid{};
    ma_hishelf_node eqHigh{};
    bool eqLowReady = false;
    bool eqMidReady = false;
    bool eqHighReady = false;
    float eqDb[3]{0.f, 0.f, 0.f};

    void shutdownEqualizer() {
        if (eqHighReady) { ma_hishelf_node_uninit(&eqHigh, nullptr); eqHighReady = false; }
        if (eqMidReady) { ma_peak_node_uninit(&eqMid, nullptr); eqMidReady = false; }
        if (eqLowReady) { ma_loshelf_node_uninit(&eqLow, nullptr); eqLowReady = false; }
    }

    bool initializeEqualizer() {
        ma_node_graph* graph = ma_engine_get_node_graph(&engine);
        const ma_uint32 channels = ma_engine_get_channels(&engine);
        const ma_uint32 sampleRate = ma_engine_get_sample_rate(&engine);

        auto lowConfig = ma_loshelf_node_config_init(channels, sampleRate, eqDb[0], 0.707, 120.0);
        ma_result result = ma_loshelf_node_init(graph, &lowConfig, nullptr, &eqLow);
        if (result != MA_SUCCESS) return false;
        eqLowReady = true;

        auto midConfig = ma_peak_node_config_init(channels, sampleRate, eqDb[1], 1.0, 1000.0);
        result = ma_peak_node_init(graph, &midConfig, nullptr, &eqMid);
        if (result != MA_SUCCESS) { shutdownEqualizer(); return false; }
        eqMidReady = true;

        auto highConfig = ma_hishelf_node_config_init(channels, sampleRate, eqDb[2], 0.707, 8000.0);
        result = ma_hishelf_node_init(graph, &highConfig, nullptr, &eqHigh);
        if (result != MA_SUCCESS) { shutdownEqualizer(); return false; }
        eqHighReady = true;

        result = ma_node_attach_output_bus(reinterpret_cast<ma_node*>(&eqLow), 0, reinterpret_cast<ma_node*>(&eqMid), 0);
        if (result == MA_SUCCESS) result = ma_node_attach_output_bus(reinterpret_cast<ma_node*>(&eqMid), 0, reinterpret_cast<ma_node*>(&eqHigh), 0);
        if (result == MA_SUCCESS) result = ma_node_attach_output_bus(reinterpret_cast<ma_node*>(&eqHigh), 0, ma_engine_get_endpoint(&engine), 0);
        for (size_t i = 0; result == MA_SUCCESS && i < 3; ++i)
            result = ma_node_attach_output_bus(reinterpret_cast<ma_node*>(&buses[i]), 0, reinterpret_cast<ma_node*>(&eqLow), 0);

        if (result != MA_SUCCESS) {
            std::fprintf(stderr, "[audio] Failed to connect master equalizer graph (%d).\n", (int)result);
            shutdownEqualizer();
            return false;
        }
        return true;
    }

    void applyEqualizer() {
        if (!eqLowReady || !eqMidReady || !eqHighReady) return;
        const ma_uint32 channels = ma_engine_get_channels(&engine);
        const ma_uint32 sampleRate = ma_engine_get_sample_rate(&engine);
        auto low = ma_loshelf_node_config_init(channels, sampleRate, eqDb[0], 0.707, 120.0);
        auto mid = ma_peak_node_config_init(channels, sampleRate, eqDb[1], 1.0, 1000.0);
        auto high = ma_hishelf_node_config_init(channels, sampleRate, eqDb[2], 0.707, 8000.0);
        ma_loshelf_node_reinit(&low.loshelf, &eqLow);
        ma_peak_node_reinit(&mid.peak, &eqMid);
        ma_hishelf_node_reinit(&high.hishelf, &eqHigh);
    }
    float master = 1.f;
    float volumes[3]{1.f, 1.f, 1.f};
    uint64_t nextVoiceId = 1;
    std::chrono::steady_clock::time_point lastUpdate = std::chrono::steady_clock::now();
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

    if (!impl->initializeEqualizer()) {
        for (size_t i = 0; i < 3; ++i) {
            if (impl->busReady[i]) { ma_sound_group_uninit(&impl->buses[i]); impl->busReady[i] = false; }
        }
        ma_engine_uninit(&impl->engine);
        return false;
    }

    ma_engine_set_volume(&impl->engine, impl->master);
    impl->ready = true;
    std::fprintf(stdout, "[audio] Audio engine initialized (48 kHz, stereo).\n");
    return true;
}

void AudioSystem::shutdown() {
    if (!impl || !impl->ready) return;

    impl->clearVoices();
    impl->shutdownEqualizer();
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
    voice->currentVolume = clampVolume(volume);
    ma_sound_set_volume(&voice->sound, voice->currentVolume);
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

uint64_t AudioSystem::play3D(const std::string& assetPath, AudioBus bus,
                              float x, float y, float z, float volume,
                              bool looping, float minDistance,
                              float maxDistance, float rolloff) {
    if (!isReady() || assetPath.empty()) return 0;
    if (!std::isfinite(x) || !std::isfinite(y) || !std::isfinite(z) ||
        !std::isfinite(minDistance) || !std::isfinite(maxDistance) ||
        !std::isfinite(rolloff) || maxDistance <= minDistance)
        return 0;

    minDistance = std::max(minDistance, 0.01f);
    maxDistance = std::max(maxDistance, minDistance + 0.01f);
    rolloff = std::clamp(rolloff, 0.f, 10.f);

    auto voice = std::make_unique<Impl::Voice>();
    std::string bytes;
    if (!vfs::read(assetPath, bytes) || bytes.empty()) {
        std::fprintf(stderr, "[audio] Cannot read spatial audio asset: %s\n", assetPath.c_str());
        return 0;
    }
    voice->encoded.assign(bytes.begin(), bytes.end());

    ma_decoder_config decoderConfig = ma_decoder_config_init(ma_format_f32, 0, 0);
    ma_result result = ma_decoder_init_memory(
        voice->encoded.data(), voice->encoded.size(), &decoderConfig, &voice->decoder);
    if (result != MA_SUCCESS) {
        std::fprintf(stderr, "[audio] Cannot decode spatial OGG/Vorbis asset '%s' (%d).\n",
                     assetPath.c_str(), (int)result);
        return 0;
    }
    voice->decoderReady = true;

    const size_t index = busIndex(bus);
    // Spatial voices have an individual reflection node; ordinary voices bypass it.
    result = ma_sound_init_from_data_source(
        &impl->engine, &voice->decoder, 0, nullptr, &voice->sound);
    if (result != MA_SUCCESS) {
        std::fprintf(stderr, "[audio] Cannot create spatial voice for '%s' (%d).\\n",
                     assetPath.c_str(), (int)result);
        return 0;
    }
    voice->soundReady = true;
    voice->spatial = true;

    const ma_uint32 sampleRate = ma_engine_get_sample_rate(&impl->engine);
    ma_delay_node_config delayConfig = ma_delay_node_config_init(
        2, sampleRate, (ma_uint32)(sampleRate * 0.047f), 0.28f);
    result = ma_delay_node_init(ma_engine_get_node_graph(&impl->engine),
                                &delayConfig, nullptr, &voice->acousticDelay);
    if (result == MA_SUCCESS) {
        voice->acousticDelayReady = true;
        ma_delay_node_set_wet(&voice->acousticDelay, 0.f);
        ma_delay_node_set_dry(&voice->acousticDelay, 1.f);
        result = ma_node_attach_output_bus(reinterpret_cast<ma_node*>(&voice->sound), 0,
            reinterpret_cast<ma_node*>(&voice->acousticDelay), 0);
        if (result == MA_SUCCESS)
            result = ma_node_attach_output_bus(reinterpret_cast<ma_node*>(&voice->acousticDelay), 0,
                reinterpret_cast<ma_node*>(&impl->buses[index]), 0);
        if (result != MA_SUCCESS) {
            std::fprintf(stderr, "[audio] Cannot connect spatial reflection node (%d); using dry route.\\n",
                         (int)result);
            ma_node_detach_output_bus(reinterpret_cast<ma_node*>(&voice->sound), 0);
            ma_delay_node_uninit(&voice->acousticDelay, nullptr);
            voice->acousticDelayReady = false;
            ma_node_attach_output_bus(reinterpret_cast<ma_node*>(&voice->sound), 0,
                reinterpret_cast<ma_node*>(&impl->buses[index]), 0);
        }
    } else {
        std::fprintf(stderr, "[audio] Cannot initialize spatial reflection node (%d); using dry route.\\n",
                     (int)result);
        ma_node_attach_output_bus(reinterpret_cast<ma_node*>(&voice->sound), 0,
            reinterpret_cast<ma_node*>(&impl->buses[index]), 0);
    }
    ma_sound_set_volume(&voice->sound, clampVolume(volume));
    ma_sound_set_looping(&voice->sound, looping ? MA_TRUE : MA_FALSE);
    ma_sound_set_position(&voice->sound, x, y, z);
    ma_sound_set_attenuation_model(&voice->sound, ma_attenuation_model_inverse);
    ma_sound_set_min_distance(&voice->sound, minDistance);
    ma_sound_set_max_distance(&voice->sound, maxDistance);
    ma_sound_set_rolloff(&voice->sound, rolloff);

    const uint64_t id = impl->nextVoiceId++;
    voice->id = id;
    result = ma_sound_start(&voice->sound);
    if (result != MA_SUCCESS) {
        std::fprintf(stderr, "[audio] Cannot start spatial sound '%s' (%d).\n",
                     assetPath.c_str(), (int)result);
        return 0;
    }

    impl->voices.emplace(id, std::move(voice));
    return id;
}

void AudioSystem::setPosition(uint64_t voiceId, float x, float y, float z) {
    if (!isReady() || !std::isfinite(x) || !std::isfinite(y) || !std::isfinite(z)) return;
    auto it = impl->voices.find(voiceId);
    if (it == impl->voices.end() || !it->second->spatial || !it->second->soundReady) return;
    ma_sound_set_position(&it->second->sound, x, y, z);
}

void AudioSystem::setSpatialReverb(uint64_t voiceId, float amount, float decay) {
    if (!isReady() || !std::isfinite(amount) || !std::isfinite(decay)) return;
    auto it = impl->voices.find(voiceId);
    if (it == impl->voices.end()) return;
    auto& voice = *it->second;
    if (!voice.spatial || !voice.acousticDelayReady) return;

    amount = std::clamp(amount, 0.f, 1.f);
    decay = std::clamp(decay, 0.f, 0.95f);
    voice.acousticWetTarget = amount;
    voice.acousticDecayTarget = decay;
}

void AudioSystem::setSpatialReverbForAll(float amount, float decay) {
    if (!isReady() || !std::isfinite(amount) || !std::isfinite(decay)) return;
    amount = std::clamp(amount, 0.f, 1.f);
    decay = std::clamp(decay, 0.f, 0.95f);
    for (auto& item : impl->voices) {
        auto& voice = *item.second;
        if (!voice.spatial || !voice.acousticDelayReady) continue;
        voice.acousticWetTarget = amount;
        voice.acousticDecayTarget = decay;
    }
}

void AudioSystem::setListener(float x, float y, float z,
                              float forwardX, float forwardY, float forwardZ,
                              float upX, float upY, float upZ) {
    if (!isReady()) return;
    const float values[] = {x, y, z, forwardX, forwardY, forwardZ, upX, upY, upZ};
    for (float value : values) if (!std::isfinite(value)) return;

    const float forwardLength = std::sqrt(forwardX * forwardX + forwardY * forwardY + forwardZ * forwardZ);
    const float upLength = std::sqrt(upX * upX + upY * upY + upZ * upZ);
    if (forwardLength < 0.0001f || upLength < 0.0001f) return;

    forwardX /= forwardLength; forwardY /= forwardLength; forwardZ /= forwardLength;
    upX /= upLength; upY /= upLength; upZ /= upLength;
    ma_engine_listener_set_position(&impl->engine, 0, x, y, z);
    ma_engine_listener_set_direction(&impl->engine, 0, forwardX, forwardY, forwardZ);
    ma_engine_listener_set_world_up(&impl->engine, 0, upX, upY, upZ);
}

void AudioSystem::stop(uint64_t voiceId) {
    auto it = impl->voices.find(voiceId);
    if (it == impl->voices.end()) return;
    if (it->second->soundReady) ma_sound_stop(&it->second->sound);
    impl->voices.erase(it);
}

bool AudioSystem::isPlaying(uint64_t voiceId) const {
    if (!impl || !impl->ready || voiceId == 0) return false;
    const auto it = impl->voices.find(voiceId);
    return it != impl->voices.end() && it->second->soundReady &&
           ma_sound_is_playing(&it->second->sound);
}

void AudioSystem::fade(uint64_t voiceId, float targetVolume, float durationSeconds, bool stopAtEnd) {
    if (!impl || !impl->ready) return;
    auto it = impl->voices.find(voiceId);
    if (it == impl->voices.end() || !it->second->soundReady) return;

    auto& voice = *it->second;
    targetVolume = clampVolume(targetVolume);
    durationSeconds = std::isfinite(durationSeconds) ? std::max(0.f, durationSeconds) : 0.f;
    const float currentVolume = voice.currentVolume;
    if (durationSeconds <= 0.f) {
        voice.currentVolume = targetVolume;
        ma_sound_set_volume(&voice.sound, targetVolume);
        voice.fading = false;
        if (stopAtEnd && targetVolume <= 0.f) {
            ma_sound_stop(&voice.sound);
            impl->voices.erase(it);
        }
        return;
    }

    voice.fadeStartVolume = currentVolume;
    voice.fadeTargetVolume = targetVolume;
    voice.fadeStarted = std::chrono::steady_clock::now();
    voice.fadeDuration = durationSeconds;
    voice.fading = true;
    voice.stopAfterFade = stopAtEnd && targetVolume <= 0.f;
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

void AudioSystem::setEqualizer(float lowDb, float midDb, float highDb) {
    auto sanitize = [](float value) {
        if (!std::isfinite(value)) return 0.f;
        return std::clamp(value, -12.f, 12.f);
    };
    impl->eqDb[0] = sanitize(lowDb);
    impl->eqDb[1] = sanitize(midDb);
    impl->eqDb[2] = sanitize(highDb);
    if (impl->ready) impl->applyEqualizer();
}

float AudioSystem::equalizerLow() const { return impl->eqDb[0]; }
float AudioSystem::equalizerMid() const { return impl->eqDb[1]; }
float AudioSystem::equalizerHigh() const { return impl->eqDb[2]; }

void AudioSystem::update() {
    if (!isReady()) return;
    const auto now = std::chrono::steady_clock::now();
    const float updateDt = std::clamp(std::chrono::duration<float>(now - impl->lastUpdate).count(), 0.f, 0.1f);
    impl->lastUpdate = now;
    const float acousticBlend = 1.f - std::exp(-updateDt * 7.f);
    for (auto it = impl->voices.begin(); it != impl->voices.end();) {
        auto& voice = *it->second;
        if (!voice.soundReady || !ma_sound_is_playing(&voice.sound)) {
            it = impl->voices.erase(it);
            continue;
        }
        if (voice.spatial && voice.acousticDelayReady) {
            voice.acousticWet += (voice.acousticWetTarget - voice.acousticWet) * acousticBlend;
            voice.acousticDecay += (voice.acousticDecayTarget - voice.acousticDecay) * acousticBlend;
            ma_delay_node_set_wet(&voice.acousticDelay, voice.acousticWet);
            ma_delay_node_set_dry(&voice.acousticDelay, 1.f - voice.acousticWet * 0.55f);
            ma_delay_node_set_decay(&voice.acousticDelay, voice.acousticDecay);
        }
        if (voice.fading) {
            const float elapsed = std::chrono::duration<float>(now - voice.fadeStarted).count();
            const float t = voice.fadeDuration > 0.f
                ? std::clamp(elapsed / voice.fadeDuration, 0.f, 1.f) : 1.f;
            const float volume = voice.fadeStartVolume +
                (voice.fadeTargetVolume - voice.fadeStartVolume) * t;
            voice.currentVolume = volume;
            ma_sound_set_volume(&voice.sound, volume);
            if (t >= 1.f) {
                voice.fading = false;
                if (voice.stopAfterFade) {
                    ma_sound_stop(&voice.sound);
                    it = impl->voices.erase(it);
                    continue;
                }
            }
        }
        ++it;
    }
}
