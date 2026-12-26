#include "Audio/AudioSystem.h"
#include "Core/EventBus.h"
#include "Core/Events.h"
#include "Core/Log.h"

#include <SDL3/SDL_audio.h>
#include <SDL3/SDL_iostream.h>
#include <glm/geometric.hpp>
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <cstring>

#if defined(_MSC_VER)
#pragma warning(push)
#pragma warning(disable : 4244 4245 4456 4457 4459 4701 4703)
#endif
#include "stb_vorbis.c"
#if defined(_MSC_VER)
#pragma warning(pop)
#endif
#ifdef L
#undef L
#endif
#ifdef C
#undef C
#endif
#ifdef R
#undef R
#endif

#if defined(FPS_PLATFORM_WINDOWS)
#include <windows.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <mferror.h>
#endif

namespace fps::audio {

namespace {
constexpr float kTwoPi = 6.28318530718f;

std::string ToLowerExt(const std::string& path) {
    const size_t dot = path.find_last_of('.');
    if (dot == std::string::npos) return {};
    std::string ext = path.substr(dot);
    for (char& ch : ext) {
        ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    }
    return ext;
}

#if defined(FPS_PLATFORM_WINDOWS)
bool DecodeAudioWithMediaFoundation(const std::string& path,
                                    std::vector<int16_t>& outPcm,
                                    int& outChannels,
                                    int& outSampleRate) {
    outPcm.clear();
    outChannels = 0;
    outSampleRate = 0;

    const int wlen = MultiByteToWideChar(CP_UTF8, 0, path.c_str(), -1, nullptr, 0);
    if (wlen <= 1) return false;
    std::wstring wpath(static_cast<size_t>(wlen - 1), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, path.c_str(), -1, wpath.data(), wlen);

    const HRESULT hrCom = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    const bool didInitCom = SUCCEEDED(hrCom);
    const HRESULT hrMf = MFStartup(MF_VERSION, MFSTARTUP_LITE);
    if (FAILED(hrMf)) {
        if (didInitCom) CoUninitialize();
        return false;
    }

    bool ok = false;
    IMFSourceReader* reader = nullptr;
    if (SUCCEEDED(MFCreateSourceReaderFromURL(wpath.c_str(), nullptr, &reader)) && reader) {
        reader->SetStreamSelection(static_cast<DWORD>(MF_SOURCE_READER_ALL_STREAMS), FALSE);
        reader->SetStreamSelection(static_cast<DWORD>(MF_SOURCE_READER_FIRST_AUDIO_STREAM), TRUE);

        IMFMediaType* partialType = nullptr;
        if (SUCCEEDED(MFCreateMediaType(&partialType)) && partialType) {
            partialType->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio);
            partialType->SetGUID(MF_MT_SUBTYPE, MFAudioFormat_PCM);
            partialType->SetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, 16);

            if (SUCCEEDED(reader->SetCurrentMediaType(static_cast<DWORD>(MF_SOURCE_READER_FIRST_AUDIO_STREAM), nullptr, partialType))) {
                IMFMediaType* actualType = nullptr;
                if (SUCCEEDED(reader->GetCurrentMediaType(static_cast<DWORD>(MF_SOURCE_READER_FIRST_AUDIO_STREAM), &actualType)) && actualType) {
                    UINT32 ch = 0;
                    UINT32 sr = 0;
                    actualType->GetUINT32(MF_MT_AUDIO_NUM_CHANNELS, &ch);
                    actualType->GetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, &sr);
                    actualType->Release();

                    if (ch > 0 && sr > 0) {
                        outChannels = static_cast<int>(ch);
                        outSampleRate = static_cast<int>(sr);
                        while (true) {
                            DWORD flags = 0;
                            IMFSample* sample = nullptr;
                            const HRESULT hrRead = reader->ReadSample(
                                static_cast<DWORD>(MF_SOURCE_READER_FIRST_AUDIO_STREAM),
                                0, nullptr, &flags, nullptr, &sample);
                            if (FAILED(hrRead) || (flags & MF_SOURCE_READERF_ENDOFSTREAM)) {
                                if (sample) sample->Release();
                                break;
                            }
                            if (sample) {
                                IMFMediaBuffer* buffer = nullptr;
                                if (SUCCEEDED(sample->ConvertToContiguousBuffer(&buffer)) && buffer) {
                                    BYTE* audioBytes = nullptr;
                                    DWORD byteLen = 0;
                                    if (SUCCEEDED(buffer->Lock(&audioBytes, nullptr, &byteLen)) && audioBytes && byteLen >= 2) {
                                        const size_t numSamples = byteLen / sizeof(int16_t);
                                        const size_t oldSize = outPcm.size();
                                        outPcm.resize(oldSize + numSamples);
                                        std::memcpy(outPcm.data() + oldSize, audioBytes, numSamples * sizeof(int16_t));
                                        buffer->Unlock();
                                    }
                                    buffer->Release();
                                }
                                sample->Release();
                            }
                        }
                        ok = !outPcm.empty();
                    }
                }
            }
            partialType->Release();
        }
        reader->Release();
    }

    MFShutdown();
    if (didInitCom) CoUninitialize();
    return ok;
}
#endif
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

    // Suppressed shot: tight muffled thump + quick air puff
    makeClip(SoundId::ShotSuppressed, 0.11f, [&](float t, float) {
        const float env = std::exp(-t * 52.0f);
        return (whiteNoise() * 0.35f + std::sin(kTwoPi * 260.0f * t) * 0.24f) * env;
    });

    // Near-miss bullet whiz-by / ricochet
    makeClip(SoundId::BulletWhiz, 0.16f, [&](float t, float dur) {
        const float u = t / dur;
        const float env = std::sin(u * 3.14159265f) * std::exp(-u * 1.4f);
        const float freq = 2400.0f - u * 1650.0f;
        return (std::sin(kTwoPi * freq * t) * 0.35f + whiteNoise() * 0.28f) * env;
    });

    // Reload: metallic double click (legacy fallback)
    makeClip(SoundId::Reload, 0.22f, [&](float t, float) {
        const float c1 = (t < 0.04f) ? std::sin(kTwoPi * 920.0f * t) * std::exp(-t * 95.0f) : 0.0f;
        const float t2 = t - 0.11f;
        const float c2 = (t2 > 0.0f && t2 < 0.05f) ? std::sin(kTwoPi * 1240.0f * t2) * std::exp(-t2 * 85.0f) : 0.0f;
        return (c1 + c2) * 0.65f;
    });

    // Reload Mag Out fallback
    makeClip(SoundId::ReloadMagOut, 0.14f, [&](float t, float) {
        const float click = std::sin(kTwoPi * 780.0f * t) * std::exp(-t * 65.0f);
        const float slide = whiteNoise() * std::exp(-t * 28.0f) * 0.28f;
        return (click * 0.55f + slide) * 0.65f;
    });

    // Reload Mag In fallback
    makeClip(SoundId::ReloadMagIn, 0.14f, [&](float t, float) {
        const float thump = std::sin(kTwoPi * 520.0f * t) * std::exp(-t * 55.0f);
        const float latch = std::sin(kTwoPi * 1420.0f * t) * std::exp(-t * 95.0f);
        return (thump * 0.5f + latch * 0.6f) * 0.7f;
    });

    // Reload Bolt Charge fallback
    makeClip(SoundId::ReloadCharge, 0.20f, [&](float t, float) {
        const float pull = (t < 0.08f) ? std::sin(kTwoPi * 1120.0f * t) * std::exp(-t * 48.0f) : 0.0f;
        const float t2 = t - 0.09f;
        const float snap = (t2 > 0.0f) ? std::sin(kTwoPi * 1650.0f * t2) * std::exp(-t2 * 60.0f) : 0.0f;
        return (pull * 0.55f + snap * 0.7f) * 0.72f;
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

    // Melee impact: heavy blunt sub-bass slam + visceral armor/bone crunch
    makeClip(SoundId::MeleeImpact, 0.28f, [&](float t, float) {
        const float freq = 118.0f * std::exp(-t * 14.0f) + 38.0f;
        const float subSlam = std::sin(kTwoPi * freq * t) * std::exp(-t * 11.5f);
        const float punch = std::sin(kTwoPi * 240.0f * t) * std::exp(-t * 34.0f);
        const float crunch = whiteNoise() * std::exp(-t * 24.0f) * 0.65f;
        return std::clamp((subSlam * 0.95f + punch * 0.55f + crunch) * 0.95f, -1.0f, 1.0f);
    });

    // Footstep: soft low tap
    makeClip(SoundId::Footstep, 0.06f, [&](float t, float) {
        const float tap = std::sin(kTwoPi * 115.0f * t) * std::exp(-t * 65.0f);
        const float scuff = whiteNoise() * std::exp(-t * 85.0f) * 0.22f;
        return (tap * 0.6f + scuff) * 0.55f;
    });

    // DryFire: crisp metallic hammer/striker click
    makeClip(SoundId::DryFire, 0.055f, [&](float t, float) {
        const float click1 = std::sin(kTwoPi * 2400.0f * t) * std::exp(-t * 140.0f);
        const float click2 = std::sin(kTwoPi * 1350.0f * t) * std::exp(-std::max(0.0f, t - 0.014f) * 120.0f) * (t >= 0.014f ? 1.0f : 0.0f);
        const float snap = whiteNoise() * std::exp(-t * 180.0f) * 0.35f;
        return (click1 * 0.65f + click2 * 0.45f + snap) * 0.70f;
    });

    // Equip: brief tactical draw rustle + bolt latch
    makeClip(SoundId::Equip, 0.20f, [&](float t, float) {
        const float rustle = whiteNoise() * std::sin((t / 0.20f) * 3.14159265f) * 0.22f;
        const float latch = (t >= 0.11f) ? (std::sin(kTwoPi * 1650.0f * (t - 0.11f)) * std::exp(-(t - 0.11f) * 85.0f) * 0.55f) : 0.0f;
        return (rustle + latch) * 0.65f;
    });

    // ImpactConcrete: gritty stone chip + muted thud
    makeClip(SoundId::ImpactConcrete, 0.13f, [&](float t, float) {
        const float thud = std::sin(kTwoPi * 190.0f * t) * std::exp(-t * 42.0f);
        const float grit = whiteNoise() * std::exp(-t * 32.0f) * 0.65f;
        return (thud * 0.45f + grit) * 0.65f;
    });

    // ImpactMetal: bright metallic ping + harmonic ring
    makeClip(SoundId::ImpactMetal, 0.22f, [&](float t, float) {
        const float ping1 = std::sin(kTwoPi * 2680.0f * t) * std::exp(-t * 22.0f);
        const float ping2 = std::sin(kTwoPi * 4120.0f * t) * std::exp(-t * 34.0f) * 0.55f;
        const float spark = whiteNoise() * std::exp(-t * 95.0f) * 0.40f;
        return (ping1 * 0.65f + ping2 + spark) * 0.60f;
    });

    // ImpactWood: resonant hollow thump + splinter crack
    makeClip(SoundId::ImpactWood, 0.12f, [&](float t, float) {
        const float hollow = std::sin(kTwoPi * 310.0f * t) * std::exp(-t * 38.0f);
        const float crack = whiteNoise() * std::exp(-t * 55.0f) * 0.50f;
        return (hollow * 0.65f + crack) * 0.65f;
    });
}

bool AudioSystem::DecodeAudioFileToMonoFloat(const std::string& path, std::vector<float>& outSamples) {
    outSamples.clear();
    const std::string ext = ToLowerExt(path);

    auto convertAndStore = [&](const SDL_AudioSpec& srcSpec, const uint8_t* srcData, int srcLen) -> bool {
        if (!srcData || srcLen <= 0) return false;
        SDL_AudioSpec dstSpec{};
        dstSpec.format = SDL_AUDIO_F32;
        dstSpec.channels = 1;
        dstSpec.freq = kSampleRate;
        Uint8* dstBuf = nullptr;
        int dstLen = 0;
        const bool ok = SDL_ConvertAudioSamples(&srcSpec, srcData, srcLen, &dstSpec, &dstBuf, &dstLen);
        if (!ok || !dstBuf || dstLen <= 0) {
            if (dstBuf) SDL_free(dstBuf);
            return false;
        }
        const size_t count = static_cast<size_t>(dstLen) / sizeof(float);
        const float* ptr = reinterpret_cast<const float*>(dstBuf);
        outSamples.assign(ptr, ptr + count);
        SDL_free(dstBuf);
        return !outSamples.empty();
    };

    if (ext == ".ogg") {
        size_t fileSize = 0;
        void* fileData = SDL_LoadFile(path.c_str(), &fileSize);
        if (!fileData || fileSize == 0) {
            if (fileData) SDL_free(fileData);
            return false;
        }
        int ch = 0, sr = 0;
        short* pcm = nullptr;
        const int frames = stb_vorbis_decode_memory(static_cast<const unsigned char*>(fileData),
                                                    static_cast<int>(fileSize), &ch, &sr, &pcm);
        SDL_free(fileData);
        if (frames <= 0 || !pcm || ch <= 0 || sr <= 0) {
            if (pcm) std::free(pcm);
            return false;
        }
        SDL_AudioSpec sp{SDL_AUDIO_S16, ch, sr};
        const bool ok = convertAndStore(sp, reinterpret_cast<const uint8_t*>(pcm), frames * ch * static_cast<int>(sizeof(short)));
        std::free(pcm);
        return ok;
    }

    if (ext == ".mp3") {
#if defined(FPS_PLATFORM_WINDOWS)
        std::vector<int16_t> pcm;
        int ch = 0, sr = 0;
        if (!DecodeAudioWithMediaFoundation(path, pcm, ch, sr)) return false;
        SDL_AudioSpec sp{SDL_AUDIO_S16, ch, sr};
        return convertAndStore(sp, reinterpret_cast<const uint8_t*>(pcm.data()), static_cast<int>(pcm.size() * sizeof(int16_t)));
#else
        return false;
#endif
    }

    size_t fileSize = 0;
    void* fileData = SDL_LoadFile(path.c_str(), &fileSize);
    if (!fileData || fileSize == 0) {
        if (fileData) SDL_free(fileData);
        return false;
    }
    SDL_IOStream* io = SDL_IOFromConstMem(fileData, fileSize);
    if (!io) { SDL_free(fileData); return false; }
    SDL_AudioSpec sp{};
    Uint8* wavBuf = nullptr;
    Uint32 wavLen = 0;
    const bool loaded = SDL_LoadWAV_IO(io, true, &sp, &wavBuf, &wavLen);
    SDL_free(fileData);
    if (!loaded || !wavBuf || wavLen == 0) {
        if (wavBuf) SDL_free(wavBuf);
        return false;
    }
    const bool ok = convertAndStore(sp, wavBuf, static_cast<int>(wavLen));
    SDL_free(wavBuf);
    return ok;
}

int AudioSystem::GetOrLoadCustomClip(const std::string& path) {
    if (path.empty()) return -1;
    auto it = m_customClipIndex.find(path);
    if (it != m_customClipIndex.end()) {
        return it->second;
    }

    std::vector<float> decoded;
    bool ok = DecodeAudioFileToMonoFloat(path, decoded);
    if (!ok && !m_assetsRoot.empty()) {
        std::string rel = path;
        if (rel.rfind("Assets/", 0) == 0) rel = rel.substr(7);
        ok = DecodeAudioFileToMonoFloat(m_assetsRoot + "/" + rel, decoded);
    }
    if (!ok) {
        m_customClipIndex[path] = -1; // Cache miss so we don't retry disk every shot
        return -1;
    }

    std::lock_guard<std::mutex> lock(m_voiceMutex);
    const int idx = static_cast<int>(m_customClips.size());
    m_customClips.push_back(std::move(decoded));
    m_customClipIndex[path] = idx;
    FPS_LOG_INFO("Cached per-weapon audio clip [%d]: %s", idx, path.c_str());
    return idx;
}

bool AudioSystem::CommitConvertedSamples(SoundId id,
                                         const SDL_AudioSpec& srcSpec,
                                         const uint8_t* srcData,
                                         int srcLen,
                                         const std::string& debugPath) {
    if (!srcData || srcLen <= 0) return false;

    SDL_AudioSpec dstSpec{};
    dstSpec.format = SDL_AUDIO_F32;
    dstSpec.channels = 1;
    dstSpec.freq = kSampleRate;

    Uint8* dstBuf = nullptr;
    int dstLen = 0;
    const bool ok = SDL_ConvertAudioSamples(&srcSpec, srcData, srcLen, &dstSpec, &dstBuf, &dstLen);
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
    FPS_LOG_INFO("Loaded custom audio clip (%zu samples): %s", sampleCount, debugPath.c_str());
    return true;
}

bool AudioSystem::LoadAudioClip(SoundId id, const std::string& path) {
    const std::string ext = ToLowerExt(path);

    if (ext == ".ogg") {
        size_t fileSize = 0;
        void* fileData = SDL_LoadFile(path.c_str(), &fileSize);
        if (!fileData || fileSize == 0) {
            if (fileData) SDL_free(fileData);
            return false;
        }
        int channels = 0;
        int sampleRate = 0;
        short* pcm = nullptr;
        const int frames = stb_vorbis_decode_memory(
            static_cast<const unsigned char*>(fileData),
            static_cast<int>(fileSize),
            &channels, &sampleRate, &pcm);
        SDL_free(fileData);
        if (frames <= 0 || !pcm || channels <= 0 || sampleRate <= 0) {
            if (pcm) std::free(pcm);
            return false;
        }
        SDL_AudioSpec srcSpec{};
        srcSpec.format = SDL_AUDIO_S16;
        srcSpec.channels = channels;
        srcSpec.freq = sampleRate;
        const int srcBytes = frames * channels * static_cast<int>(sizeof(short));
        const bool ok = CommitConvertedSamples(id, srcSpec, reinterpret_cast<const uint8_t*>(pcm), srcBytes, path);
        std::free(pcm);
        return ok;
    }

    if (ext == ".mp3") {
#if defined(FPS_PLATFORM_WINDOWS)
        std::vector<int16_t> pcm;
        int channels = 0;
        int sampleRate = 0;
        if (!DecodeAudioWithMediaFoundation(path, pcm, channels, sampleRate)) {
            return false;
        }
        SDL_AudioSpec srcSpec{};
        srcSpec.format = SDL_AUDIO_S16;
        srcSpec.channels = channels;
        srcSpec.freq = sampleRate;
        const int srcBytes = static_cast<int>(pcm.size() * sizeof(int16_t));
        return CommitConvertedSamples(id, srcSpec, reinterpret_cast<const uint8_t*>(pcm.data()), srcBytes, path);
#else
        FPS_LOG_WARN("MP3 decoding is not available on this platform (use .ogg or .wav): %s", path.c_str());
        return false;
#endif
    }

    return LoadWavClip(id, path);
}

bool AudioSystem::LoadWavClip(SoundId id, const std::string& wavPath) {
    size_t fileSize = 0;
    void* fileData = SDL_LoadFile(wavPath.c_str(), &fileSize);
    if (!fileData || fileSize == 0) {
        if (fileData) SDL_free(fileData);
        return false;
    }
    SDL_IOStream* io = SDL_IOFromConstMem(fileData, fileSize);
    if (!io) {
        SDL_free(fileData);
        return false;
    }

    SDL_AudioSpec srcSpec{};
    Uint8* wavBuf = nullptr;
    Uint32 wavLen = 0;
    const bool loaded = SDL_LoadWAV_IO(io, true, &srcSpec, &wavBuf, &wavLen);
    SDL_free(fileData);
    if (!loaded || !wavBuf || wavLen == 0) {
        if (wavBuf) SDL_free(wavBuf);
        return false;
    }

    const bool ok = CommitConvertedSamples(id, srcSpec, wavBuf, static_cast<int>(wavLen), wavPath);
    SDL_free(wavBuf);
    return ok;
}

void AudioSystem::SetAssetsRoot(const std::string& assetsRoot) {
    std::string norm = assetsRoot;
    while (!norm.empty() && (norm.back() == '/' || norm.back() == '\\')) {
        norm.pop_back();
    }
    if (norm == m_assetsRoot && m_initialized) {
        return;
    }
    m_assetsRoot = std::move(norm);
    if (m_initialized) {
        LoadDefaultAssetSounds();
    }
}

void AudioSystem::SetMasterVolume(float volume) {
    std::lock_guard<std::mutex> lock(m_voiceMutex);
    m_masterVolume = std::clamp(volume, 0.0f, 1.0f);
}

void AudioSystem::LoadDefaultAssetSounds() {
    auto loadFirst = [&](SoundId id, std::initializer_list<const char*> relPaths) {
        for (const char* rel : relPaths) {
            const std::string fullPath = m_assetsRoot.empty() ? std::string(rel) : (m_assetsRoot + "/" + rel);
            if (LoadAudioClip(id, fullPath)) {
                return;
            }
        }
    };

    loadFirst(SoundId::ShotRifle, {"Sounds/Ak47-T.ogg", "Sounds/Ak47-T.wav", "Sounds/Ak47-T.mp3"});
    loadFirst(SoundId::ShotEnemy, {"Sounds/Ak47-T.wav", "Sounds/Ak47-T.ogg", "Sounds/Ak47-T.mp3"});
    loadFirst(SoundId::ShotSuppressed, {"Sounds/supressedGunshot_fix.wav", "Sounds/supressedGunshot_fix.ogg"});
    loadFirst(SoundId::BulletWhiz, {"Sounds/Bullet_Ricochet/Ricochet1.wav", "Sounds/Bullet_Ricochet/Ricochet2.wav", "Sounds/Bullet_Ricochet/Ricochet3.wav"});
    loadFirst(SoundId::Explosion,  {"Sounds/Explosions/SharpExplosion.wav", "Sounds/Explosions/Explosion.mp3"});
    loadFirst(SoundId::Footstep,   {"Sounds/Steps/Tile-FootStep.wav", "Sounds/Steps/651516__1bob__footsteps.wav", "Sounds/Steps/ConcreteStep.mp3"});
    loadFirst(SoundId::ReloadMagOut, {"Sounds/ak47_clipout.ogg", "Sounds/ak47_clipout.wav"});
    loadFirst(SoundId::ReloadMagIn, {"Sounds/ak47_clipIn.ogg", "Sounds/ak47_clipIn.wav"});
    loadFirst(SoundId::ReloadCharge, {"Sounds/ak47_charge.ogg", "Sounds/ak47_charge.wav"});

    loadFirst(SoundId::HitHeadshot, {"Sounds/HeadshotSound_fixed.ogg", "Sounds/HeadshotSound.ogg", "Sounds/headshot.ogg", "Sounds/enemy_headshot.wav"});
    loadFirst(SoundId::HitBody,     {"Sounds/Hurt/Hit1.ogg", "Sounds/Hurt/Hit1.wav", "Sounds/Hurt/Hit1.mp3", "Sounds/enemy_hit.wav"});
    loadFirst(SoundId::KillConfirm, {"Sounds/enemy_kill.wav", "Sounds/enemy_kill.ogg", "Sounds/enemy_kill.mp3"});
    loadFirst(SoundId::PlayerHurt,  {"Sounds/Hurt/PainHurt.ogg", "Sounds/Hurt/PainHurt.wav", "Sounds/Hurt/PainHurt.mp3", "Sounds/Hurt/HurtPain1.mp3"});
    loadFirst(SoundId::MenuMusic,   {"Sounds/menu_sample.ogg", "Sounds/menu_sample.wav", "Sounds/menu_sample.mp3"});
    loadFirst(SoundId::BattleAmbiance, {"Sounds/WarAmbiance.ogg", "Sounds/war_ambiance.mp3"});

    // Load randomized hurt/pain clips (used for player damage & spatial enemy death cries)
    m_hurtPainClipIndices.clear();
    const char* hurtBases[] = {
        "Sounds/Hurt/HurtPain1",
        "Sounds/Hurt/HurtPain2",
        "Sounds/Hurt/HurtPain3",
        "Sounds/Hurt/HurtPain4",
        "Sounds/Hurt/HurtPain5",
        "Sounds/Hurt/HurtPain6",
        "Sounds/Hurt/HurtPain7",
        "Sounds/Hurt/PainHurt"
    };
    const char* exts[] = {".ogg", ".wav", ".mp3"};
    for (const char* base : hurtBases) {
        for (const char* ext : exts) {
            const std::string rel = std::string(base) + ext;
            const std::string fullPath = m_assetsRoot.empty() ? rel : (m_assetsRoot + "/" + rel);
            const int idx = GetOrLoadCustomClip(fullPath);
            if (idx >= 0) {
                m_hurtPainClipIndices.push_back(idx);
                break;
            }
        }
    }
}

bool AudioSystem::Initialize() {
    if (m_initialized) {
        return true;
    }

    SynthesizeSounds();
    LoadDefaultAssetSounds();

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
            if (e.isSuppressed) {
                Play2D(SoundId::ShotSuppressed, 0.62f, 0.05f);
            } else if (e.customFireSoundPath && e.customFireSoundPath[0] != '\0') {
                PlayCustom2D(e.customFireSoundPath, snd, 0.65f, 0.06f);
            } else {
                Play2D(snd, 0.65f, 0.06f);
            }
        } else {
            PlaySpatial(snd, e.origin, 0.85f, 0.08f, 35.0f);
            // Near-miss bullet whiz-by / ricochet when enemy rounds zip past the player camera
            glm::vec3 listenerPos{0.0f};
            {
                std::lock_guard<std::mutex> lock(m_voiceMutex);
                listenerPos = m_listenerPos;
            }
            const glm::vec3 seg = e.hasHitPoint ? (e.hitPoint - e.origin) : (e.direction * 35.0f);
            const float segLenSq = glm::dot(seg, seg);
            if (segLenSq > 9.0f) {
                const float t = std::clamp(glm::dot(listenerPos - e.origin, seg) / segLenSq, 0.0f, 1.0f);
                const glm::vec3 closest = e.origin + seg * t;
                const float passDist = glm::length(listenerPos - closest);
                const float fromMuzzle = glm::length(closest - e.origin);
                if (passDist > 0.35f && passDist < 2.6f && fromMuzzle > 2.5f) {
                    PlaySpatial(SoundId::BulletWhiz, closest, 0.68f, 0.14f, 12.0f);
                }
            }
        }
    });

    bus.Subscribe<core::WeaponReloadedEvent>([this](const core::WeaponReloadedEvent& e) {
        if (e.started) {
            const float dur = std::max(e.reloadDuration, 0.6f);
            if (e.customStartSoundPath && e.customStartSoundPath[0] != '\0') {
                PlayCustom2D(e.customStartSoundPath, SoundId::ReloadMagOut, 0.72f, 0.03f, 0.05f);
            } else {
                Play2D(SoundId::ReloadMagOut, 0.72f, 0.03f, 0.05f);
            }
            if (e.customMidSoundPath && e.customMidSoundPath[0] != '\0') {
                PlayCustom2D(e.customMidSoundPath, SoundId::ReloadMagIn, 0.76f, 0.03f, dur * 0.48f);
            } else {
                Play2D(SoundId::ReloadMagIn, 0.76f, 0.03f, dur * 0.48f);
            }
        } else {
            if (e.customEndSoundPath && e.customEndSoundPath[0] != '\0') {
                PlayCustom2D(e.customEndSoundPath, SoundId::ReloadCharge, 0.78f, 0.03f, 0.0f);
            } else {
                Play2D(SoundId::ReloadCharge, 0.78f, 0.03f, 0.0f);
            }
        }
    });

    bus.Subscribe<core::HitConfirmedEvent>([this](const core::HitConfirmedEvent& e) {
        if (e.isHitbox) {
            if (e.isHeadshot) {
                Play2D(SoundId::HitHeadshot, 0.75f, 0.04f);
            } else {
                Play2D(SoundId::HitBody, 0.65f, 0.06f);
            }
        } else {
            SoundId imp = SoundId::ImpactConcrete;
            if (e.surfaceType == physics::SurfaceType::Metal) imp = SoundId::ImpactMetal;
            else if (e.surfaceType == physics::SurfaceType::Wood) imp = SoundId::ImpactWood;
            PlaySpatial(imp, e.hitPoint, 0.55f, 0.09f, 32.0f);
        }
    });

    bus.Subscribe<core::EntityDamagedEvent>([this](const core::EntityDamagedEvent& e) {
        if (e.isPlayer) {
            if (e.isMelee) {
                Play2D(SoundId::MeleeImpact, 1.0f, 0.05f);
                PlayHurtPain2D(0.88f, 0.03f);
            } else {
                PlayHurtPain2D(0.75f, 0.0f);
            }
        }
    });

    bus.Subscribe<core::EntityKilledEvent>([this](const core::EntityKilledEvent& e) {
        if (!e.isPlayer) {
            PlayHurtPainSpatial(e.position, 0.95f, 45.0f);
            Play2D(SoundId::KillConfirm, 0.55f, 0.03f);
        }
    });
}

