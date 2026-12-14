#include "Audio/AudioSystem.h"
#include "Core/EventBus.h"
#include "Core/Events.h"
#include "Core/Log.h"

#include <SDL3/SDL_audio.h>
#include <glm/geometric.hpp>
#include <algorithm>
#include <cmath>

namespace fps::audio {

namespace {
constexpr float kTwoPi = 6.28318530718f;
}

AudioSystem::~AudioSystem() {
    Shutdown();
}

float AudioSystem::NextRandom(float minVal, float maxVal) {
    uint32_t x = m_rngState;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    m_rngState = x;
    const float u = static_cast<float>(x & 0x00FFFFFFu) / static_cast<float>(0x01000000u);
    return minVal + (maxVal - minVal) * u;
}

void AudioSystem::SynthesizeSounds() {
    uint32_t noiseState = 0x2468ACE1u;
    auto whiteNoise = [&]() -> float {
        noiseState ^= noiseState << 13;
        noiseState ^= noiseState >> 17;
        noiseState ^= noiseState << 5;
        return (static_cast<float>(noiseState & 0xFFFFu) / 32768.0f) - 1.0f;
    };

    auto makeClip = [&](SoundId id, float durationSec, auto&& sampleFn) {
        const size_t count = static_cast<size_t>(durationSec * static_cast<float>(kSampleRate));
        auto& buf = m_clips[static_cast<size_t>(id)];
        buf.resize(count);
        for (size_t i = 0; i < count; ++i) {
            const float t = static_cast<float>(i) / static_cast<float>(kSampleRate);
            buf[i] = std::clamp(sampleFn(t, durationSec), -1.0f, 1.0f);
        }
    };

    // Pistol: sharp crack + quick punch
    makeClip(SoundId::ShotPistol, 0.14f, [&](float t, float) {
        const float punch = std::sin(kTwoPi * (210.0f * std::exp(-t * 28.0f)) * t) * std::exp(-t * 32.0f);
        const float crack = whiteNoise() * std::exp(-t * 42.0f);
        return (punch * 0.65f + crack * 0.55f) * 0.85f;
    });

    // Rifle: heavier transient + resonant body
    makeClip(SoundId::ShotRifle, 0.18f, [&](float t, float) {
        const float body = std::sin(kTwoPi * (145.0f * std::exp(-t * 20.0f)) * t) * std::exp(-t * 24.0f);
        const float crack = whiteNoise() * std::exp(-t * 30.0f);
        return (body * 0.7f + crack * 0.65f) * 0.9f;
    });

    // Sniper: deep cannon thump + long tail
    makeClip(SoundId::ShotSniper, 0.36f, [&](float t, float) {
        const float boom = std::sin(kTwoPi * (95.0f * std::exp(-t * 10.0f)) * t) * std::exp(-t * 11.0f);
        const float tail = whiteNoise() * std::exp(-t * 14.0f);
        return (boom * 0.85f + tail * 0.7f) * 0.95f;
    });

    // Enemy shot: distinct mid-band snap
    makeClip(SoundId::ShotEnemy, 0.16f, [&](float t, float) {
        const float tone = std::sin(kTwoPi * (320.0f * std::exp(-t * 18.0f)) * t) * std::exp(-t * 26.0f);
        const float noise = whiteNoise() * std::exp(-t * 34.0f);
        return (tone * 0.55f + noise * 0.5f) * 0.8f;
    });

    // Reload: metallic double click
    makeClip(SoundId::Reload, 0.22f, [&](float t, float) {
        const float c1 = (t < 0.04f) ? std::sin(kTwoPi * 920.0f * t) * std::exp(-t * 95.0f) : 0.0f;
        const float t2 = t - 0.11f;
        const float c2 = (t2 > 0.0f && t2 < 0.05f) ? std::sin(kTwoPi * 1240.0f * t2) * std::exp(-t2 * 85.0f) : 0.0f;
        return (c1 + c2) * 0.65f;
    });

    // Body hitmarker: crisp tick
    makeClip(SoundId::HitBody, 0.055f, [&](float t, float) {
        return std::sin(kTwoPi * 1350.0f * t) * std::exp(-t * 70.0f) * 0.65f;
    });

    // Headshot hitmarker: bright metallic dink
    makeClip(SoundId::HitHeadshot, 0.11f, [&](float t, float) {
        const float ping = std::sin(kTwoPi * 2450.0f * t) * 0.6f + std::sin(kTwoPi * 3680.0f * t) * 0.4f;
        return ping * std::exp(-t * 38.0f) * 0.85f;
    });

    // Kill confirm: ascending two-tone chime
    makeClip(SoundId::KillConfirm, 0.18f, [&](float t, float) {
        const float freq = (t < 0.07f) ? 880.0f : 1320.0f;
        return std::sin(kTwoPi * freq * t) * std::exp(-t * 18.0f) * 0.6f;
    });

    // Player hurt: low thud
    makeClip(SoundId::PlayerHurt, 0.16f, [&](float t, float) {
        const float thud = std::sin(kTwoPi * 82.0f * t) * std::exp(-t * 20.0f);
        const float grit = whiteNoise() * std::exp(-t * 36.0f) * 0.25f;
        return (thud * 0.8f + grit) * 0.75f;
    });

    // Explosion: deep sub-bass boom + crackling blast tail
    makeClip(SoundId::Explosion, 0.65f, [&](float t, float) {
        const float sub = std::sin(kTwoPi * (68.0f * std::exp(-t * 4.5f)) * t) * std::exp(-t * 4.8f);
        const float blast = whiteNoise() * std::exp(-t * 6.5f);
        return (sub * 0.9f + blast * 0.75f) * 0.95f;
    });

    // Pickup: bright ascending triad chime
    makeClip(SoundId::Pickup, 0.20f, [&](float t, float) {
        const float freq = (t < 0.065f) ? 660.0f : (t < 0.13f ? 880.0f : 1175.0f);
        return std::sin(kTwoPi * freq * t) * std::exp(-t * 14.0f) * 0.6f;
    });

    // Melee swing: quick filtered whoosh
    makeClip(SoundId::MeleeSwing, 0.14f, [&](float t, float) {
        const float env = std::sin((t / 0.14f) * 3.14159265f);
        return whiteNoise() * env * 0.45f;
    });

    // Footstep: soft low tap
    makeClip(SoundId::Footstep, 0.06f, [&](float t, float) {
        const float tap = std::sin(kTwoPi * 115.0f * t) * std::exp(-t * 65.0f);
        const float scuff = whiteNoise() * std::exp(-t * 85.0f) * 0.22f;
        return (tap * 0.6f + scuff) * 0.55f;
    });
}

bool AudioSystem::LoadWavClip(SoundId id, const std::string& wavPath) {
    SDL_AudioSpec srcSpec{};
    Uint8* wavBuf = nullptr;
    Uint32 wavLen = 0;
    if (!SDL_LoadWAV(wavPath.c_str(), &srcSpec, &wavBuf, &wavLen)) {
        return false;
    }

    SDL_AudioSpec dstSpec{};
    dstSpec.format = SDL_AUDIO_F32;
    dstSpec.channels = 1;
    dstSpec.freq = kSampleRate;

    Uint8* dstBuf = nullptr;
    int dstLen = 0;
    const bool ok = SDL_ConvertAudioSamples(&srcSpec, wavBuf, static_cast<int>(wavLen), &dstSpec, &dstBuf, &dstLen);
    SDL_free(wavBuf);
    if (!ok || !dstBuf || dstLen <= 0) {
        if (dstBuf) SDL_free(dstBuf);
        return false;
    }

    const size_t sampleCount = static_cast<size_t>(dstLen) / sizeof(float);
    const float* samples = reinterpret_cast<const float*>(dstBuf);
    {
        std::lock_guard<std::mutex> lock(m_voiceMutex);
        auto& clip = m_clips[static_cast<size_t>(id)];
        clip.assign(samples, samples + sampleCount);
    }
    SDL_free(dstBuf);
    FPS_LOG_INFO("Loaded custom WAV clip (%zu samples): %s", sampleCount, wavPath.c_str());
    return true;
}

bool AudioSystem::Initialize() {
    if (m_initialized) {
        return true;
    }

    SynthesizeSounds();

    SDL_AudioSpec spec{};
    spec.format = SDL_AUDIO_F32;
    spec.channels = 2;
    spec.freq = kSampleRate;

    m_stream = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec, AudioCallback, this);
    if (!m_stream) {
        FPS_LOG_WARN("SDL_OpenAudioDeviceStream failed (continuing silent): %s", SDL_GetError());
        return false;
    }

