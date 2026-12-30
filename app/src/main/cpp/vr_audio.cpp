// OpenSL ES stereo SFX mixer + lightweight Doom MUS music synthesizer for Quest 3

#include <SLES/OpenSLES.h>
#include <SLES/OpenSLES_Android.h>
#include <android/log.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <mutex>
#include <unordered_map>
#include <vector>

extern "C" {
#include "doomtype.h"
#include "i_sound.h"
#include "m_misc.h"
#include "w_wad.h"
#include "z_zone.h"

// Required by i_sound.c when FEATURE_SOUND is defined
int use_libsamplerate = 0;
float libsamplerate_scale = 0.65f;
}

#define LOGI(...) __android_log_print(ANDROID_LOG_INFO, "QuestDoomVR", __VA_ARGS__)
#define LOGE(...) __android_log_print(ANDROID_LOG_ERROR, "QuestDoomVR", __VA_ARGS__)

namespace {

constexpr int kSampleRate = 44100;
constexpr int kBufferFrames = 512; // ~11.6ms low latency per buffer
constexpr int kNumBuffers = 2;
constexpr int kMaxSfxChannels = 16;
constexpr int kMaxMusicVoices = 16;

struct CachedSfx {
    uint32_t sampleRate = 11025;
    std::vector<int16_t> samples;
};

struct SfxChannel {
    bool active = false;
    const CachedSfx* sfx = nullptr;
    double pos = 0.0;
    double step = 0.25;
    float leftGain = 0.0f;
    float rightGain = 0.0f;
};

struct MusicVoice {
    bool active = false;
    int channel = 0;
    int note = 0;
    bool percussion = false;
    double phase = 0.0;
    double freq = 440.0;
    float velocity = 0.5f;
    float env = 0.0f;
    bool releasing = false;
    uint32_t noiseState = 123456789u;
};

struct MusSong {
    std::vector<uint8_t> data;
    uint16_t scoreStart = 0;
    uint16_t scoreLen = 0;
};

class QuestAudioEngine {
public:
    bool Init();
    void Shutdown();

    int GetSfxLumpNum(sfxinfo_t* sfxinfo, bool usePrefix);
    int StartSound(sfxinfo_t* sfxinfo, int channel, int vol, int sep);
    void UpdateSoundParams(int channel, int vol, int sep);
    void StopSound(int channel);
    bool SoundIsPlaying(int channel);

    void SetMusicVolume(int vol);
    void PauseMusic();
    void ResumeMusic();
    void* RegisterSong(void* data, int len);
    void UnRegisterSong(void* handle);
    void PlaySong(void* handle, bool looping);
    void StopSong();
    bool MusicIsPlaying();

private:
    static void BufferCallback(SLAndroidSimpleBufferQueueItf bq, void* context);
    void MixAndEnqueue();
    void AdvanceMusEvents(double deltaSec);
    void NoteOn(int ch, int note, int vel);
    void NoteOff(int ch, int note);
    const CachedSfx* LoadOrGetSfx(int lumpNum);

    std::mutex mutex_;
    bool initialized_ = false;

    SLObjectItf engineObj_ = nullptr;
    SLEngineItf engineItf_ = nullptr;
    SLObjectItf outputMixObj_ = nullptr;
    SLObjectItf playerObj_ = nullptr;
    SLPlayItf playerPlay_ = nullptr;
    SLAndroidSimpleBufferQueueItf playerBQ_ = nullptr;

    int16_t mixBuffers_[kNumBuffers][kBufferFrames * 2]{};
    int curBufIdx_ = 0;

    std::unordered_map<int, CachedSfx> sfxCache_;
    SfxChannel channels_[kMaxSfxChannels]{};

