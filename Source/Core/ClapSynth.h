#pragma once

#include "Effects.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <numbers>
#include <vector>

namespace openclapper::core {

enum class NoiseType {
    White = 0,
    Pink = 1,
    Velvet = 2,
    LoFi = 3,
    Granular = 4
};

enum class ClickType {
    Needle = 0,
    Crack = 1,
    Thump = 2,
    Snap = 3
};

struct LayerSettings {
    float velocityResponse = 1.0f;
    bool mute = false;
    bool solo = false;
    bool operator==(const LayerSettings&) const noexcept = default;
};

struct ClapSynthSettings {
    // Body, noise, transient, pre-clap; these indices also define auxiliary output order.
    std::array<LayerSettings, 4> layers{};
    bool ampEnabled = false;
    float ampAttackMs = 0.0f;
    float ampDecayMs = 100.0f;
    float ampSustain = 0.8f;
    float ampReleaseMs = 200.0f;

    // Pre-Clap Flam (Micro-bursts)
    int preClapCount = 3;         // 1..5 micro-bursts before main slap
    float preClapSpreadMs = 1.5f;// 0..5 ms, whole flam stays inside kMaxTimingOffsetMs
    float preClapDecayMs = 8.0f;  // 2..35 ms decay of each burst
    float preClapJitter = 0.15f;  // 0..1 timing and pitch humanization
    float preClapFlamSpread = 0.45f; // 0..1 stereo micro-panning spread
    float preClapLevel = 0.85f;   // 0..1 volume of pre-claps
    float preShiftMs = 0.0f;      // 0..85 ms pre-beat flam and aspirated scoop lead-in
    float crowdDensity = 0.0f;    // 0..1 extra staggered ensemble hands (up to 16 total)

    // Resonant Body / Tone & Impact Slam
    float toneQ = 3.2f;           // 0.5..12.0 resonance
    float toneDecayMs = 160.0f;   // 15..1200 ms tone decay
    float tonePitchEnv = 0.0f;    // -24..+24 semitones, decays to the MIDI note
    float tonePitchDecayMs = 28.0f; // 3..600 ms pitch sweep time
    float toneHPF = 20.0f;        // 20..12000 Hz body high-pass
    float toneLPF = 20000.0f;     // 100..20000 Hz body low-pass
    float toneLevel = 0.75f;      // 0..1 level of tone core
    float impactPunch = 0.45f;    // 0..1 low-mid chest slam & multi-hand slap density
    float palmFormant = 0.0f;     // -1..+1 dual-cavity cupped/flat palm formant shift

    // Noise & Sizzle
    NoiseType noiseType = NoiseType::White;
    float noiseAttackMs = 0.0f;   // 0..20 ms
    float noiseHoldMs = 12.0f;    // 0..90 ms
    float noiseDecayMs = 320.0f;  // 20..2200 ms
    float noiseCurve = -0.25f;    // -1..+1 shape curve (-1 exp, 0 lin, +1 sustained shoulder)
    float noiseHPF = 350.0f;      // 20..2500 Hz
    float noiseLPF = 9500.0f;     // 800..20000 Hz
    float noiseResonance = 0.2f;  // 0..1 tonal resonance on the noise phase
    float noiseStereoWidth = 1.0f;// 0 (mono) .. 2 (ultra-wide)
    float noiseLevel = 0.85f;     // 0..1

    // Click / Transient
    ClickType clickType = ClickType::Needle;
    float clickLevel = 0.4f;      // 0..1
    float clickFreqHz = 4500.0f;  // 1000..12000 Hz
    float clickDecayMs = 0.8f;    // 0.2..20 ms transient time constant
    float keyTracking = 1.0f;         // 0 = root pitch, 1 = follow the MIDI note
    float pitchBendSemitones = 0.0f;  // Live MIDI pitch wheel offset in semitones

    bool operator==(const ClapSynthSettings&) const noexcept = default;
};

[[nodiscard]] inline float midiNoteToHz(int midiNote) noexcept {
    const int note = std::clamp(midiNote, 0, 127);
    return 440.0f * std::pow(2.0f, static_cast<float>(note - 69) / 12.0f);
}

// MIDI 60 (C3 in DAWs that call middle C "C3") plays the designed clap. Key tracking
// transposes other notes from here, and the body sits at kBasePitchHz on this note.
inline constexpr int kBaseNote = 60;
inline constexpr float kBasePitchHz = 440.0f;

// Biquad filter state
struct BiquadState {
    float x1 = 0.0f;
    float x2 = 0.0f;
    float y1 = 0.0f;
    float y2 = 0.0f;