void AudioSystem::SetListener(const glm::vec3& position, const glm::vec3& right) {
    std::lock_guard<std::mutex> lock(m_voiceMutex);
    m_listenerPos = position;
    m_listenerRight = glm::normalize(right);
}

void AudioSystem::Play2D(SoundId id, float volume, float pitchVariance, float delaySec) {
    if (!m_initialized) return;

    const float pitch = 1.0f + NextRandom(-pitchVariance, pitchVariance);
    const float startCursor = (delaySec > 0.0f) ? (-delaySec * static_cast<float>(kSampleRate)) : 0.0f;
    std::lock_guard<std::mutex> lock(m_voiceMutex);
    for (Voice& v : m_voices) {
        if (!v.active) {
            v.active = true;
            v.looping = false;
            v.isMusic = false;
            v.sound = id;
            v.customClipIndex = -1;
            v.cursor = startCursor;
            v.pitchRatio = std::clamp(pitch, 0.5f, 2.0f);
            v.gainLeft = volume;
            v.gainRight = volume;
            return;
        }
    }
}

void AudioSystem::PlayCustom2D(const std::string& path, SoundId fallbackId, float volume, float pitchVariance, float delaySec) {
    if (!m_initialized) return;
    const int customIdx = GetOrLoadCustomClip(path);
    if (customIdx < 0) {
        Play2D(fallbackId, volume, pitchVariance, delaySec);
        return;
    }

    const float pitch = 1.0f + NextRandom(-pitchVariance, pitchVariance);
    const float startCursor = (delaySec > 0.0f) ? (-delaySec * static_cast<float>(kSampleRate)) : 0.0f;
    std::lock_guard<std::mutex> lock(m_voiceMutex);
    for (Voice& v : m_voices) {
        if (!v.active) {
            v.active = true;
            v.looping = false;
            v.isMusic = false;
            v.sound = fallbackId;
            v.customClipIndex = customIdx;
            v.cursor = startCursor;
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
            v.looping = false;
            v.isMusic = false;
            v.sound = id;
            v.customClipIndex = -1;
            v.cursor = 0.0f;
            v.pitchRatio = std::clamp(pitch, 0.5f, 2.0f);
            v.gainLeft = leftGain;
            v.gainRight = rightGain;
            return;
        }
    }
}