    // MUS sequencer state
    MusSong* currentSong_ = nullptr;
    size_t musOffset_ = 0;
    double musWaitSec_ = 0.0;
    bool musPlaying_ = false;
    bool musPaused_ = false;
    bool musLooping_ = true;
    float musicVolume_ = 0.45f;
    int chanVol_[16]{};
    int chanLastVel_[16]{};
    MusicVoice voices_[kMaxMusicVoices]{};
};

QuestAudioEngine g_audio;
bool g_useSfxPrefix = true;

bool QuestAudioEngine::Init() {
    std::lock_guard<std::mutex> lock(mutex_);
    if (initialized_) return true;

    for (int i = 0; i < 16; ++i) {
        chanVol_[i] = 100;
        chanLastVel_[i] = 100;
    }

    if (slCreateEngine(&engineObj_, 0, nullptr, 0, nullptr, nullptr) != SL_RESULT_SUCCESS) {
        LOGE("OpenSL ES: slCreateEngine failed");
        return false;
    }
    if ((*engineObj_)->Realize(engineObj_, SL_BOOLEAN_FALSE) != SL_RESULT_SUCCESS) return false;
    if ((*engineObj_)->GetInterface(engineObj_, SL_IID_ENGINE, &engineItf_) != SL_RESULT_SUCCESS) return false;

    if ((*engineItf_)->CreateOutputMix(engineItf_, &outputMixObj_, 0, nullptr, nullptr) != SL_RESULT_SUCCESS) return false;
    if ((*outputMixObj_)->Realize(outputMixObj_, SL_BOOLEAN_FALSE) != SL_RESULT_SUCCESS) return false;

    SLDataLocator_AndroidSimpleBufferQueue locBufq{SL_DATALOCATOR_ANDROIDSIMPLEBUFFERQUEUE, kNumBuffers};
    SLDataFormat_PCM fmtPCM{
        SL_DATAFORMAT_PCM,
        2,
        SL_SAMPLINGRATE_44_1,
        SL_PCMSAMPLEFORMAT_FIXED_16,
        SL_PCMSAMPLEFORMAT_FIXED_16,
        SL_SPEAKER_FRONT_LEFT | SL_SPEAKER_FRONT_RIGHT,
        SL_BYTEORDER_LITTLEENDIAN
    };
    SLDataSource audioSrc{&locBufq, &fmtPCM};

    SLDataLocator_OutputMix locOutmix{SL_DATALOCATOR_OUTPUTMIX, outputMixObj_};
    SLDataSink audioSnk{&locOutmix, nullptr};

    const SLInterfaceID ids[1] = {SL_IID_BUFFERQUEUE};
    const SLboolean req[1] = {SL_BOOLEAN_TRUE};

    if ((*engineItf_)->CreateAudioPlayer(engineItf_, &playerObj_, &audioSrc, &audioSnk, 1, ids, req) != SL_RESULT_SUCCESS) {
        LOGE("OpenSL ES: CreateAudioPlayer failed");
        return false;
    }
    if ((*playerObj_)->Realize(playerObj_, SL_BOOLEAN_FALSE) != SL_RESULT_SUCCESS) return false;
    if ((*playerObj_)->GetInterface(playerObj_, SL_IID_PLAY, &playerPlay_) != SL_RESULT_SUCCESS) return false;
    if ((*playerObj_)->GetInterface(playerObj_, SL_IID_BUFFERQUEUE, &playerBQ_) != SL_RESULT_SUCCESS) return false;
    if ((*playerBQ_)->RegisterCallback(playerBQ_, BufferCallback, this) != SL_RESULT_SUCCESS) return false;

    initialized_ = true;

    // Prime buffers with silence and start playback
    std::memset(mixBuffers_, 0, sizeof(mixBuffers_));
    for (int i = 0; i < kNumBuffers; ++i) {
        (*playerBQ_)->Enqueue(playerBQ_, mixBuffers_[i], sizeof(mixBuffers_[i]));
    }
    (*playerPlay_)->SetPlayState(playerPlay_, SL_PLAYSTATE_PLAYING);

    LOGI("OpenSL ES audio initialized (44.1kHz stereo, 16ch SFX + MUS synth)");
    return true;
}

void QuestAudioEngine::Shutdown() {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!initialized_) return;
    initialized_ = false;

    if (playerPlay_) (*playerPlay_)->SetPlayState(playerPlay_, SL_PLAYSTATE_STOPPED);
    if (playerObj_) { (*playerObj_)->Destroy(playerObj_); playerObj_ = nullptr; }
    if (outputMixObj_) { (*outputMixObj_)->Destroy(outputMixObj_); outputMixObj_ = nullptr; }
    if (engineObj_) { (*engineObj_)->Destroy(engineObj_); engineObj_ = nullptr; }
    playerPlay_ = nullptr;
    playerBQ_ = nullptr;
    engineItf_ = nullptr;
}

