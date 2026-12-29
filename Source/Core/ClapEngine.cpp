#include "ClapEngine.h"
#include <algorithm>
#include <bit>
#include <cmath>

namespace openclapper::core {

namespace {

[[nodiscard]] inline float dbToLin(float db) noexcept {
    return std::pow(10.0f, db / 20.0f);
}

} // namespace

// ============================================================================
// ClapEngine
// ============================================================================

void ClapEngine::prepare(double sampleRate) {
    sampleRate_ = sampleRate;
    for (auto& voice : voices_) {
        voice.synth.prepare(sampleRate);
    }
    reverseSynth_.prepare(sampleRate);
    reverb_.prepare(sampleRate);
    distL_.reset();
    distR_.reset();
    eq_.prepare(sampleRate);
    compressor_.prepare(sampleRate);
    limiter_.prepare(sampleRate);

    const int maxReverseSamples = static_cast<int>(sampleRate * 2.0);
    reverseBufferL_.assign(maxReverseSamples, 0.0f);
    reverseBufferR_.assign(maxReverseSamples, 0.0f);
    const size_t minEchoSamples = std::max<size_t>(16, static_cast<size_t>(sampleRate * 2.0) + 2);
    size_t pow2EchoSamples = 16;
    while (pow2EchoSamples < minEchoSamples)
        pow2EchoSamples <<= 1;
    echoMask_ = pow2EchoSamples - 1;
    echoBufferL_.assign(pow2EchoSamples, 0.0f);
    echoBufferR_.assign(pow2EchoSamples, 0.0f);
    echoWriteIndex_ = 0;
    fadeSamples_ = std::max(1, static_cast<int>(std::lround(sampleRate * 0.003)));
    reset();
}

void ClapEngine::reset() noexcept {
    for (auto& voice : voices_) {
        voice.synth.reset();
        voice.triggerOrder = 0;
        voice.sustained = false;
    }
    activeVoicesMask_ = 0;
    rolls_ = {};
    fadeLeft_ = 0;
    masterGain_ = -1.0f;
    sustainDown_ = false;
    fallbackPpq_ = 0.0;
    hasTransportPosition_ = false;
    pendingTrigger_ = false;
    voiceOrderCounter_ = 0;
    lastTriggeredVoice_ = 0;
    reverb_.reset();
    distL_.reset();
    distR_.reset();
    eq_.reset();
    compressor_.reset();
    limiter_.reset();
    std::fill(echoBufferL_.begin(), echoBufferL_.end(), 0.0f);
    std::fill(echoBufferR_.begin(), echoBufferR_.end(), 0.0f);
    echoWriteIndex_ = 0;
    componentDelay_ = {};
    componentDelayPos_ = 0;
    reversePlayHead_ = -1;
    reverseDuration_ = 0;
    isReversing_ = false;
    currentPeak_ = 0.0f;
    currentLimiterGain_ = 1.0f;
    currentBeatPhase_ = 0.0f;
    currentClapProgress_ = 1.0f;
    ccVolume_ = 1.0f;
    ccBrightness_ = 1.0f;
}

void ClapEngine::panic() noexcept {
    for (auto& voice : voices_) {
        voice.synth.reset();
        voice.triggerOrder = 0;
        voice.sustained = false;
    }
    activeVoicesMask_ = 0;
    rolls_ = {};
    fadeLeft_ = 0;
    sustainDown_ = false;
    pendingTrigger_ = false;
    voiceOrderCounter_ = 0;
    reversePlayHead_ = -1;
    reverseDuration_ = 0;
    isReversing_ = false;
    std::fill(echoBufferL_.begin(), echoBufferL_.end(), 0.0f);
    std::fill(echoBufferR_.begin(), echoBufferR_.end(), 0.0f);
    echoWriteIndex_ = 0;
    componentDelay_ = {};
    componentDelayPos_ = 0;
    reverb_.reset();
    distL_.reset();
    distR_.reset();
    eq_.reset();
    compressor_.reset();
    limiter_.reset();
    currentPeak_ = 0.0f;
    currentLimiterGain_ = 1.0f;
    currentClapProgress_ = 1.0f;
}

void ClapEngine::allNotesOff(const EngineSettings& settings) noexcept {
    rolls_ = {};
    sustainDown_ = false;
    for (std::size_t i = 0; i < voices_.size(); ++i) {
        auto& voice = voices_[i];
        voice.sustained = false;
        if (!voice.synth.isPlaying()) continue;
        if (settings.synth.ampEnabled) {
            voice.synth.noteOff(settings.synth);
            if (!voice.synth.isPlaying())
                activeVoicesMask_ &= ~(uint32_t{ 1 } << static_cast<uint32_t>(i));
        } else {
            voice.synth.reset();
            activeVoicesMask_ &= ~(uint32_t{ 1 } << static_cast<uint32_t>(i));
        }
    }
}

void ClapEngine::setSustain(bool down, const EngineSettings& settings) noexcept {
    sustainDown_ = down;
    if (down) return;
    for (auto& voice : voices_) {
        if (!voice.sustained) continue;
        voice.sustained = false;
        if (voice.synth.isPlaying())
            voice.synth.noteOff(settings.synth);
    }
}

void ClapEngine::triggerClap(
    const EngineSettings& settings,
    double samplePpq,
    double bpm,
    double beatsPerBar,
    float velocity,
    int midiNote,
    bool reverseCue) noexcept {
    pendingTrigger_ = true;
    triggerSerial_++;
    currentClapProgress_ = 0.0f;
    reverb_.triggerGate();

    const auto fadeOut = [this](const Voice& voice) {
        if (!voice.synth.isPlaying()) return;
        fading_ = voice;
        fadeLeft_ = fadeSamples_;
    };
    if (settings.chokeGroup > 0) {
        for (std::size_t i = 0; i < voices_.size(); ++i) {
            auto& active = voices_[i];
            if (active.chokeGroup == settings.chokeGroup) {
                fadeOut(active);
                active.synth.reset();
                activeVoicesMask_ &= ~(uint32_t{ 1 } << static_cast<uint32_t>(i));
            }
        }
    }
    const std::size_t voiceIndex = allocateVoice();
    auto& voice = voices_[voiceIndex];
    fadeOut(voice);

    // Check if reverse sync should be engaged
    const bool engageReverse = shouldTriggerReverse(settings.effects.reverseMode, reverseCue, samplePpq, beatsPerBar);
    if (engageReverse && settings.effects.reverseMode != ReverseSyncMode::Off) {
        reverseDuration_ = computeSyncedReverseSamples(settings.effects.reverseMode, samplePpq, bpm, beatsPerBar, sampleRate_);
        reverseDuration_ = std::min(reverseDuration_, static_cast<int>(reverseBufferL_.size()));

        // Buffers and the preview voice are prepared before audio processing.
        auto preview = settings.synth;
        preview.ampEnabled = false;
        reverseSynth_.trigger(preview, midiNote, velocity);
        int copyCount = 0;
        while (copyCount < reverseDuration_ && reverseSynth_.isPlaying()) {
            const auto frame = reverseSynth_.processSample(preview);
            if (!reverseSynth_.isPlaying()) break;
            reverseBufferL_[copyCount] = frame.left;
            reverseBufferR_[copyCount++] = frame.right;
        }
        std::reverse(reverseBufferL_.begin(), reverseBufferL_.begin() + copyCount);
        std::reverse(reverseBufferR_.begin(), reverseBufferR_.begin() + copyCount);
        // End the reversed hit on the beat and ramp over its length.
        for (int i = reverseDuration_ - 1; i >= 0; --i) {
            const int source = i - (reverseDuration_ - copyCount);
            const float gain = static_cast<float>(source) / static_cast<float>(copyCount) * settings.effects.reverseMix;
            reverseBufferL_[i] = source >= 0 ? reverseBufferL_[source] * gain : 0.0f;
            reverseBufferR_[i] = source >= 0 ? reverseBufferR_[source] * gain : 0.0f;
        }
        reversePlayHead_ = 0;
        isReversing_ = true;
    }

    voice.synth.trigger(settings.synth, midiNote, velocity);
    if (voice.synth.isPlaying())
        activeVoicesMask_ |= (uint32_t{ 1 } << static_cast<uint32_t>(voiceIndex));
    else
        activeVoicesMask_ &= ~(uint32_t{ 1 } << static_cast<uint32_t>(voiceIndex));
    voice.auditionSamples = reverseCue ? static_cast<int>(sampleRate_ * 0.15) : 0;
    voice.note = midiNote;
    voice.chokeGroup = settings.chokeGroup;
    voice.sustained = false;
    voice.triggerOrder = ++voiceOrderCounter_;
    lastTriggeredVoice_ = voiceIndex;
}

std::size_t ClapEngine::allocateVoice() const noexcept {
    for (std::size_t i = 0; i < voices_.size(); ++i) {
        if (!voices_[i].synth.isPlaying()) {
            return i;
        }
    }

    std::size_t oldestVoice = 0;
    for (std::size_t i = 1; i < voices_.size(); ++i) {
        if (voices_[i].triggerOrder < voices_[oldestVoice].triggerOrder) {
            oldestVoice = i;
        }
    }
    return oldestVoice;
}

void ClapEngine::handleMidi(const EngineSettings& settings, const Transport& transport, const MidiTrigger& trigger) noexcept {
    if (transport.ppqPosition && hasTransportPosition_
        && std::abs(*transport.ppqPosition - fallbackPpq_) > 2.0 / sampleRate_)
        rolls_ = {};
    if (transport.ppqPosition) fallbackPpq_ = *transport.ppqPosition;
    hasTransportPosition_ = transport.ppqPosition.has_value();
    if (trigger.noteOff) {
        for (auto& voice : voices_) {
            if (voice.note == trigger.noteNumber && voice.channel == trigger.channel) {
                if (sustainDown_ && settings.synth.ampEnabled)
                    voice.sustained = true;
                else
                    voice.synth.noteOff(settings.synth);
            }
        }
        for (auto& roll : rolls_)
            if (roll.trigger.noteNumber == trigger.noteNumber && roll.trigger.channel == trigger.channel)
                roll.remaining = 0;
        return;
    }

    const int velocity = std::clamp(static_cast<int>(std::lround(trigger.velocity * 127.0f)), 0, 127);
    if (!trigger.audition && (trigger.noteNumber < settings.keyLow || trigger.noteNumber > settings.keyHigh
        || velocity < settings.velocityLow || velocity > settings.velocityHigh)) {
        ++droppedNoteSerial_;
        return;
    }

    const double bpm = std::isfinite(transport.bpm) && transport.bpm > 0.0 ? transport.bpm : 138.0;
    const double ppq = transport.ppqPosition.value_or(fallbackPpq_);
    triggerClap(settings, ppq, bpm, transport.beatsPerBar, trigger.velocity, trigger.noteNumber, trigger.audition);
    voices_[lastTriggeredVoice_].channel = trigger.channel;
    for (auto& roll : rolls_) {
        if ((settings.chokeGroup > 0 && roll.chokeGroup == settings.chokeGroup)
            || (roll.trigger.noteNumber == trigger.noteNumber && roll.trigger.channel == trigger.channel))
            roll.remaining = 0;
    }
    if (settings.rollDivision <= 0 || !transport.isPlaying) return;

    auto* slot = &rolls_.front();
    for (auto& roll : rolls_)
        if (roll.remaining == 0) { slot = &roll; break; }
    const double division = kRollDivisionBeats[static_cast<size_t>(std::clamp(settings.rollDivision, 1, 4))];
    double nextPpq = ppq + division;
    if (transport.ppqPosition) {
        const double halfSamplePpq = bpm / (120.0 * sampleRate_);
        nextPpq = (std::floor((ppq + halfSamplePpq) / division) + 1.0) * division;
    }
    *slot = {trigger, nextPpq, division, std::clamp(settings.rollHits, 1, 32) - 1, settings.chokeGroup};
}

void ClapEngine::process(
    const EngineSettings& settings,
    const Transport& transport,
    std::span<const MidiTrigger> midiTriggers,
    float* const* channels,
    int numChannels,
    int numSamples,
    std::span<const MidiCcEvent> controlChanges,
    std::span<float* const> componentChannels) noexcept {
    if (settings.bypass || numChannels < 2 || channels == nullptr || numSamples < 0) {
        return;
    }
    if (!settings.useLegacyCcVolume) ccVolume_ = 1.0f;
    if (!settings.useLegacyCcBrightness) ccBrightness_ = 1.0f;

    // Process MIDI Control Changes
    for (const auto& cc : controlChanges) {
        if (cc.controller == 7 && settings.useLegacyCcVolume) {
            ccVolume_ = static_cast<float>(cc.value) / 127.0f;
        } else if (cc.controller == 74 && settings.useLegacyCcBrightness) {
            ccBrightness_ = static_cast<float>(cc.value) / 127.0f;
        } else if (cc.controller == 120) {
            panic();
        } else if (cc.controller == 123) {
            allNotesOff(settings);
        } else if (cc.controller == 121) {
            ccVolume_ = 1.0f;
            ccBrightness_ = 1.0f;
            setSustain(false, settings);
        }
    }

    if (!transport.isPlaying || settings.rollDivision <= 0) rolls_ = {};

    // A seek invalidates pending fills; do not emit their missed hits at the new position.
    if (transport.ppqPosition && hasTransportPosition_
        && std::abs(*transport.ppqPosition - fallbackPpq_) > 2.0 / sampleRate_)
        rolls_ = {};
    hasTransportPosition_ = transport.ppqPosition.has_value();

    // Transport position tracking
    double ppq = transport.ppqPosition.value_or(fallbackPpq_);
    const double bpm = std::isfinite(transport.bpm) && transport.bpm > 0.0 ? transport.bpm : 138.0;
    const double ppqPerSample = (bpm / 60.0) / sampleRate_;
    const double beatsPerBar = transport.beatsPerBar > 0.0 ? transport.beatsPerBar : 4.0;

    int triggerIdx = 0;
    float blockPeak = 0.0f;
    float blockLimiterGain = 1.0f;
    const float targetGain = dbToLin(settings.effects.outputGainDb) * ccVolume_;
    const float gainStep = static_cast<float>(1.0 / (0.005 * sampleRate_));

    auto activeSettings = settings.synth;
    if (std::abs(ccBrightness_ - 1.0f) > 0.001f) {
        activeSettings.noiseLPF = std::clamp(settings.synth.noiseLPF * ccBrightness_, 200.0f, 20000.0f);
    }

    bool anyRollActive = false;
    for (const auto& roll : rolls_) {
        if (roll.remaining > 0) {
            anyRollActive = true;
            break;
        }
    }

    bool wantComponents = false;
    for (size_t channel = 0; channel < componentChannels.size() && channel < 8; ++channel) {
        if (componentChannels[channel] != nullptr) {
            wantComponents = true;
            break;
        }
    }

    const float echoMix = std::clamp(settings.effects.echoMix, 0.0f, 1.0f);
    const bool echoActive = !echoBufferL_.empty() && echoMix > 0.001f;
    size_t echoDelaySamples = 1;
    if (echoActive) {
        const double safeBpm = std::clamp(std::isfinite(bpm) && bpm > 0.0 ? bpm : 138.0, 40.0, 260.0);
        echoDelaySamples = std::clamp<size_t>(
            static_cast<size_t>(0.375 * 60.0 / safeBpm * sampleRate_), 1, echoBufferL_.size() - 1);
    }
    const float reverbMix = std::clamp(settings.effects.reverbMix, 0.0f, 1.0f);
    const bool reverbActive = reverbMix > 0.001f;
    const float revDry = 1.0f - reverbMix * 0.5f;
    const bool distActive = settings.effects.distMix > 0.001f;
    const float distDry = 1.0f - settings.effects.distMix;
    const float distWet = settings.effects.distMix;
    const bool widthActive = settings.effects.stereoWidth != 1.0f;
    const float halfWidth = 0.5f * settings.effects.stereoWidth;

    int sample = 0;
    while (sample < numSamples) {
        while (triggerIdx < static_cast<int>(midiTriggers.size()) && midiTriggers[triggerIdx].sampleOffset <= sample) {
            const auto& trig = midiTriggers[triggerIdx++];
            auto eventTransport = transport;
            if (eventTransport.ppqPosition) *eventTransport.ppqPosition = ppq;
            fallbackPpq_ = ppq;
            handleMidi(settings, eventTransport, trig);
            for (const auto& roll : rolls_) {
                if (roll.remaining > 0) {
                    anyRollActive = true;
                    break;
                }
            }
        }

        if (anyRollActive) {
            anyRollActive = false;
            for (auto& roll : rolls_) {
                if (roll.remaining > 0) {
                    if (ppq + ppqPerSample * 0.5 >= roll.nextPpq) {
                        triggerClap(settings, ppq, bpm, beatsPerBar, roll.trigger.velocity, roll.trigger.noteNumber, false);
                        voices_[lastTriggeredVoice_].channel = roll.trigger.channel;
                        if (roll.trigger.audition)
                            voices_[lastTriggeredVoice_].auditionSamples = static_cast<int>(sampleRate_ * 0.15);
                        --roll.remaining;
                        roll.nextPpq += roll.divisionBeats;
                    }
                    if (roll.remaining > 0)
                        anyRollActive = true;
                }
            }
        }
        pendingTrigger_ = false;

        // Compute longest event-free sub-span (up to 64 samples) so each active voice stays hot in L1 cache.
        int spanLen = std::min(64, numSamples - sample);
        if (triggerIdx < static_cast<int>(midiTriggers.size())) {
            spanLen = std::min(spanLen, std::max(1, midiTriggers[triggerIdx].sampleOffset - sample));
        }
        if (anyRollActive && ppqPerSample > 0.0) {
            for (const auto& roll : rolls_) {
                if (roll.remaining <= 0) continue;
                const double deltaPpq = roll.nextPpq - (ppq + ppqPerSample * 0.5);
                if (deltaPpq <= 0.0) {
                    spanLen = 1;
                    break;
                }
                const int stepsUntilRoll = static_cast<int>(std::ceil(deltaPpq / ppqPerSample));
                spanLen = std::min(spanLen, std::max(1, stepsUntilRoll));
            }
        }

        std::array<float, 64> spanL{};
        std::array<float, 64> spanR{};
        std::array<std::array<StereoFrame, 4>, 64> spanComp;
        if (wantComponents)
            spanComp.fill({});
        uint64_t mainHitMask = 0;

        for (uint32_t mask = activeVoicesMask_; mask != 0; mask &= (mask - 1)) {
            const uint32_t voiceBit = static_cast<uint32_t>(std::countr_zero(mask));
            auto& voice = voices_[static_cast<size_t>(voiceBit)];
            for (int k = 0; k < spanLen; ++k) {
                if (!voice.synth.isPlaying()) {
                    activeVoicesMask_ &= ~(uint32_t{ 1 } << voiceBit);
                    break;
                }
                if (voice.auditionSamples > 0 && --voice.auditionSamples == 0)
                    voice.synth.noteOff(activeSettings);
                bool voiceMainHitStarted = false;
                if (wantComponents) {
                    std::array<StereoFrame, 4> voiceComponents{};
                    const auto frame = voice.synth.processSample(activeSettings, &voiceMainHitStarted, &voiceComponents);
                    for (size_t layer = 0; layer < 4; ++layer) {
                        spanComp[static_cast<size_t>(k)][layer].left += voiceComponents[layer].left;
                        spanComp[static_cast<size_t>(k)][layer].right += voiceComponents[layer].right;
                    }
                    spanL[static_cast<size_t>(k)] += frame.left;
                    spanR[static_cast<size_t>(k)] += frame.right;
                } else {
                    const auto frame = voice.synth.processSample(activeSettings, &voiceMainHitStarted, nullptr);
                    spanL[static_cast<size_t>(k)] += frame.left;
                    spanR[static_cast<size_t>(k)] += frame.right;
                }
                if (voiceMainHitStarted)
                    mainHitMask |= (uint64_t{ 1 } << static_cast<uint32_t>(k));
            }
            if (!voice.synth.isPlaying())
                activeVoicesMask_ &= ~(uint32_t{ 1 } << voiceBit);
        }

        if (fadeLeft_ > 0) {
            const float invFade = 1.0f / static_cast<float>(fadeSamples_);
            for (int k = 0; k < spanLen && fadeLeft_ > 0; ++k) {
                const float gain = static_cast<float>(fadeLeft_) * invFade;
                --fadeLeft_;
                if (!fading_.synth.isPlaying()) continue;
                if (fading_.auditionSamples > 0 && --fading_.auditionSamples == 0)
                    fading_.synth.noteOff(activeSettings);
                bool voiceMainHitStarted = false;
                if (wantComponents) {
                    std::array<StereoFrame, 4> voiceComponents{};
                    const auto frame = fading_.synth.processSample(activeSettings, &voiceMainHitStarted, &voiceComponents);
                    for (size_t layer = 0; layer < 4; ++layer) {
                        spanComp[static_cast<size_t>(k)][layer].left += voiceComponents[layer].left * gain;
                        spanComp[static_cast<size_t>(k)][layer].right += voiceComponents[layer].right * gain;
                    }
                    spanL[static_cast<size_t>(k)] += frame.left * gain;
                    spanR[static_cast<size_t>(k)] += frame.right * gain;
                } else {
                    const auto frame = fading_.synth.processSample(activeSettings, &voiceMainHitStarted, nullptr);
                    spanL[static_cast<size_t>(k)] += frame.left * gain;
                    spanR[static_cast<size_t>(k)] += frame.right * gain;
                }
                if (voiceMainHitStarted)
                    mainHitMask |= (uint64_t{ 1 } << static_cast<uint32_t>(k));
            }
        }

        if (voices_[lastTriggeredVoice_].synth.isPlaying()) {
            currentClapProgress_ = voices_[lastTriggeredVoice_].synth.getEnvelopeProgress();
        } else {
            currentClapProgress_ = 1.0f;
        }

        for (int k = 0; k < spanLen; ++k) {
            const int outIdx = sample + k;
            float sL = spanL[static_cast<size_t>(k)];
            float sR = spanR[static_cast<size_t>(k)];

            if ((mainHitMask >> static_cast<uint32_t>(k)) & 1ULL) {
                reverb_.triggerGate();
            }

            if (reversePlayHead_ >= 0 && reversePlayHead_ < reverseDuration_) {
                sL += reverseBufferL_[reversePlayHead_];
                sR += reverseBufferR_[reversePlayHead_];
                reversePlayHead_++;
            } else {
                reversePlayHead_ = -1;
                isReversing_ = false;
            }

            if (echoActive) {
                const size_t readIdx = (echoWriteIndex_ - echoDelaySamples) & echoMask_;
                const float delayedL = echoBufferL_[readIdx];
                const float delayedR = echoBufferR_[readIdx];
                echoBufferL_[echoWriteIndex_] = static_cast<float>(detail::fastTanhD(static_cast<double>(sL + delayedR * 0.35f)));
                echoBufferR_[echoWriteIndex_] = static_cast<float>(detail::fastTanhD(static_cast<double>(sR + delayedL * 0.35f)));
                echoWriteIndex_ = (echoWriteIndex_ + 1) & echoMask_;
                const float wetEcho = echoMix * 0.65f;
                sL += delayedL * wetEcho;
                sR += delayedR * wetEcho;
            }

            if (reverbActive) {
                const auto reverbFrame = reverb_.process(
                    sL, sR,
                    settings.effects.reverbSize,
                    settings.effects.reverbDecayMs,
                    settings.effects.reverbDamp,
                    settings.effects.reverbGateMs,
                    sampleRate_);
                sL = sL * revDry + reverbFrame.left * reverbMix;
                sR = sR * revDry + reverbFrame.right * reverbMix;
            }

            if (distActive) {
                const float wetDistL = distL_.processSample(sL, settings.effects.distType, settings.effects.distDrive, settings.effects.distTone, sampleRate_);
                const float wetDistR = distR_.processSample(sR, settings.effects.distType, settings.effects.distDrive, settings.effects.distTone, sampleRate_);
                sL = sL * distDry + wetDistL * distWet;
                sR = sR * distDry + wetDistR * distWet;
            }

            if (widthActive) {
                const float mid = (sL + sR) * 0.5f;
                const float side = (sL - sR) * halfWidth;
                sL = mid + side;
                sR = mid - side;
            }

            eq_.process(sL, sR, settings.effects.eq);
            compressor_.process(sL, sR, settings.effects.compressor);

            if (settings.zeroLatency)
                limiter_.processZeroLatency(sL, sR, settings.effects.limiter);
            else
                limiter_.process(sL, sR, settings.effects.limiter);
            blockLimiterGain = std::min(blockLimiterGain, limiter_.gain());

            masterGain_ = masterGain_ < 0.0f || targetGain == 0.0f
                ? targetGain
                : std::clamp(targetGain, masterGain_ - gainStep, masterGain_ + gainStep);
            const float masterGain = masterGain_;
            sL *= masterGain;
            sR *= masterGain;

            if (wantComponents) {
                const auto& components = spanComp[static_cast<size_t>(k)];
                const auto delayedComponents = settings.zeroLatency ? components : componentDelay_[componentDelayPos_];
                componentDelay_[componentDelayPos_] = components;
                componentDelayPos_ = (componentDelayPos_ + 1) & (kLatencySamples - 1);
                for (size_t channel = 0; channel < componentChannels.size() && channel < 8; ++channel) {
                    if (componentChannels[channel] == nullptr) continue;
                    const auto& frame = delayedComponents[channel / 2];
                    componentChannels[channel][outIdx] = (channel % 2 == 0 ? frame.left : frame.right) * masterGain;
                }
            } else if (!settings.zeroLatency) {
                componentDelay_[componentDelayPos_] = {};
                componentDelayPos_ = (componentDelayPos_ + 1) & (kLatencySamples - 1);
            }

            channels[0][outIdx] = sL;
            channels[1][outIdx] = sR;

            const float framePeak = std::max(std::abs(sL), std::abs(sR));
            blockPeak = std::max(blockPeak, framePeak);
        }

        sample += spanLen;
        ppq += ppqPerSample * static_cast<double>(spanLen);
    }

    fallbackPpq_ = ppq;
    currentPeak_ = blockPeak;
    currentLimiterGain_ = blockLimiterGain;
    currentBeatPhase_ = static_cast<float>(std::fmod(ppq, 1.0));
}

} // namespace openclapper::core