    void reset() noexcept {
        x1 = x2 = y1 = y2 = 0.0f;
    }
};

struct BiquadCoeffs {
    float b0 = 0.0f;
    float b1 = 0.0f;
    float b2 = 0.0f;
    float a1 = 0.0f;
    float a2 = 0.0f;
};

// Clean stereo clap frame
struct StereoFrame {
    float left = 0.0f;
    float right = 0.0f;
};

struct ImpactSaturator {
    struct ChannelOversampler {
        PolyphaseHalfband2x halfband{};
        double prevU = 0.0;
        double prevF1 = 0.0;

        void reset() noexcept {
            halfband.reset();
            prevU = 0.0;
            prevF1 = 0.0;
        }
    };

    ChannelOversampler leftChan{};
    ChannelOversampler rightChan{};
    float envDb = -36.0f;
    double cachedRate = -1.0;
    float coeff2ms = 0.01f;

    void reset() noexcept {
        leftChan.reset();
        rightChan.reset();
        envDb = -36.0f;
    }

    [[nodiscard]] StereoFrame process(float inL, float inR, float amount, float driveScale, double sampleRate) noexcept;
};

struct CoupledPalmResonator {
    float y1A = 0.0f, y2A = 0.0f;
    float y1B = 0.0f, y2B = 0.0f;
    float twoRCosA = 0.0f, rSqA = 0.0f, normA = 0.0f;
    float twoRCosB = 0.0f, rSqB = 0.0f, normB = 0.0f;
    float coupling = 0.0f;
    double cachedRate = -1.0;
    float rateRatio = 1.0f;
    float rMin = 0.35f;
    float rMax = 0.996f;

    void reset() noexcept {
        y1A = y2A = y1B = y2B = 0.0f;
    }

    void configure(float freqHz, float q, double sampleRate) noexcept;

    [[nodiscard]] float process(float x) noexcept {
        const float inA = x * normA + coupling * y1B;
        const float inB = x * normB - coupling * y1A;
        const float outA = twoRCosA * y1A - rSqA * y2A + inA;
        const float outB = twoRCosB * y1B - rSqB * y2B + inB;
        y2A = y1A;
        y1A = outA;
        y2B = y1B;
        y1B = outB;
        return outA + 0.16f * outB;
    }
};

// Stereo allpass diffuser for smooth transient dispersion without metallic comb flutter
struct AllpassDiffuser {
    std::vector<float> buffer;
    size_t mask = 0;
    size_t maxDelayInt = 0;
    size_t baseDelay = 1;
    size_t writeIndex = 0;
    float feedback = 0.6f;

    void prepare(size_t delaySamples, float g = 0.6f, size_t modMargin = 8) {
        baseDelay = std::max<size_t>(2, delaySamples);
        const size_t minCap = baseDelay + modMargin + 8;
        size_t pow2Cap = 16;
        while (pow2Cap < minCap)
            pow2Cap <<= 1;
        buffer.assign(pow2Cap, 0.0f);
        mask = pow2Cap - 1;
        maxDelayInt = pow2Cap - 4;
        writeIndex = 0;
        feedback = g;
    }

    void reset() noexcept {
        std::fill(buffer.begin(), buffer.end(), 0.0f);
        writeIndex = 0;
    }

    [[nodiscard]] float process(float in) noexcept {
        if (buffer.empty()) {
            return in;
        }
        const float delayed = buffer[(writeIndex - baseDelay) & mask];
        const float out = -feedback * in + delayed;
        buffer[writeIndex] = in + feedback * delayed;
        writeIndex = (writeIndex + 1) & mask;
        return out;
    }

