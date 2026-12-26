#pragma once

#include <memory>
#include <string>
#include <cstdint>

enum class AudioBus : uint8_t {
    Environment = 0,
    Effects = 1,
    Music = 2
};

// Client-side audio facade. The implementation is intentionally hidden so
// miniaudio types do not leak into the rest of the engine.
class AudioSystem {
public:
    AudioSystem();
    ~AudioSystem();

    AudioSystem(const AudioSystem&) = delete;
    AudioSystem& operator=(const AudioSystem&) = delete;

    bool initialize();
    void shutdown();
    bool isReady() const;

    // Loads an OGG/Vorbis asset through VFS and starts playback.
    // Returns 0 on failure.
    uint64_t play(const std::string& assetPath, AudioBus bus,
                  float volume = 1.f, bool looping = false);
    // Spatial playback in world coordinates. Distances use engine world units.
    uint64_t play3D(const std::string& assetPath, AudioBus bus,
                    float x, float y, float z, float volume = 1.f,
                    bool looping = false, float minDistance = 1.f,
                    float maxDistance = 30.f, float rolloff = 1.f);
    void setPosition(uint64_t voiceId, float x, float y, float z);
    // Applies a per-voice room-reflection effect. Has no effect on non-spatial voices.
    void setSpatialReverb(uint64_t voiceId, float amount, float decay);
    void setSpatialReverbForAll(float amount, float decay);
    void setListener(float x, float y, float z,
                     float forwardX, float forwardY, float forwardZ,
                     float upX, float upY, float upZ);
    void stop(uint64_t voiceId);
    bool isPlaying(uint64_t voiceId) const;
    // Smoothly changes a voice's gain; optionally stops it after fading to zero.
    void fade(uint64_t voiceId, float targetVolume, float durationSeconds, bool stopAtEnd = false);
    void stopAll();

    void setMasterVolume(float volume);
    void setBusVolume(AudioBus bus, float volume);
    float masterVolume() const;
    float busVolume(AudioBus bus) const;

    // Shared 3-band master equalizer, in decibels (-12 dB to +12 dB).
    void setEqualizer(float lowDb, float midDb, float highDb);
    float equalizerLow() const;
    float equalizerMid() const;
    float equalizerHigh() const;

    // Reclaims finished one-shot voices. Safe to call once per frame.
    void update();

private:
    struct Impl;
    std::unique_ptr<Impl> impl;
};