    SDL_ResumeAudioStreamDevice(m_stream);
    m_initialized = true;
    FPS_LOG_INFO("Spatial AudioSystem initialized (%d Hz stereo, %zu voices)", kSampleRate, kMaxVoices);
    return true;
}

void AudioSystem::Shutdown() {
    if (m_stream) {
        SDL_DestroyAudioStream(m_stream);
        m_stream = nullptr;
    }
    m_initialized = false;
}

void AudioSystem::BindEvents(core::EventBus& bus) {
    bus.Subscribe<core::WeaponFiredEvent>([this](const core::WeaponFiredEvent& e) {
        SoundId snd = SoundId::ShotRifle;
        switch (e.soundKind) {
            case core::WeaponSoundKind::Pistol: snd = SoundId::ShotPistol; break;
            case core::WeaponSoundKind::Rifle:  snd = SoundId::ShotRifle; break;
            case core::WeaponSoundKind::Sniper: snd = SoundId::ShotSniper; break;
            case core::WeaponSoundKind::Enemy:  snd = SoundId::ShotEnemy; break;
        }
        if (e.isPlayer) {
            Play2D(snd, 0.65f, 0.06f);
        } else {
            PlaySpatial(snd, e.origin, 0.85f, 0.08f, 35.0f);
        }
    });

    bus.Subscribe<core::WeaponReloadedEvent>([this](const core::WeaponReloadedEvent&) {
        Play2D(SoundId::Reload, 0.6f, 0.04f);
    });

    bus.Subscribe<core::HitConfirmedEvent>([this](const core::HitConfirmedEvent& e) {
        if (!e.isHitbox) return;
        if (e.isHeadshot) {
            Play2D(SoundId::HitHeadshot, 0.75f, 0.04f);
        } else {
            Play2D(SoundId::HitBody, 0.65f, 0.06f);
        }
    });

    bus.Subscribe<core::EntityDamagedEvent>([this](const core::EntityDamagedEvent& e) {
        if (e.isPlayer) {
            Play2D(SoundId::PlayerHurt, 0.7f, 0.07f);
        }
    });

    bus.Subscribe<core::EntityKilledEvent>([this](const core::EntityKilledEvent& e) {
        if (!e.isPlayer) {
            Play2D(SoundId::KillConfirm, 0.7f, 0.03f);
        }
    });
}