    [[nodiscard]] float processModulated(float in, double modSamples) noexcept {
        if (buffer.empty()) {
            return in;
        }
        const double delay = std::clamp(static_cast<double>(baseDelay) + modSamples, 1.5, static_cast<double>(maxDelayInt));
        const float delayed = readHermiteCircularPow2(buffer.data(), mask, delay, writeIndex);
        const float out = -feedback * in + delayed;
        buffer[writeIndex] = in + feedback * delayed;
        writeIndex = (writeIndex + 1) & mask;
        return out;
    }
};

/** Release time of the room gate, shared with the reported plugin tail. */
inline constexpr float kReverbGateReleaseMs = 64.0f;

/** Flam and attack offsets never push a clap off the beat by more than this. */
inline constexpr float kMaxTimingOffsetMs = 5.0f;

// All bursts fit inside kMaxTimingOffsetMs, so more bursts can shorten the spacing.
[[nodiscard]] inline float flamSpacingMs(int bursts, float requestedMs) noexcept {
    const int gaps = std::max(1, bursts - 1);
    return std::min(std::clamp(requestedMs, 0.0f, kMaxTimingOffsetMs), kMaxTimingOffsetMs / static_cast<float>(gaps));
}

inline constexpr int kMaxCrowdHands = 16;

[[nodiscard]] inline int totalHandCount(const ClapSynthSettings& settings) noexcept {
    const int base = std::clamp(settings.preClapCount, 0, 5);
    const float crowd = std::clamp(settings.crowdDensity, 0.0f, 1.0f);
    if (crowd <= 0.001f) return base;
    const int extra = std::max(1, static_cast<int>(std::lround(crowd * 11.0f)));
    return std::min(kMaxCrowdHands, base + extra);
}

[[nodiscard]] inline float crowdSpreadWindowMs(const ClapSynthSettings& settings) noexcept {
    const float clampedShift = std::clamp(settings.preShiftMs, 0.0f, 85.0f);
    const float preShift = settings.ampEnabled ? 0.0f : clampedShift;
    const float crowd = std::clamp(settings.crowdDensity, 0.0f, 1.0f);
    const float spread = std::clamp(settings.preClapSpreadMs, 0.0f, kMaxTimingOffsetMs);
    if (preShift > 0.001f) {
        return preShift + std::min(kMaxTimingOffsetMs, spread * 0.6f + crowd * 3.5f);
    }
    if (crowd > 0.001f) {
        return kMaxTimingOffsetMs + crowd * (15.0f + spread * 3.0f);
    }
    const int base = std::clamp(settings.preClapCount, 0, 5);
    return flamSpacingMs(base, spread) * static_cast<float>(std::max(0, base - 1));
}

// Algorithmic stereo diffuser / reverb with gate
class GatedStereoReverb {
public:
    void prepare(double sampleRate);
    void reset() noexcept;
    void triggerGate() noexcept;
    [[nodiscard]] StereoFrame process(float inLeft, float inRight, float size, float decayMs, float damp, float gateMs, double sampleRate) noexcept;

private:
    AllpassDiffuser diffL1_;
    AllpassDiffuser diffL2_;
    AllpassDiffuser diffL3_;
    AllpassDiffuser diffR1_;
    AllpassDiffuser diffR2_;
    AllpassDiffuser diffR3_;
    std::vector<float> delayL1_;
    std::vector<float> delayL2_;
    std::vector<float> delayL3_;
    std::vector<float> delayR1_;
    std::vector<float> delayR2_;
    std::vector<float> delayR3_;
    size_t delayMask_ = 0;
    size_t writeL1_ = 0, writeL2_ = 0, writeL3_ = 0;
    size_t writeR1_ = 0, writeR2_ = 0, writeR3_ = 0;
    std::array<float, 6> dampStates_{};
    float hpfStateL_ = 0.0f, hpfStateR_ = 0.0f;
    float hpfCoeff_ = 0.018f;
    double lfoPhaseL_ = 0.0;
    double lfoPhaseR_ = 0.0;
    int sampleCounter_ = 0;
    float gateEnvelope_ = 1.0f;
    int silentTankCount_ = 0;
    int maxTankClearSamples_ = 4096;
    bool tankSilent_ = true;

    float cachedSize_ = -1.0f;
    float cachedDecayMs_ = -1.0f;
    float cachedDamp_ = -1.0f;
    double cachedRate_ = -1.0;
    float dampFactor_ = 0.4f;
    std::array<double, 6> delayTapSamples_{};
    std::array<float, 6> loopGi_{};
};

// Procedural MIDI-pitched clap voice
class ClapSynth {
public:
    static constexpr int kMaxHands = kMaxCrowdHands;

