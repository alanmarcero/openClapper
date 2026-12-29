#include "Parameters.h"
#include "../suite/MidiCcMapping.h"
#include <algorithm>
#include <cmath>
#include <optional>
#include <vector>

namespace openclapper::params {

juce::String formatSigned(float value, const juce::String& unit) {
    const float tenths = std::round(value * 10.0f) / 10.0f;
    if (std::abs(tenths) < 0.05f) return "0.0 " + unit;
    return (tenths > 0.0f ? "+" : "") + juce::String(tenths, 1) + " " + unit;
}

juce::String formatMilliseconds(float ms) {
    if (ms < 9.95f) return juce::String(ms, 1) + " ms";
    if (ms < 999.5f) return juce::String(juce::roundToInt(ms)) + " ms";
    return juce::String(ms / 1000.0f, ms < 9995.0f ? 2 : 1) + " s";
}

float eqNoteToHz(int midiNote) noexcept { return suite::eq::noteToHz(midiNote); }

int eqHzToNearestMidi(float hz, int minMidi, int maxMidi) noexcept {
    return suite::eq::nearestMidi(hz, minMidi, maxMidi);
}

juce::String formatEqNote(float hz, int minMidi, int maxMidi) {
    return suite::eq::formatNote(hz, minMidi, maxMidi);
}

std::pair<int, int> eqBandMidiLimits(const juce::String& freqParamId) noexcept {
    return suite::eq::bandLimits(freqParamId);
}

float parseEqNoteOrHz(const juce::String& text, int minMidi, int maxMidi) {
    return suite::eq::parseNoteOrHz(text, minMidi, maxMidi, [](const juce::String& trimmed) {
        const float number = trimmed.getFloatValue();
        return trimmed.containsIgnoreCase("k") ? number * 1000.0f : number;
    });
}

juce::AudioProcessorValueTreeState::ParameterLayout createParameterLayout() {
    std::vector<std::unique_ptr<juce::RangedAudioParameter>> params;
    using Attributes = juce::AudioParameterFloatAttributes;
    // dB, st, ct and ratio text use the JUCE parser, which reads the leading number.
    const auto percent = Attributes()
        .withStringFromValueFunction([](float value, int) { return juce::String(juce::roundToInt(value * 100.0f)) + "%"; })
        .withValueFromStringFunction([](const juce::String& text) { return text.getFloatValue() / 100.0f; });
    const auto signedPercent = Attributes()
        .withStringFromValueFunction([](float value, int) {
            const int rounded = juce::roundToInt(value * 100.0f);
            return (rounded > 0 ? "+" : "") + juce::String(rounded) + "%";
        })
        .withValueFromStringFunction([](const juce::String& text) { return text.getFloatValue() / 100.0f; });
    const auto decibels = Attributes().withStringFromValueFunction([](float db, int) { return formatSigned(db, "dB"); });
    const auto hertz = Attributes()
        .withStringFromValueFunction([](float hz, int) {
            if (juce::roundToInt(hz) < 1000) return juce::String(juce::roundToInt(hz)) + " Hz";
            return juce::String(hz / 1000.0f, hz < 9995.0f ? 2 : 1) + " kHz";
        })
        .withValueFromStringFunction([](const juce::String& text) {
            const bool kilohertz = text.containsIgnoreCase("k");
            return text.getFloatValue() * (kilohertz ? 1000.0f : 1.0f);
        });
    const auto milliseconds = Attributes()
        .withStringFromValueFunction([](float ms, int) { return formatMilliseconds(ms); })
        .withValueFromStringFunction([](const juce::String& text) {
            const auto unit = text.trim().toLowerCase();
            const bool seconds = unit.endsWith("s") && !unit.endsWith("ms");
            return text.getFloatValue() * (seconds ? 1000.0f : 1.0f);
        });

    // Pre-Clap Flam
    params.push_back(std::make_unique<juce::AudioParameterInt>(
        juce::ParameterID{ kPreBursts, 1 }, "Pre-Clap Bursts", 1, 5, 3));
    params.push_back(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{ kPreSpread, 1 }, "Pre-Clap Spread", juce::NormalisableRange<float>(0.0f, openclapper::core::kMaxTimingOffsetMs, 0.1f), 1.5f,
        milliseconds));
    params.push_back(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{ kPreDecay, 1 }, "Pre-Clap Decay", juce::NormalisableRange<float>(2.0f, 35.0f, 0.1f), 8.0f,
        milliseconds));
    params.push_back(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{ kPreJitter, 1 }, "Pre-Clap Humanize", juce::NormalisableRange<float>(0.0f, 1.0f, 0.01f), 0.15f, percent));
    params.push_back(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{ kFlamSpread, 1 }, "Flam Pan", juce::NormalisableRange<float>(0.0f, 1.0f, 0.01f), 0.45f, percent));
    params.push_back(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{ kPreLevel, 1 }, "Pre-Clap Level", juce::NormalisableRange<float>(0.0f, 1.0f, 0.01f), 0.85f, percent));
    params.push_back(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{ kPreShift, 1 }, "Pre-Clap Shift", juce::NormalisableRange<float>(0.0f, 85.0f, 0.1f, 0.45f), 0.0f,
        milliseconds));
    params.push_back(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{ kCrowdDensity, 1 }, "Pre-Clap Crowd", juce::NormalisableRange<float>(0.0f, 1.0f, 0.01f), 0.0f, percent));

    // Resonant Body / Tone & Impact Slam
    params.push_back(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{ kToneQ, 1 }, "Tone Q", juce::NormalisableRange<float>(0.5f, 12.0f, 0.1f), 3.2f));
    params.push_back(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{ kToneDecay, 1 }, "Tone Decay", juce::NormalisableRange<float>(15.0f, 1200.0f, 1.0f, 0.38f), 160.0f,
        milliseconds));
    params.push_back(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{ kTonePitchEnv, 1 }, "Body Pitch Sweep", juce::NormalisableRange<float>(-24.0f, 24.0f, 0.1f), 0.0f,
        Attributes().withStringFromValueFunction([](float value, int) { return formatSigned(value, "st"); })));
    params.push_back(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{ kTonePitchDecay, 1 }, "Body Pitch Time", juce::NormalisableRange<float>(3.0f, 600.0f, 0.1f, 0.35f), 28.0f,
        milliseconds));
    params.push_back(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{ kToneHPF, 1 }, "Body HPF", juce::NormalisableRange<float>(20.0f, 12000.0f, 1.0f, 0.35f), 20.0f,
        hertz));
    params.push_back(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{ kToneLPF, 1 }, "Body LPF", juce::NormalisableRange<float>(100.0f, 20000.0f, 1.0f, 0.35f), 20000.0f,
        hertz));
    params.push_back(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{ kToneLevel, 1 }, "Tone Level", juce::NormalisableRange<float>(0.0f, 1.0f, 0.01f), 0.75f, percent));
    params.push_back(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{ kImpactPunch, 1 }, "Impact", juce::NormalisableRange<float>(0.0f, 1.0f, 0.01f), 0.45f, percent));
    params.push_back(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{ kPalmFormant, 1 }, "Body Formant", juce::NormalisableRange<float>(-1.0f, 1.0f, 0.01f), 0.0f, signedPercent));

    // Noise & Sizzle
    juce::StringArray noiseTypes{ "White", "Pink", "Velvet", "Lo-Fi", "Granular" };
    params.push_back(std::make_unique<juce::AudioParameterChoice>(
        juce::ParameterID{ kNoiseType, 1 }, "Noise Type", noiseTypes, 0));
    params.push_back(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{ kNoiseAttack, 1 }, "Noise Attack", juce::NormalisableRange<float>(0.0f, openclapper::core::kMaxTimingOffsetMs, 0.1f), 0.0f,
        milliseconds));
    params.push_back(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{ kNoiseHold, 1 }, "Noise Hold", juce::NormalisableRange<float>(0.0f, 90.0f, 0.1f), 12.0f,
        milliseconds));
    params.push_back(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{ kNoiseDecay, 1 }, "Noise Decay", juce::NormalisableRange<float>(20.0f, 2200.0f, 1.0f, 0.38f), 320.0f,
        milliseconds));
    params.push_back(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{ kNoiseCurve, 1 }, "Noise Curve", juce::NormalisableRange<float>(-1.0f, 1.0f, 0.01f), -0.25f, signedPercent));
    params.push_back(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{ kNoiseHPF, 1 }, "Noise HPF", juce::NormalisableRange<float>(20.0f, 2500.0f, 1.0f, 0.35f), 350.0f,
        hertz));
    params.push_back(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{ kNoiseLPF, 1 }, "Noise LPF", juce::NormalisableRange<float>(800.0f, 20000.0f, 1.0f, 0.35f), 9500.0f,
        hertz));
    params.push_back(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{ kNoiseResonance, 1 }, "Noise Tone", juce::NormalisableRange<float>(0.0f, 1.0f, 0.01f), 0.2f, percent));
    params.push_back(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{ kNoiseStereoWidth, 1 }, "Noise Width", juce::NormalisableRange<float>(0.0f, 2.0f, 0.01f), 1.0f, percent));
    params.push_back(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{ kNoiseLevel, 1 }, "Noise Level", juce::NormalisableRange<float>(0.0f, 1.0f, 0.01f), 0.85f, percent));

    // Click / Transient
    juce::StringArray clickTypes{ "Needle", "Crack", "Thump", "Snap" };
    params.push_back(std::make_unique<juce::AudioParameterChoice>(
        juce::ParameterID{ kClickType, 1 }, "Click Type", clickTypes, 0));
    params.push_back(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{ kClickLevel, 1 }, "Click Level", juce::NormalisableRange<float>(0.0f, 1.0f, 0.01f), 0.4f, percent));
    params.push_back(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{ kClickFreq, 1 }, "Click Freq", juce::NormalisableRange<float>(1000.0f, 12000.0f, 10.0f, 0.35f), 4500.0f,
        hertz));
    params.push_back(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{ kClickDecay, 1 }, "Click Decay", juce::NormalisableRange<float>(0.2f, 20.0f, 0.1f, 0.35f), 0.8f,
        milliseconds));

    // Impact Distortion
    juce::StringArray distTypes{ "Tape", "Tube", "Hard Clip", "Wavefold" };
    params.push_back(std::make_unique<juce::AudioParameterChoice>(
        juce::ParameterID{ kDistType, 1 }, "Distortion Type", distTypes, 0));
    params.push_back(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{ kDistDrive, 1 }, "Distortion Drive", juce::NormalisableRange<float>(0.0f, 1.0f, 0.01f), 0.25f, percent));
    params.push_back(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{ kDistTone, 1 }, "Distortion Tone", juce::NormalisableRange<float>(-1.0f, 1.0f, 0.01f), 0.0f, signedPercent));
    params.push_back(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{ kDistMix, 1 }, "Distortion Mix", juce::NormalisableRange<float>(0.0f, 1.0f, 0.01f), 0.35f, percent));

    // Compressor
    params.push_back(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{ kCompThresh, 1 }, "Comp Threshold", juce::NormalisableRange<float>(-40.0f, 0.0f, 0.5f), -14.0f,
        decibels));
    params.push_back(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{ kCompRatio, 1 }, "Comp Ratio", juce::NormalisableRange<float>(1.0f, 20.0f, 0.1f), 4.0f,
        Attributes().withStringFromValueFunction([](float ratio, int) { return juce::String(ratio, 1) + ":1"; })));
    params.push_back(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{ kCompAttack, 1 }, "Comp Attack", juce::NormalisableRange<float>(0.1f, 50.0f, 0.1f, 0.35f), 5.0f,
        milliseconds));
    params.push_back(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{ kCompRelease, 1 }, "Comp Release", juce::NormalisableRange<float>(10.0f, 500.0f, 1.0f, 0.35f), 80.0f,
        milliseconds));
    params.push_back(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{ kCompMakeup, 1 }, "Comp Makeup", juce::NormalisableRange<float>(0.0f, 24.0f, 0.5f), 3.0f,
        decibels));
    params.push_back(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{ kCompMix, 1 }, "Comp Mix", juce::NormalisableRange<float>(0.0f, 1.0f, 0.01f), 1.0f, percent));

    // Limiter
    params.push_back(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{ kLimiterCeiling, 1 }, "Limiter Ceiling", juce::NormalisableRange<float>(-12.0f, 0.0f, 0.1f), -0.3f,
        decibels));
    params.push_back(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{ kLimiterRelease, 1 }, "Limiter Release", juce::NormalisableRange<float>(5.0f, 100.0f, 0.5f), 20.0f,
        milliseconds));
    params.push_back(std::make_unique<juce::AudioParameterBool>(
        juce::ParameterID{ kLimiterEnabled, 1 }, "Limiter", true));

    // Trance Gated Reverb
    params.push_back(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{ kReverbSize, 1 }, "Reverb Size", juce::NormalisableRange<float>(0.1f, 1.0f, 0.01f), 0.65f, percent));
    params.push_back(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{ kReverbDecay, 1 }, "Reverb Decay", juce::NormalisableRange<float>(50.0f, 2500.0f, 10.0f, 0.35f), 680.0f,
        milliseconds));
    params.push_back(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{ kReverbDamp, 1 }, "Reverb Damp", juce::NormalisableRange<float>(0.0f, 1.0f, 0.01f), 0.4f, percent));
    params.push_back(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{ kReverbGate, 1 }, "Reverb Gate", juce::NormalisableRange<float>(0.0f, 1400.0f, 5.0f), 280.0f,
        milliseconds.withStringFromValueFunction([](float ms, int) {
            if (ms <= 0.0f) return juce::String("Off");
            return formatMilliseconds(ms);
        })));
    params.push_back(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{ kReverbMix, 1 }, "Reverb Mix", juce::NormalisableRange<float>(0.0f, 1.0f, 0.01f), 0.35f, percent));

    params.push_back(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{ kEchoMix, 1 }, "Echo Mix", juce::NormalisableRange<float>(0.0f, 1.0f, 0.01f), 0.0f, percent));
    params.push_back(std::make_unique<juce::AudioParameterBool>(
        juce::ParameterID{ kLockIn, 1 }, "Lock In", false));
    params.push_back(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{ kKeyTracking, 1 }, "Key Tracking", juce::NormalisableRange<float>(0.0f, 1.0f, 0.01f), 1.0f, percent));

    // Reverse & Sync
    juce::StringArray revModes{ "Off", "Beat End (Sync)", "Beat 4 Auto", "1/2 Beat", "1/4 Beat" };
    params.push_back(std::make_unique<juce::AudioParameterChoice>(
        juce::ParameterID{ kReverseMode, 1 }, "Reverse Mode", revModes, 0));
    params.push_back(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{ kReverseMix, 1 }, "Reverse Mix", juce::NormalisableRange<float>(0.0f, 1.0f, 0.01f), 0.5f, percent));

    // Global / Master
    params.push_back(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{ kStereoWidth, 1 }, "Master Width", juce::NormalisableRange<float>(0.0f, 2.0f, 0.01f), 1.0f, percent));
    params.push_back(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{ kOutputGain, 1 }, "Output Gain", juce::NormalisableRange<float>(-36.0f, 12.0f, 0.5f), 0.0f,
        decibels));
    const auto makeNoteRange = [](int minMidi, int maxMidi) {
        const float minHz = eqNoteToHz(minMidi);
        const float maxHz = eqNoteToHz(maxMidi);
        return juce::NormalisableRange<float>(
            minHz,
            maxHz,
            [minMidi, maxMidi](float, float, float proportion) {
                const float clamped = std::clamp(proportion, 0.0f, 1.0f);
                const int midi = juce::roundToInt(static_cast<float>(minMidi)
                    + clamped * static_cast<float>(maxMidi - minMidi));
                return eqNoteToHz(std::clamp(midi, minMidi, maxMidi));
            },
            [minMidi, maxMidi](float, float, float value) {
                const int midi = eqHzToNearestMidi(value, minMidi, maxMidi);
                return static_cast<float>(midi - minMidi) / static_cast<float>(maxMidi - minMidi);
            },
            [minMidi, maxMidi](float, float, float value) {
                return eqNoteToHz(eqHzToNearestMidi(value, minMidi, maxMidi));
            });
    };
    const auto makeNoteText = [](int minMidi, int maxMidi) {
        return Attributes()
            .withStringFromValueFunction([minMidi, maxMidi](float hz, int) { return formatEqNote(hz, minMidi, maxMidi); })
            .withValueFromStringFunction([minMidi, maxMidi](const juce::String& text) { return parseEqNoteOrHz(text, minMidi, maxMidi); });
    };
    params.push_back(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{ kEqLowFreq, 1 }, "Low EQ Freq", makeNoteRange(kEqLowMinMidi, kEqLowMaxMidi), eqNoteToHz(40),
        makeNoteText(kEqLowMinMidi, kEqLowMaxMidi)));
    params.push_back(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{ kEqLowDb, 1 }, "Low EQ Gain", juce::NormalisableRange<float>(-12.0f, 12.0f, 0.1f), 0.0f,
        decibels));
    params.push_back(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{ kEqMidFreq, 1 }, "Mid EQ Freq", makeNoteRange(kEqMidMinMidi, kEqMidMaxMidi), eqNoteToHz(81),
        makeNoteText(kEqMidMinMidi, kEqMidMaxMidi)));
    params.push_back(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{ kEqMidDb, 1 }, "Mid EQ Gain", juce::NormalisableRange<float>(-12.0f, 12.0f, 0.1f), 0.0f,
        decibels));
    params.push_back(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{ kEqHighFreq, 1 }, "High EQ Freq", makeNoteRange(kEqHighMinMidi, kEqHighMaxMidi), eqNoteToHz(117),
        makeNoteText(kEqHighMinMidi, kEqHighMaxMidi)));
    params.push_back(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{ kEqHighDb, 1 }, "High EQ Gain", juce::NormalisableRange<float>(-12.0f, 12.0f, 0.1f), 0.0f,
        decibels));
    params.push_back(std::make_unique<juce::AudioParameterInt>(
        juce::ParameterID{ kPreset, 1 }, "Preset Index", 0, kHostProgramCount - 1, 0));

    for (size_t layer = 0; layer < kLayerNames.size(); ++layer) {
        params.push_back(std::make_unique<juce::AudioParameterBool>(
            juce::ParameterID{kLayerMute[layer], 1}, juce::String(kLayerNames[layer]) + " Mute", false));
        params.push_back(std::make_unique<juce::AudioParameterBool>(
            juce::ParameterID{kLayerSolo[layer], 1}, juce::String(kLayerNames[layer]) + " Solo", false));
        if (layer < kLayerVelocity.size())
            params.push_back(std::make_unique<juce::AudioParameterFloat>(
                juce::ParameterID{kLayerVelocity[layer], 1}, juce::String(kLayerNames[layer]) + " Velocity Response",
                juce::NormalisableRange<float>(0, 2, 0.01f), 1.0f, percent));
    }
    for (const auto& parameter : kPerformanceParameters) {
        if (juce::String(parameter.id) == "amp_enabled") {
            params.push_back(std::make_unique<juce::AudioParameterBool>(juce::ParameterID{parameter.id, 1}, parameter.name, false));
            continue;
        }
        const bool continuous = juce::String(parameter.id).startsWith("amp_");
        const bool sustain = juce::String(parameter.id) == "amp_sustain";
        const float step = sustain ? 0.01f : 1.0f;
        if (continuous) {
            params.push_back(std::make_unique<juce::AudioParameterFloat>(
                juce::ParameterID{parameter.id, 1}, parameter.name,
                juce::NormalisableRange<float>(parameter.minimum, parameter.maximum, step, parameter.maximum > 1 ? 0.35f : 1.0f), parameter.initial,
                sustain ? percent : milliseconds));
            continue;
        }
        const bool isKeyZone = juce::String(parameter.id).startsWith("key_");
        const auto intAttrs = isKeyZone
            ? juce::AudioParameterIntAttributes().withValueFromStringFunction([](const juce::String& text) {
                  // Key names follow the DAW convention where MIDI 60 is C3, one octave below scientific pitch.
                  if (const auto midi = suite::eq::parseNoteMidi(text)) return std::clamp(*midi + 12, 0, 127);
                  return text.getIntValue();
              })
            : juce::AudioParameterIntAttributes();
        params.push_back(std::make_unique<juce::AudioParameterInt>(
            juce::ParameterID{parameter.id, 1}, parameter.name, static_cast<int>(parameter.minimum),
            static_cast<int>(parameter.maximum), static_cast<int>(parameter.initial), intAttrs));
    }
    params.push_back(std::make_unique<juce::AudioParameterChoice>(juce::ParameterID{"roll_division", 1}, "Roll Division",
        juce::StringArray{"Off", "1/8", "1/16", "1/32", "1/16 Triplet"}, 0));
    return { params.begin(), params.end() };
}

