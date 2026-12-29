#include "ClapSynth.h"
#include <algorithm>
#include <bit>
#include <cmath>
#include <numbers>
#include <ranges>

#if defined(__SSE2__) || defined(_M_X64) || (defined(_M_IX86_FP) && _M_IX86_FP >= 2)
#include <cstring>
#include <emmintrin.h>
#define OPENCLAPPER_SSE2 1
#endif

namespace openclapper::core {

namespace {

[[nodiscard]] constexpr float pi() noexcept {
    return std::numbers::pi_v<float>;
}

// Fast exp(-x) for non-negative envelope arguments (< 3.5e-5 relative error).
[[nodiscard]] inline float fastExpNeg(float x) noexcept {
    if (x <= 0.0f) return 1.0f;
    if (x >= 87.0f) return 0.0f;
    const float t = x * 1.44269504f;
    const int k = static_cast<int>(t);
    const float f = t - static_cast<float>(k);
    const float p = 1.0f + f * (-0.6931417f + f * (0.2401536f + f * (-0.0558263f + f * 0.0089893f)));
    const uint32_t scaleBits = static_cast<uint32_t>(127 - k) << 23;
    return std::bit_cast<float>(scaleBits) * p;
}

[[nodiscard]] inline size_t nextPowerOfTwo(size_t value) noexcept {
    size_t p = 64;
    while (p < value)
        p <<= 1;
    return p;
}

[[nodiscard]] float computeNoiseTailEnvelope(float mainAge,
                                             bool ampEnabled,
                                             float attackSamples,
                                             float holdSamples,
                                             float decaySamples,
                                             float curve) noexcept {
    if (mainAge < 0.0f) {
        return 0.0f;
    }
    if (ampEnabled) {
        return 1.0f;
    }
    if (mainAge < attackSamples && attackSamples > 0.0f) {
        return mainAge / attackSamples;
    }
    if (mainAge < attackSamples + holdSamples) {
        return 1.0f;
    }
    const float decayT = mainAge - attackSamples - holdSamples;
    if (decayT >= decaySamples) {
        return 0.0f;
    }
    // Curve only changes how fast the exponential falls. The tail always
    // settles to silence instead of holding a shelf and then stopping.
    const float clampedCurve = std::clamp(curve, -1.0f, 1.0f);
    const float tauScale = 0.20f + (clampedCurve + 1.0f) * 0.5f * 0.42f;
    const float tau = std::max(1.0f, decaySamples * tauScale);
    const float progress = decayT / decaySamples;
    float window = 1.0f;
    if (progress > 0.82f) {
        const float fade = (progress - 0.82f) * (1.0f / 0.18f);
        window = 0.5f * (1.0f + std::cos(pi() * fade));
    }
    return fastExpNeg(decayT / tau) * window;
}

// Fast xorshift32 PRNG
[[nodiscard]] inline float nextRandomFloat(uint32_t& state) noexcept {
    state ^= state << 13;
    state ^= state >> 17;
    state ^= state << 5;
    return (static_cast<float>(state) * (2.0f / 4294967296.0f)) - 1.0f;
}

[[nodiscard]] inline double nextUniform01(uint32_t& state) noexcept {
    state ^= state << 13;
    state ^= state >> 17;
    state ^= state << 5;
    return static_cast<double>(state >> 8) * (1.0 / 16777216.0);
}

// Biquad highpass filter coefficients (12 dB/oct)
void computeHighpassCoeffs(float freqHz, double sampleRate, float& b0, float& b1, float& b2, float& a1, float& a2) noexcept {
    const float nyquist = static_cast<float>(sampleRate) * 0.5f;
    const float clampedFreq = std::clamp(freqHz, 10.0f, nyquist * 0.95f);
    const float w0 = 2.0f * pi() * clampedFreq / static_cast<float>(sampleRate);
    const float cosW0 = std::cos(w0);
    const float alpha = std::sin(w0) * 0.70710678f; // Q = 0.707 (Butterworth)

    const float a0 = 1.0f + alpha;
    b0 = ((1.0f + cosW0) * 0.5f) / a0;
    b1 = (-(1.0f + cosW0)) / a0;
    b2 = ((1.0f + cosW0) * 0.5f) / a0;
    a1 = (-2.0f * cosW0) / a0;
    a2 = (1.0f - alpha) / a0;
}

// Biquad lowpass filter coefficients (12 dB/oct)
void computeLowpassCoeffs(float freqHz, double sampleRate, float& b0, float& b1, float& b2, float& a1, float& a2) noexcept {
    const float nyquist = static_cast<float>(sampleRate) * 0.5f;
    const float clampedFreq = std::clamp(freqHz, 20.0f, nyquist * 0.95f);
    const float w0 = 2.0f * pi() * clampedFreq / static_cast<float>(sampleRate);
    const float cosW0 = std::cos(w0);
    const float alpha = std::sin(w0) * 0.70710678f; // Q = 0.707 (Butterworth)

    const float a0 = 1.0f + alpha;
    b0 = ((1.0f - cosW0) * 0.5f) / a0;
    b1 = (1.0f - cosW0) / a0;
    b2 = ((1.0f - cosW0) * 0.5f) / a0;
    a1 = (-2.0f * cosW0) / a0;
    a2 = (1.0f - alpha) / a0;
}

void computeBandpassCoeffs(float freqHz, float q, double sampleRate, float& b0, float& b1, float& b2, float& a1, float& a2) noexcept {
    const float nyquist = static_cast<float>(sampleRate) * 0.5f;
    const float clampedFreq = std::clamp(freqHz, 20.0f, nyquist * 0.95f);
    const float clampedQ = std::clamp(q, 0.1f, 30.0f);
    const float w0 = 2.0f * pi() * clampedFreq / static_cast<float>(sampleRate);
    const float alpha = std::sin(w0) / (2.0f * clampedQ);
    const float cosW0 = std::cos(w0);
    const float a0 = 1.0f + alpha;
    b0 = alpha / a0;
    b1 = 0.0f;
    b2 = -alpha / a0;
    a1 = (-2.0f * cosW0) / a0;
    a2 = (1.0f - alpha) / a0;
}

// Process one biquad sample Direct Form II transposed or Direct Form I
[[nodiscard]] inline float processBiquad(float in, BiquadState& s, float b0, float b1, float b2, float a1, float a2) noexcept {
    const float out = b0 * in + b1 * s.x1 + b2 * s.x2 - a1 * s.y1 - a2 * s.y2;
    s.x2 = s.x1;
    s.x1 = in;
    s.y2 = s.y1;
    s.y1 = out;
    return out;
}

#if defined(OPENCLAPPER_SSE2)
[[nodiscard]] inline __m128 load2f(const std::array<float, 2>& pair) noexcept {
    double packed = 0.0;
    std::memcpy(&packed, pair.data(), sizeof(double));
    return _mm_castpd_ps(_mm_set_sd(packed));
}

inline void store2f(std::array<float, 2>& pair, __m128 v) noexcept {
    const double packed = _mm_cvtsd_f64(_mm_castps_pd(v));
    std::memcpy(pair.data(), &packed, sizeof(double));
}

// 2-lane [L, R] Direct Form II Transposed biquad step sharing coefficients across stereo channels.
[[nodiscard]] inline __m128 stepBiquad2(
    __m128 x, std::array<float, 2>& s1Pair, std::array<float, 2>& s2Pair,
    float b0, float b1, float b2, float a1, float a2) noexcept {
    const __m128 s1 = load2f(s1Pair);
    const __m128 s2 = load2f(s2Pair);
    const __m128 y = _mm_add_ps(_mm_mul_ps(_mm_set1_ps(b0), x), s1);
    const __m128 nextS1 = _mm_sub_ps(_mm_add_ps(_mm_mul_ps(_mm_set1_ps(b1), x), s2), _mm_mul_ps(_mm_set1_ps(a1), y));
    const __m128 nextS2 = _mm_sub_ps(_mm_mul_ps(_mm_set1_ps(b2), x), _mm_mul_ps(_mm_set1_ps(a2), y));
    store2f(s1Pair, nextS1);
    store2f(s2Pair, nextS2);
    return y;
}
#endif

} // namespace

StereoFrame ImpactSaturator::process(float inL, float inR, float amount, float driveScale, double sampleRate) noexcept {
    const float clampedAmount = std::clamp(amount, 0.0f, 1.0f);
    if (sampleRate != cachedRate) {
        cachedRate = sampleRate;
        coeff2ms = 1.0f - std::exp(-1.0f / std::max(1.0f, 0.002f * static_cast<float>(sampleRate)));
    }

    // Once transient punch has decayed below 1e-5, compression gain is 1.0 and drive is linear (0.03);
    // keep stepping the 2x polyphase halfband so group delay stays continuous without ADAA divisions.
    if (clampedAmount < 1.0e-5f) {
        envDb += coeff2ms * (-100.0f - envDb);
        const auto [upL0, upL1] = leftChan.halfband.upsample(static_cast<double>(inL));
        const auto [upR0, upR1] = rightChan.halfband.upsample(static_cast<double>(inR));
        leftChan.prevU = upL1 * 0.03;
        leftChan.prevF1 = 0.5 * leftChan.prevU * leftChan.prevU;
        rightChan.prevU = upR1 * 0.03;
        rightChan.prevF1 = 0.5 * rightChan.prevU * rightChan.prevU;
        return {
            static_cast<float>(leftChan.halfband.downsample(upL0, upL1)),
            static_cast<float>(rightChan.halfband.downsample(upR0, upR1))
        };
    }

    const float peak = std::max({ std::abs(inL), std::abs(inR), 1.0e-5f });
    const float detDb = 20.0f * std::log10(peak);
    envDb += coeff2ms * (detDb - envDb);

    const float overDb = std::max(0.0f, envDb - (-11.5f));
    const float compDb = (5.8f - overDb * 0.50f) * clampedAmount;
    const float compGain = std::exp2(compDb * (1.0f / 6.0205999f));
    const double drive = 0.03 + static_cast<double>(driveScale * clampedAmount);
    const double invTanhDrive = 1.0 / detail::fastTanhD(drive);

    const auto shapeChannel = [&](double x, ChannelOversampler& ch) {
        const auto [up0, up1] = ch.halfband.upsample(x);
        const double y0 = adaaTanh1(up0 * drive, ch.prevU, ch.prevF1) * invTanhDrive;
        const double y1 = adaaTanh1(up1 * drive, ch.prevU, ch.prevF1) * invTanhDrive;
        return static_cast<float>(ch.halfband.downsample(y0, y1));
    };

    return {
        shapeChannel(static_cast<double>(inL * compGain), leftChan),
        shapeChannel(static_cast<double>(inR * compGain), rightChan)
    };
}

void CoupledPalmResonator::configure(float freqHz, float q, double sampleRate) noexcept {
    const float sr = static_cast<float>(sampleRate);
    const float nyquistGuard = sr * 0.48f;
    // Scale the pole limits and the coupling from 48 kHz, so that the modes act the same at all rates.
    if (sampleRate != cachedRate) {
        cachedRate = sampleRate;
        rateRatio = static_cast<float>(48000.0 / sampleRate);
        rMin = rateRatio == 1.0f ? 0.35f : std::pow(0.35f, rateRatio);
        rMax = rateRatio == 1.0f ? 0.996f : std::pow(0.996f, rateRatio);
    }
    const auto setupMode = [&](float modeHz, float modeQ, float& twoRCos, float& rSq, float& norm) {
        const float clampedHz = std::clamp(modeHz, 20.0f, nyquistGuard);
        const float w = 2.0f * pi() * clampedHz / sr;
        const float cosW = std::cos(w);
        const float r = std::clamp(fastExpNeg(pi() * clampedHz / (std::max(0.4f, modeQ) * sr)), rMin, rMax);
        const float r2 = r * r;
        const float denom = std::max(1.0e-6f, (1.0f + r2) * (1.0f + r2) - 4.0f * r2 * cosW * cosW);
        twoRCos = 2.0f * r * cosW;
        rSq = r2;
        norm = 0.54f * std::sqrt(((1.0f - r2) * denom) / (1.0f + r2));
        return r;
    };
    const float rPrimary = setupMode(freqHz, q, twoRCosA, rSqA, normA);
    (void)setupMode(freqHz * 1.39f, std::min(2.4f, q * 0.45f), twoRCosB, rSqB, normB);
    // The peak gain of each mode increases with the rate squared. Without rateRatio, the loop gain also increases
    // and low notes oscillate above 48 kHz.
    coupling = 0.04f * (1.0f - rPrimary) * rateRatio;
}

// ============================================================================
// GatedStereoReverb
// ============================================================================

void GatedStereoReverb::prepare(double sampleRate) {
    const double safeRate = std::max(1000.0, sampleRate);
    const size_t apMargin = static_cast<size_t>(std::max(8.0, safeRate * 0.001));
    diffL1_.prepare(std::max<size_t>(8, static_cast<size_t>(safeRate * 0.0031)), 0.62f, apMargin);
    diffL2_.prepare(std::max<size_t>(8, static_cast<size_t>(safeRate * 0.0079)), 0.58f, apMargin);
    diffL3_.prepare(std::max<size_t>(8, static_cast<size_t>(safeRate * 0.0113)), 0.54f, apMargin);
    diffR1_.prepare(std::max<size_t>(8, static_cast<size_t>(safeRate * 0.0023)), 0.62f, apMargin);
    diffR2_.prepare(std::max<size_t>(8, static_cast<size_t>(safeRate * 0.0058)), 0.58f, apMargin);
    diffR3_.prepare(std::max<size_t>(8, static_cast<size_t>(safeRate * 0.0097)), 0.54f, apMargin);

    const size_t ringCap = nextPowerOfTwo(static_cast<size_t>(safeRate * 0.0487) + 16);
    delayMask_ = ringCap - 1;
    delayL1_.assign(ringCap, 0.0f);
    delayL2_.assign(ringCap, 0.0f);
    delayL3_.assign(ringCap, 0.0f);
    delayR1_.assign(ringCap, 0.0f);
    delayR2_.assign(ringCap, 0.0f);
    delayR3_.assign(ringCap, 0.0f);

    hpfCoeff_ = static_cast<float>(1.0 - std::exp(-2.0 * pi() * 140.0 / safeRate));
    maxTankClearSamples_ = static_cast<int>(ringCap + diffL3_.buffer.size() + 64);
    cachedSize_ = -1.0f;
    cachedDecayMs_ = -1.0f;
    cachedDamp_ = -1.0f;
    cachedRate_ = safeRate;
    reset();
}

void GatedStereoReverb::reset() noexcept {
    diffL1_.reset();
    diffL2_.reset();
    diffL3_.reset();
    diffR1_.reset();
    diffR2_.reset();
    diffR3_.reset();
    std::fill(delayL1_.begin(), delayL1_.end(), 0.0f);
    std::fill(delayL2_.begin(), delayL2_.end(), 0.0f);
    std::fill(delayL3_.begin(), delayL3_.end(), 0.0f);
    std::fill(delayR1_.begin(), delayR1_.end(), 0.0f);
    std::fill(delayR2_.begin(), delayR2_.end(), 0.0f);
    std::fill(delayR3_.begin(), delayR3_.end(), 0.0f);
    writeL1_ = writeL2_ = writeL3_ = 0;
    writeR1_ = writeR2_ = writeR3_ = 0;
    dampStates_.fill(0.0f);
    hpfStateL_ = hpfStateR_ = 0.0f;
    lfoPhaseL_ = 0.0;
    lfoPhaseR_ = 0.25;
    sampleCounter_ = 0;
    gateEnvelope_ = 1.0f;
    silentTankCount_ = maxTankClearSamples_;
    tankSilent_ = true;
}

void GatedStereoReverb::triggerGate() noexcept {
    sampleCounter_ = 0;
    gateEnvelope_ = 1.0f;
}

StereoFrame GatedStereoReverb::process(
    float inLeft,
    float inRight,
    float size,
    float decayMs,
    float damp,
    float gateMs,
    double sampleRate) noexcept {
    if (delayL1_.empty()) {
        return { inLeft, inRight };
    }

    sampleCounter_++;

    const bool silentIn = std::abs(inLeft) <= 1.0e-12f && std::abs(inRight) <= 1.0e-12f;
    if (silentIn && tankSilent_) {
        return { 0.0f, 0.0f };
    }
    if (!silentIn) {
        tankSilent_ = false;
        silentTankCount_ = 0;
    }

    gateEnvelope_ = 1.0f;
    if (gateMs > 0.0f) {
        const float gateSamples = (gateMs * 0.001f) * static_cast<float>(sampleRate);
        const float releaseSamples = std::max(1.0f, (kReverbGateReleaseMs * 0.001f) * static_cast<float>(sampleRate));
        const float elapsed = static_cast<float>(sampleCounter_);
        if (elapsed >= gateSamples + releaseSamples) {
            gateEnvelope_ = 0.0f;
        } else if (elapsed > gateSamples) {
            const float fade = (elapsed - gateSamples) / releaseSamples;
            gateEnvelope_ = 0.5f * (1.0f + std::cos(pi() * fade));
        }
    }

    if (size != cachedSize_ || decayMs != cachedDecayMs_ || damp != cachedDamp_ || sampleRate != cachedRate_) {
        cachedSize_ = size;
        cachedDecayMs_ = decayMs;
        cachedDamp_ = damp;
        cachedRate_ = sampleRate;
        const double safeRate = std::max(1000.0, sampleRate);
        hpfCoeff_ = static_cast<float>(1.0 - std::exp(-2.0 * pi() * 140.0 / safeRate));

        const double sizeScale = 0.55 + 0.45 * std::clamp(static_cast<double>(size), 0.0, 1.0);
        constexpr std::array<double, 6> kBaseTimesSec{ 0.0297, 0.0371, 0.0439, 0.0313, 0.0419, 0.0487 };
        const double t60Sec = std::max(0.01, static_cast<double>(decayMs) * 0.001);
        dampFactor_ = std::clamp(damp, 0.0f, 0.85f);
        for (size_t i = 0; i < 6; ++i) {
            const double tauSec = kBaseTimesSec[i] * sizeScale;
            delayTapSamples_[i] = tauSec * safeRate;
            loopGi_[i] = static_cast<float>(std::clamp(std::pow(10.0, -3.0 * tauSec / t60Sec), 0.0001, 0.995));
        }
    }

    hpfStateL_ += hpfCoeff_ * (inLeft - hpfStateL_);
    const float cleanInL = inLeft - hpfStateL_;
    hpfStateR_ += hpfCoeff_ * (inRight - hpfStateR_);
    const float cleanInR = inRight - hpfStateR_;

    lfoPhaseL_ += 2.0 * pi() * 0.73 / sampleRate;
    if (lfoPhaseL_ > 2.0 * pi()) lfoPhaseL_ -= 2.0 * pi();
    lfoPhaseR_ += 2.0 * pi() * 0.91 / sampleRate;
    if (lfoPhaseR_ > 2.0 * pi()) lfoPhaseR_ -= 2.0 * pi();

    const double modDepth = 0.000018 * sampleRate;
    const double modL = std::sin(lfoPhaseL_) * modDepth;
    const double modR = std::cos(lfoPhaseR_) * modDepth;

    const float diffInL = diffL3_.processModulated(
        diffL2_.processModulated(diffL1_.processModulated(cleanInL, modL), -0.7 * modL), -0.3 * modL);
    const float diffInR = diffR3_.processModulated(
        diffR2_.processModulated(diffR1_.processModulated(cleanInR, modR), -0.7 * modR), -0.3 * modR);

    const std::array<float, 6> rawOuts{
        readHermiteCircularPow2(delayL1_.data(), delayMask_, delayTapSamples_[0], writeL1_),
        readHermiteCircularPow2(delayL2_.data(), delayMask_, delayTapSamples_[1], writeL2_),
        readHermiteCircularPow2(delayL3_.data(), delayMask_, delayTapSamples_[2], writeL3_),
        readHermiteCircularPow2(delayR1_.data(), delayMask_, delayTapSamples_[3], writeR1_),
        readHermiteCircularPow2(delayR2_.data(), delayMask_, delayTapSamples_[4], writeR2_),
        readHermiteCircularPow2(delayR3_.data(), delayMask_, delayTapSamples_[5], writeR3_)
    };

    const float oneMinusDamp = 1.0f - dampFactor_;
    std::array<float, 6> dampedScaled{};
    float householderSum = 0.0f;
    float tankPeak = std::abs(cleanInL) + std::abs(cleanInR);
    for (size_t i = 0; i < 6; ++i) {
        tankPeak = std::max(tankPeak, std::abs(rawOuts[i]));
        dampStates_[i] = dampStates_[i] * dampFactor_ + rawOuts[i] * oneMinusDamp;
        dampedScaled[i] = dampStates_[i] * loopGi_[i];
        householderSum += dampedScaled[i];
    }
    const float commonMix = householderSum * (1.0f / 3.0f);

    delayL1_[writeL1_] = diffInL * 0.55f + (dampedScaled[0] - commonMix);
    delayL2_[writeL2_] = -diffInL * 0.42f + (dampedScaled[1] - commonMix);
    delayL3_[writeL3_] = diffInL * 0.34f + (dampedScaled[2] - commonMix);
    delayR1_[writeR1_] = diffInR * 0.55f + (dampedScaled[3] - commonMix);
    delayR2_[writeR2_] = diffInR * 0.42f + (dampedScaled[4] - commonMix);
    delayR3_[writeR3_] = -diffInR * 0.34f + (dampedScaled[5] - commonMix);

    writeL1_ = (writeL1_ + 1) & delayMask_;
    writeL2_ = (writeL2_ + 1) & delayMask_;
    writeL3_ = (writeL3_ + 1) & delayMask_;
    writeR1_ = (writeR1_ + 1) & delayMask_;
    writeR2_ = (writeR2_ + 1) & delayMask_;
    writeR3_ = (writeR3_ + 1) & delayMask_;

    if (silentIn) {
        if (tankPeak < 1.0e-8f) {
            if (++silentTankCount_ >= maxTankClearSamples_) {
                tankSilent_ = true;
            }
        } else {
            silentTankCount_ = 0;
        }
    }

    const float wetL = 0.56f * (rawOuts[0] - rawOuts[1] + rawOuts[2]);
    const float wetR = 0.56f * (rawOuts[3] + rawOuts[4] - rawOuts[5]);
    const float outLeft = (wetL - wetR * 0.22f) * gateEnvelope_;
    const float outRight = (wetR - wetL * 0.22f) * gateEnvelope_;
    return { outLeft, outRight };
}

// ============================================================================
// ClapSynth
// ============================================================================

void ClapSynth::prepare(double sampleRate) {
    sampleRate_ = sampleRate;
    constexpr std::array poles{0.99765, 0.96300, 0.57000};
    constexpr std::array gains{0.0990460, 0.2965164, 1.0526913};
    for (size_t i = 0; i < poles.size(); ++i) {
        const auto pole = std::pow(poles[i], 44100.0 / sampleRate);
        pinkPoles_[i] = static_cast<float>(pole);
        pinkGains_[i] = static_cast<float>(gains[i] * (1.0 - pole) / (1.0 - poles[i]));
    }
    lofiStep_ = std::min(1.0, 12000.0 / sampleRate);
    // White noise has a fixed level per sample, so its level per Hz decreases when the rate increases.
    // 48 kHz stays the same.
    whiteScale_ = static_cast<float>(std::sqrt(sampleRate / 48000.0));
    velvetTd_ = std::max(1.5, sampleRate / 16000.0);
    velvetGain_ = static_cast<float>(std::sqrt(0.39 * velvetTd_));
    contactRiseSteps_ = static_cast<float>(1.0 / std::max(1.0, 0.00035 * sampleRate));
    const float srF = static_cast<float>(std::max(1000.0, sampleRate));
    constexpr float kDetuneL = 0.99510202f; // exp2(-8.5 / 1200)
    constexpr float kDetuneR = 1.00550298f; // exp2(9.5 / 1200)
    impactLpCoeffL_ = 1.0f - std::exp(-2.0f * pi() * (340.0f * kDetuneL) / srF);
    impactLpCoeffR_ = 1.0f - std::exp(-2.0f * pi() * (340.0f * kDetuneR) / srF);
    reset();
}

void ClapSynth::reset() noexcept {
    isPlaying_ = false;
    amplitude_ = 0.0f;
    releaseAge_ = -1;
    preHPF_L_.reset();
    preHPF_R_.reset();
    preLPF_L_.reset();
    preLPF_R_.reset();
    preHPF2_L_.reset();
    preHPF2_R_.reset();
    preLPF2_L_.reset();
    preLPF2_R_.reset();
    totalSamplesPlayed_ = 0;
    totalDurationSamples_ = 0;
    mainStartSamples_ = 0;
    burstCount_ = 0;
    std::ranges::for_each(burstFormantStates_, [](BiquadState& s) { s.reset(); });
    palmModalL_.reset();
    palmModalR_.reset();
    toneBloomFilterL_.reset();
    toneBloomFilterR_.reset();
    palmCuppedL_.reset();
    palmCuppedR_.reset();
    palmFlatL_.reset();
    palmFlatR_.reset();
    clickPhase_ = 0.0;
    clickSkinPhase_ = 0.0;
    clickPrevWavelet_ = 0.0f;
    impactNoiseSat_.reset();
    impactToneSat_.reset();
    impactLpL_ = 0.0f;
    impactLpR_ = 0.0f;
    toneHPF_L_.reset();
    toneHPF_R_.reset();
    toneLPF_L_.reset();
    toneLPF_R_.reset();
    lastToneFrequency_ = -1.0f;
    lastToneQ_ = -1.0f;
    lastPalmFormant_ = -99.0f;
    lastToneHPF_ = -1.0f;
    lastToneLPF_ = -1.0f;
    lastHPF_ = -1.0f;
    lastLPF_ = -1.0f;
    lastNoiseResFreq_ = -1.0f;
    lastNoiseResQ_ = -1.0f;
    noiseHPF_L_.reset();
    noiseHPF_R_.reset();
    noiseLPF_L_.reset();
    noiseLPF_R_.reset();
    noiseHPF2_L_.reset();
    noiseHPF2_R_.reset();
    noiseLPF2_L_.reset();
    noiseLPF2_R_.reset();
    noiseResL_.reset();
    noiseResR_.reset();
    pinkLeft_.fill(0.0f);
    pinkRight_.fill(0.0f);
    velvetL_ = { 0, 0, 0, 0x243f6a88U };
    velvetR_ = { 0, 0, 0, 0x85a308d3U };
    granularL_ = {};
    granularR_ = {};
    scoopPrngL_ = 0x517cc1b7U;
    scoopPrngR_ = 0x27220a95U;
    scoopLpL_ = 0.0f;
    scoopLpR_ = 0.0f;
    lofiHeld_ = {};
    lofiPhase_ = 1.0;
    lastBurstStartSample_ = 0;
    cachedVelResp_.fill(-1.0f);
    cachedVelScale_.fill(1.0f);
    preFiltersSettled_ = false;
    noiseFiltersSettled_ = false;
    lastBurstDecayMs_ = -1.0f;
    lastBendSemis_ = -1000.0f;
    lastFormantQ_ = -1.0f;
    for (auto& p : noiseDf2S1_) p.fill(0.0f);
    for (auto& p : noiseDf2S2_) p.fill(0.0f);
    for (auto& p : preDf2S1_) p.fill(0.0f);
    for (auto& p : preDf2S2_) p.fill(0.0f);
    for (auto& p : toneDf2S1_) p.fill(0.0f);
    for (auto& p : toneDf2S2_) p.fill(0.0f);
}

void ClapSynth::trigger(const ClapSynthSettings& settings, int midiNote, float velocity) noexcept {
    reset();
    isPlaying_ = true;
    ampEnabled_ = settings.ampEnabled;
    velocity_ = std::clamp(velocity, 0.0f, 1.0f);
    midiNote_ = std::clamp(midiNote, 0, 127);
    ++triggerCount_;
    const auto spreadQuant = static_cast<uint32_t>(std::lround(std::clamp(settings.preClapSpreadMs, 0.0f, kMaxTimingOffsetMs) * 100.0f));
    const auto decayQuant = static_cast<uint32_t>(std::lround(std::clamp(settings.noiseDecayMs, 1.0f, 5000.0f) * 10.0f));
    const uint32_t timingSalt = (spreadQuant ^ (decayQuant * 0x27d4eb2dU)) * 0x165667b1U;
    // Seed each note like the note that played the same pitch when A4 (69) was the base, so
    // C3 renders sample-for-sample what A4 rendered before.
    const auto seedNote = static_cast<uint32_t>(midiNote_ - kBaseNote + 69);
    prngState_ = 0x9e3779b9U ^ (seedNote * 0x85ebca6bU) ^ (triggerCount_ * 0xc2b2ae35U) ^ timingSalt;
    if (prngState_ == 0) {
        prngState_ = 0x12345678U;
    }

    const float rawPreShiftMs = std::clamp(settings.preShiftMs, 0.0f, 85.0f);
    const float clampedPreShiftMs = ampEnabled_ ? 0.0f : rawPreShiftMs;
    const float clampedCrowd = std::clamp(settings.crowdDensity, 0.0f, 1.0f);
    const bool legacyHands = clampedPreShiftMs <= 0.001f && clampedCrowd <= 0.001f;
    const int baseBursts = std::clamp(settings.preClapCount, 0, 5);
    const int fullHandCount = totalHandCount(settings);
    burstCount_ = legacyHands ? baseBursts : fullHandCount;
    const int shiftedMainSamples = static_cast<int>(std::lround(clampedPreShiftMs * 0.001 * sampleRate_));
    mainStartSamples_ = clampedPreShiftMs > 0.001f ? shiftedMainSamples : 0;
    const float sr = static_cast<float>(sampleRate_);
    const float spreadSamples = flamSpacingMs(baseBursts, settings.preClapSpreadMs) * 0.001f * sr;
    const int maxOffsetSamples = std::max(0, static_cast<int>(std::lround(kMaxTimingOffsetMs * 0.001 * sampleRate_)));

    const float track = std::clamp(settings.keyTracking, 0.0f, 1.0f);
    const float fromRoot = midiNoteToHz(midiNote_) / midiNoteToHz(kBaseNote);
    keyTrackingRatio_ = std::pow(std::max(fromRoot, 1.0e-4f), track);
    const float trackedHz = kBasePitchHz * keyTrackingRatio_;
    const float baseFormantHz = std::clamp(1350.0f + trackedHz * 0.35f, 1000.0f, 2400.0f);

    if (legacyHands) {
        std::ranges::for_each(std::views::iota(0, burstCount_), [&](int i) {
            const auto idx = static_cast<size_t>(i);
            const float jitter = std::clamp(settings.preClapJitter, 0.0f, 1.0f);
            const float jitterTime = nextRandomFloat(prngState_) * 0.5f * jitter * spreadSamples;
            const int start = static_cast<int>(std::lround(static_cast<float>(i) * spreadSamples + jitterTime));
            burstStartSamples_[idx] = std::clamp(start, 0, maxOffsetSamples);
            const float jitterAmp = 1.0f + nextRandomFloat(prngState_) * 0.2f * jitter;
            const float progression = burstCount_ > 1 ? static_cast<float>(i) / static_cast<float>(burstCount_ - 1) : 1.0f;
            const float pressure = 0.63f + 0.37f * progression;
            burstAmplitudes_[idx] = std::clamp(settings.preClapLevel * pressure * jitterAmp, 0.0f, 1.0f);
            const float dir = (i % 2 == 0) ? -1.0f : 1.0f;
            const float spreadFrac = static_cast<float>(i + 1) / static_cast<float>(std::max(1, burstCount_));
            burstPans_[idx] = std::clamp(dir * settings.preClapFlamSpread * spreadFrac, -1.0f, 1.0f);

            const uint32_t handSeed = (prngState_ ^ (static_cast<uint32_t>(i + 1) * 0x9e3779b9U)) * 0x85ebca6bU;
            burstPrngStates_[idx] = handSeed != 0U ? handSeed : 0x6d2b79f5U;
            const float formantVariation = nextRandomFloat(burstPrngStates_[idx]) * 0.08f;
            const float handFormantHz = baseFormantHz * (1.0f + formantVariation);
            auto& coeffs = burstFormantCoeffs_[idx];
            computeBandpassCoeffs(handFormantHz, 0.58f, sampleRate_, coeffs.b0, coeffs.b1, coeffs.b2, coeffs.a1, coeffs.a2);
        });
    }

    if (!legacyHands) {
        const float windowMs = crowdSpreadWindowMs(settings);
        const int crowdMaxSamples = std::max(maxOffsetSamples, static_cast<int>(std::lround(windowMs * 0.001 * sampleRate_)));
        const int preShiftMaxSamples = mainStartSamples_ + maxOffsetSamples;
        const int maxWindowSamples = clampedPreShiftMs > 0.001f ? preShiftMaxSamples : crowdMaxSamples;
        const float spanSamples = std::min(static_cast<float>(maxWindowSamples), windowMs * 0.001f * sr);
        const int extraCount = std::max(0, burstCount_ - baseBursts);
        const float crowdNorm = 1.0f / std::sqrt(1.0f + 0.16f * static_cast<float>(extraCount));
        const float keyFormantScale = std::sqrt(std::clamp(keyTrackingRatio_, 0.5f, 1.8f));

        std::ranges::for_each(std::views::iota(0, burstCount_), [&](int i) {
            const auto idx = static_cast<size_t>(i);
            const bool isExtraHand = i >= baseBursts;
            const float baseJitter = std::clamp(settings.preClapJitter, 0.0f, 1.0f);
            const float crowdJitterFloor = 0.25f + 0.35f * clampedCrowd;
            const float handJitter = (isExtraHand && crowdJitterFloor > baseJitter) ? crowdJitterFloor : baseJitter;
            const float frac = burstCount_ > 1 ? static_cast<float>(i) / static_cast<float>(burstCount_ - 1) : 0.0f;
            const float shapeExp = clampedPreShiftMs > 0.001f ? 0.85f : 1.28f;
            const float curvedFrac = std::pow(frac, shapeExp);
            const float shapedFrac = burstCount_ > 1 ? curvedFrac : 0.0f;
            const float avgStep = spanSamples / static_cast<float>(std::max(1, burstCount_ - 1));
            const float jitterTime = nextRandomFloat(prngState_) * 0.55f * handJitter * avgStep;
            const int candidateStart = static_cast<int>(std::lround(shapedFrac * spanSamples + jitterTime));
            const int rawStart = burstCount_ > 1 ? candidateStart : 0;
            burstStartSamples_[idx] = std::clamp(rawStart, 0, maxWindowSamples);

            float pressure = 0.92f;
            if (clampedPreShiftMs > 0.001f && burstStartSamples_[idx] <= mainStartSamples_) {
                const float leadU = std::clamp(static_cast<float>(burstStartSamples_[idx]) / std::max(1.0f, static_cast<float>(mainStartSamples_)), 0.0f, 1.0f);
                pressure = 0.28f + 0.72f * (leadU * leadU * (3.0f - 2.0f * leadU));
            }
            if (clampedPreShiftMs <= 0.001f) {
                const float relPos = spanSamples > 1.0f ? static_cast<float>(burstStartSamples_[idx]) / spanSamples : 0.0f;
                pressure = 0.96f - 0.38f * relPos;
            }
            const float jitterAmp = 1.0f + nextRandomFloat(prngState_) * 0.22f * handJitter;
            burstAmplitudes_[idx] = std::clamp(settings.preClapLevel * pressure * jitterAmp * crowdNorm, 0.0f, 1.0f);

            const float dir = (i % 2 == 0) ? -1.0f : 1.0f;
            const float panBoost = isExtraHand ? 0.92f * clampedCrowd : 0.45f * clampedCrowd;
            const float panWidth = std::clamp(settings.preClapFlamSpread + panBoost, 0.0f, 1.0f);
            const float golden = std::fmod(0.381966f * static_cast<float>(i + 1), 1.0f);
            const float linearFrac = static_cast<float>(i + 1) / static_cast<float>(std::max(1, burstCount_));
            const float spreadFrac = isExtraHand ? (0.52f + 0.48f * golden) : linearFrac;
            burstPans_[idx] = std::clamp(dir * panWidth * spreadFrac, -1.0f, 1.0f);

            const uint32_t handSeed = (prngState_ ^ (static_cast<uint32_t>(i + 1) * 0x9e3779b9U)) * 0x85ebca6bU;
            burstPrngStates_[idx] = handSeed != 0U ? handSeed : 0x6d2b79f5U;
            const float randFormant = nextRandomFloat(burstPrngStates_[idx]);
            const float goldenFormant = std::fmod(0.61803399f * static_cast<float>(i) + 0.17f, 1.0f);
            const float formantPos = std::clamp(goldenFormant + randFormant * 0.12f, 0.0f, 1.0f);
            const float crowdFormantHz = std::clamp((920.0f + formantPos * (2380.0f - 920.0f)) * keyFormantScale, 920.0f, 2380.0f);
            const float baseHandHz = baseFormantHz * (1.0f + randFormant * 0.08f);
            const float handFormantHz = isExtraHand ? crowdFormantHz : baseHandHz;
            const float extraQ = 0.78f + 0.65f * std::abs(nextRandomFloat(burstPrngStates_[idx]));
            const float handQ = isExtraHand ? extraQ : 0.58f;
            auto& coeffs = burstFormantCoeffs_[idx];
            computeBandpassCoeffs(handFormantHz, handQ, sampleRate_, coeffs.b0, coeffs.b1, coeffs.b2, coeffs.a1, coeffs.a2);
        });
    }

    const uint32_t vSeedL = (prngState_ ^ 0x243f6a88U) * 0x9e3779b1U;
    const uint32_t vSeedR = (prngState_ ^ 0x85a308d3U) * 0xc2b2ae3dU;
    velvetL_.prng = vSeedL != 0U ? vSeedL : 0x243f6a88U;
    velvetR_.prng = vSeedR != 0U ? vSeedR : 0x85a308d3U;
    velvetL_.sampleIndex = 0;
    velvetR_.sampleIndex = 0;
    velvetL_.gridIndex = 0;
    velvetR_.gridIndex = 0;
    velvetL_.nextPulseSample = static_cast<int64_t>(std::floor(nextUniform01(velvetL_.prng) * velvetTd_));
    velvetR_.nextPulseSample = static_cast<int64_t>(std::floor(nextUniform01(velvetR_.prng) * velvetTd_));

    const uint32_t sSeedL = (prngState_ ^ 0x517cc1b7U) * 0x85ebca77U;
    const uint32_t sSeedR = (prngState_ ^ 0x27220a95U) * 0xc2b2ae3dU;
    scoopPrngL_ = sSeedL != 0U ? sSeedL : 0x517cc1b7U;
    scoopPrngR_ = sSeedR != 0U ? sSeedR : 0x27220a95U;

    const uint32_t gSeedL = (prngState_ ^ 0x6a09e667U) * 0x9e3779b1U;
    const uint32_t gSeedR = (prngState_ ^ 0xbb67ae85U) * 0xc2b2ae35U;
    granularL_.prng = gSeedL != 0U ? gSeedL : 0x6a09e667U;
    granularR_.prng = gSeedR != 0U ? gSeedR : 0xbb67ae85U;
    granularL_.samplesToNext = static_cast<int>(nextUniform01(granularL_.prng) * 0.0025 * sampleRate_);
    granularR_.samplesToNext = static_cast<int>(nextUniform01(granularR_.prng) * 0.0025 * sampleRate_);

    const float mainStartMs = static_cast<float>(mainStartSamples_) * 1000.0f / sr;
    int lastBurstSample = 0;
    for (int i = 0; i < burstCount_; ++i) {
        const auto idx = static_cast<size_t>(i);
        lastBurstSample = std::max(lastBurstSample, burstStartSamples_[idx]);
        const float panAngle = (burstPans_[idx] + 1.0f) * (0.25f * pi());
        burstCosPan_[idx] = std::cos(panAngle);
        burstSinPan_[idx] = std::sin(panAngle);
        burstEnv_[idx] = burstAmplitudes_[idx];
    }
    lastBurstStartSample_ = lastBurstSample;
    const float dynamicLastBurstMs = static_cast<float>(lastBurstSample) * 1000.0f / sr;
    const float lastBurstMs = legacyHands ? kMaxTimingOffsetMs : dynamicLastBurstMs;
    const bool hasPreActivity = burstCount_ > 0 || mainStartSamples_ > 0;
    const float preEndMs = std::max(lastBurstMs, mainStartMs) + settings.preClapDecayMs * 4.0f;
    const float burstTailMs = hasPreActivity ? preEndMs : 0.0f;
    const float noiseTailMs = settings.noiseAttackMs + settings.noiseHoldMs + settings.noiseDecayMs * 4.0f;
    float clickScale = 1.0f;
    if (settings.clickType == ClickType::Thump) clickScale = 2.5f;
    if (settings.clickType == ClickType::Snap) clickScale = 2.2f;
    const float clickTailMs = std::clamp(settings.clickDecayMs, 0.2f, 20.0f) * clickScale * 6.0f;
    const float mainTailMs = mainStartMs + std::max({ noiseTailMs, settings.toneDecayMs * 6.0f, clickTailMs, 20.0f });
    const float totalTimeMs = std::max(burstTailMs, mainTailMs);
    totalDurationSamples_ = static_cast<int>(totalTimeMs * 0.001f * sr);
}

StereoFrame ClapSynth::generateNoise(NoiseType type) noexcept {
    const StereoFrame white{nextRandomFloat(prngState_), nextRandomFloat(prngState_)};
    if (type == NoiseType::Pink) {
        const auto filter = [&](float input, std::array<float, 3>& memory) {
            float sum = input * 0.1848f;
            for (size_t i = 0; i < memory.size(); ++i) {
                memory[i] = pinkPoles_[i] * memory[i] + input * pinkGains_[i];
                sum += memory[i];
            }
            return sum * 0.35f;
        };
        return {filter(white.left, pinkLeft_), filter(white.right, pinkRight_)};
    }
    if (type == NoiseType::Velvet) {
        const auto stepVelvet = [&](VelvetChannelState& state) {
            float sample = 0.0f;
            while (state.sampleIndex >= state.nextPulseSample) {
                if (state.sampleIndex == state.nextPulseSample) {
                    const float randPulse = nextRandomFloat(state.prng);
                    const float sign = randPulse >= 0.0f ? 1.0f : -1.0f;
                    sample = sign * velvetGain_;
                }
                ++state.gridIndex;
                const double jitter = nextUniform01(state.prng);
                state.nextPulseSample = static_cast<int64_t>(std::floor((static_cast<double>(state.gridIndex) + jitter) * velvetTd_));
            }
            ++state.sampleIndex;
            return sample;
        };
        return {stepVelvet(velvetL_), stepVelvet(velvetR_)};
    }
    if (type == NoiseType::LoFi) {
        if (lofiPhase_ >= 1.0) {
            lofiPhase_ -= 1.0;
            lofiHeld_ = {std::round(white.left * 15.0f) / 15.0f, std::round(white.right * 15.0f) / 15.0f};
        }
        lofiPhase_ += lofiStep_;
        return lofiHeld_;
    }
    if (type == NoiseType::Granular) {
        const auto stepPink = [&](float input, std::array<float, 3>& memory) {
            float sum = input * 0.1848f;
            std::ranges::for_each(std::views::iota(size_t{ 0 }, memory.size()), [&](size_t i) {
                memory[i] = pinkPoles_[i] * memory[i] + input * pinkGains_[i];
                sum += memory[i];
            });
            return sum * 0.35f;
        };
        const float pinkL = stepPink(white.left, pinkLeft_);
        const float pinkR = stepPink(white.right, pinkRight_);
        const float sr = static_cast<float>(sampleRate_);
        const auto stepGrain = [&](float w, float p, GranularChannelState& g) {
            if (g.samplesToNext <= 0) {
                // Stochastic multi-grain room rattle at ~45-120 Hz grain density
                const double intervalSec = 0.00833 + 0.01389 * nextUniform01(g.prng);
                g.samplesToNext = std::max(1, static_cast<int>(std::lround(intervalSec * sampleRate_)));
                const float tauSec = 0.00125f + 0.00145f * static_cast<float>(nextUniform01(g.prng));
                g.decayMul = std::exp(-1.0f / std::max(1.0f, tauSec * sr));
                g.attackMul = std::exp(-1.0f / std::max(1.0f, 0.00022f * sr));
                g.grainGain = 2.45f + 1.15f * static_cast<float>(nextUniform01(g.prng));
                g.env = 1.0f;
                g.attackEnv = 1.0f;
            }
            --g.samplesToNext;
            const float shapedEnv = g.env * (1.0f - g.attackEnv);
            g.env *= g.decayMul;
            g.attackEnv *= g.attackMul;
            const float bed = 0.22f * w + 0.24f * p;
            const float burstCarrier = 0.80f * w + 0.35f * p;
            return bed + shapedEnv * g.grainGain * burstCarrier;
        };
        return {stepGrain(white.left, pinkL, granularL_), stepGrain(white.right, pinkR, granularR_)};
    }
    return white;
}

float ClapSynth::getEnvelopeProgress() const noexcept {
    if (!isPlaying_ || totalDurationSamples_ <= 0) {
        return 1.0f;
    }
    return std::clamp(static_cast<float>(totalSamplesPlayed_) / static_cast<float>(totalDurationSamples_), 0.0f, 1.0f);
}

void ClapSynth::noteOff(const ClapSynthSettings& settings) noexcept {
    if (!ampEnabled_ || releaseAge_ >= 0) return;
    releaseStart_ = amplitude_;
    releaseSamples_ = static_cast<int>(std::clamp(settings.ampReleaseMs, 0.0f, 20000.0f) * 0.001 * sampleRate_);
    releaseAge_ = 0;
}

StereoFrame ClapSynth::processSample(const ClapSynthSettings& settings, bool* mainHitStarted,
                                     std::array<StereoFrame, 4>* components) noexcept {
    if (components != nullptr) *components = {};

    if (mainHitStarted != nullptr) {
        *mainHitStarted = false;
    }

    if (!isPlaying_) {
        return { 0.0f, 0.0f };
    }

    const auto currentSample = totalSamplesPlayed_++;
    if (mainHitStarted != nullptr && currentSample == mainStartSamples_) {
        *mainHitStarted = true;
    }
    if (!ampEnabled_ && currentSample >= totalDurationSamples_) {
        isPlaying_ = false;
        return { 0.0f, 0.0f };
    }

    if (ampEnabled_) {
        const double attack = std::max(0.0f, settings.ampAttackMs) * 0.001 * sampleRate_;
        const double decay = std::max(0.0f, settings.ampDecayMs) * 0.001 * sampleRate_;
        const float sustain = std::clamp(settings.ampSustain, 0.0f, 1.0f);
        if (releaseAge_ >= 0) {
            if (releaseAge_ >= releaseSamples_) {
                isPlaying_ = false;
                return {};
            }
            amplitude_ = releaseStart_ * (1.0f - static_cast<float>(releaseAge_++) / static_cast<float>(releaseSamples_));
        } else if (currentSample < attack) {
            amplitude_ = static_cast<float>(currentSample / attack);
        } else if (currentSample < attack + decay) {
            amplitude_ = 1.0f - (1.0f - sustain) * static_cast<float>((currentSample - attack) / decay);
        } else {
            amplitude_ = sustain;
        }
    } else {
        amplitude_ = 1.0f;
    }

    std::array<float, 4> layerGains{};
    std::array<bool, 4> layerActive{};
    const bool anySolo = settings.layers[0].solo || settings.layers[1].solo
                      || settings.layers[2].solo || settings.layers[3].solo;
    for (size_t layer = 0; layer < layerGains.size(); ++layer) {
        const auto& control = settings.layers[layer];
        if (!control.mute && (!anySolo || control.solo)) {
            layerActive[layer] = true;
            const float resp = std::clamp(control.velocityResponse, 0.0f, 2.0f);
            if (resp != cachedVelResp_[layer]) {
                cachedVelResp_[layer] = resp;
                cachedVelScale_[layer] = velocity_ == 1.0f ? 1.0f : std::pow(velocity_, resp);
            }
            layerGains[layer] = amplitude_ * cachedVelScale_[layer];
        }
    }

    float burstSignalL = 0.0f;
    float burstSignalR = 0.0f;
    const float sr = static_cast<float>(sampleRate_);
    if (settings.preClapDecayMs != lastBurstDecayMs_) {
        lastBurstDecayMs_ = settings.preClapDecayMs;
        burstDecaySamples_ = std::max(1.0f, lastBurstDecayMs_ * 0.001f * sr);
        maxBurstAge_ = burstDecaySamples_ * 4.0f;
        burstDecayMul_ = fastExpNeg(1.0f / burstDecaySamples_);
    }
    const float maxBurstAge = maxBurstAge_;
    if (burstCount_ > 0 && static_cast<float>(currentSample - lastBurstStartSample_) < maxBurstAge) {
        for (int i = 0; i < burstCount_; ++i) {
            const auto idx = static_cast<size_t>(i);
            const auto age = currentSample - burstStartSamples_[idx];
            if (age < 0 || static_cast<float>(age) >= maxBurstAge) {
                continue;
            }

            const float contact = std::min(1.0f, static_cast<float>(age) * contactRiseSteps_);
            const float handSampleEnv = contact * burstEnv_[idx];
            burstEnv_[idx] *= burstDecayMul_;
            const float rawHand = nextRandomFloat(burstPrngStates_[idx]) * whiteScale_;
            const auto& fc = burstFormantCoeffs_[idx];
            const float formantHand = processBiquad(rawHand, burstFormantStates_[idx], fc.b0, fc.b1, fc.b2, fc.a1, fc.a2) * 1.85f;
            const float handSample = formantHand * handSampleEnv;
            burstSignalL += handSample * burstCosPan_[idx];
            burstSignalR += handSample * burstSinPan_[idx];
        }
    }

    const float mainAge = static_cast<float>(currentSample - mainStartSamples_);
    if (mainStartSamples_ > 0 && settings.preClapLevel > 0.001f) {
        const float releaseSamples = std::max(1.0f, 0.0014f * sr);
        float scoopEnv = 0.0f;
        float leadU = 1.0f;
        if (currentSample <= mainStartSamples_) {
            leadU = static_cast<float>(currentSample) / static_cast<float>(mainStartSamples_);
            scoopEnv = leadU * leadU * (0.35f + 0.65f * leadU);
        } else if (mainAge < releaseSamples * 5.0f) {
            scoopEnv = fastExpNeg(mainAge / releaseSamples);
        }
        if (scoopEnv > 0.0f) {
            const float cutoffHz = std::min(750.0f + 7750.0f * leadU * leadU, sr * 0.45f);
            const float alpha = 1.0f - fastExpNeg(2.0f * pi() * cutoffHz / sr);
            const float rawScoopL = nextRandomFloat(scoopPrngL_) * whiteScale_;
            const float rawScoopR = nextRandomFloat(scoopPrngR_) * whiteScale_;
            scoopLpL_ += alpha * (rawScoopL - scoopLpL_);
            scoopLpR_ += alpha * (rawScoopR - scoopLpR_);
            const float scoopGain = 0.36f * std::clamp(settings.preClapLevel, 0.0f, 1.0f) * scoopEnv;
            burstSignalL += scoopLpL_ * scoopGain;
            burstSignalR += scoopLpR_ * scoopGain;
        }
    }

    const float attackSamples = std::clamp(settings.noiseAttackMs, 0.0f, kMaxTimingOffsetMs) * 0.001f * sr;
    const float holdSamples = std::max(0.0f, settings.noiseHoldMs * 0.001f * sr);
    const float decaySamples = std::max(1.0f, settings.noiseDecayMs * 0.001f * sr);
    const float impact = std::clamp(settings.impactPunch, 0.0f, 1.0f);
    const float noiseEnv = computeNoiseTailEnvelope(
        mainAge, ampEnabled_, attackSamples, holdSamples, decaySamples, settings.noiseCurve);

    const float toneDecaySamples = std::max(1.0f, settings.toneDecayMs * 0.001f * sr);
    const float toneEnv = ampEnabled_ ? 1.0f : fastExpNeg(std::max(0.0f, mainAge) / toneDecaySamples);
    const bool toneWanted = settings.toneLevel > 0.001f && layerActive[0] && (ampEnabled_ || toneEnv > 8.0e-5f);
    const bool noiseFeedActive = (noiseEnv > 0.0f && settings.noiseLevel > 0.0f && layerActive[1]);
    const bool clickMightNeedNoise = mainAge >= 0.0f && mainAge <= 0.095f * sr && settings.clickLevel > 0.001f;
    if (!ampEnabled_ && !toneWanted && !noiseFeedActive && !clickMightNeedNoise
        && currentSample > std::max(lastBurstStartSample_, mainStartSamples_)
        && static_cast<float>(currentSample - lastBurstStartSample_) >= maxBurstAge
        && mainAge > attackSamples + holdSamples + decaySamples
        && (preFiltersSettled_ || !layerActive[3])
        && (noiseFiltersSettled_ || !layerActive[1])) {
        isPlaying_ = false;
        totalSamplesPlayed_ = totalDurationSamples_;
        return {};
    }
    const auto [rawNoiseL, rawNoiseR] = (ampEnabled_ || toneWanted || noiseFeedActive || clickMightNeedNoise || mainAge < 0.0f)
        ? generateNoise(settings.noiseType)
        : StereoFrame{ 0.0f, 0.0f };
    const float hzScale = settings.noiseType == NoiseType::LoFi ? 1.0f : whiteScale_;

    float clickSample = 0.0f;
    const float clampedClickDecayMs = std::clamp(settings.clickDecayMs, 0.2f, 20.0f);
    if (clickMightNeedNoise) {
        const float nyquistClick = sr * 0.45f;
        const bool isSnap = settings.clickType == ClickType::Snap;
        float baseClickHz = std::clamp(settings.clickFreqHz, 200.0f, nyquistClick);
        float chirpRatio = 1.65f;
        float clickGain = 1.56f;
        float waveletMs = std::clamp(clampedClickDecayMs * 1.15f, 0.4f, 1.35f);
        if (settings.clickType == ClickType::Crack) {
            chirpRatio = 2.05f;
            clickGain = 1.85f;
            waveletMs = std::clamp(clampedClickDecayMs * 1.45f, 0.55f, 1.75f);
        }
        if (settings.clickType == ClickType::Thump) {
            baseClickHz = std::clamp(baseClickHz * 0.28f, 140.0f, std::min(480.0f, nyquistClick));
            chirpRatio = 2.20f;
            clickGain = 1.85f;
            waveletMs = clampedClickDecayMs * 2.5f;
        }
        if (isSnap) {
            const float snapNorm = std::clamp(std::log2(std::clamp(settings.clickFreqHz, 1000.0f, 12000.0f) * 0.001f) * 0.27894294f, 0.0f, 1.0f);
            baseClickHz = std::clamp(1850.0f + snapNorm * (3400.0f - 1850.0f), 200.0f, std::min(3400.0f, nyquistClick));
            chirpRatio = 1.18f;
            clickGain = 1.92f;
            waveletMs = std::clamp(2.8f + clampedClickDecayMs * 1.8f, 3.2f, 14.0f);
        }
        const float snapTauMs = std::clamp(1.15f + clampedClickDecayMs * 0.45f, 1.2f, 4.5f);
        const float extendedSupportMs = std::max(waveletMs, isSnap ? snapTauMs * 4.0f : clampedClickDecayMs * 4.5f);
        const float supportMs = (clampedClickDecayMs > 1.2f || isSnap) ? extendedSupportMs : waveletMs;
        const float supportSamples = std::max(4.0f, supportMs * 0.001f * sr);
        // Ramp the onset over one 48 kHz sample and start the wavelet after the ramp.
        // This keeps the onset peak and energy the same at every rate.
        const float onsetSamples = std::max(1.0f, sr / 48000.0f);
        const float onset = std::min(1.0f, (mainAge + 1.0f) / onsetSamples);
        const float age = std::max(0.0f, mainAge + 1.0f - onsetSamples);
        if (age <= supportSamples + 1.0f) {
            float waveletPacket = 0.0f;
            if (age < supportSamples) {
                const float u = age / supportSamples;
                const float legacyTauMs = clampedClickDecayMs > 1.2f ? clampedClickDecayMs : waveletMs * 0.32f;
                const float tauMs = isSnap ? snapTauMs : legacyTauMs;
                const float tauSamples = std::max(2.0f, tauMs * 0.001f * sr);
                const float chirpSpanMs = isSnap ? 0.45f : waveletMs * 0.35f;
                const float chirpEnv = std::exp(-age / std::max(1.5f, chirpSpanMs * 0.001f * sr));
                const float instHz = std::clamp(baseClickHz * (1.0f + (chirpRatio - 1.0f) * chirpEnv), 40.0f, nyquistClick);
                const float wInst = 2.0f * pi() * instHz / sr;
                const float taper = std::cos(0.5f * pi() * u);
                const float minPhaseEnv = std::exp(-age / tauSamples) * taper * taper * onset;
                // Scale the 48 kHz floor, so it acts below the same frequency at every rate.
                const float diffNorm = 1.0f / std::max(0.22f * 48000.0f / sr, 2.0f * std::sin(0.5f * wInst));
                float carrier = static_cast<float>(std::cos(clickPhase_));
                if (settings.clickType == ClickType::Crack && clampedClickDecayMs > 1.2f) {
                    const float tailBlend = std::clamp(age / std::max(1.0f, waveletMs * 0.001f * sr), 0.0f, 1.0f);
                    carrier = carrier * (1.0f - 0.55f * tailBlend) + rawNoiseL * (0.65f * tailBlend);
                }
                waveletPacket = carrier * minPhaseEnv * diffNorm;
                if (isSnap) {
                    // Crisp 0.65 ms flesh-on-thenar skin snap transient atop the 1.85-3.4 kHz cavity pop
                    const float skinHz = std::min(instHz * 2.25f, nyquistClick);
                    const float wSkin = 2.0f * pi() * skinHz / sr;
                    const float skinEnv = std::exp(-age / std::max(1.5f, 0.00065f * sr)) * taper * onset;
                    const float skinDiffNorm = 1.0f / std::max(0.22f * 48000.0f / sr, 2.0f * std::sin(0.5f * wSkin));
                    waveletPacket += static_cast<float>(std::cos(clickSkinPhase_)) * skinEnv * skinDiffNorm * 0.58f;
                    if (onset >= 1.0f) clickSkinPhase_ += static_cast<double>(wSkin);
                }
                if (onset >= 1.0f) clickPhase_ += static_cast<double>(wInst);
            }
            clickSample = (waveletPacket - clickPrevWavelet_) * clickGain * settings.clickLevel;
            clickPrevWavelet_ = waveletPacket;
        }
    }

    // Impact density runs fast (2 ms) log-domain transient compression into 2x oversampled ADAA saturation.
    if (std::abs(settings.noiseHPF - lastHPF_) > 0.1f) {
        lastHPF_ = settings.noiseHPF;
        computeHighpassCoeffs(lastHPF_, sampleRate_, b0_h_, b1_h_, b2_h_, a1_h_, a2_h_);
    }
    if (std::abs(settings.noiseLPF - lastLPF_) > 0.1f) {
        lastLPF_ = settings.noiseLPF;
        computeLowpassCoeffs(lastLPF_, sampleRate_, b0_l_, b1_l_, b2_l_, a1_l_, a2_l_);
    }

    if (settings.pitchBendSemitones != lastBendSemis_) {
        lastBendSemis_ = settings.pitchBendSemitones;
        cachedBendRatio_ = std::abs(lastBendSemis_) > 1.0e-4f
            ? std::exp2(std::clamp(lastBendSemis_, -48.0f, 48.0f) / 12.0f)
            : 1.0f;
    }
    const float bendRatio = cachedBendRatio_;

    float filteredNoiseL = 0.0f;
    float filteredNoiseR = 0.0f;
    if (noiseFeedActive) {
        noiseFiltersSettled_ = false;
        StereoFrame shapedNoise{ rawNoiseL, rawNoiseR };
        if (impact > 0.001f && mainAge < 0.120f * sr) {
            const float attackSat = mainAge >= 0.0f ? fastExpNeg(mainAge / (0.008f * sr)) : 0.0f;
            shapedNoise = impactNoiseSat_.process(rawNoiseL, rawNoiseR, impact * attackSat, 1.15f, sampleRate_);
        }
        const float noiseGain = hzScale * noiseEnv * settings.noiseLevel;
#if defined(OPENCLAPPER_SSE2)
        const std::array<float, 2> inPair{ shapedNoise.left * noiseGain, shapedNoise.right * noiseGain };
        __m128 nV = load2f(inPair);
        nV = stepBiquad2(nV, noiseDf2S1_[0], noiseDf2S2_[0], b0_h_, b1_h_, b2_h_, a1_h_, a2_h_);
        nV = stepBiquad2(nV, noiseDf2S1_[1], noiseDf2S2_[1], b0_h_, b1_h_, b2_h_, a1_h_, a2_h_);
        nV = stepBiquad2(nV, noiseDf2S1_[2], noiseDf2S2_[2], b0_l_, b1_l_, b2_l_, a1_l_, a2_l_);
        nV = stepBiquad2(nV, noiseDf2S1_[3], noiseDf2S2_[3], b0_l_, b1_l_, b2_l_, a1_l_, a2_l_);
        std::array<float, 2> outPair{};
        store2f(outPair, nV);
        filteredNoiseL = outPair[0];
        filteredNoiseR = outPair[1];
#else
        const float totalNoiseL = shapedNoise.left * noiseGain;
        const float totalNoiseR = shapedNoise.right * noiseGain;
        const float filteredHP_L = processBiquad(
            processBiquad(totalNoiseL, noiseHPF_L_, b0_h_, b1_h_, b2_h_, a1_h_, a2_h_),
            noiseHPF2_L_, b0_h_, b1_h_, b2_h_, a1_h_, a2_h_);
        const float filteredHP_R = processBiquad(
            processBiquad(totalNoiseR, noiseHPF_R_, b0_h_, b1_h_, b2_h_, a1_h_, a2_h_),
            noiseHPF2_R_, b0_h_, b1_h_, b2_h_, a1_h_, a2_h_);
        filteredNoiseL = processBiquad(
            processBiquad(filteredHP_L, noiseLPF_L_, b0_l_, b1_l_, b2_l_, a1_l_, a2_l_),
            noiseLPF2_L_, b0_l_, b1_l_, b2_l_, a1_l_, a2_l_);
        filteredNoiseR = processBiquad(
            processBiquad(filteredHP_R, noiseLPF_R_, b0_l_, b1_l_, b2_l_, a1_l_, a2_l_),
            noiseLPF2_R_, b0_l_, b1_l_, b2_l_, a1_l_, a2_l_);
#endif
    } else if (!noiseFiltersSettled_ && layerActive[1]) {
#if defined(OPENCLAPPER_SSE2)
        __m128 nV = _mm_setzero_ps();
        nV = stepBiquad2(nV, noiseDf2S1_[0], noiseDf2S2_[0], b0_h_, b1_h_, b2_h_, a1_h_, a2_h_);
        nV = stepBiquad2(nV, noiseDf2S1_[1], noiseDf2S2_[1], b0_h_, b1_h_, b2_h_, a1_h_, a2_h_);
        nV = stepBiquad2(nV, noiseDf2S1_[2], noiseDf2S2_[2], b0_l_, b1_l_, b2_l_, a1_l_, a2_l_);
        nV = stepBiquad2(nV, noiseDf2S1_[3], noiseDf2S2_[3], b0_l_, b1_l_, b2_l_, a1_l_, a2_l_);
        std::array<float, 2> outPair{};
        store2f(outPair, nV);
        filteredNoiseL = outPair[0];
        filteredNoiseR = outPair[1];
#else
        const float filteredHP_L = processBiquad(
            processBiquad(0.0f, noiseHPF_L_, b0_h_, b1_h_, b2_h_, a1_h_, a2_h_),
            noiseHPF2_L_, b0_h_, b1_h_, b2_h_, a1_h_, a2_h_);
        const float filteredHP_R = processBiquad(
            processBiquad(0.0f, noiseHPF_R_, b0_h_, b1_h_, b2_h_, a1_h_, a2_h_),
            noiseHPF2_R_, b0_h_, b1_h_, b2_h_, a1_h_, a2_h_);
        filteredNoiseL = processBiquad(
            processBiquad(filteredHP_L, noiseLPF_L_, b0_l_, b1_l_, b2_l_, a1_l_, a2_l_),
            noiseLPF2_L_, b0_l_, b1_l_, b2_l_, a1_l_, a2_l_);
        filteredNoiseR = processBiquad(
            processBiquad(filteredHP_R, noiseLPF_R_, b0_l_, b1_l_, b2_l_, a1_l_, a2_l_),
            noiseLPF2_R_, b0_l_, b1_l_, b2_l_, a1_l_, a2_l_);
#endif
    }

    if (!ampEnabled_ && mainAge >= 0.0f && (filteredNoiseL != 0.0f || filteredNoiseR != 0.0f)) {
        const float snapSamples = 0.0022f * sr;
        if (mainAge < snapSamples) {
            const float snap = 1.0f + 2.0f * (1.0f - mainAge / snapSamples);
            filteredNoiseL *= snap;
            filteredNoiseR *= snap;
        }
    }

    if (!noiseFiltersSettled_ && layerActive[1] && mainAge >= 0.0f && settings.noiseResonance > 0.001f) {
        const float resonance = std::clamp(settings.noiseResonance, 0.0f, 1.0f);
        const float resQ = 2.5f + resonance * 19.5f;
        const float nyquistGuard = sr * 0.45f;
        const float resFreq = std::clamp(kBasePitchHz * keyTrackingRatio_ * bendRatio, 40.0f, nyquistGuard);
        if (std::abs(resFreq - lastNoiseResFreq_) > 0.4f || std::abs(resQ - lastNoiseResQ_) > 0.02f) {
            lastNoiseResFreq_ = resFreq;
            lastNoiseResQ_ = resQ;
            constexpr float kResDetuneL = 0.99654026f; // exp2(-6 / 1200)
            constexpr float kResDetuneR = 1.00347175f; // exp2(6 / 1200)
            computeBandpassCoeffs(std::clamp(resFreq * kResDetuneL, 40.0f, nyquistGuard), resQ, sampleRate_,
                                  b0_nr_, b1_nr_, b2_nr_, a1_nr_, a2_nr_);
            computeBandpassCoeffs(std::clamp(resFreq * kResDetuneR, 40.0f, nyquistGuard), resQ, sampleRate_,
                                  b0_nrr_, b1_nrr_, b2_nrr_, a1_nrr_, a2_nrr_);
            noiseResGain_ = resonance * (0.85f + 0.45f * std::sqrt(resQ));
        }
        const float resL = b0_nr_ * (filteredNoiseL - noiseResL_.x2) - a1_nr_ * noiseResL_.y1 - a2_nr_ * noiseResL_.y2;
        noiseResL_.x2 = noiseResL_.x1;
        noiseResL_.x1 = filteredNoiseL;
        noiseResL_.y2 = noiseResL_.y1;
        noiseResL_.y1 = resL;
        const float resR = b0_nrr_ * (filteredNoiseR - noiseResR_.x2) - a1_nrr_ * noiseResR_.y1 - a2_nrr_ * noiseResR_.y2;
        noiseResR_.x2 = noiseResR_.x1;
        noiseResR_.x1 = filteredNoiseR;
        noiseResR_.y2 = noiseResR_.y1;
        noiseResR_.y1 = resR;
        filteredNoiseL += resL * noiseResGain_;
        filteredNoiseR += resR * noiseResGain_;
    }

    if (!noiseFeedActive && !noiseFiltersSettled_ && mainAge > attackSamples + holdSamples + decaySamples) {
        const float tailState = std::abs(filteredNoiseL) + std::abs(filteredNoiseR)
            + std::abs(noiseDf2S1_[3][0]) + std::abs(noiseDf2S1_[3][1])
            + std::abs(noiseLPF2_L_.y1) + std::abs(noiseLPF2_L_.y2)
            + std::abs(noiseResL_.y1) + std::abs(noiseResL_.y2);
        if (tailState < 1.0e-8f) {
            noiseFiltersSettled_ = true;
        }
    }

    float toneSampleL = 0.0f;
    float toneSampleR = 0.0f;
    if (mainAge >= 0.0f && toneWanted) {
        const float pitchDecaySamples = std::max(1.0f, std::clamp(settings.tonePitchDecayMs, 3.0f, 600.0f) * 0.001f * sr);
        const float pitchSemitones = std::abs(settings.tonePitchEnv) > 1.0e-4f
            ? (std::clamp(settings.tonePitchEnv, -24.0f, 24.0f) * fastExpNeg(mainAge / pitchDecaySamples))
            : 0.0f;
        const float pitchRatio = std::abs(pitchSemitones) > 1.0e-3f ? std::exp2(pitchSemitones * (1.0f / 12.0f)) : 1.0f;
        const float nyquistGuard = sr * 0.48f;
        const float fundamental = std::clamp(kBasePitchHz * keyTrackingRatio_ * pitchRatio * bendRatio,
                                             20.0f, nyquistGuard);
        const float toneQ = std::clamp(settings.toneQ, 0.5f, 12.0f);
        const float palmFormant = std::clamp(settings.palmFormant, -1.0f, 1.0f);
        constexpr float detuneL = 0.99510202f; // exp2(-8.5 / 1200)
        constexpr float detuneR = 1.00550298f; // exp2(9.5 / 1200)
        if (std::abs(fundamental - lastToneFrequency_) > 1.2f || std::abs(toneQ - lastToneQ_) > 0.01f) {
            lastToneFrequency_ = fundamental;
            lastToneQ_ = toneQ;
            const float fundL = std::clamp(fundamental * detuneL, 20.0f, nyquistGuard);
            const float fundR = std::clamp(fundamental * detuneR, 20.0f, nyquistGuard);
            palmModalL_.configure(fundL, toneQ, sampleRate_);
            palmModalR_.configure(fundR, toneQ, sampleRate_);
            const float bloomBaseHz = std::clamp(980.0f + fundamental * 0.28f, 900.0f, 1700.0f);
            const float bloomHzL = std::clamp(bloomBaseHz * 0.92f, 900.0f, 1700.0f);
            const float bloomHzR = std::clamp(bloomBaseHz * 1.08f, 900.0f, 1700.0f);
            computeBandpassCoeffs(bloomHzL, 0.72f, sampleRate_, bloomCoeffsL_.b0, bloomCoeffsL_.b1, bloomCoeffsL_.b2, bloomCoeffsL_.a1, bloomCoeffsL_.a2);
            computeBandpassCoeffs(bloomHzR, 0.72f, sampleRate_, bloomCoeffsR_.b0, bloomCoeffsR_.b1, bloomCoeffsR_.b2, bloomCoeffsR_.a1, bloomCoeffsR_.a2);
        }
        if (std::abs(palmFormant) > 0.0005f
            && (std::abs(palmFormant - lastPalmFormant_) > 0.005f || std::abs(toneQ - lastFormantQ_) > 0.01f)) {
            lastPalmFormant_ = palmFormant;
            lastFormantQ_ = toneQ;
            const float amount = std::abs(palmFormant);
            const float keyScale = 0.85f + 0.15f * std::clamp(keyTrackingRatio_, 0.5f, 1.6f);
            const float maxFormantHz = std::min(2350.0f, nyquistGuard);
            const float cuppedHz = std::clamp((1020.0f + 150.0f * palmFormant) * keyScale, 870.0f, std::min(1380.0f, maxFormantHz));
            const float flatHz = std::clamp((1920.0f + 340.0f * palmFormant) * keyScale, 1520.0f, maxFormantHz);
            const float cavityQ = 1.85f + 2.65f * amount + 0.15f * std::min(toneQ, 8.0f);
            computeBandpassCoeffs(std::clamp(cuppedHz * 0.96f, 860.0f, maxFormantHz), cavityQ, sampleRate_,
                                  palmCuppedCoeffsL_.b0, palmCuppedCoeffsL_.b1, palmCuppedCoeffsL_.b2, palmCuppedCoeffsL_.a1, palmCuppedCoeffsL_.a2);
            computeBandpassCoeffs(std::clamp(cuppedHz * 1.04f, 860.0f, maxFormantHz), cavityQ, sampleRate_,
                                  palmCuppedCoeffsR_.b0, palmCuppedCoeffsR_.b1, palmCuppedCoeffsR_.b2, palmCuppedCoeffsR_.a1, palmCuppedCoeffsR_.a2);
            computeBandpassCoeffs(std::clamp(flatHz * 0.96f, 860.0f, maxFormantHz), cavityQ, sampleRate_,
                                  palmFlatCoeffsL_.b0, palmFlatCoeffsL_.b1, palmFlatCoeffsL_.b2, palmFlatCoeffsL_.a1, palmFlatCoeffsL_.a2);
            computeBandpassCoeffs(std::clamp(flatHz * 1.04f, 860.0f, maxFormantHz), cavityQ, sampleRate_,
                                  palmFlatCoeffsR_.b0, palmFlatCoeffsR_.b1, palmFlatCoeffsR_.b2, palmFlatCoeffsR_.a1, palmFlatCoeffsR_.a2);
        }
        const float impulse = mainAge < 1.0f ? 2.2f : 0.0f;
        const float knockEnv = fastExpNeg(mainAge / std::max(1.0f, 0.006f * sr));
        const float modalDriveWeight = 0.30f + 0.70f * knockEnv;
        const float knockL = palmModalL_.process(impulse + rawNoiseL * modalDriveWeight);
        const float knockR = palmModalR_.process(impulse + rawNoiseR * modalDriveWeight);
        const float bloomMix = 1.0f / (1.0f + 0.12f * std::max(0.0f, toneQ - 2.0f));
        const float bloomL = processBiquad(rawNoiseL * hzScale, toneBloomFilterL_,
                                           bloomCoeffsL_.b0, bloomCoeffsL_.b1, bloomCoeffsL_.b2, bloomCoeffsL_.a1, bloomCoeffsL_.a2)
            * (0.70f * bloomMix);
        const float bloomR = processBiquad(rawNoiseR * hzScale, toneBloomFilterR_,
                                           bloomCoeffsR_.b0, bloomCoeffsR_.b1, bloomCoeffsR_.b2, bloomCoeffsR_.a1, bloomCoeffsR_.a2)
            * (0.70f * bloomMix);
        float formantL = 0.0f;
        float formantR = 0.0f;
        const float formantAmount = std::abs(palmFormant);
        if (formantAmount > 0.0005f) {
            const float negBias = std::max(0.0f, -palmFormant);
            const float posBias = std::max(0.0f, palmFormant);
            const float cuppedGain = formantAmount * (0.32f + 1.65f * negBias);
            const float flatGain = formantAmount * (0.28f + 1.65f * posBias);
            const float exciteWeight = 0.38f + 0.62f * knockEnv;
            const float exciteL = impulse * 0.35f + rawNoiseL * hzScale * exciteWeight;
            const float exciteR = impulse * 0.35f + rawNoiseR * hzScale * exciteWeight;
            const float cupL = processBiquad(exciteL, palmCuppedL_, palmCuppedCoeffsL_.b0, palmCuppedCoeffsL_.b1, palmCuppedCoeffsL_.b2, palmCuppedCoeffsL_.a1, palmCuppedCoeffsL_.a2);
            const float cupR = processBiquad(exciteR, palmCuppedR_, palmCuppedCoeffsR_.b0, palmCuppedCoeffsR_.b1, palmCuppedCoeffsR_.b2, palmCuppedCoeffsR_.a1, palmCuppedCoeffsR_.a2);
            const float fltL = processBiquad(exciteL, palmFlatL_, palmFlatCoeffsL_.b0, palmFlatCoeffsL_.b1, palmFlatCoeffsL_.b2, palmFlatCoeffsL_.a1, palmFlatCoeffsL_.a2);
            const float fltR = processBiquad(exciteR, palmFlatR_, palmFlatCoeffsR_.b0, palmFlatCoeffsR_.b1, palmFlatCoeffsR_.b2, palmFlatCoeffsR_.a1, palmFlatCoeffsR_.a2);
            formantL = cupL * cuppedGain + fltL * flatGain;
            formantR = cupR * cuppedGain + fltR * flatGain;
        }
        float thumpL = 0.0f;
        float thumpR = 0.0f;
        const float lowBoxTrim = 1.0f - 0.46f * formantAmount;
        if (impact > 0.001f && mainAge < 0.050f * sr) {
            impactLpL_ += impactLpCoeffL_ * (rawNoiseL * hzScale - impactLpL_);
            impactLpR_ += impactLpCoeffR_ * (rawNoiseR * hzScale - impactLpR_);
            const float thumpEnv = fastExpNeg(mainAge / (0.016f * sr));
            thumpL = impactLpL_ * thumpEnv * impact * 2.2f * lowBoxTrim;
            thumpR = impactLpR_ * thumpEnv * impact * 2.2f * lowBoxTrim;
        }
        const float knockGain = (1.28f + 0.45f * std::min(toneQ, 6.0f) * (1.0f / 6.0f)) * (1.0f - 0.56f * formantAmount);
        toneSampleL = knockL * knockGain + bloomL + formantL + thumpL;
        toneSampleR = knockR * knockGain + bloomR + formantR + thumpR;
        if (impact > 0.001f && mainAge < 0.090f * sr) {
            const auto satTone = impactToneSat_.process(toneSampleL, toneSampleR, impact * knockEnv, 0.75f, sampleRate_);
            toneSampleL = satTone.left;
            toneSampleR = satTone.right;
        }
        if (std::abs(settings.toneHPF - lastToneHPF_) > 0.5f || lastToneHPF_ < 0.0f) {
            lastToneHPF_ = settings.toneHPF;
            computeHighpassCoeffs(lastToneHPF_, sampleRate_, b0_th_, b1_th_, b2_th_, a1_th_, a2_th_);
        }
        if (std::abs(settings.toneLPF - lastToneLPF_) > 0.5f || lastToneLPF_ < 0.0f) {
            lastToneLPF_ = settings.toneLPF;
            computeLowpassCoeffs(lastToneLPF_, sampleRate_, b0_tl_, b1_tl_, b2_tl_, a1_tl_, a2_tl_);
        }
#if defined(OPENCLAPPER_SSE2)
        {
            const std::array<float, 2> tIn{ toneSampleL, toneSampleR };
            __m128 tV = load2f(tIn);
            tV = stepBiquad2(tV, toneDf2S1_[0], toneDf2S2_[0], b0_th_, b1_th_, b2_th_, a1_th_, a2_th_);
            tV = stepBiquad2(tV, toneDf2S1_[1], toneDf2S2_[1], b0_tl_, b1_tl_, b2_tl_, a1_tl_, a2_tl_);
            std::array<float, 2> tOut{};
            store2f(tOut, tV);
            toneSampleL = tOut[0];
            toneSampleR = tOut[1];
        }
#else
        toneSampleL = processBiquad(toneSampleL, toneHPF_L_, b0_th_, b1_th_, b2_th_, a1_th_, a2_th_);
        toneSampleL = processBiquad(toneSampleL, toneLPF_L_, b0_tl_, b1_tl_, b2_tl_, a1_tl_, a2_tl_);
        toneSampleR = processBiquad(toneSampleR, toneHPF_R_, b0_th_, b1_th_, b2_th_, a1_th_, a2_th_);
        toneSampleR = processBiquad(toneSampleR, toneLPF_R_, b0_tl_, b1_tl_, b2_tl_, a1_tl_, a2_tl_);
#endif
        const float bodyLevel = toneEnv * settings.toneLevel;
        toneSampleL *= bodyLevel;
        toneSampleR *= bodyLevel;
    }

    if (settings.noiseStereoWidth != 1.0f && (filteredNoiseL != 0.0f || filteredNoiseR != 0.0f)) {
        const float mid = (filteredNoiseL + filteredNoiseR) * 0.5f;
        const float side = (filteredNoiseL - filteredNoiseR) * 0.5f * settings.noiseStereoWidth;
        filteredNoiseL = mid + side;
        filteredNoiseR = mid - side;
    }

    float preLeft = 0.0f;
    float preRight = 0.0f;
    if (burstSignalL != 0.0f || burstSignalR != 0.0f) {
        preFiltersSettled_ = false;
    }
    if (!preFiltersSettled_ && layerActive[3]) {
#if defined(OPENCLAPPER_SSE2)
        const std::array<float, 2> pIn{ burstSignalL, burstSignalR };
        __m128 pV = load2f(pIn);
        pV = stepBiquad2(pV, preDf2S1_[0], preDf2S2_[0], b0_h_, b1_h_, b2_h_, a1_h_, a2_h_);
        pV = stepBiquad2(pV, preDf2S1_[1], preDf2S2_[1], b0_h_, b1_h_, b2_h_, a1_h_, a2_h_);
        pV = stepBiquad2(pV, preDf2S1_[2], preDf2S2_[2], b0_l_, b1_l_, b2_l_, a1_l_, a2_l_);
        pV = stepBiquad2(pV, preDf2S1_[3], preDf2S2_[3], b0_l_, b1_l_, b2_l_, a1_l_, a2_l_);
        std::array<float, 2> pOut{};
        store2f(pOut, pV);
        preLeft = pOut[0];
        preRight = pOut[1];
#else
        const float preHighL = processBiquad(
            processBiquad(burstSignalL, preHPF_L_, b0_h_, b1_h_, b2_h_, a1_h_, a2_h_),
            preHPF2_L_, b0_h_, b1_h_, b2_h_, a1_h_, a2_h_);
        const float preHighR = processBiquad(
            processBiquad(burstSignalR, preHPF_R_, b0_h_, b1_h_, b2_h_, a1_h_, a2_h_),
            preHPF2_R_, b0_h_, b1_h_, b2_h_, a1_h_, a2_h_);
        preLeft = processBiquad(
            processBiquad(preHighL, preLPF_L_, b0_l_, b1_l_, b2_l_, a1_l_, a2_l_),
            preLPF2_L_, b0_l_, b1_l_, b2_l_, a1_l_, a2_l_);
        preRight = processBiquad(
            processBiquad(preHighR, preLPF_R_, b0_l_, b1_l_, b2_l_, a1_l_, a2_l_),
            preLPF2_R_, b0_l_, b1_l_, b2_l_, a1_l_, a2_l_);
#endif
        if (settings.noiseStereoWidth != 1.0f) {
            const float preMid = (preLeft + preRight) * 0.5f;
            const float preSide = (preLeft - preRight) * 0.5f * settings.noiseStereoWidth;
            preLeft = preMid + preSide;
            preRight = preMid - preSide;
        }
        if (burstSignalL == 0.0f && burstSignalR == 0.0f
            && currentSample > std::max(lastBurstStartSample_, mainStartSamples_)
            && std::abs(preLeft) + std::abs(preRight)
               + std::abs(preDf2S1_[3][0]) + std::abs(preDf2S1_[3][1])
               + std::abs(preLPF2_L_.y1) + std::abs(preLPF2_L_.y2)
               + std::abs(preLPF2_R_.y1) + std::abs(preLPF2_R_.y2) < 1.0e-8f) {
            preFiltersSettled_ = true;
        }
    }

    const std::array<StereoFrame, 4> layers{{
        {toneSampleL * layerGains[0], toneSampleR * layerGains[0]},
        {filteredNoiseL * layerGains[1], filteredNoiseR * layerGains[1]},
        {clickSample * layerGains[2], clickSample * layerGains[2]},
        {preLeft * layerGains[3], preRight * layerGains[3]}
    }};
    // Leave the limiter some room. Factory levels are trimmed again on the way out.
    constexpr float kHeadroom = 0.12f;
    std::array<StereoFrame, 4> scaled{};
    for (size_t layer = 0; layer < layers.size(); ++layer) {
        scaled[layer].left = layers[layer].left * kHeadroom;
        scaled[layer].right = layers[layer].right * kHeadroom;
    }
    if (!ampEnabled_ && totalDurationSamples_ > 0) {
        const int fadeSamples = std::max(1, static_cast<int>(0.004 * sampleRate_));
        const int remaining = totalDurationSamples_ - static_cast<int>(currentSample);
        if (remaining < fadeSamples) {
            const float fade = std::clamp(static_cast<float>(remaining) / static_cast<float>(fadeSamples), 0.0f, 1.0f);
            for (auto& layer : scaled) {
                layer.left *= fade;
                layer.right *= fade;
            }
        }
    }
    if (components != nullptr) *components = scaled;
    StereoFrame mix;
    for (const auto& layer : scaled) {
        mix.left += layer.left;
        mix.right += layer.right;
    }
    if (!std::isfinite(mix.left) || !std::isfinite(mix.right)) {
        palmModalL_.reset();
        palmModalR_.reset();
        toneBloomFilterL_.reset();
        toneBloomFilterR_.reset();
        palmCuppedL_.reset();
        palmCuppedR_.reset();
        palmFlatL_.reset();
        palmFlatR_.reset();
        clickPhase_ = 0.0;
        clickSkinPhase_ = 0.0;
        clickPrevWavelet_ = 0.0f;
        return {};
    }
    return mix;
}

void ClapSynth::renderBlock(
    std::vector<float>& leftOut,
    std::vector<float>& rightOut,
    const ClapSynthSettings& settings,
    float velocity,
    int midiNote) noexcept {
    trigger(settings, midiNote, velocity);

    leftOut.resize(totalDurationSamples_);
    rightOut.resize(totalDurationSamples_);

    for (int i = 0; i < totalDurationSamples_; ++i) {
        const auto frame = processSample(settings);
        leftOut[i] = frame.left;
        rightOut[i] = frame.right;
    }
}

} // namespace openclapper::core