    void prepare(double sampleRate);
    void reset() noexcept;
    void trigger(const ClapSynthSettings& settings, int midiNote, float velocity = 1.0f) noexcept;
    void noteOff(const ClapSynthSettings& settings) noexcept;
    [[nodiscard]] StereoFrame processSample(const ClapSynthSettings& settings, bool* mainHitStarted = nullptr,
                                            std::array<StereoFrame, 4>* components = nullptr) noexcept;
    [[nodiscard]] bool isPlaying() const noexcept { return isPlaying_; }
    [[nodiscard]] float getEnvelopeProgress() const noexcept;

    // Direct render block for offline preview and reverse swells.
    void renderBlock(
        std::vector<float>& leftOut,
        std::vector<float>& rightOut,
        const ClapSynthSettings& settings,
        float velocity = 1.0f,
        int midiNote = kBaseNote) noexcept;

private:
    [[nodiscard]] StereoFrame generateNoise(NoiseType type) noexcept;

    double sampleRate_ = 48000.0;
    bool isPlaying_ = false;
    float velocity_ = 1.0f;
    float keyTrackingRatio_ = 1.0f;
    int midiNote_ = kBaseNote;
    uint32_t triggerCount_ = 0;

    int64_t totalSamplesPlayed_ = 0;
    bool ampEnabled_ = false;
    float amplitude_ = 0.0f;
    float releaseStart_ = 0.0f;
    int releaseSamples_ = 0;
    int releaseAge_ = -1;
    int totalDurationSamples_ = 0;
    int mainStartSamples_ = 0;

    int burstCount_ = 0;
    int lastBurstStartSample_ = 0;
    std::array<int, kMaxHands> burstStartSamples_{};
    std::array<float, kMaxHands> burstAmplitudes_{};
    std::array<float, kMaxHands> burstPans_{};
    std::array<float, kMaxHands> burstCosPan_{};
    std::array<float, kMaxHands> burstSinPan_{};
    std::array<float, kMaxHands> burstEnv_{};
    float lastBurstDecayMs_ = -1.0f;
    float burstDecaySamples_ = 1.0f;
    float maxBurstAge_ = 4.0f;
    float burstDecayMul_ = 0.99f;
    std::array<uint32_t, kMaxHands> burstPrngStates_{};
    std::array<BiquadState, kMaxHands> burstFormantStates_{};
    std::array<BiquadCoeffs, kMaxHands> burstFormantCoeffs_{};
    std::array<float, 4> cachedVelResp_{{ -1.0f, -1.0f, -1.0f, -1.0f }};
    std::array<float, 4> cachedVelScale_{{ 1.0f, 1.0f, 1.0f, 1.0f }};
    float impactLpCoeffL_ = 0.04f;
    float impactLpCoeffR_ = 0.04f;
    bool preFiltersSettled_ = false;
    bool noiseFiltersSettled_ = false;

    CoupledPalmResonator palmModalL_{};
    CoupledPalmResonator palmModalR_{};
    BiquadState toneBloomFilterL_{};
    BiquadState toneBloomFilterR_{};
    BiquadState palmCuppedL_{};
    BiquadState palmCuppedR_{};
    BiquadState palmFlatL_{};
    BiquadState palmFlatR_{};
    BiquadState toneHPF_L_{};
    BiquadState toneHPF_R_{};
    BiquadState toneLPF_L_{};
    BiquadState toneLPF_R_{};
    float lastToneFrequency_ = -1.0f;
    float lastToneQ_ = -1.0f;
    float lastFormantQ_ = -1.0f;
    float lastPalmFormant_ = -99.0f;
    BiquadCoeffs bloomCoeffsL_{};
    BiquadCoeffs bloomCoeffsR_{};
    BiquadCoeffs palmCuppedCoeffsL_{};
    BiquadCoeffs palmCuppedCoeffsR_{};
    BiquadCoeffs palmFlatCoeffsL_{};
    BiquadCoeffs palmFlatCoeffsR_{};
    double clickPhase_ = 0.0;
    double clickSkinPhase_ = 0.0;
    float clickPrevWavelet_ = 0.0f;
    ImpactSaturator impactNoiseSat_{};
    ImpactSaturator impactToneSat_{};
    float impactLpL_ = 0.0f;
    float impactLpR_ = 0.0f;
    float lastToneHPF_ = -1.0f, lastToneLPF_ = -1.0f;
    float b0_th_ = 0.0f, b1_th_ = 0.0f, b2_th_ = 0.0f, a1_th_ = 0.0f, a2_th_ = 0.0f;
    float b0_tl_ = 1.0f, b1_tl_ = 0.0f, b2_tl_ = 0.0f, a1_tl_ = 0.0f, a2_tl_ = 0.0f;