void AudioSystem::PlayHurtPain2D(float volume, float delaySec) {
    if (!m_initialized) return;
    if (m_hurtPainClipIndices.empty()) {
        Play2D(SoundId::PlayerHurt, volume, 0.07f, delaySec);
        return;
    }
    const size_t pick = static_cast<size_t>(std::clamp(
        static_cast<int>(NextRandom(0.0f, static_cast<float>(m_hurtPainClipIndices.size()))),
        0, static_cast<int>(m_hurtPainClipIndices.size()) - 1));
    const int clipIdx = m_hurtPainClipIndices[pick];
    const float pitch = 1.0f + NextRandom(-0.06f, 0.06f);
    const float startCursor = (delaySec > 0.0f) ? (-delaySec * static_cast<float>(kSampleRate)) : 0.0f;
    std::lock_guard<std::mutex> lock(m_voiceMutex);
    for (Voice& v : m_voices) {
        if (!v.active) {
            v.active = true;
            v.looping = false;
            v.isMusic = false;
            v.sound = SoundId::PlayerHurt;
            v.customClipIndex = clipIdx;
            v.cursor = startCursor;
            v.pitchRatio = std::clamp(pitch, 0.5f, 2.0f);
            v.gainLeft = volume;
            v.gainRight = volume;
            return;
        }
    }
}

