#include "Effects.h"
#include <algorithm>
#include <cmath>
#include <numbers>
#include <ranges>

namespace openclapper::core {

namespace {

[[nodiscard]] inline float dbToLin(float db) noexcept {
    return std::pow(10.0f, db / 20.0f);
}

[[nodiscard]] inline float linToDb(float lin) noexcept {
    return 20.0f * std::log10(std::max(lin, 1e-6f));
}

} // namespace

// ============================================================================
// DistortionShaper
// ============================================================================

namespace {

struct NonlinearEval {
    double f0 = 0.0;
    double f1 = 0.0;
    double f2 = 0.0;
};

[[nodiscard]] inline double evalLi2Half(double p) noexcept {
    // 20-term unrolled Horner evaluation of Li_2(p) on [0, 0.5] (< 1.2e-9 truncation error).
    double s = p * (1.0 / 400.0);
    s = p * ((1.0 / 361.0) + s);
    s = p * ((1.0 / 324.0) + s);
    s = p * ((1.0 / 289.0) + s);
    s = p * ((1.0 / 256.0) + s);
    s = p * ((1.0 / 225.0) + s);
    s = p * ((1.0 / 196.0) + s);
    s = p * ((1.0 / 169.0) + s);
    s = p * ((1.0 / 144.0) + s);
    s = p * ((1.0 / 121.0) + s);
    s = p * ((1.0 / 100.0) + s);
    s = p * ((1.0 / 81.0) + s);
    s = p * ((1.0 / 64.0) + s);
    s = p * ((1.0 / 49.0) + s);
    s = p * ((1.0 / 36.0) + s);
    s = p * ((1.0 / 25.0) + s);
    s = p * ((1.0 / 16.0) + s);
    s = p * ((1.0 / 9.0) + s);
    s = p * ((1.0 / 4.0) + s);
    return p * (1.0 + s);
}

[[nodiscard]] inline NonlinearEval evalCurve(DistortionType type, double u) noexcept {
    if (type == DistortionType::Tape) {
        const double c = std::clamp(u, -18.0, 18.0);
        const double w = std::abs(c);
        const double sign = c >= 0.0 ? 1.0 : -1.0;
        const double e = std::exp(-2.0 * w);
        const double invOnePlusE = 1.0 / (1.0 + e);
        const double t = sign * (1.0 - e) * invOnePlusE;
        const double ln1pe = std::log1p(e);
        const double lc = w + ln1pe - std::numbers::ln2;
        const double p = e * invOnePlusE;
        const double li2P = evalLi2Half(p);
        constexpr double kR0 = (std::numbers::pi * std::numbers::pi) / 24.0;
        const double rW = 0.5 * li2P + 0.25 * ln1pe * ln1pe;
        const double gAbs = 0.5 * w * w - w * std::numbers::ln2 + (kR0 - rW);
        return {
            t + 0.18 * t * t,
            0.18 * c + lc - 0.18 * t,
            0.09 * c * c + sign * gAbs - 0.18 * lc
        };
    }

    if (type == DistortionType::Tube) {
        const double c = std::clamp(u, -40.0, 40.0);
        if (c >= 0.0) {
            const double ln1p = std::log1p(c);
            return {
                1.3 * (c / (1.0 + c)),
                1.3 * (c - ln1p),
                1.3 * (0.5 * c * c - (1.0 + c) * ln1p + c)
            };
        }
        constexpr double a = 0.45;
        constexpr double scale = 1.3 / a;
        constexpr double invA = 1.0 / a;
        constexpr double invA2 = 1.0 / (a * a);
        const double oneMinusAx = 1.0 - a * c;
        const double lnTerm = std::log(oneMinusAx);
        return {
            1.3 * (c / oneMinusAx),
            scale * (-c - invA * lnTerm),
            scale * (-0.5 * c * c + invA2 * (oneMinusAx * lnTerm + a * c))
        };
    }

    if (type == DistortionType::HardClip) {
        if (u > 1.0) {
            return { 1.0, u - 0.5, 0.5 * u * u - 0.5 * u + (1.0 / 6.0) };
        }
        if (u < -1.0) {
            return { -1.0, -u - 0.5, -0.5 * u * u - 0.5 * u - (1.0 / 6.0) };
        }
        return { u, 0.5 * u * u, (1.0 / 6.0) * u * u * u };
    }

    const double c = std::clamp(u, -64.0, 64.0);
    const double s = std::sin(c);
    return { s, 1.0 - std::cos(c), c - s };
}

} // namespace

void DistortionShaper::reset() noexcept {
    stage1_.reset();
    stage2_.reset();
    u1_ = u2_ = 0.0;
    f1Prev1_ = f2Prev1_ = f2Prev2_ = 0.0;
    lastType_ = -1;
    primed_ = false;
    toneFilterState_ = 0.0f;
    dcX_ = 0.0;
    dcY_ = 0.0;
    wetDelay_.fill(0.0f);
    wetWrite_ = 0;
    silentSamples_ = 64;
}

float DistortionShaper::processSample(
    float input,
    DistortionType type,
    float drive,
    float tone,
    double sampleRate) noexcept {
    if (drive <= 0.001f) {
        return input;
    }

    if (std::abs(input) <= 1.0e-12f) {
        if (silentSamples_ >= 64) {
            return 0.0f;
        }
        if (std::abs(dcY_) + std::abs(dcX_) + static_cast<double>(std::abs(toneFilterState_)) < 1.0e-9) {
            ++silentSamples_;
            if (silentSamples_ >= 64) {
                reset();
                return 0.0f;
            }
        }
    } else {
        silentSamples_ = 0;
    }

    const int typeInt = static_cast<int>(type);
    if (typeInt != lastType_) {
        lastType_ = typeInt;
        primed_ = false;
    }

    if (typeInt != cachedCoeffType_ || drive != cachedDrive_ || tone != cachedTone_ || sampleRate != cachedRate_) {
        cachedCoeffType_ = typeInt;
        cachedDrive_ = drive;
        cachedTone_ = tone;
        cachedRate_ = sampleRate;

        const double gain = static_cast<double>(dbToLin(drive * 28.0f));
        double preScale = 1.0;
        if (type == DistortionType::Tape) preScale = 1.2;
        if (type == DistortionType::HardClip) preScale = 1.5;
        if (type == DistortionType::Wavefold) preScale = 0.7 * std::numbers::pi;
        totalScale_ = gain * preScale;

        compGain_ = 1.0f / (1.0f + drive * 0.8f);
        if (type == DistortionType::HardClip) compGain_ = 1.0f / (1.0f + drive * 0.35f);
        if (type == DistortionType::Wavefold) compGain_ = 1.0f / (1.0f + drive * 0.45f);

        const double safeRate = std::max(1.0, sampleRate);
        if (std::abs(tone) > 0.01f) {
            toneAlpha_ = 1.0f - std::pow(1.0f - std::clamp(std::abs(tone) * 0.5f, 0.01f, 0.9f),
                                         static_cast<float>(48000.0 / safeRate));
        } else {
            toneAlpha_ = 0.0f;
        }
        dcPole_ = std::exp(-2.0 * std::numbers::pi * 25.0 / safeRate);
        const float lag = std::min(30.0f, static_cast<float>(3.15 * std::max(0.0, sampleRate / 48000.0 - 1.0)));
        lagWhole_ = static_cast<size_t>(lag);
        lagFrac_ = lag - static_cast<float>(lagWhole_);
    }

    // 4x polyphase half-band oversampling + singularity-free ADAA2 suppresses even/odd harmonic foldback.
    const auto [s2_0, s2_1] = stage1_.upsample(static_cast<double>(input));
    const auto [s4_0, s4_1] = stage2_.upsample(s2_0);
    const auto [s4_2, s4_3] = stage2_.upsample(s2_1);
    const std::array<double, 4> u4{
        s4_0 * totalScale_,
        s4_1 * totalScale_,
        s4_2 * totalScale_,
        s4_3 * totalScale_
    };

    if (!primed_) {
        const auto init = evalCurve(type, u4[0]);
        u1_ = u2_ = u4[0];
        f1Prev1_ = init.f1;
        f2Prev1_ = f2Prev2_ = init.f2;
        primed_ = true;
    }

    const auto halfHat = [&](double a, double f1A, double f2A, double b, double f2B) noexcept {
        const double d = b - a;
        if (std::abs(d) > 1.0e-4) {
            return (f2B - f2A - d * f1A) / (d * d);
        }
        return 0.5 * evalCurve(type, (2.0 * a + b) * (1.0 / 3.0)).f0;
    };

    std::array<double, 4> y4{};
    for (size_t i = 0; i < 4; ++i) {
        const double u0 = u4[i];
        const auto cur = evalCurve(type, u0);
        y4[i] = halfHat(u1_, f1Prev1_, f2Prev1_, u0, cur.f2)
              + halfHat(u1_, f1Prev1_, f2Prev1_, u2_, f2Prev2_);
        u2_ = u1_;
        f2Prev2_ = f2Prev1_;
        u1_ = u0;
        f1Prev1_ = cur.f1;
        f2Prev1_ = cur.f2;
    }

    const double d2_0 = stage2_.downsample(y4[0], y4[1]);
    const double d2_1 = stage2_.downsample(y4[2], y4[3]);
    float output = static_cast<float>(stage1_.downsample(d2_0, d2_1)) * compGain_;

    if (toneAlpha_ > 0.0f) {
        toneFilterState_ += toneAlpha_ * (output - toneFilterState_);
        const float highBoost = output + (output - toneFilterState_) * (tone * 1.5f);
        output = tone < 0.0f ? toneFilterState_ : highBoost;
    }

    const double outD = static_cast<double>(output);
    const double blocked = outD - dcX_ + dcPole_ * dcY_;
    dcX_ = outD;
    dcY_ = blocked;

    constexpr size_t kMask = 31u;
    wetDelay_[wetWrite_] = static_cast<float>(blocked);
    const float newer = wetDelay_[(wetWrite_ - lagWhole_) & kMask];
    const float older = wetDelay_[(wetWrite_ - lagWhole_ - 1) & kMask];
    wetWrite_ = (wetWrite_ + 1) & kMask;
    return newer + lagFrac_ * (older - newer);
}

// ============================================================================
// StereoCompressor
// ============================================================================

void StereoCompressor::prepare(double sampleRate) {
    sampleRate_ = std::max(1.0, sampleRate);
    cachedAttackMs_ = -1.0f;
    cachedReleaseMs_ = -1.0f;
    cachedMakeupDb_ = -100.0f;
    reset();
}

void StereoCompressor::reset() noexcept {
    envelopeDb_ = -100.0f;
}

void StereoCompressor::process(float& left, float& right, const CompressorSettings& settings) noexcept {
    if (settings.attackMs != cachedAttackMs_) {
        cachedAttackMs_ = settings.attackMs;
        attackCoeff_ = std::exp(-1.0f / (std::max(0.1f, cachedAttackMs_) * 0.001f * static_cast<float>(sampleRate_)));
    }
    if (settings.releaseMs != cachedReleaseMs_) {
        cachedReleaseMs_ = settings.releaseMs;
        releaseCoeff_ = std::exp(-1.0f / (std::max(1.0f, cachedReleaseMs_) * 0.001f * static_cast<float>(sampleRate_)));
    }
    if (settings.makeupDb != cachedMakeupDb_) {
        cachedMakeupDb_ = settings.makeupDb;
        makeupLin_ = dbToLin(cachedMakeupDb_);
    }

    const float peak = std::max(std::abs(left), std::abs(right));
    if (peak <= 1.0e-6f && envelopeDb_ <= -99.9f) {
        envelopeDb_ = -120.0f;
        if (peak == 0.0f)
            return;
        const float staticGain = (1.0f - settings.mix) + makeupLin_ * settings.mix;
        left *= staticGain;
        right *= staticGain;
        return;
    }

    const float dryL = left;
    const float dryR = right;
    const float rms = std::sqrt(0.5f * (left * left + right * right));
    const float detectorSignal = peak * 0.82f + rms * 0.18f;
    const float inputDb = linToDb(detectorSignal);

    const float coeff = inputDb > envelopeDb_ ? attackCoeff_ : releaseCoeff_;
    envelopeDb_ = inputDb + coeff * (envelopeDb_ - inputDb);

    float gainDb = 0.0f;
    if (envelopeDb_ > settings.thresholdDb && settings.ratio > 1.0f) {
        const float overDb = envelopeDb_ - settings.thresholdDb;
        gainDb = -overDb * (1.0f - (1.0f / settings.ratio));
    }

    const float totalGainLin = gainDb == 0.0f ? makeupLin_ : (dbToLin(gainDb) * makeupLin_);
    left = dryL * (1.0f - settings.mix) + (left * totalGainLin) * settings.mix;
    right = dryR * (1.0f - settings.mix) + (right * totalGainLin) * settings.mix;
}

void ThreeBandEq::prepare(double sampleRate) noexcept {
    sampleRate_ = std::max(8000.0, sampleRate);
    glideCoeff_ = 1.0f - std::exp(-1.0f / (0.020f * static_cast<float>(sampleRate_)));
    reset();
}

void ThreeBandEq::reset() noexcept {
    std::ranges::for_each(bands_, [](Band& band) {
        band.z1L = band.z2L = band.z1R = band.z2R = 0.0;
        band.b0 = 1.0;
        band.b1 = band.b2 = band.a1 = band.a2 = 0.0;
        band.lastTargetHz = -1.0f;
        band.initialized = false;
        band.settled = false;
        band.isUnity = true;
    });
}

void ThreeBandEq::updateBand(Band& band, BandType type, float minHz, float maxHz,
                             float targetHz, float targetDb) noexcept {
    const float clampedHz = std::clamp(std::isfinite(targetHz) ? targetHz : minHz,
                                       minHz, std::min(maxHz, static_cast<float>(sampleRate_ * 0.45)));
    const float clampedDb = std::clamp(std::isfinite(targetDb) ? targetDb : 0.0f, -12.0f, 12.0f);
    if (clampedHz != band.lastTargetHz) {
        band.lastTargetHz = clampedHz;
        band.lastTargetLogFreq = std::log(clampedHz);
        band.settled = false;
    }
    const float targetLogFreq = band.lastTargetLogFreq;
    if (!band.initialized) {
        band.smoothedLogFreq = targetLogFreq;
        band.smoothedDb = clampedDb;
        band.initialized = true;
        band.settled = false;
    } else if (band.settled && std::abs(clampedDb - band.smoothedDb) <= 1.0e-5f) {
        return;
    } else {
        band.settled = false;
        band.smoothedLogFreq += glideCoeff_ * (targetLogFreq - band.smoothedLogFreq);
        band.smoothedDb += glideCoeff_ * (clampedDb - band.smoothedDb);
        if (std::abs(targetLogFreq - band.smoothedLogFreq) <= 1.0e-5f
            && std::abs(clampedDb - band.smoothedDb) <= 1.0e-4f) {
            band.smoothedLogFreq = targetLogFreq;
            band.smoothedDb = clampedDb;
            band.settled = true;
        }
    }

    if (std::abs(band.smoothedDb) < 0.005f) {
        band.b0 = 1.0;
        band.b1 = band.b2 = band.a1 = band.a2 = 0.0;
        band.isUnity = true;
        return;
    }
    band.isUnity = false;

    const double freq = static_cast<double>(std::exp(band.smoothedLogFreq));
    const double omega = 2.0 * std::numbers::pi * std::clamp(freq / sampleRate_, 1.0e-5, 0.45);
    const double sn = std::sin(omega);
    const double cs = std::cos(omega);
    const double amp = std::pow(10.0, static_cast<double>(band.smoothedDb) / 40.0);

    if (type == BandType::peak) {
        const double alpha = sn / (2.0 * 0.9);
        const double invA0 = 1.0 / (1.0 + alpha / amp);
        band.b0 = (1.0 + alpha * amp) * invA0;
        band.b1 = (-2.0 * cs) * invA0;
        band.b2 = (1.0 - alpha * amp) * invA0;
        band.a1 = band.b1;
        band.a2 = (1.0 - alpha / amp) * invA0;
        return;
    }

    const double alpha = sn * (0.5 * std::numbers::sqrt2);
    const double twoRootAmpAlpha = 2.0 * std::sqrt(amp) * alpha;
    if (type == BandType::lowShelf) {
        const double invA0 = 1.0 / ((amp + 1.0) + (amp - 1.0) * cs + twoRootAmpAlpha);
        band.b0 = (amp * ((amp + 1.0) - (amp - 1.0) * cs + twoRootAmpAlpha)) * invA0;
        band.b1 = (2.0 * amp * ((amp - 1.0) - (amp + 1.0) * cs)) * invA0;
        band.b2 = (amp * ((amp + 1.0) - (amp - 1.0) * cs - twoRootAmpAlpha)) * invA0;
        band.a1 = (-2.0 * ((amp - 1.0) + (amp + 1.0) * cs)) * invA0;
        band.a2 = ((amp + 1.0) + (amp - 1.0) * cs - twoRootAmpAlpha) * invA0;
        return;
    }

    const double invA0 = 1.0 / ((amp + 1.0) - (amp - 1.0) * cs + twoRootAmpAlpha);
    band.b0 = (amp * ((amp + 1.0) + (amp - 1.0) * cs + twoRootAmpAlpha)) * invA0;
    band.b1 = (-2.0 * amp * ((amp - 1.0) + (amp + 1.0) * cs)) * invA0;
    band.b2 = (amp * ((amp + 1.0) + (amp - 1.0) * cs - twoRootAmpAlpha)) * invA0;
    band.a1 = (2.0 * ((amp - 1.0) - (amp + 1.0) * cs)) * invA0;
    band.a2 = ((amp + 1.0) - (amp - 1.0) * cs - twoRootAmpAlpha) * invA0;
}

void ThreeBandEq::filterBand(Band& band, float& left, float& right) noexcept {
    if (band.isUnity && band.z1L == 0.0 && band.z2L == 0.0 && band.z1R == 0.0 && band.z2R == 0.0)
        return;

    const double xL = static_cast<double>(left);
    const double yL = band.b0 * xL + band.z1L;
    band.z1L = band.b1 * xL - band.a1 * yL + band.z2L;
    band.z2L = band.b2 * xL - band.a2 * yL;
    left = std::isfinite(yL) ? static_cast<float>(yL) : 0.0f;

    const double xR = static_cast<double>(right);
    const double yR = band.b0 * xR + band.z1R;
    band.z1R = band.b1 * xR - band.a1 * yR + band.z2R;
    band.z2R = band.b2 * xR - band.a2 * yR;
    right = std::isfinite(yR) ? static_cast<float>(yR) : 0.0f;
}

void ThreeBandEq::process(float& left, float& right, const ThreeBandEqSettings& settings) noexcept {
    updateBand(bands_[0], BandType::lowShelf, 25.0f, 400.0f, settings.lowFreqHz, settings.lowGainDb);
    updateBand(bands_[1], BandType::peak, 200.0f, 6000.0f, settings.midFreqHz, settings.midGainDb);
    updateBand(bands_[2], BandType::highShelf, 1760.0f, 18000.0f, settings.highFreqHz, settings.highGainDb);
    filterBand(bands_[0], left, right);
    filterBand(bands_[1], left, right);
    filterBand(bands_[2], left, right);
}

// ============================================================================
// BrickwallLimiter
// ============================================================================

void BrickwallLimiter::prepare(double sampleRate) {
    sampleRate_ = std::max(1.0, sampleRate);
    cachedCeilingDb_ = -100.0f;
    cachedReleaseMs_ = -1.0f;
    reset();
}

void BrickwallLimiter::reset() noexcept {
    delayL_.fill(0.0f);
    delayR_.fill(0.0f);
    tpHistL_.fill(0.0f);
    tpHistR_.fill(0.0f);
    scDelay_.fill(1.0f);
    minWindow_.fill(1.0f);
    smoothBuf_.fill(1.0f);
    writePos_ = 0;
    tpPos_ = 0;
    scPos_ = 0;
    minPos_ = 0;
    smoothPos_ = 0;
    envGain_ = 1.0f;
    appliedGain_ = 1.0f;
    tpHotCountdown_ = 0;
    minNonOneCount_ = 0;
    smoothNonOneCount_ = 0;
}

void BrickwallLimiter::process(float& left, float& right, const LimiterSettings& settings) noexcept {
    const float delayedL = delayL_[writePos_];
    const float delayedR = delayR_[writePos_];
    delayL_[writePos_] = left;
    delayR_[writePos_] = right;
    writePos_ = (writePos_ + 1) & 63u;

    tpPos_ = (tpPos_ + 7) & 7u;
    tpHistL_[tpPos_] = left;
    tpHistR_[tpPos_] = right;

    if (settings.ceilingDb != cachedCeilingDb_) {
        cachedCeilingDb_ = settings.ceilingDb;
        ceiling_ = dbToLin(cachedCeilingDb_);
    }
    if (settings.releaseMs != cachedReleaseMs_) {
        cachedReleaseMs_ = settings.releaseMs;
        releaseCoeff_ = std::exp(-1.0f / (std::max(1.0f, cachedReleaseMs_) * 0.001f * static_cast<float>(sampleRate_)));
    }

    const float samplePeak = std::max(std::abs(left), std::abs(right));
    if (samplePeak * 1.66f > ceiling_)
        tpHotCountdown_ = 8;

    float desiredGain = 1.0f;
    if (settings.enabled && tpHotCountdown_ > 0) {
        --tpHotCountdown_;
        // 4x polyphase Hamming-windowed sinc true-peak detector catches inter-sample overshoots.
        constexpr std::array<std::array<float, 8>, 3> kTruePeakPhases{{
            { -0.01094f, 0.04517f, -0.14368f, 0.89501f, 0.27766f, -0.08123f, 0.02335f, -0.00534f },
            { -0.01054f, 0.04647f, -0.15245f, 0.61652f, 0.61652f, -0.15245f, 0.04647f, -0.01054f },
            { -0.00534f, 0.02335f, -0.08123f, 0.27766f, 0.89501f, -0.14368f, 0.04517f, -0.01094f }
        }};
        float truePeak = samplePeak;
        for (const auto& coeffs : kTruePeakPhases) {
            float accL = 0.0f;
            float accR = 0.0f;
            for (size_t m = 0; m < 8; ++m) {
                const size_t idx = (tpPos_ + m) & 7u;
                accL += coeffs[m] * tpHistL_[idx];
                accR += coeffs[m] * tpHistR_[idx];
            }
            truePeak = std::max({ truePeak, std::abs(accL), std::abs(accR) });
        }
        if (truePeak > ceiling_ && truePeak > 1.0e-6f)
            desiredGain = ceiling_ / truePeak;
    }

    const float scTarget = scDelay_[scPos_];
    scDelay_[scPos_] = desiredGain;
    if (++scPos_ == scDelay_.size()) scPos_ = 0;

    if (minWindow_[minPos_] < 1.0f) --minNonOneCount_;
    minWindow_[minPos_] = scTarget;
    if (scTarget < 1.0f) ++minNonOneCount_;
    if (++minPos_ == minWindow_.size()) minPos_ = 0;
    const float holdTarget = minNonOneCount_ == 0 ? 1.0f : *std::ranges::min_element(minWindow_);

    if (holdTarget < envGain_) {
        envGain_ = holdTarget;
    } else if (envGain_ < 1.0f || holdTarget < 1.0f) {
        envGain_ = holdTarget + releaseCoeff_ * (envGain_ - holdTarget);
        if (holdTarget >= 1.0f && envGain_ >= 0.9999999f)
            envGain_ = 1.0f;
    }

    if (smoothBuf_[smoothPos_] < 1.0f) --smoothNonOneCount_;
    smoothBuf_[smoothPos_] = envGain_;
    if (envGain_ < 1.0f) ++smoothNonOneCount_;
    if (++smoothPos_ == smoothBuf_.size()) smoothPos_ = 0;

    if (!settings.enabled) {
        left = delayedL;
        right = delayedR;
        appliedGain_ = 1.0f;
        return;
    }

    float smoothGain = 1.0f;
    if (smoothNonOneCount_ > 0) {
        double sumGain = 0.0;
        for (float g : smoothBuf_) sumGain += static_cast<double>(g);
        smoothGain = static_cast<float>(sumGain * (1.0 / static_cast<double>(smoothBuf_.size())));
    }
    appliedGain_ = smoothGain;

    left = std::clamp(delayedL * smoothGain, -ceiling_, ceiling_);
    right = std::clamp(delayedR * smoothGain, -ceiling_, ceiling_);
}

void BrickwallLimiter::processZeroLatency(float& left, float& right, const LimiterSettings& settings) noexcept {
    if (!settings.enabled) {
        appliedGain_ = 1.0f;
        return;
    }
    if (settings.ceilingDb != cachedCeilingDb_) {
        cachedCeilingDb_ = settings.ceilingDb;
        ceiling_ = dbToLin(cachedCeilingDb_);
    }
    const float peak = std::max(std::abs(left), std::abs(right));
    if (peak <= ceiling_ && envGain_ >= 0.9999999f) {
        envGain_ = 1.0f;
        appliedGain_ = 1.0f;
        return;
    }
    if (settings.releaseMs != cachedReleaseMs_) {
        cachedReleaseMs_ = settings.releaseMs;
        releaseCoeff_ = std::exp(-1.0f / (std::max(1.0f, cachedReleaseMs_) * 0.001f * static_cast<float>(sampleRate_)));
    }
    const float desiredGain = (peak > ceiling_ && peak > 1.0e-6f) ? (ceiling_ / peak) : 1.0f;
    envGain_ = desiredGain < envGain_ ? desiredGain : (desiredGain + releaseCoeff_ * (envGain_ - desiredGain));
    appliedGain_ = envGain_;
    left = std::clamp(left * envGain_, -ceiling_, ceiling_);
    right = std::clamp(right * envGain_, -ceiling_, ceiling_);
}

// ============================================================================
// Host-Synced Reverse Clap Swell Helper
// ============================================================================

bool shouldTriggerReverse(
    ReverseSyncMode mode,
    bool manualCue,
    double ppqPosition,
    double beatsPerBar) noexcept {
    if (mode == ReverseSyncMode::Off) {
        return manualCue;
    }
    if (mode == ReverseSyncMode::Beat4Auto) {
        const double barBeats = beatsPerBar > 0.0 ? beatsPerBar : 4.0;
        const double beatInBar = std::fmod(ppqPosition, barBeats);
        return beatInBar >= (barBeats - 1.0 - 0.05);
    }
    return true;
}

double reverseTargetPpq(
    ReverseSyncMode mode,
    double ppqPosition,
    double beatsPerBar) noexcept {
    const double barBeats = beatsPerBar > 0.0 ? beatsPerBar : 4.0;
    switch (mode) {
        case ReverseSyncMode::Beat4Auto: {
            const double currentBar = std::floor(ppqPosition / barBeats);
            return (currentBar + 1.0) * barBeats;
        }
        case ReverseSyncMode::BeatEnd:
            return std::floor(ppqPosition) + 1.0;
        case ReverseSyncMode::HalfBeat:
            return (std::floor(ppqPosition * 2.0) + 1.0) / 2.0;
        case ReverseSyncMode::QuarterBeat:
            return (std::floor(ppqPosition * 4.0) + 1.0) / 4.0;
        case ReverseSyncMode::Off:
        default:
            return ppqPosition + 1.0;
    }
}

int computeSyncedReverseSamples(
    ReverseSyncMode mode,
    double ppqPosition,
    double bpm,
    double beatsPerBar,
    double sampleRate) noexcept {
    if (mode == ReverseSyncMode::Off || bpm <= 0.0) {
        return static_cast<int>(sampleRate * 0.45); // Default 450 ms
    }
    const double targetPpq = reverseTargetPpq(mode, ppqPosition, beatsPerBar);
    const double beatsUntilTarget = std::max(0.01, targetPpq - ppqPosition);
    const double secondsUntilTarget = beatsUntilTarget * (60.0 / bpm);
    return std::max(32, static_cast<int>(secondsUntilTarget * sampleRate));
}

} // namespace openclapper::core