    BiquadState preHPF_L_{}, preHPF_R_{}, preLPF_L_{}, preLPF_R_{};
    BiquadState preHPF2_L_{}, preHPF2_R_{}, preLPF2_L_{}, preLPF2_R_{};
    BiquadState noiseHPF_L_{};
    BiquadState noiseHPF_R_{};
    BiquadState noiseLPF_L_{};
    BiquadState noiseLPF_R_{};
    BiquadState noiseHPF2_L_{};
    BiquadState noiseHPF2_R_{};
    BiquadState noiseLPF2_L_{};
    BiquadState noiseLPF2_R_{};
    BiquadState noiseResL_{};
    BiquadState noiseResR_{};

    // Filter cache to avoid recalculating biquad trig every sample
    float lastHPF_ = -1.0f;
    float lastLPF_ = -1.0f;
    float lastNoiseResFreq_ = -1.0f;
    float lastNoiseResQ_ = -1.0f;
    float noiseResGain_ = 0.0f;
    float lastBendSemis_ = -1000.0f;
    float cachedBendRatio_ = 1.0f;
    std::array<std::array<float, 2>, 4> noiseDf2S1_{};
    std::array<std::array<float, 2>, 4> noiseDf2S2_{};
    std::array<std::array<float, 2>, 4> preDf2S1_{};
    std::array<std::array<float, 2>, 4> preDf2S2_{};
    std::array<std::array<float, 2>, 2> toneDf2S1_{};
    std::array<std::array<float, 2>, 2> toneDf2S2_{};
    float b0_h_ = 0.0f, b1_h_ = 0.0f, b2_h_ = 0.0f, a1_h_ = 0.0f, a2_h_ = 0.0f;
    float b0_l_ = 0.0f, b1_l_ = 0.0f, b2_l_ = 0.0f, a1_l_ = 0.0f, a2_l_ = 0.0f;
    float b0_nr_ = 0.0f, b1_nr_ = 0.0f, b2_nr_ = 0.0f, a1_nr_ = 0.0f, a2_nr_ = 0.0f;
    float b0_nrr_ = 0.0f, b1_nrr_ = 0.0f, b2_nrr_ = 0.0f, a1_nrr_ = 0.0f, a2_nrr_ = 0.0f;

    struct VelvetChannelState {
        int64_t sampleIndex = 0;
        int64_t gridIndex = 0;
        int64_t nextPulseSample = 0;
        uint32_t prng = 0x243f6a88U;
    };

    struct GranularChannelState {
        int samplesToNext = 0;
        float env = 0.0f;
        float attackEnv = 0.0f;
        float decayMul = 0.99f;
        float attackMul = 0.85f;
        float grainGain = 1.0f;
        uint32_t prng = 0x6a09e667U;
    };

    // PRNG seed for deterministic and jittered noise
    uint32_t prngState_ = 0x12345678;
    uint32_t scoopPrngL_ = 0x517cc1b7U;
    uint32_t scoopPrngR_ = 0x27220a95U;
    float scoopLpL_ = 0.0f;
    float scoopLpR_ = 0.0f;
    VelvetChannelState velvetL_{};
    VelvetChannelState velvetR_{};
    GranularChannelState granularL_{};
    GranularChannelState granularR_{};
    double velvetTd_ = 3.2;
    float velvetGain_ = 0.96f;
    std::array<float, 3> pinkPoles_{}, pinkGains_{}, pinkLeft_{}, pinkRight_{};
    StereoFrame lofiHeld_{};
    double lofiPhase_ = 1.0, lofiStep_ = 0.25;
    float whiteScale_ = 1.0f;
    float contactRiseSteps_ = 1.0f;
};

} // namespace openclapper::core