void AudioSystem::PlayHurtPainSpatial(const glm::vec3& worldPos, float volume, float maxDist) {
    if (!m_initialized) return;
    if (m_hurtPainClipIndices.empty()) {
        PlaySpatial(SoundId::PlayerHurt, worldPos, volume, 0.08f, maxDist);
        return;
    }
    const size_t pick = static_cast<size_t>(std::clamp(
        static_cast<int>(NextRandom(0.0f, static_cast<float>(m_hurtPainClipIndices.size()))),
        0, static_cast<int>(m_hurtPainClipIndices.size()) - 1));
    const int clipIdx = m_hurtPainClipIndices[pick];
    const float pitch = 1.0f + NextRandom(-0.08f, 0.08f);
    std::lock_guard<std::mutex> lock(m_voiceMutex);

    const glm::vec3 delta = worldPos - m_listenerPos;
    const float dist = glm::length(delta);
    if (dist >= maxDist) return;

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
            v.looping = false;
            v.isMusic = false;
            v.sound = SoundId::PlayerHurt;
            v.customClipIndex = clipIdx;
            v.cursor = 0.0f;
            v.pitchRatio = std::clamp(pitch, 0.5f, 2.0f);
            v.gainLeft = leftGain;
            v.gainRight = rightGain;
            return;
        }
    }
}

