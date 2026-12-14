#pragma once

#include <glm/vec3.hpp>
#include <array>
#include <cstdint>
#include <mutex>
#include <string>
#include <vector>

struct SDL_AudioStream;

namespace fps::core {
class EventBus;
}

namespace fps::audio {

enum class SoundId : uint8_t {
    ShotPistol = 0,
    ShotRifle,
    ShotSniper,
    ShotEnemy,
    Reload,
    HitBody,
    HitHeadshot,
    KillConfirm,
    PlayerHurt,
    Explosion,
    Pickup,
    MeleeSwing,
    Footstep,
    Count
};

class AudioSystem {
public:
    AudioSystem() = default;
    ~AudioSystem();

    AudioSystem(const AudioSystem&) = delete;
    AudioSystem& operator=(const AudioSystem&) = delete;

    bool Initialize();
    void Shutdown();

    void BindEvents(core::EventBus& bus);
    void SetListener(const glm::vec3& position, const glm::vec3& right);

    // Loads a custom .wav file (auto-converted to 48kHz mono float32) to override a procedural sound
    bool LoadWavClip(SoundId id, const std::string& wavPath);

    void Play2D(SoundId id, float volume = 0.8f, float pitchVariance = 0.05f);
    void PlaySpatial(SoundId id, const glm::vec3& worldPos, float volume = 0.9f, float pitchVariance = 0.06f, float maxDist = 40.0f);

    [[nodiscard]] size_t GetActiveVoiceCount() const {
        size_t count = 0;
        for (const Voice& v : m_voices) {
            if (v.active) ++count;
        }
        return count;
    }
    [[nodiscard]] static constexpr size_t GetMaxVoices() { return kMaxVoices; }

private:
    struct Voice {
        bool active = false;
        SoundId sound = SoundId::ShotRifle;
        float cursor = 0.0f;
        float pitchRatio = 1.0f;
        float gainLeft = 1.0f;
        float gainRight = 1.0f;
    };

    void SynthesizeSounds();
    void MixAudio(float* outStereo, int numFrames);
    float NextRandom(float minVal, float maxVal);

    static void AudioCallback(void* userdata, SDL_AudioStream* stream, int additionalAmount, int totalAmount);

    static constexpr int kSampleRate = 48000;
    static constexpr size_t kMaxVoices = 24;

    SDL_AudioStream* m_stream = nullptr;
    std::array<std::vector<float>, static_cast<size_t>(SoundId::Count)> m_clips;
    std::array<Voice, kMaxVoices> m_voices{};
    std::mutex m_voiceMutex;

    glm::vec3 m_listenerPos{0.0f};
    glm::vec3 m_listenerRight{1.0f, 0.0f, 0.0f};
    uint32_t m_rngState = 0x9E3779B9u;
    bool m_initialized = false;
};

} // namespace fps::audio