ParamRefs::ParamRefs(const juce::AudioProcessorValueTreeState& apvts) noexcept
    : preBursts(apvts.getRawParameterValue(kPreBursts)),
      preSpread(apvts.getRawParameterValue(kPreSpread)),
      preDecay(apvts.getRawParameterValue(kPreDecay)),
      preJitter(apvts.getRawParameterValue(kPreJitter)),
      flamSpread(apvts.getRawParameterValue(kFlamSpread)),
      preLevel(apvts.getRawParameterValue(kPreLevel)),
      preShift(apvts.getRawParameterValue(kPreShift)),
      crowdDensity(apvts.getRawParameterValue(kCrowdDensity)),
      toneQ(apvts.getRawParameterValue(kToneQ)),
      toneDecay(apvts.getRawParameterValue(kToneDecay)),
      tonePitchEnv(apvts.getRawParameterValue(kTonePitchEnv)),
      tonePitchDecay(apvts.getRawParameterValue(kTonePitchDecay)),
      toneHPF(apvts.getRawParameterValue(kToneHPF)),
      toneLPF(apvts.getRawParameterValue(kToneLPF)),
      toneLevel(apvts.getRawParameterValue(kToneLevel)),
      impactPunch(apvts.getRawParameterValue(kImpactPunch)),
      palmFormant(apvts.getRawParameterValue(kPalmFormant)),
      noiseType(apvts.getRawParameterValue(kNoiseType)),
      noiseAttack(apvts.getRawParameterValue(kNoiseAttack)),
      noiseHold(apvts.getRawParameterValue(kNoiseHold)),
      noiseDecay(apvts.getRawParameterValue(kNoiseDecay)),
      noiseCurve(apvts.getRawParameterValue(kNoiseCurve)),
      noiseHPF(apvts.getRawParameterValue(kNoiseHPF)),
      noiseLPF(apvts.getRawParameterValue(kNoiseLPF)),
      noiseResonance(apvts.getRawParameterValue(kNoiseResonance)),
      noiseStereoWidth(apvts.getRawParameterValue(kNoiseStereoWidth)),
      noiseLevel(apvts.getRawParameterValue(kNoiseLevel)),
      clickType(apvts.getRawParameterValue(kClickType)),
      clickLevel(apvts.getRawParameterValue(kClickLevel)),
      clickFreq(apvts.getRawParameterValue(kClickFreq)),
      clickDecay(apvts.getRawParameterValue(kClickDecay)),
      distType(apvts.getRawParameterValue(kDistType)),
      distDrive(apvts.getRawParameterValue(kDistDrive)),
      distTone(apvts.getRawParameterValue(kDistTone)),
      distMix(apvts.getRawParameterValue(kDistMix)),
      compThresh(apvts.getRawParameterValue(kCompThresh)),
      compRatio(apvts.getRawParameterValue(kCompRatio)),
      compAttack(apvts.getRawParameterValue(kCompAttack)),
      compRelease(apvts.getRawParameterValue(kCompRelease)),
      compMakeup(apvts.getRawParameterValue(kCompMakeup)),
      compMix(apvts.getRawParameterValue(kCompMix)),
      limiterCeiling(apvts.getRawParameterValue(kLimiterCeiling)),
      limiterRelease(apvts.getRawParameterValue(kLimiterRelease)),
      limiterEnabled(apvts.getRawParameterValue(kLimiterEnabled)),
      echoMix(apvts.getRawParameterValue(kEchoMix)),
      keyTracking(apvts.getRawParameterValue(kKeyTracking)),
      reverbSize(apvts.getRawParameterValue(kReverbSize)),
      reverbDecay(apvts.getRawParameterValue(kReverbDecay)),
      reverbDamp(apvts.getRawParameterValue(kReverbDamp)),
      reverbGate(apvts.getRawParameterValue(kReverbGate)),
      reverbMix(apvts.getRawParameterValue(kReverbMix)),
      reverseMode(apvts.getRawParameterValue(kReverseMode)),
      reverseMix(apvts.getRawParameterValue(kReverseMix)),
      eqLowFreq(apvts.getRawParameterValue(kEqLowFreq)),
      eqLowDb(apvts.getRawParameterValue(kEqLowDb)),
      eqMidFreq(apvts.getRawParameterValue(kEqMidFreq)),
      eqMidDb(apvts.getRawParameterValue(kEqMidDb)),
      eqHighFreq(apvts.getRawParameterValue(kEqHighFreq)),
      eqHighDb(apvts.getRawParameterValue(kEqHighDb)),
      stereoWidth(apvts.getRawParameterValue(kStereoWidth)),
      outputGain(apvts.getRawParameterValue(kOutputGain)),
      keyLow(apvts.getRawParameterValue("key_low")),
      keyHigh(apvts.getRawParameterValue("key_high")),
      velocityLow(apvts.getRawParameterValue("velocity_low")),
      velocityHigh(apvts.getRawParameterValue("velocity_high")),
      chokeGroup(apvts.getRawParameterValue("choke_group")),
      rollDivision(apvts.getRawParameterValue("roll_division")),
      rollHits(apvts.getRawParameterValue("roll_hits")),
      ampEnabled(apvts.getRawParameterValue("amp_enabled")),
      ampAttack(apvts.getRawParameterValue("amp_attack")),
      ampDecay(apvts.getRawParameterValue("amp_decay")),
      ampSustain(apvts.getRawParameterValue("amp_sustain")),
      ampRelease(apvts.getRawParameterValue("amp_release")) {
    for (size_t layer = 0; layer < kLayerNames.size(); ++layer) {
        layerMute[layer] = apvts.getRawParameterValue(kLayerMute[layer]);
        layerSolo[layer] = apvts.getRawParameterValue(kLayerSolo[layer]);
        if (layer < kLayerVelocity.size())
            layerVelocity[layer] = apvts.getRawParameterValue(kLayerVelocity[layer]);
    }
}