void AudioSystem::PlayLoopingMusic(SoundId id, float volume) {
    if (!m_initialized) return;
    if (m_clips[static_cast<size_t>(id)].empty()) return;
    std::lock_guard<std::mutex> lock(m_voiceMutex);
    for (Voice& v : m_voices) {
        if (v.active && v.isMusic) {
            if (v.sound == id) {
                v.gainLeft = volume;
                v.gainRight = volume;
                return;
            }
            v.active = false;
        }
    }
    for (Voice& v : m_voices) {
        if (!v.active) {
            v.active = true;
            v.looping = true;
            v.isMusic = true;
            v.sound = id;
            v.customClipIndex = -1;
            v.cursor = 0.0f;
            v.pitchRatio = 1.0f;
            v.gainLeft = volume;
            v.gainRight = volume;
            return;
        }
    }
}

void AudioSystem::StopMusic() {
    std::lock_guard<std::mutex> lock(m_voiceMutex);
    for (Voice& v : m_voices) {
        if (v.active && v.isMusic) {
            v.active = false;
            v.looping = false;
            v.isMusic = false;
        }
    }
}

bool AudioSystem::IsMusicPlaying() const {
    std::lock_guard<std::mutex> lock(m_voiceMutex);
    for (const Voice& v : m_voices) {
        if (v.active && v.isMusic) return true;
    }
    return false;
}

void AudioSystem::MixAudio(float* outStereo, int numFrames) {
    std::fill(outStereo, outStereo + numFrames * 2, 0.0f);

    std::lock_guard<std::mutex> lock(m_voiceMutex);
    for (Voice& v : m_voices) {
        if (!v.active) continue;
        const std::vector<float>& clip = (v.customClipIndex >= 0 && v.customClipIndex < static_cast<int>(m_customClips.size()))
            ? m_customClips[static_cast<size_t>(v.customClipIndex)]
            : m_clips[static_cast<size_t>(v.sound)];
        if (clip.empty()) {
            v.active = false;
            continue;
        }
        const float maxIdx = static_cast<float>(clip.size() - 1);

        for (int i = 0; i < numFrames; ++i) {
            if (v.cursor < 0.0f) {
                v.cursor += 1.0f;
                continue;
            }
            if (v.cursor >= maxIdx) {
                if (v.looping && maxIdx > 0.0f) {
                    v.cursor -= maxIdx;
                } else {
                    v.active = false;
                    break;
                }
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
        outStereo[i] = std::clamp(outStereo[i] * m_masterVolume, -0.95f, 0.95f);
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