const CachedSfx* QuestAudioEngine::LoadOrGetSfx(int lumpNum) {
    auto it = sfxCache_.find(lumpNum);
    if (it != sfxCache_.end()) return &it->second;

    if (lumpNum < 0 || lumpNum >= static_cast<int>(numlumps)) return nullptr;
    int len = W_LumpLength(lumpNum);
    if (len < 8) return nullptr;

    const uint8_t* raw = static_cast<const uint8_t*>(W_CacheLumpNum(lumpNum, PU_CACHE));
    if (!raw) return nullptr;

    uint16_t format = static_cast<uint16_t>(raw[0] | (raw[1] << 8));
    uint16_t rate = static_cast<uint16_t>(raw[2] | (raw[3] << 8));
    uint32_t sampleCount = static_cast<uint32_t>(raw[4] | (raw[5] << 8) | (raw[6] << 16) | (raw[7] << 24));

    if (format != 3 || rate < 1000 || rate > 48000) return nullptr;
    uint32_t maxAvail = static_cast<uint32_t>(len - 8);
    if (sampleCount > maxAvail) sampleCount = maxAvail;
    if (sampleCount <= 32) return nullptr;

    // Trim 16-byte DMX padding at start and end to avoid clicks
    uint32_t startOff = (sampleCount > 32) ? 16 : 0;
    uint32_t endOff = (sampleCount > 32) ? (sampleCount - 16) : sampleCount;

    CachedSfx sfx;
    sfx.sampleRate = rate;
    sfx.samples.resize(endOff - startOff);
    for (uint32_t i = startOff; i < endOff; ++i) {
        int s = static_cast<int>(raw[8 + i]) - 128;
        sfx.samples[i - startOff] = static_cast<int16_t>(s * 256);
    }

    auto [inserted, _] = sfxCache_.emplace(lumpNum, std::move(sfx));
    return &inserted->second;
}

int QuestAudioEngine::GetSfxLumpNum(sfxinfo_t* sfxinfo, bool usePrefix) {
    char namebuf[16];
    if (sfxinfo->link != nullptr) sfxinfo = sfxinfo->link;
    if (usePrefix) {
        M_snprintf(namebuf, sizeof(namebuf), "ds%s", sfxinfo->name);
    } else {
        M_snprintf(namebuf, sizeof(namebuf), "%s", sfxinfo->name);
    }
    int lump = W_CheckNumForName(namebuf);
    if (lump < 0) lump = W_CheckNumForName("dspistol");
    return lump;
}

void QuestAudioEngine::UpdateSoundParams(int channel, int vol, int sep) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (channel < 0 || channel >= kMaxSfxChannels) return;
    float v = static_cast<float>(std::clamp(vol, 0, 127)) / 127.0f;
    float pan = static_cast<float>(std::clamp(sep, 0, 254)) / 254.0f; // 0=left, 1=right
    channels_[channel].leftGain = v * std::cos(pan * 1.5707963f);
    channels_[channel].rightGain = v * std::sin(pan * 1.5707963f);
}

int QuestAudioEngine::StartSound(sfxinfo_t* sfxinfo, int channel, int vol, int sep) {
    if (!sfxinfo || channel < 0 || channel >= kMaxSfxChannels) return -1;
    const CachedSfx* sfx = nullptr;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (!initialized_) return -1;
        sfx = LoadOrGetSfx(sfxinfo->lumpnum);
        if (!sfx || sfx->samples.empty()) return -1;

        float v = static_cast<float>(std::clamp(vol, 0, 127)) / 127.0f;
        float pan = static_cast<float>(std::clamp(sep, 0, 254)) / 254.0f;

        auto& ch = channels_[channel];
        ch.active = true;
        ch.sfx = sfx;
        ch.pos = 0.0;
        ch.step = static_cast<double>(sfx->sampleRate) / static_cast<double>(kSampleRate);
        ch.leftGain = v * std::cos(pan * 1.5707963f);
        ch.rightGain = v * std::sin(pan * 1.5707963f);
    }
    return channel;
}

void QuestAudioEngine::StopSound(int channel) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (channel >= 0 && channel < kMaxSfxChannels) {
        channels_[channel].active = false;
    }
}

bool QuestAudioEngine::SoundIsPlaying(int channel) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (channel < 0 || channel >= kMaxSfxChannels) return false;
    return channels_[channel].active;
}

void QuestAudioEngine::SetMusicVolume(int vol) {
    std::lock_guard<std::mutex> lock(mutex_);
    musicVolume_ = (static_cast<float>(std::clamp(vol, 0, 127)) / 127.0f) * 0.45f;
}