void AudioSystem::SetListener(const glm::vec3& position, const glm::vec3& right) {
    std::lock_guard<std::mutex> lock(m_voiceMutex);
    m_listenerPos = position;
    m_listenerRight = glm::normalize(right);
}

void AudioSystem::Play2D(SoundId id, float volume, float pitchVariance) {
    if (!m_initialized) return;

    const float pitch = 1.0f + NextRandom(-pitchVariance, pitchVariance);
    std::lock_guard<std::mutex> lock(m_voiceMutex);
    for (Voice& v : m_voices) {
        if (!v.active) {
            v.active = true;
            v.sound = id;
            v.cursor = 0.0f;
            v.pitchRatio = std::clamp(pitch, 0.5f, 2.0f);
            v.gainLeft = volume;
            v.gainRight = volume;
            return;
        }
    }
}

void AudioSystem::PlaySpatial(SoundId id, const glm::vec3& worldPos, float volume, float pitchVariance, float maxDist) {
    if (!m_initialized) return;

    const float pitch = 1.0f + NextRandom(-pitchVariance, pitchVariance);
    std::lock_guard<std::mutex> lock(m_voiceMutex);

    const glm::vec3 delta = worldPos - m_listenerPos;
    const float dist = glm::length(delta);
    if (dist >= maxDist) {
        return;
    }

    const float atten = std::clamp(1.0f - (dist / maxDist), 0.0f, 1.0f);
    const float smoothAtten = atten * atten * volume;

    float pan = 0.0f;
    if (dist > 0.05f) {
        pan = std::clamp(glm::dot(delta / dist, m_listenerRight), -1.0f, 1.0f);
    }

    const float leftGain = smoothAtten * std::sqrt(0.5f * (1.0f - pan));
    const float rightGain = smoothAtten * std::sqrt(0.5f * (1.0f + pan));

    for (Voice& v : m_voices) {
        if (!v.active) {
            v.active = true;
            v.sound = id;
            v.cursor = 0.0f;
            v.pitchRatio = std::clamp(pitch, 0.5f, 2.0f);
            v.gainLeft = leftGain;
            v.gainRight = rightGain;
            return;
        }
    }
}

void AudioSystem::MixAudio(float* outStereo, int numFrames) {
    std::fill(outStereo, outStereo + numFrames * 2, 0.0f);

    std::lock_guard<std::mutex> lock(m_voiceMutex);
    for (Voice& v : m_voices) {
        if (!v.active) continue;
        const auto& clip = m_clips[static_cast<size_t>(v.sound)];
        if (clip.empty()) {
            v.active = false;
            continue;
        }
        const float maxIdx = static_cast<float>(clip.size() - 1);

        for (int i = 0; i < numFrames; ++i) {
            if (v.cursor >= maxIdx) {
                v.active = false;
                break;
            }
            const size_t idx0 = static_cast<size_t>(v.cursor);
            const size_t idx1 = std::min(idx0 + 1, clip.size() - 1);
            const float frac = v.cursor - static_cast<float>(idx0);
            const float sample = clip[idx0] * (1.0f - frac) + clip[idx1] * frac;

            outStereo[i * 2 + 0] += sample * v.gainLeft;
            outStereo[i * 2 + 1] += sample * v.gainRight;
            v.cursor += v.pitchRatio;
        }
    }

    for (int i = 0; i < numFrames * 2; ++i) {
        outStereo[i] = std::clamp(outStereo[i], -0.95f, 0.95f);
    }
}

void AudioSystem::AudioCallback(void* userdata, SDL_AudioStream* stream, int additionalAmount, int totalAmount) {
    (void)totalAmount;
    if (additionalAmount <= 0 || !userdata) return;

    auto* self = static_cast<AudioSystem*>(userdata);
    constexpr int kChunkFrames = 256;
    float mixBuf[kChunkFrames * 2];

    int bytesRemaining = additionalAmount;
    while (bytesRemaining > 0) {
        const int frames = std::min(kChunkFrames, bytesRemaining / static_cast<int>(sizeof(float) * 2));
        if (frames <= 0) break;
        self->MixAudio(mixBuf, frames);
        SDL_PutAudioStreamData(stream, mixBuf, frames * static_cast<int>(sizeof(float) * 2));
        bytesRemaining -= frames * static_cast<int>(sizeof(float) * 2);
    }
}

} // namespace fps::audio