openclapper::core::EngineSettings readSettings(const ParamRefs& refs,
                                     const MidiCcMapping* midiCc) noexcept {
    const auto valueOf = [midiCc](const std::atomic<float>* raw) noexcept {
        if (raw == nullptr) return 0.0f;
        if (midiCc != nullptr) return midiCc->valueFor(raw);
        return raw->load(std::memory_order_relaxed);
    };
    openclapper::core::EngineSettings s;
    if (midiCc != nullptr) {
        s.useLegacyCcVolume = !midiCc->hasMapping(7);
        s.useLegacyCcBrightness = !midiCc->hasMapping(74);
    }

    s.synth.preClapCount = static_cast<int>(valueOf(refs.preBursts));
    s.synth.preClapSpreadMs = std::min(openclapper::core::kMaxTimingOffsetMs,
        std::max(0.0f, valueOf(refs.preSpread)));
    s.synth.preClapDecayMs = valueOf(refs.preDecay);
    s.synth.preClapJitter = valueOf(refs.preJitter);
    if (refs.flamSpread != nullptr) s.synth.preClapFlamSpread = valueOf(refs.flamSpread);
    s.synth.preClapLevel = valueOf(refs.preLevel);
    if (refs.preShift != nullptr) s.synth.preShiftMs = std::clamp(valueOf(refs.preShift), 0.0f, 85.0f);
    if (refs.crowdDensity != nullptr) s.synth.crowdDensity = std::clamp(valueOf(refs.crowdDensity), 0.0f, 1.0f);

    s.synth.toneQ = valueOf(refs.toneQ);
    s.synth.toneDecayMs = valueOf(refs.toneDecay);
    s.synth.tonePitchEnv = valueOf(refs.tonePitchEnv);
    s.synth.tonePitchDecayMs = valueOf(refs.tonePitchDecay);
    s.synth.toneHPF = valueOf(refs.toneHPF);
    s.synth.toneLPF = valueOf(refs.toneLPF);
    s.synth.toneLevel = valueOf(refs.toneLevel);
    if (refs.impactPunch != nullptr) s.synth.impactPunch = valueOf(refs.impactPunch);
    if (refs.palmFormant != nullptr) s.synth.palmFormant = std::clamp(valueOf(refs.palmFormant), -1.0f, 1.0f);

    s.synth.noiseType = static_cast<openclapper::core::NoiseType>(static_cast<int>(valueOf(refs.noiseType)));
    s.synth.noiseAttackMs = std::min(openclapper::core::kMaxTimingOffsetMs,
        std::max(0.0f, valueOf(refs.noiseAttack)));
    s.synth.noiseHoldMs = valueOf(refs.noiseHold);
    s.synth.noiseDecayMs = valueOf(refs.noiseDecay);
    s.synth.noiseCurve = valueOf(refs.noiseCurve);
    s.synth.noiseHPF = valueOf(refs.noiseHPF);
    s.synth.noiseLPF = valueOf(refs.noiseLPF);
    if (refs.noiseResonance != nullptr) s.synth.noiseResonance = valueOf(refs.noiseResonance);
    s.synth.noiseStereoWidth = valueOf(refs.noiseStereoWidth);
    s.synth.noiseLevel = valueOf(refs.noiseLevel);

    if (refs.clickType != nullptr) {
        s.synth.clickType = static_cast<openclapper::core::ClickType>(static_cast<int>(valueOf(refs.clickType)));
    }
    s.synth.clickLevel = valueOf(refs.clickLevel);
    s.synth.clickFreqHz = valueOf(refs.clickFreq);
    s.synth.clickDecayMs = valueOf(refs.clickDecay);

    s.effects.distType = static_cast<openclapper::core::DistortionType>(static_cast<int>(valueOf(refs.distType)));
    s.effects.distDrive = valueOf(refs.distDrive);
    s.effects.distTone = valueOf(refs.distTone);
    s.effects.distMix = valueOf(refs.distMix);

    s.effects.compressor.thresholdDb = valueOf(refs.compThresh);
    s.effects.compressor.ratio = valueOf(refs.compRatio);
    s.effects.compressor.attackMs = valueOf(refs.compAttack);
    s.effects.compressor.releaseMs = valueOf(refs.compRelease);
    s.effects.compressor.makeupDb = valueOf(refs.compMakeup);
    s.effects.compressor.mix = valueOf(refs.compMix);

    s.effects.limiter.ceilingDb = valueOf(refs.limiterCeiling);
    s.effects.limiter.releaseMs = valueOf(refs.limiterRelease);
    s.effects.limiter.enabled = valueOf(refs.limiterEnabled) > 0.5f;

    if (refs.echoMix != nullptr) s.effects.echoMix = valueOf(refs.echoMix);
    if (refs.keyTracking != nullptr) s.synth.keyTracking = valueOf(refs.keyTracking);

    s.effects.reverbSize = valueOf(refs.reverbSize);
    s.effects.reverbDecayMs = valueOf(refs.reverbDecay);
    s.effects.reverbDamp = valueOf(refs.reverbDamp);
    s.effects.reverbGateMs = valueOf(refs.reverbGate);
    s.effects.reverbMix = valueOf(refs.reverbMix);

    s.effects.reverseMode = static_cast<openclapper::core::ReverseSyncMode>(static_cast<int>(valueOf(refs.reverseMode)));
    s.effects.reverseMix = valueOf(refs.reverseMix);

    s.effects.eq.lowFreqHz = valueOf(refs.eqLowFreq);
    s.effects.eq.lowGainDb = valueOf(refs.eqLowDb);
    s.effects.eq.midFreqHz = valueOf(refs.eqMidFreq);
    s.effects.eq.midGainDb = valueOf(refs.eqMidDb);
    s.effects.eq.highFreqHz = valueOf(refs.eqHighFreq);
    s.effects.eq.highGainDb = valueOf(refs.eqHighDb);
    s.effects.stereoWidth = valueOf(refs.stereoWidth);
    s.effects.outputGainDb = valueOf(refs.outputGain);

    for (size_t layer = 0; layer < kLayerNames.size(); ++layer) {
        s.synth.layers[layer].mute = valueOf(refs.layerMute[layer]) > 0.5f;
        s.synth.layers[layer].solo = valueOf(refs.layerSolo[layer]) > 0.5f;
        if (layer < kLayerVelocity.size())
            s.synth.layers[layer].velocityResponse = valueOf(refs.layerVelocity[layer]);
    }
    s.keyLow = static_cast<int>(valueOf(refs.keyLow));
    s.keyHigh = static_cast<int>(valueOf(refs.keyHigh));
    s.velocityLow = static_cast<int>(valueOf(refs.velocityLow));
    s.velocityHigh = static_cast<int>(valueOf(refs.velocityHigh));
    s.chokeGroup = static_cast<int>(valueOf(refs.chokeGroup));
    s.rollDivision = static_cast<int>(valueOf(refs.rollDivision));
    s.rollHits = static_cast<int>(valueOf(refs.rollHits));
    s.synth.ampEnabled = valueOf(refs.ampEnabled) > 0.5f;
    s.synth.ampAttackMs = valueOf(refs.ampAttack);
    s.synth.ampDecayMs = valueOf(refs.ampDecay);
    s.synth.ampSustain = valueOf(refs.ampSustain);
    s.synth.ampReleaseMs = valueOf(refs.ampRelease);
    return s;
}

openclapper::core::EngineSettings readSettings(const juce::AudioProcessorValueTreeState& apvts,
                                     const MidiCcMapping* midiCc) {
    return readSettings(ParamRefs{ apvts }, midiCc);
}

} // namespace openclapper::params