void QuestAudioEngine::PauseMusic() {
    std::lock_guard<std::mutex> lock(mutex_);
    musPaused_ = true;
}

void QuestAudioEngine::ResumeMusic() {
    std::lock_guard<std::mutex> lock(mutex_);
    musPaused_ = false;
}

void* QuestAudioEngine::RegisterSong(void* data, int len) {
    if (!data || len < 16) return nullptr;
    const uint8_t* bytes = static_cast<const uint8_t*>(data);
    // Check MUS signature "MUS\x1A"
    if (bytes[0] != 'M' || bytes[1] != 'U' || bytes[2] != 'S' || bytes[3] != 0x1A) {
        return nullptr;
    }
    auto* song = new MusSong();
    song->data.assign(bytes, bytes + len);
    song->scoreLen = static_cast<uint16_t>(bytes[4] | (bytes[5] << 8));
    song->scoreStart = static_cast<uint16_t>(bytes[6] | (bytes[7] << 8));
    if (song->scoreStart >= static_cast<size_t>(len)) {
        delete song;
        return nullptr;
    }
    return song;
}

void QuestAudioEngine::UnRegisterSong(void* handle) {
    std::lock_guard<std::mutex> lock(mutex_);
    auto* song = static_cast<MusSong*>(handle);
    if (currentSong_ == song) {
        currentSong_ = nullptr;
        musPlaying_ = false;
    }
    delete song;
}

void QuestAudioEngine::PlaySong(void* handle, bool looping) {
    std::lock_guard<std::mutex> lock(mutex_);
    auto* song = static_cast<MusSong*>(handle);
    currentSong_ = song;
    musLooping_ = looping;
    musPaused_ = false;
    for (auto& v : voices_) v.active = false;
    if (song) {
        musOffset_ = song->scoreStart;
        musWaitSec_ = 0.0;
        musPlaying_ = true;
    } else {
        musPlaying_ = false;
    }
}

void QuestAudioEngine::StopSong() {
    std::lock_guard<std::mutex> lock(mutex_);
    musPlaying_ = false;
    for (auto& v : voices_) v.active = false;
}

bool QuestAudioEngine::MusicIsPlaying() {
    std::lock_guard<std::mutex> lock(mutex_);
    return musPlaying_ && !musPaused_;
}

void QuestAudioEngine::NoteOn(int ch, int note, int vel) {
    int slot = -1;
    for (int i = 0; i < kMaxMusicVoices; ++i) {
        if (!voices_[i].active) { slot = i; break; }
    }
    if (slot < 0) slot = 0;

    auto& v = voices_[slot];
    v.active = true;
    v.channel = ch;
    v.note = note;
    v.percussion = (ch == 15);
    v.phase = 0.0;
    v.freq = 440.0 * std::pow(2.0, (note - 69) / 12.0);
    float chV = static_cast<float>(chanVol_[ch & 15]) / 127.0f;
    v.velocity = (static_cast<float>(std::clamp(vel, 1, 127)) / 127.0f) * chV;
    v.env = 1.0f;
    v.releasing = v.percussion; // Percussion auto-decays
}

void QuestAudioEngine::NoteOff(int ch, int note) {
    for (auto& v : voices_) {
        if (v.active && v.channel == ch && v.note == note) {
            v.releasing = true;
        }
    }
}

