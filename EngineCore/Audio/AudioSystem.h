#pragma once

#include <glm/vec3.hpp>
#include <array>
#include <cstdint>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

struct SDL_AudioSpec;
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
    ShotSuppressed,
    BulletWhiz,
    Reload,
    ReloadMagOut,
    ReloadMagIn,
    ReloadCharge,
    HitBody,
    HitHeadshot,
    KillConfirm,
    PlayerHurt,
    Explosion,
    Pickup,
    MeleeSwing,
    MeleeImpact,
    Footstep,
    DryFire,
    Equip,
    ImpactConcrete,
    ImpactMetal,
    ImpactWood,
    MenuMusic,
    BattleAmbiance,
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
    void SetAssetsRoot(const std::string& assetsRoot);
    void SetMasterVolume(float volume);
    [[nodiscard]] float GetMasterVolume() const { return m_masterVolume; }

    // Loads a custom .wav, .ogg, or (on Windows) .mp3 file (auto-converted to 48kHz mono float32)
    bool LoadAudioClip(SoundId id, const std::string& path);
    bool LoadWavClip(SoundId id, const std::string& wavPath);

    void Play2D(SoundId id, float volume = 0.8f, float pitchVariance = 0.05f, float delaySec = 0.0f);
    void PlayCustom2D(const std::string& path, SoundId fallbackId, float volume = 0.8f, float pitchVariance = 0.05f, float delaySec = 0.0f);
    void PlaySpatial(SoundId id, const glm::vec3& worldPos, float volume = 0.9f, float pitchVariance = 0.06f, float maxDist = 40.0f);
    void PlayHurtPain2D(float volume = 0.80f, float delaySec = 0.0f);
    void PlayHurtPainSpatial(const glm::vec3& worldPos, float volume = 0.95f, float maxDist = 45.0f);
    void PlayLoopingMusic(SoundId id, float volume = 0.38f);
    void StopMusic();
    [[nodiscard]] bool IsMusicPlaying() const;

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
        bool looping = false;
        bool isMusic = false;
        SoundId sound = SoundId::ShotRifle;
        int customClipIndex = -1;
        float cursor = 0.0f;
        float pitchRatio = 1.0f;
        float gainLeft = 1.0f;
        float gainRight = 1.0f;
    };

    void SynthesizeSounds();
    void LoadDefaultAssetSounds();
    int GetOrLoadCustomClip(const std::string& path);
    bool DecodeAudioFileToMonoFloat(const std::string& path, std::vector<float>& outSamples);
    bool CommitConvertedSamples(SoundId id, const SDL_AudioSpec& srcSpec, const uint8_t* srcData, int srcLen, const std::string& debugPath);
    void MixAudio(float* outStereo, int numFrames);
    float NextRandom(float minVal, float maxVal);

    static void AudioCallback(void* userdata, SDL_AudioStream* stream, int additionalAmount, int totalAmount);

    static constexpr int kSampleRate = 48000;
    static constexpr size_t kMaxVoices = 24;

    std::string m_assetsRoot = "Assets";
    SDL_AudioStream* m_stream = nullptr;
    std::array<std::vector<float>, static_cast<size_t>(SoundId::Count)> m_clips;
    std::vector<std::vector<float>> m_customClips;
    std::unordered_map<std::string, int> m_customClipIndex;
    std::vector<int> m_hurtPainClipIndices;
    std::array<Voice, kMaxVoices> m_voices{};
    mutable std::mutex m_voiceMutex;

    glm::vec3 m_listenerPos{0.0f};
    glm::vec3 m_listenerRight{1.0f, 0.0f, 0.0f};
    uint32_t m_rngState = 0x9E3779B9u;
    float m_masterVolume = 1.0f;
    bool m_initialized = false;
};

} // namespace fps::audio