void QuestAudioEngine::AdvanceMusEvents(double deltaSec) {
    if (!musPlaying_ || musPaused_ || !currentSong_) return;
    musWaitSec_ -= deltaSec;

    const auto& d = currentSong_->data;
    int guard = 0;
    while (musWaitSec_ <= 0.0 && guard++ < 64) {
        if (musOffset_ >= d.size()) {
            if (musLooping_) {
                musOffset_ = currentSong_->scoreStart;
            } else {
                musPlaying_ = false;
                return;
            }
        }

        uint8_t ev = d[musOffset_++];
        bool lastFlag = (ev & 0x80) != 0;
        int evType = (ev >> 4) & 0x07;
        int ch = ev & 0x0F;

        switch (evType) {
            case 0: { // Release note
                if (musOffset_ < d.size()) {
                    int note = d[musOffset_++] & 0x7F;
                    NoteOff(ch, note);
                }
                break;
            }
            case 1: { // Play note
                if (musOffset_ < d.size()) {
                    uint8_t b = d[musOffset_++];
                    int note = b & 0x7F;
                    int vel = chanLastVel_[ch];
                    if ((b & 0x80) && musOffset_ < d.size()) {
                        vel = d[musOffset_++] & 0x7F;
                        chanLastVel_[ch] = vel;
                    }
                    NoteOn(ch, note, vel);
                }
                break;
            }
            case 2: // Pitch bend
            case 3: // System event
                if (musOffset_ < d.size()) musOffset_++;
                break;
            case 4: { // Controller
                if (musOffset_ + 1 < d.size()) {
                    uint8_t ctrl = d[musOffset_++] & 0x7F;
                    uint8_t val = d[musOffset_++] & 0x7F;
                    if (ctrl == 3) chanVol_[ch] = val; // Volume
                }
                break;
            }
            case 6: { // Score end
                if (musLooping_) {
                    musOffset_ = currentSong_->scoreStart;
                    for (auto& v : voices_) v.releasing = true;
                } else {
                    musPlaying_ = false;
                    return;
                }
                break;
            }
            default:
                break;
        }

        if (lastFlag) {
            uint32_t ticks = 0;
            while (musOffset_ < d.size()) {
                uint8_t tb = d[musOffset_++];
                ticks = (ticks << 7) | (tb & 0x7F);
                if ((tb & 0x80) == 0) break;
            }
            // Doom MUS ticks run at 140 Hz
            musWaitSec_ += static_cast<double>(ticks) / 140.0;
        }
    }
}

void QuestAudioEngine::BufferCallback(SLAndroidSimpleBufferQueueItf, void* context) {
    static_cast<QuestAudioEngine*>(context)->MixAndEnqueue();
}

void QuestAudioEngine::MixAndEnqueue() {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!initialized_ || !playerBQ_) return;

    int16_t* out = mixBuffers_[curBufIdx_];
    curBufIdx_ = (curBufIdx_ + 1) % kNumBuffers;

    const double invSR = 1.0 / static_cast<double>(kSampleRate);
    // Step MUS sequencer at sub-block resolution (4 steps per buffer = ~2.9ms accuracy)
    constexpr int kSubBlock = 128;

    for (int f = 0; f < kBufferFrames; ++f) {
        if ((f % kSubBlock) == 0) {
            AdvanceMusEvents(static_cast<double>(kSubBlock) * invSR);
        }

        float mixL = 0.0f;
        float mixR = 0.0f;

        // 1. Mix active Doom SFX channels (with linear interpolation)
        for (int c = 0; c < kMaxSfxChannels; ++c) {
            auto& ch = channels_[c];
            if (!ch.active || !ch.sfx) continue;

            size_t idx = static_cast<size_t>(ch.pos);
            if (idx >= ch.sfx->samples.size()) {
                ch.active = false;
                continue;
            }
            float s0 = static_cast<float>(ch.sfx->samples[idx]) / 32768.0f;
            float s1 = (idx + 1 < ch.sfx->samples.size())
                           ? (static_cast<float>(ch.sfx->samples[idx + 1]) / 32768.0f)
                           : 0.0f;
            float frac = static_cast<float>(ch.pos - static_cast<double>(idx));
            float sample = s0 + (s1 - s0) * frac;

            mixL += sample * ch.leftGain * 0.75f;
            mixR += sample * ch.rightGain * 0.75f;

            ch.pos += ch.step;
            if (ch.pos >= static_cast<double>(ch.sfx->samples.size())) {
                ch.active = false;
            }
        }

        // 2. Mix lightweight Doom MUS chiptune/FM synth voices
        if (musPlaying_ && !musPaused_ && musicVolume_ > 0.001f) {
            float musSample = 0.0f;
            for (auto& v : voices_) {
                if (!v.active) continue;
                float s = 0.0f;
                if (v.percussion) {
                    v.noiseState = v.noiseState * 1664525u + 1013904223u;
                    float noise = static_cast<float>(static_cast<int32_t>(v.noiseState)) / 2147483648.0f;
                    s = noise * v.env * 0.5f;
                    v.env *= 0.9990f;
                } else {
                    // Warm retro saw+square hybrid reminiscent of OPL2/AdLib Doom music
                    double p = v.phase - std::floor(v.phase);
                    float saw = static_cast<float>(2.0 * p - 1.0);
                    float sq = (p < 0.35) ? 0.6f : -0.6f;
                    s = (saw * 0.55f + sq * 0.45f) * v.env;
                    v.phase += v.freq * invSR;
                    if (v.releasing) {
                        v.env *= 0.9982f;
                    } else {
                        v.env *= 0.99992f; // Gentle natural sustain decay
                    }
                }
                musSample += s * v.velocity * 0.14f;
                if (v.env < 0.005f) v.active = false;
            }
            mixL += musSample * musicVolume_;
            mixR += musSample * musicVolume_;
        }

        // Soft clip for clean punchy output
        mixL = std::tanh(mixL);
        mixR = std::tanh(mixR);

        out[f * 2 + 0] = static_cast<int16_t>(mixL * 32000.0f);
        out[f * 2 + 1] = static_cast<int16_t>(mixR * 32000.0f);
    }

    (*playerBQ_)->Enqueue(playerBQ_, out, kBufferFrames * 2 * sizeof(int16_t));
}

// =========================================================================
// C Interface for DoomGeneric sound_module_t / music_module_t
// =========================================================================

snddevice_t g_soundDevices[] = {
    SNDDEVICE_SB,
    SNDDEVICE_PAS,
    SNDDEVICE_GUS,
    SNDDEVICE_WAVEBLASTER,
    SNDDEVICE_SOUNDCANVAS,
    SNDDEVICE_AWE32,
};

snddevice_t g_musicDevices[] = {
    SNDDEVICE_SB,
    SNDDEVICE_ADLIB,
    SNDDEVICE_GENMIDI,
    SNDDEVICE_GUS,
};

boolean Sfx_Init(boolean use_sfx_prefix) {
    g_useSfxPrefix = (use_sfx_prefix != 0);
    return g_audio.Init() ? true : false;
}

void Sfx_Shutdown(void) { g_audio.Shutdown(); }
int Sfx_GetLumpNum(sfxinfo_t* sfx) { return g_audio.GetSfxLumpNum(sfx, g_useSfxPrefix); }
void Sfx_Update(void) {}
void Sfx_UpdateParams(int ch, int vol, int sep) { g_audio.UpdateSoundParams(ch, vol, sep); }
int Sfx_Start(sfxinfo_t* sfx, int ch, int vol, int sep) { return g_audio.StartSound(sfx, ch, vol, sep); }
void Sfx_Stop(int ch) { g_audio.StopSound(ch); }
boolean Sfx_IsPlaying(int ch) { return g_audio.SoundIsPlaying(ch) ? true : false; }
void Sfx_Cache(sfxinfo_t*, int) {}

boolean Mus_Init(void) { return g_audio.Init() ? true : false; }
void Mus_Shutdown(void) {}
void Mus_SetVol(int v) { g_audio.SetMusicVolume(v); }
void Mus_Pause(void) { g_audio.PauseMusic(); }
void Mus_Resume(void) { g_audio.ResumeMusic(); }
void* Mus_Register(void* data, int len) { return g_audio.RegisterSong(data, len); }
void Mus_UnRegister(void* h) { g_audio.UnRegisterSong(h); }
void Mus_Play(void* h, boolean looping) { g_audio.PlaySong(h, looping != 0); }
void Mus_Stop(void) { g_audio.StopSong(); }
boolean Mus_IsPlaying(void) { return g_audio.MusicIsPlaying() ? true : false; }
void Mus_Poll(void) {}

} // namespace

extern "C" {

sound_module_t DG_sound_module = {
    g_soundDevices,
    sizeof(g_soundDevices) / sizeof(g_soundDevices[0]),
    Sfx_Init,
    Sfx_Shutdown,
    Sfx_GetLumpNum,
    Sfx_Update,
    Sfx_UpdateParams,
    Sfx_Start,
    Sfx_Stop,
    Sfx_IsPlaying,
    Sfx_Cache,
};

music_module_t DG_music_module = {
    g_musicDevices,
    sizeof(g_musicDevices) / sizeof(g_musicDevices[0]),
    Mus_Init,
    Mus_Shutdown,
    Mus_SetVol,
    Mus_Pause,
    Mus_Resume,
    Mus_Register,
    Mus_UnRegister,
    Mus_Play,
    Mus_Stop,
    Mus_IsPlaying,
    Mus_Poll,
};

} // extern "C"
