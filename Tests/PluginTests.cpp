#include "Parameters.h"
#include "PluginEditor.h"
#include "PluginProcessor.h"
#include "Presets.h"
#include "Theme.h"
#include <algorithm>
#include <array>
#include <catch2/catch_test_macros.hpp>
#include <catch2/catch_approx.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>
#include <cmath>
#include <numeric>
#include <ranges>
#include <utility>
#include <vector>

using Catch::Matchers::WithinAbs;

namespace {
template <typename Widget, typename Predicate>
Widget* findVisible(juce::Component& root, Predicate matches) {
    for (auto* child : root.getChildren()) {
        if (!child->isVisible()) continue;
        if (auto* widget = dynamic_cast<Widget*>(child); widget && matches(*widget)) return widget;
        if (auto* result = findVisible<Widget>(*child, matches)) return result;
    }
    return nullptr;
}

void click(juce::Component& editor, const juce::String& name) {
    auto* button = findVisible<juce::Button>(editor, [&](const auto& b) {
        return b.getButtonText() == name || b.getName() == name;
    });
    INFO(name);
    REQUIRE(button != nullptr);
    REQUIRE(button->getHeight() >= 36);
    button->onClick();
}

void checkTargets(juce::Component& root, juce::Component& parent) {
    for (auto* child : parent.getChildren()) {
        if (!child->isVisible()) continue;
        if (dynamic_cast<juce::TextButton*>(child) || dynamic_cast<juce::ComboBox*>(child)) {
            CAPTURE(child->getName());
            REQUIRE(child->getWidth() >= 44);
            REQUIRE(child->getHeight() >= 36);
            const auto bounds = root.getLocalArea(child, child->getLocalBounds());
            REQUIRE(root.getLocalBounds().contains(bounds));
            auto* target = root.getComponentAt(bounds.getCentre());
            REQUIRE((target == child || child->isParentOf(target)));
        }
        checkTargets(root, *child);
    }
}

// Card timers do not run in tests. This applies the current dimming at once.
void refreshCards(juce::Component& parent) {
    std::ranges::for_each(parent.getChildren(), [](juce::Component* child) {
        if (auto* card = dynamic_cast<openclapper::ui::ControlGroup*>(child)) card->refresh();
        refreshCards(*child);
    });
}

void snapshot(juce::Component& editor, const char* filename) {
    refreshCards(editor);
    checkTargets(editor, editor);
    const auto image = editor.createComponentSnapshot(editor.getLocalBounds());
    REQUIRE(image.isValid());
    const auto directory = juce::SystemStats::getEnvironmentVariable("OPENCLAPPER_SCREENSHOTS", {});
    if (directory.isEmpty()) return;
    auto file = juce::File(directory).getChildFile(filename);
    REQUIRE(file.deleteFile());
    juce::FileOutputStream stream(file);
    REQUIRE(stream.openedOk());
    REQUIRE(juce::PNGImageFormat().writeImageToStream(image, stream));
}
}

TEST_CASE("OpenClapperProcessor instantiates with valid parameters", "[plugin]") {
    OpenClapperProcessor processor;
    REQUIRE(processor.getName() == "openClapper");
    REQUIRE(processor.acceptsMidi());
    REQUIRE_FALSE(processor.producesMidi());

    REQUIRE(processor.parameters.getParameter(openclapper::params::kPreBursts) != nullptr);
    REQUIRE(processor.parameters.getParameter(openclapper::params::kFlamSpread) != nullptr);
    REQUIRE(processor.parameters.getParameter(openclapper::params::kClickType) != nullptr);
    REQUIRE(processor.parameters.getParameter(openclapper::params::kNoiseType) != nullptr);
    REQUIRE(processor.parameters.getParameter(openclapper::params::kDistDrive) != nullptr);
    REQUIRE(processor.parameters.getParameter(openclapper::params::kCompThresh) != nullptr);
    REQUIRE(processor.parameters.getParameter(openclapper::params::kLimiterCeiling) != nullptr);
    REQUIRE(processor.parameters.getParameter(openclapper::params::kReverbMix) != nullptr);
}

TEST_CASE("OpenClapper exposes automatable body sweep, body filters, and transient decay", "[plugin][parameters]") {
    OpenClapperProcessor processor;
    for (const auto* id : { openclapper::params::kTonePitchEnv, openclapper::params::kTonePitchDecay,
                            openclapper::params::kToneHPF, openclapper::params::kToneLPF,
                            openclapper::params::kClickDecay, openclapper::params::kEchoMix,
                            openclapper::params::kLockIn }) {
        auto* parameter = processor.parameters.getParameter(id);
        REQUIRE(parameter != nullptr);
        CHECK(parameter->isAutomatable());
    }
}

TEST_CASE("Every float parameter reads back the text it shows", "[plugin][parameters]") {
    OpenClapperProcessor processor;
    std::vector<juce::RangedAudioParameter*> floats;
    std::ranges::for_each(processor.getParameters(), [&](juce::AudioProcessorParameter* parameter) {
        if (auto* ranged = dynamic_cast<juce::AudioParameterFloat*>(parameter)) floats.push_back(ranged);
    });
    REQUIRE(floats.size() == 62);
    constexpr std::array positions{ 0.0f, 0.1f, 0.25f, 0.5f, 0.75f, 0.9f, 1.0f };
    std::vector<std::string> mismatches;
    std::ranges::for_each(floats, [&](juce::RangedAudioParameter* parameter) {
        std::ranges::for_each(positions, [&](float position) {
            const auto text = parameter->getText(position, 0);
            const auto readBack = parameter->getText(parameter->getValueForText(text), 0);
            if (readBack != text)
                mismatches.push_back((parameter->getParameterID() + ": " + text + " reads back as " + readBack).toStdString());
        });
    });
    CAPTURE(mismatches);
    REQUIRE(mismatches.empty());
}

TEST_CASE("Parameters show units and accept typed units, kHz, seconds and Off", "[plugin][parameters]") {
    using namespace openclapper::params;
    OpenClapperProcessor processor;
    const auto shown = [&](const char* id, float value) {
        auto* parameter = processor.parameters.getParameter(id);
        return parameter->getText(parameter->convertTo0to1(value), 0);
    };
    const auto typed = [&](const char* id, const char* text) {
        auto* parameter = processor.parameters.getParameter(id);
        return parameter->convertFrom0to1(parameter->getValueForText(text));
    };
    CHECK(shown(kPreJitter, 0.04f) == "4%");
    CHECK(shown(kStereoWidth, 0.95f) == "95%");
    CHECK(shown(kNoiseCurve, 0.2f) == "+20%");
    CHECK(shown(kOutputGain, 3.0f) == "+3.0 dB");
    CHECK(shown(kEqLowDb, -0.04f) == "0.0 dB");
    CHECK(shown(kLimiterCeiling, -1.0f) == "-1.0 dB");
    CHECK(shown(kNoiseLPF, 850.0f) == "850 Hz");
    CHECK(shown(kNoiseLPF, 6800.0f) == "6.80 kHz");
    CHECK(shown(kPreSpread, 4.5f) == "4.5 ms");
    CHECK(shown(kNoiseDecay, 160.0f) == "160 ms");
    CHECK(shown(kNoiseDecay, 1200.0f) == "1.20 s");
    CHECK(shown(kCompRatio, 2.5f) == "2.5:1");
    CHECK(shown(kReverbGate, 0.0f) == "Off");
    CHECK(shown("amp_sustain", 0.8f) == "80%");

    CHECK(typed(kReverbMix, "50") == Catch::Approx(0.5f));
    CHECK(typed(kReverbMix, "50%") == Catch::Approx(0.5f));
    CHECK(typed(kNoiseCurve, "-25%") == Catch::Approx(-0.25f));
    CHECK(typed(kNoiseLPF, "4.5k") == Catch::Approx(4500.0f));
    CHECK(typed(kNoiseLPF, "4.5 kHz") == Catch::Approx(4500.0f));
    CHECK(typed(kNoiseLPF, "4500 Hz") == Catch::Approx(4500.0f));
    CHECK(typed(kToneDecay, "1.2 s") == Catch::Approx(1200.0f));
    CHECK(typed(kToneDecay, "160 ms") == Catch::Approx(160.0f));
    CHECK(typed(kOutputGain, "+3 dB") == Catch::Approx(3.0f));
    CHECK(typed(kCompRatio, "2.5:1") == Catch::Approx(2.5f));
    CHECK(typed(kReverbGate, "Off") == Catch::Approx(0.0f));

    std::unique_ptr<juce::AudioProcessorEditor> editor(processor.createEditor());
    auto* roomMix = findVisible<juce::Slider>(*editor, [](const juce::Slider& slider) {
        return slider.getParentComponent()->getComponentID() == kReverbMix;
    });
    REQUIRE(roomMix != nullptr);
    CHECK(roomMix->getTextFromValue(roomMix->getValue()) == shown(kReverbMix, 0.0f));
    CHECK(roomMix->getValueFromText("50%") == Catch::Approx(0.5));
}

TEST_CASE("Echo mix and Lock in follow the shared drum-synth controls", "[plugin][dsp]") {
    OpenClapperProcessor dry, wet;
    dry.prepareToPlay(48000.0, 512);
    wet.prepareToPlay(48000.0, 512);
    auto* echo = wet.parameters.getParameter(openclapper::params::kEchoMix);
    REQUIRE(echo != nullptr);
    echo->setValueNotifyingHost(1.0f);
    for (OpenClapperProcessor* processor : { &dry, &wet }) {
        processor->parameters.getParameter(openclapper::params::kReverbMix)->setValueNotifyingHost(0.0f);
        processor->parameters.getParameter(openclapper::params::kReverseMix)->setValueNotifyingHost(0.0f);
    }
    juce::AudioBuffer<float> dryBuffer(2, 48000), wetBuffer(2, 48000);
    juce::MidiBuffer midi;
    midi.addEvent(juce::MidiMessage::noteOn(1, 69, 1.0f), 0);
    dry.processBlock(dryBuffer, midi);
    midi.clear();
    midi.addEvent(juce::MidiMessage::noteOn(1, 69, 1.0f), 0);
    wet.processBlock(wetBuffer, midi);
    double lateDry = 0.0;
    double lateWet = 0.0;
    for (int i = 24000; i < 48000; ++i) {
        lateDry += std::abs(dryBuffer.getSample(0, i));
        lateWet += std::abs(wetBuffer.getSample(0, i));
    }
    REQUIRE(lateWet > lateDry + 0.05);

    auto* lock = wet.parameters.getParameter(openclapper::params::kLockIn);
    REQUIRE(lock != nullptr);
    lock->setValueNotifyingHost(1.0f);
    wet.serviceLockIn();
    REQUIRE(wet.isClapLockedIn());
    juce::AudioBuffer<float> first(2, 2048), second(2, 2048);
    juce::MidiBuffer note;
    note.addEvent(juce::MidiMessage::noteOn(1, 69, 1.0f), 0);
    wet.processBlock(first, note);
    wet.parameters.getParameter(openclapper::params::kToneDecay)->setValueNotifyingHost(0.0f);
    note.clear();
    note.addEvent(juce::MidiMessage::noteOn(1, 69, 1.0f), 0);
    wet.processBlock(second, note);
    float changed = 0.0f;
    for (int i = 0; i < first.getNumSamples(); ++i)
        changed += std::abs(first.getSample(0, i) - second.getSample(0, i));
    CHECK(changed < 0.0001f);
    lock->setValueNotifyingHost(0.0f);
    wet.serviceLockIn();
    REQUIRE_FALSE(wet.isClapLockedIn());
}

TEST_CASE("Host program list matches the 56 factory claps in editor order", "[plugin]") {
    OpenClapperProcessor processor;
    const auto& bank = openclapper::presets::factoryPresets();
    REQUIRE(processor.getNumPrograms() == openclapper::presets::kFactoryProgramCount);
    REQUIRE(bank.size() == static_cast<size_t>(openclapper::presets::kFactoryProgramCount));
    for (int index = 0; index < processor.getNumPrograms(); ++index) {
        INFO(index);
        REQUIRE(processor.getProgramName(index) == bank[static_cast<size_t>(index)].name);
        processor.setCurrentProgram(index);
        REQUIRE(processor.getCurrentProgram() == index);
        REQUIRE(processor.getSelectedPresetIndex() == index);
    }
    REQUIRE(processor.parameters.getRawParameterValue(openclapper::params::kPreset)->load() == Catch::Approx(43.0f));
}

TEST_CASE("All factory presets render and use tuned noise", "[plugin][presets]") {
    OpenClapperProcessor processor;
    processor.prepareToPlay(48000.0, 8192);
    juce::AudioBuffer<float> buffer(2, 8192);

    for (int index = 0; index < processor.getNumPrograms(); ++index) {
        processor.setCurrentProgram(index);
        buffer.clear();
        juce::MidiBuffer midi;
        midi.addEvent(juce::MidiMessage::noteOn(1, 69, static_cast<juce::uint8>(100)), 0);
        processor.processBlock(buffer, midi);

        float peak = 0.0f;
        for (int channel = 0; channel < buffer.getNumChannels(); ++channel) {
            for (int sample = 0; sample < buffer.getNumSamples(); ++sample) {
                const float value = buffer.getSample(channel, sample);
                REQUIRE(std::isfinite(value));
                peak = std::max(peak, std::abs(value));
            }
        }
        REQUIRE(peak > 0.00001f);

        auto settings = openclapper::params::readSettings(processor.parameters).synth;
        settings.preClapCount = 0;
        settings.noiseLevel = 0.0f;
        settings.clickLevel = 0.0f;
        auto alternate = settings;
        alternate.noiseType = settings.noiseType == openclapper::core::NoiseType::White
            ? openclapper::core::NoiseType::Pink
            : openclapper::core::NoiseType::White;

        openclapper::core::ClapSynth originalSynth;
        openclapper::core::ClapSynth alternateSynth;
        originalSynth.prepare(48000.0);
        alternateSynth.prepare(48000.0);
        std::vector<float> originalLeft, originalRight, alternateLeft, alternateRight;
        originalSynth.renderBlock(originalLeft, originalRight, settings, 1.0f, 69);
        alternateSynth.renderBlock(alternateLeft, alternateRight, alternate, 1.0f, 69);
        float difference = 0.0f;
        for (size_t sample = 0; sample < std::min(originalLeft.size(), alternateLeft.size()); ++sample)
            difference += std::abs(originalLeft[sample] - alternateLeft[sample]);
        REQUIRE(difference > 0.01f);
    }

}

TEST_CASE("Factory claps deliver impactful punch and sustained decay options", "[plugin][bank]") {
    const auto& bank = openclapper::presets::factoryPresets();
    int largeImpactCount = 0;
    std::ranges::for_each(std::views::iota(size_t{0}, bank.size()), [&](size_t i) {
        INFO(bank[i].name);
        OpenClapperProcessor processor;
        processor.selectPreset(static_cast<int>(i));
        REQUIRE(processor.parameters.getRawParameterValue("amp_enabled")->load() < 0.5f);
        const int tailSamples = std::clamp(static_cast<int>(std::ceil((processor.getTailLengthSeconds() + 0.15) * 48000.0)),
                                           48000, 120000);
        processor.prepareToPlay(48000, tailSamples);
        juce::AudioBuffer<float> audio(2, tailSamples);
        juce::MidiBuffer midi;
        midi.addEvent(juce::MidiMessage::noteOn(1, 69, 1.0f), 0);
        processor.processBlock(audio, midi);
        const auto peak = audio.getMagnitude(0, audio.getNumSamples());
        double total = 0, cumulative = 0;
        const int msCount = tailSamples / 48;
        std::vector<double> byMs(static_cast<size_t>(msCount), 0.0);
        std::ranges::for_each(std::views::iota(0, msCount * 48), [&](int s) {
            const double left = audio.getSample(0, s), right = audio.getSample(1, s);
            byMs[static_cast<size_t>(s / 48)] += left * left + right * right;
        });
        std::ranges::for_each(byMs, [&](double energy) { total += energy; });
        int endMs = 0;
        while (endMs < msCount && cumulative < total * 0.99)
            cumulative += byMs[static_cast<size_t>(endMs++)];
        if (endMs >= 200) ++largeImpactCount;
        CAPTURE(peak, endMs);
        REQUIRE(std::isfinite(total));
        REQUIRE(peak > 0.25f);
        REQUIRE(peak <= 1.0f);
        REQUIRE(endMs >= 75);
        REQUIRE(audio.getMagnitude(std::max(0, tailSamples - 4800), std::min(4800, tailSamples)) < peak * 0.02f);
    });
    REQUIRE(largeImpactCount >= 24);
}

TEST_CASE("Factory claps use the limiter as a ceiling and stay distinct", "[plugin][bank][quality]") {
    const auto& bank = openclapper::presets::factoryPresets();
    constexpr double rate = 48000.0;
    constexpr int samples = 48000;
    std::vector<std::vector<double>> signatures;
    std::vector<float> peaks;
    signatures.reserve(bank.size());

    const auto signature = [](const juce::AudioBuffer<float>& audio) {
        const int n = audio.getNumSamples();
        int peakIndex = 0;
        float peak = 0.0f;
        for (int i = 0; i < n; ++i) {
            const float value = std::max(std::abs(audio.getSample(0, i)), std::abs(audio.getSample(1, i)));
            if (value > peak) { peak = value; peakIndex = i; }
        }
        std::vector<double> bands(8, 1.0e-12);
        const int start = std::max(0, peakIndex - 64);
        const int end = std::min(n, peakIndex + 7200);
        for (int i = start; i < end; ++i) {
            const double sample = 0.5 * (audio.getSample(0, i) + audio.getSample(1, i));
            const double window = 0.5 - 0.5 * std::cos(2.0 * 3.141592653589793 * (i - start) / std::max(1, end - start - 1));
            const double weighted = sample * window;
            const double t = static_cast<double>(i) / rate;
            for (int band = 0; band < 8; ++band) {
                const double freq = 180.0 * std::pow(2.0, band * 0.75);
                bands[static_cast<size_t>(band)] += weighted * std::sin(2.0 * 3.141592653589793 * freq * t);
            }
        }
        for (double& band : bands) band = std::log(std::abs(band) + 1.0e-8);
        const double mean = std::accumulate(bands.begin(), bands.end(), 0.0) / bands.size();
        for (double& band : bands) band -= mean;
        std::array<double, 5> envelope{};
        for (int bin = 0; bin < 5; ++bin) {
            const int a = std::min(n - 1, peakIndex + bin * 2400);
            const int b = std::min(n, a + 2400);
            double energy = 0.0;
            for (int i = a; i < b; ++i) {
                const double sample = audio.getSample(0, i);
                energy += sample * sample;
            }
            envelope[static_cast<size_t>(bin)] = std::log(std::sqrt(energy / std::max(1, b - a)) + 1.0e-8);
        }
        const double envMean = std::accumulate(envelope.begin(), envelope.end(), 0.0) / envelope.size();
        for (double value : envelope) bands.push_back((value - envMean) * 1.2);
        return bands;
    };

    for (size_t index = 0; index < bank.size(); ++index) {
        INFO(bank[index].name);
        OpenClapperProcessor processor;
        processor.selectPreset(static_cast<int>(index));
        processor.prepareToPlay(rate, samples);
        juce::AudioBuffer<float> audio(2, samples);
        juce::MidiBuffer midi;
        midi.addEvent(juce::MidiMessage::noteOn(1, openclapper::core::kBaseNote, 1.0f), 0);
        processor.processBlock(audio, midi);

        double sum = 0.0;
        float peak = 0.0f;
        int peakIndex = 0;
        for (int i = 0; i < samples; ++i) {
            const float left = audio.getSample(0, i);
            const float right = audio.getSample(1, i);
            REQUIRE(std::isfinite(left));
            REQUIRE(std::isfinite(right));
            sum += static_cast<double>(left) + right;
            const float frame = std::max(std::abs(left), std::abs(right));
            if (frame > peak) { peak = frame; peakIndex = i; }
        }
        REQUIRE(std::abs(sum / (samples * 2.0)) < 1.0e-4);
        int onset = samples;
        const float onsetThreshold = std::max(peak * 0.01f, 1.0e-4f);
        for (int i = 0; i < samples; ++i) {
            const float frame = std::max(std::abs(audio.getSample(0, i)), std::abs(audio.getSample(1, i)));
            if (frame >= onsetThreshold) { onset = i; break; }
        }
        const int latency = processor.getLatencySamples();
        const float preShiftSec = processor.parameters.getRawParameterValue(openclapper::params::kPreShift)->load() * 0.001f;
        const float crowd = processor.parameters.getRawParameterValue(openclapper::params::kCrowdDensity)->load();
        if (preShiftSec > 0.0f) {
            REQUIRE(onset - latency < static_cast<int>(rate * preShiftSec * 0.6));
            REQUIRE(peakIndex - latency >= static_cast<int>(rate * preShiftSec * 0.8));
            REQUIRE(peakIndex - latency <= static_cast<int>(rate * (preShiftSec + 0.008)));
        }
        if (preShiftSec <= 0.0f) {
            REQUIRE(onset - latency <= static_cast<int>(rate * (0.001 + 0.003 * crowd)));
            REQUIRE(peakIndex - latency <= static_cast<int>(rate * (0.004 + 0.018 * crowd)));
        }

        constexpr int nfft = 4096;
        double weighted = 0.0;
        double magSum = 0.0;
        double body = 0.0;
        double air = 0.0;
        double weight = 0.0;
        for (int k = 1; k <= nfft / 2; ++k) {
            double re = 0.0;
            double im = 0.0;
            for (int n = 0; n < nfft && n < samples; ++n) {
                const double window = 0.5 - 0.5 * std::cos(2.0 * 3.141592653589793 * n / (nfft - 1));
                const double sample = 0.5 * (audio.getSample(0, n) + audio.getSample(1, n)) * window;
                const double angle = 2.0 * 3.141592653589793 * k * n / nfft;
                re += sample * std::cos(angle);
                im -= sample * std::sin(angle);
            }
            const double powerBin = re * re + im * im;
            const double freq = rate * k / nfft;
            const double mag = std::sqrt(powerBin);
            magSum += mag;
            weighted += freq * mag;
            if (freq >= 200.0 && freq < 500.0) weight += powerBin;
            if (freq >= 800.0 && freq < 2500.0) body += powerBin;
            if (freq >= 8000.0 && freq < 20000.0) air += powerBin;
        }
        const double centroid = weighted / (magSum + 1.0e-12);
        // Body smack has to carry the clap, and the top end still has to be open.
        REQUIRE(body / (body + air + weight + 1.0e-12) > 0.18);
        REQUIRE(body >= air);
        REQUIRE(centroid > 2800.0);
        REQUIRE(air / (body + air + 1.0e-12) > 0.05);

        REQUIRE(peak > 0.30f);
        REQUIRE(peak < 0.72f);
        const float ceiling = std::pow(10.0f, processor.parameters.getRawParameterValue(openclapper::params::kLimiterCeiling)->load() / 20.0f);
        const float output = std::pow(10.0f, processor.parameters.getRawParameterValue(openclapper::params::kOutputGain)->load() / 20.0f);
        REQUIRE(peak < ceiling * output * std::pow(10.0f, -1.0f / 20.0f));

        std::vector<float> mono(static_cast<size_t>(std::min(samples - peakIndex, 4800)));
        for (size_t i = 0; i < mono.size(); ++i) {
            const int at = peakIndex + static_cast<int>(i);
            mono[i] = 0.5f * (audio.getSample(0, at) + audio.getSample(1, at));
        }
        if (mono.size() > 2000) {
            const auto late = mono.begin() + 1920;
            double mean = 0.0;
            for (auto it = late; it != mono.end(); ++it) mean += *it;
            mean /= static_cast<double>(mono.end() - late);
            std::vector<double> ac(400, 0.0);
            double power = 0.0;
            for (auto it = late; it != mono.end(); ++it) {
                const double value = *it - mean;
                power += value * value;
            }
            for (int lag = 16; lag < 320; ++lag) {
                double sumLag = 0.0;
                for (int i = 0; i + lag < static_cast<int>(mono.end() - late); ++i)
                    sumLag += (mono[static_cast<size_t>(1920 + i)] - mean) * (mono[static_cast<size_t>(1920 + i + lag)] - mean);
                ac[static_cast<size_t>(lag)] = sumLag;
            }
            const double salience = power > 1.0e-8 ? *std::max_element(ac.begin(), ac.end()) / power : 0.0;
            REQUIRE(salience < 0.55);
        }
        peaks.push_back(peak);
        signatures.push_back(signature(audio));
    }

    const auto db = [](float peak) { return 20.0f * std::log10(std::max(peak, 1.0e-8f)); };
    const auto [low, high] = std::minmax_element(peaks.begin(), peaks.end());
    REQUIRE(db(*high) - db(*low) > 0.4f);

    const auto cosine = [](const std::vector<double>& a, const std::vector<double>& b) {
        double dot = 0.0, na = 0.0, nb = 0.0;
        for (size_t i = 0; i < a.size(); ++i) {
            dot += a[i] * b[i];
            na += a[i] * a[i];
            nb += b[i] * b[i];
        }
        return dot / std::sqrt(na * nb + 1.0e-12);
    };
    double nearest = 0.0;
    for (size_t i = 0; i < signatures.size(); ++i) {
        double best = 0.0;
        for (size_t j = 0; j < signatures.size(); ++j) {
            if (i == j) continue;
            best = std::max(best, cosine(signatures[i], signatures[j]));
        }
        nearest = std::max(nearest, best);
    }
    REQUIRE(nearest < 0.999);
}

TEST_CASE("Hand spacing and noise attack cannot exceed 5 ms, including old sessions", "[plugin][timing]") {
    OpenClapperProcessor processor;
    auto* spread = processor.parameters.getParameter(openclapper::params::kPreSpread);
    auto* attack = processor.parameters.getParameter(openclapper::params::kNoiseAttack);
    REQUIRE(spread->getNormalisableRange().end == Catch::Approx(openclapper::core::kMaxTimingOffsetMs));
    REQUIRE(attack->getNormalisableRange().end == Catch::Approx(openclapper::core::kMaxTimingOffsetMs));
    spread->setValueNotifyingHost(spread->convertTo0to1(40.0f));
    attack->setValueNotifyingHost(attack->convertTo0to1(18.0f));
    REQUIRE(processor.parameters.getRawParameterValue(openclapper::params::kPreSpread)->load() <= 5.01f);
    REQUIRE(processor.parameters.getRawParameterValue(openclapper::params::kNoiseAttack)->load() <= 5.01f);

    auto state = processor.parameters.copyState();
    for (int child = 0; child < state.getNumChildren(); ++child) {
        auto node = state.getChild(child);
        const auto id = node.getProperty("id").toString();
        if (id == openclapper::params::kPreSpread) node.setProperty("value", 33.0f, nullptr);
        if (id == openclapper::params::kNoiseAttack) node.setProperty("value", 16.0f, nullptr);
    }
    juce::MemoryBlock data;
    juce::AudioProcessor::copyXmlToBinary(*state.createXml(), data);
    OpenClapperProcessor restored;
    restored.setStateInformation(data.getData(), static_cast<int>(data.getSize()));
    REQUIRE(restored.parameters.getRawParameterValue(openclapper::params::kPreSpread)->load() <= 5.01f);
    REQUIRE(restored.parameters.getRawParameterValue(openclapper::params::kNoiseAttack)->load() <= 5.01f);
}

TEST_CASE("OpenClapperProcessor renders audio upon MIDI note-on", "[plugin]") {
    OpenClapperProcessor processor;
    processor.prepareToPlay(48000.0, 512);

    juce::AudioBuffer<float> buffer(2, 512);
    juce::MidiBuffer midi;
    midi.addEvent(juce::MidiMessage::noteOn(1, 69, (juce::uint8)100), 0);

    processor.processBlock(buffer, midi);

    float maxSample = 0.0f;
    for (int ch = 0; ch < 2; ++ch) {
        for (int i = 0; i < 512; ++i) {
            maxSample = std::max(maxSample, std::abs(buffer.getSample(ch, i)));
        }
    }

    REQUIRE(maxSample > 0.0f);
    REQUIRE(processor.displayPeak.load() > 0.0f);
    REQUIRE(processor.displayTriggerCount.load() >= 1);
}

TEST_CASE("OpenClapperProcessor saves and restores state information", "[plugin]") {
    OpenClapperProcessor proc1;
    proc1.setCurrentProgram(5);
    const std::array<std::pair<const char*, float>, 5> featureValues {{
        { openclapper::params::kTonePitchEnv, -8.5f },
        { openclapper::params::kTonePitchDecay, 110.0f },
        { openclapper::params::kToneHPF, 650.0f },
        { openclapper::params::kToneLPF, 7200.0f },
        { openclapper::params::kClickDecay, 3.2f }
    }};
    for (const auto& [id, value] : featureValues) {
        auto* parameter = proc1.parameters.getParameter(id);
        REQUIRE(parameter != nullptr);
        parameter->setValueNotifyingHost(parameter->convertTo0to1(value));
    }
    for (const auto& parameter : openclapper::params::kPerformanceParameters) {
        auto* value = proc1.parameters.getParameter(parameter.id);
        value->setValueNotifyingHost(0.7f);
    }

    juce::MemoryBlock block;
    proc1.getStateInformation(block);
    REQUIRE(block.getSize() > 0);

    OpenClapperProcessor proc2;
    proc2.setStateInformation(block.getData(), static_cast<int>(block.getSize()));

    const float p1 = proc1.parameters.getRawParameterValue(openclapper::params::kDistDrive)->load();
    const float p2 = proc2.parameters.getRawParameterValue(openclapper::params::kDistDrive)->load();
    REQUIRE(std::abs(p1 - p2) < 0.001f);
    for (const auto& parameter : openclapper::params::kPerformanceParameters)
        REQUIRE(std::abs(proc1.parameters.getRawParameterValue(parameter.id)->load()
            - proc2.parameters.getRawParameterValue(parameter.id)->load()) < 0.001f);
    for (const auto& [id, value] : featureValues)
        REQUIRE(std::abs(proc2.parameters.getRawParameterValue(id)->load() - value) < 0.11f);
}

TEST_CASE("Native editor browses, auditions and edits clap layers and held notes", "[plugin][gui]") {
    OpenClapperProcessor processor;
    processor.prepareToPlay(48000, 512);
    std::unique_ptr<juce::AudioProcessorEditor> editor(processor.createEditor());
    REQUIRE(editor != nullptr);
    editor->setVisible(true);
    auto* browser = findVisible<juce::ComboBox>(*editor, [](const auto& b) { return b.getName() == "Factory preset"; });
    REQUIRE(browser != nullptr);
    REQUIRE(browser->getNumItems() == openclapper::presets::kFactoryProgramCount);
    CHECK(browser->getRootMenu()->getNumItems() == 8);
    snapshot(*editor, "openClapper-screenshot.png");
    click(*editor, "Previous");
    const int lastProgram = processor.getNumPrograms() - 1;
    REQUIRE(processor.getSelectedPresetIndex() == lastProgram);
    REQUIRE(processor.getCurrentProgram() == lastProgram);
    click(*editor, "Next");
    REQUIRE(processor.getSelectedPresetIndex() == 0);
    browser->setSelectedId(13, juce::sendNotificationSync);
    REQUIRE(processor.getSelectedPresetIndex() == 12);
    click(*editor, "Audition C3");
    juce::AudioBuffer<float> audio(2, 512);
    juce::MidiBuffer midi;
    processor.processBlock(audio, midi);
    REQUIRE(audio.getMagnitude(0, 512) > 0.01f);

    const auto edit = [&](const char* id, float value) {
        auto* slider = findVisible<juce::Slider>(*editor, [id](const auto& control) {
            return control.getParentComponent()->getComponentID() == id;
        });
        INFO(id);
        REQUIRE(slider != nullptr);
        slider->setValue(value, juce::sendNotificationSync);
        REQUIRE(processor.parameters.getRawParameterValue(id)->load() == Catch::Approx(value));
    };
    click(*editor, "Layers");
    edit("pre_decay", 6);
    edit("noise_hold", 4);
    edit("tone_decay", 60);
    edit("click_decay", 2);
    snapshot(*editor, "openClapper-screenshot-advanced.png");
    click(*editor, "Effects");
    edit("reverb_gate", 100);
    snapshot(*editor, "openClapper-effects.png");
    click(*editor, "MIDI");
    click(*editor, "Hold notes");
    REQUIRE(processor.parameters.getRawParameterValue("amp_enabled")->load() == Catch::Approx(1.0f));
    edit("amp_attack", 5);
    edit("amp_decay", 160);
    edit("amp_sustain", 0.75f);
    edit("amp_release", 420);
    snapshot(*editor, "openClapper-performance.png");
    click(*editor, "One-shot");
    REQUIRE(processor.parameters.getRawParameterValue("amp_enabled")->load() == Catch::Approx(0.0f));
    click(*editor, "Clap");
}

TEST_CASE("SVG hands follow host tempo and seeks, rest on stop, and pulse without a host", "[plugin][gui][clock]") {
    struct Playhead : juce::AudioPlayHead {
        PositionInfo info;
        juce::Optional<PositionInfo> getPosition() const override { return info; }
    } host;
    OpenClapperProcessor processor;
    processor.setRateAndBufferSizeDetails(48000, 480);
    processor.prepareToPlay(48000, 480);
    processor.setPlayHead(&host);
    std::unique_ptr<juce::AudioProcessorEditor> editor(processor.createEditor());
    const auto render = [&] {
        juce::MidiBuffer midi;
        juce::AudioBuffer<float> audio(2, 480);
        processor.processBlock(audio, midi);
        return editor->createComponentSnapshot({editor->getWidth() - 97, 134, 82, 54});
    };
    const auto difference = [](const juce::Image& a, const juce::Image& b) {
        int count = 0;
        for (int y = 0; y < a.getHeight(); ++y)
            for (int x = 0; x < a.getWidth(); ++x)
                if (a.getPixelAt(x,y) != b.getPixelAt(x,y)) ++count;
        return count;
    };
    host.info.setIsPlaying(true);
    host.info.setBpm(120);
    host.info.setPpqPosition(8);
    const auto downbeat = render();
    REQUIRE(processor.displayBeatPhase.load() == Catch::Approx(0.02f));
    host.info.setBpm(90);
    host.info.setPpqPosition(-1.5);
    const auto offbeat = render();
    REQUIRE(processor.displayBeatPhase.load() == Catch::Approx(0.515f));
    REQUIRE(processor.displayBpm.load() == Catch::Approx(90.0f));
    REQUIRE(difference(downbeat, offbeat) > 80);
    host.info.setIsPlaying(false);
    const auto stopped = render();
    host.info.setPpqPosition(16);
    REQUIRE(difference(stopped, render()) == 0);
    REQUIRE(processor.displayBeatPhase.load() < 0.0f);
    processor.setPlayHead(nullptr);
    render();
    REQUIRE(processor.displayBpm.load() == Catch::Approx(138.0f));
    const auto internal = processor.displayBeatPhase.load();
    render();
    REQUIRE(processor.displayBeatPhase.load() == Catch::Approx(internal + 0.023f));
}

TEST_CASE("Performance controls expose all approved clap features", "[plugin][performance]") {
    OpenClapperProcessor processor;
    for (const auto* id : {"body_velocity", "noise_velocity", "click_velocity", "body_mute", "body_solo",
                           "noise_mute", "noise_solo", "click_mute", "click_solo", "pre_mute", "pre_solo",
                           "key_low", "key_high", "velocity_low", "velocity_high", "choke_group",
                           "roll_division", "roll_hits", "amp_enabled", "amp_attack", "amp_decay", "amp_sustain", "amp_release"}) {
        INFO(id);
        REQUIRE(processor.parameters.getParameter(id) != nullptr);
    }
    REQUIRE(processor.getBusCount(false) == 5);
}

namespace {
void performanceValue(OpenClapperProcessor& processor, const char* id, float value) {
    auto* parameter = processor.parameters.getParameter(id);
    REQUIRE(parameter != nullptr);
    parameter->setValueNotifyingHost(parameter->convertTo0to1(value));
}
float performanceRender(OpenClapperProcessor& processor, int note = 69, float velocity = 1.0f) {
    processor.prepareToPlay(48000, 4096);
    juce::AudioBuffer<float> audio(2, 4096);
    juce::MidiBuffer midi;
    midi.addEvent(juce::MidiMessage::noteOn(1, note, velocity), 0);
    processor.processBlock(audio, midi);
    return audio.getMagnitude(0, audio.getNumSamples());
}
}

TEST_CASE("MIDI zones reject notes and velocities outside inclusive bounds", "[plugin][performance]") {
    OpenClapperProcessor processor;
    performanceValue(processor, "key_low", 60);
    performanceValue(processor, "key_high", 72);
    performanceValue(processor, "velocity_low", 64);
    REQUIRE(performanceRender(processor, 59) <= 0.0000001f);
    REQUIRE(performanceRender(processor, 69, 0.25f) <= 0.0000001f);
    REQUIRE(performanceRender(processor, 60) > 0.0f);
    REQUIRE(performanceRender(processor, 72) > 0.0f);
}

TEST_CASE("Muting all components silences synthesis and solo selects a component", "[plugin][performance]") {
    OpenClapperProcessor processor;
    for (const auto* id : {"body_mute", "noise_mute", "click_mute", "pre_mute"})
        performanceValue(processor, id, 1);
    REQUIRE(performanceRender(processor) <= 0.0000001f);
    performanceValue(processor, "body_mute", 0);
    performanceValue(processor, "body_solo", 1);
    REQUIRE(performanceRender(processor) > 0.0f);
}

TEST_CASE("Rolls count finite host tempo retriggers", "[plugin][performance]") {
    OpenClapperProcessor processor;
    performanceValue(processor, "roll_division", 3);
    performanceValue(processor, "roll_hits", 4);
    processor.prepareToPlay(48000, 48000);
    juce::AudioBuffer<float> audio(2, 48000);
    juce::MidiBuffer midi;
    midi.addEvent(juce::MidiMessage::noteOn(1, 69, 1.0f), 0);
    processor.processBlock(audio, midi);
    REQUIRE(processor.displayTriggerCount.load() == 4);
}

TEST_CASE("ADSR release accepts twenty seconds and survives note off", "[plugin][performance]") {
    OpenClapperProcessor processor;
    performanceValue(processor, "amp_enabled", 1);
    performanceValue(processor, "amp_release", 20000);
    REQUIRE(processor.parameters.getRawParameterValue("amp_release")->load() == Catch::Approx(20000.0f));
    REQUIRE(processor.getTailLengthSeconds() >= 20.0);
    processor.prepareToPlay(48000, 48000);
    juce::AudioBuffer<float> audio(2, 48000);
    juce::MidiBuffer midi;
    midi.addEvent(juce::MidiMessage::noteOn(1, 69, 1.0f), 0);
    midi.addEvent(juce::MidiMessage::noteOff(1, 69), 24000);
    processor.processBlock(audio, midi);
    REQUIRE(audio.getMagnitude(36000, 12000) > 0.001f);
}

TEST_CASE("Body velocity response can ignore velocity independently", "[plugin][performance]") {
    OpenClapperProcessor quiet, loud;
    for (auto* processor : {&quiet, &loud}) {
        performanceValue(*processor, "body_solo", 1);
        performanceValue(*processor, "body_velocity", 0);
    }
    REQUIRE(std::abs(performanceRender(quiet, 69, 0.25f) - performanceRender(loud)) < 0.00001f);
}

TEST_CASE("Component buses deliver independent body noise click and pre-claps", "[plugin][performance]") {
    OpenClapperProcessor processor;
    REQUIRE(processor.getBusCount(false) == 5);
    auto layout = processor.getBusesLayout();
    for (int bus = 1; bus < 5; ++bus)
        layout.outputBuses.set(bus, juce::AudioChannelSet::stereo());
    REQUIRE(processor.setBusesLayout(layout));
    processor.prepareToPlay(48000, 4096);
    juce::AudioBuffer<float> audio(10, 4096);
    juce::MidiBuffer midi;
    midi.addEvent(juce::MidiMessage::noteOn(1, 69, 1.0f), 0);
    processor.processBlock(audio, midi);
    for (int bus = 1; bus < 5; ++bus) {
        INFO(bus);
        REQUIRE(audio.getMagnitude(bus * 2, 0, 4096) > 0.00001f);
    }
}

TEST_CASE("Choke groups stop previous voices on a new accepted note", "[plugin][performance]") {
    OpenClapperProcessor processor;
    performanceValue(processor, "amp_enabled", 1);
    performanceValue(processor, "body_solo", 1);
    performanceValue(processor, "choke_group", 1);
    processor.prepareToPlay(48000, 1024);
    juce::AudioBuffer<float> audio(2, 1024);
    juce::MidiBuffer midi;
    midi.addEvent(juce::MidiMessage::noteOn(1, 60, 1.0f), 0);
    processor.processBlock(audio, midi);
    midi.clear();
    midi.addEvent(juce::MidiMessage::noteOn(1, 69, 1.0f), 0);
    midi.addEvent(juce::MidiMessage::noteOff(1, 69), 1);
    performanceValue(processor, "amp_release", 0);
    processor.processBlock(audio, midi);
    midi.clear();
    processor.processBlock(audio, midi);
    processor.processBlock(audio, midi);
    // Shared effects are disabled so a held old voice cannot hide in an effects tail.
    performanceValue(processor, "reverb_mix", 0);
    performanceValue(processor, "dist_mix", 0);
    performanceValue(processor, "comp_mix", 0);
    processor.processBlock(audio, midi);
    REQUIRE(audio.getMagnitude(0, 1024) <= 0.0000001f);
}

TEST_CASE("A note-off sent while bypassed releases the held clap", "[plugin][performance]") {
    OpenClapperProcessor processor;
    performanceValue(processor, "amp_enabled", 1);
    performanceValue(processor, "amp_release", 0);
    performanceValue(processor, "reverb_mix", 0);
    performanceValue(processor, "dist_mix", 0);
    performanceValue(processor, "comp_mix", 0);
    processor.prepareToPlay(48000, 1024);
    juce::AudioBuffer<float> audio(2, 1024);
    juce::MidiBuffer midi;
    midi.addEvent(juce::MidiMessage::noteOn(1, 69, 1.0f), 0);
    processor.processBlock(audio, midi);
    midi.clear();
    midi.addEvent(juce::MidiMessage::noteOff(1, 69), 0);
    processor.processBlockBypassed(audio, midi);
    CHECK(audio.getMagnitude(0, 1024) == 0.0f);
    midi.clear();
    processor.processBlock(audio, midi);
    processor.processBlock(audio, midi);
    CHECK(audio.getMagnitude(0, 1024) <= 0.0000001f);
}

TEST_CASE("Old bank states recall their held sound as a custom patch", "[plugin][performance]") {
    OpenClapperProcessor processor;
    performanceValue(processor, "amp_enabled", 1);
    performanceValue(processor, "amp_release", 20000);
    auto legacy = processor.parameters.copyState();
    legacy.removeProperty("clap_bank", nullptr);
    legacy.setProperty("selected_preset", 44, nullptr);
    juce::MemoryBlock data;
    juce::AudioProcessor::copyXmlToBinary(*legacy.createXml(), data);
    processor.selectPreset(1);
    processor.setStateInformation(data.getData(), static_cast<int>(data.getSize()));
    REQUIRE(processor.getSelectedPresetIndex() == -1);
    REQUIRE(processor.parameters.getRawParameterValue("amp_enabled")->load() == Catch::Approx(1.0f));
    REQUIRE(processor.parameters.getRawParameterValue("amp_release")->load() == Catch::Approx(20000.0f));
    processor.getStateInformation(data);
    OpenClapperProcessor restored;
    restored.setStateInformation(data.getData(), static_cast<int>(data.getSize()));
    REQUIRE(restored.getSelectedPresetIndex() == -1);
    REQUIRE(restored.parameters.getRawParameterValue("amp_enabled")->load() == Catch::Approx(1.0f));
}

TEST_CASE("Loading an old state resets absent performance controls to compatibility defaults", "[plugin][performance]") {
    OpenClapperProcessor processor;
    auto oldState = processor.parameters.copyState();
    for (int child = oldState.getNumChildren(); --child >= 0;) {
        const auto id = oldState.getChild(child).getProperty("id").toString();
        if (id == "amp_enabled" || id == "body_mute" || id == "roll_division")
            oldState.removeChild(child, nullptr);
    }
    performanceValue(processor, "amp_enabled", 1);
    performanceValue(processor, "body_mute", 1);
    performanceValue(processor, "roll_division", 3);
    juce::MemoryBlock state;
    auto xml = oldState.createXml();
    juce::AudioProcessor::copyXmlToBinary(*xml, state);
    processor.setStateInformation(state.getData(), static_cast<int>(state.getSize()));
    REQUIRE(processor.parameters.getRawParameterValue("amp_enabled")->load() <= 0.0000001f);
    REQUIRE(processor.parameters.getRawParameterValue("body_mute")->load() <= 0.0000001f);
    REQUIRE(processor.parameters.getRawParameterValue("roll_division")->load() <= 0.0000001f);
}

TEST_CASE("Host tail includes the last hit of a finite fill", "[plugin][performance]") {
    OpenClapperProcessor processor;
    performanceValue(processor, "roll_division", 1);
    performanceValue(processor, "roll_hits", 32);
    REQUIRE(processor.getTailLengthSeconds() > 6.7);
}

TEST_CASE("Audition releases a full ADSR patch automatically", "[plugin][performance]") {
    OpenClapperProcessor processor;
    performanceValue(processor, "amp_enabled", 1);
    performanceValue(processor, "amp_release", 200);
    performanceValue(processor, openclapper::params::kReverbMix, 0);
    performanceValue(processor, openclapper::params::kDistMix, 0);
    performanceValue(processor, openclapper::params::kCompMix, 0);
    processor.prepareToPlay(48000, 48000);
    processor.triggerAudition();
    juce::AudioBuffer<float> audio(2, 48000);
    juce::MidiBuffer midi;
    processor.processBlock(audio, midi);
    REQUIRE(audio.getMagnitude(0, 12000) > 0.001f);
    REQUIRE(audio.getMagnitude(36000, 12000) < 0.0000001f);
}

TEST_CASE("Legacy preset automation preserves all original normalized program values", "[plugin][performance]") {
    OpenClapperProcessor processor, restored;
    auto* selector = processor.parameters.getParameter(openclapper::params::kPreset);
    for (int program = 0; program < 44; ++program) {
        INFO(program);
        const float legacyAutomation = static_cast<float>(program) / 43.0f;
        selector->setValueNotifyingHost(legacyAutomation);
        REQUIRE(processor.parameters.getRawParameterValue(openclapper::params::kPreset)->load()
            == Catch::Approx(static_cast<float>(program)));
        juce::MemoryBlock state;
        processor.getStateInformation(state);
        restored.setStateInformation(state.getData(), static_cast<int>(state.getSize()));
        REQUIRE(restored.parameters.getParameter(openclapper::params::kPreset)->getValue()
            == Catch::Approx(legacyAutomation));
    }
    processor.setCurrentProgram(43);
    processor.selectPreset(55);
    REQUIRE(processor.getCurrentProgram() == 55);
    REQUIRE(processor.getSelectedPresetIndex() == 55);
    REQUIRE(processor.getProgramName(55) == openclapper::presets::factoryPresets()[55].name);
    REQUIRE(selector->getValue() == Catch::Approx(1.0f));
    REQUIRE(processor.parameters.getRawParameterValue(openclapper::params::kPreset)->load() == Catch::Approx(43.0f));
    juce::MemoryBlock impactState;
    processor.getStateInformation(impactState);
    restored.setStateInformation(impactState.getData(), static_cast<int>(impactState.getSize()));
    REQUIRE(restored.getCurrentProgram() == 55);
    REQUIRE(restored.getSelectedPresetIndex() == 55);
    REQUIRE(restored.parameters.getRawParameterValue("amp_enabled")->load() == Catch::Approx(0.0f));
}

TEST_CASE("The high shelf reaches down to A6", "[effects][eq]") {
    // At its corner an RBJ shelf has half its gain: +6 dB of a +12 dB boost.
    openclapper::core::ThreeBandEq eq;
    eq.prepare(48000.0);
    const openclapper::core::ThreeBandEqSettings settings{ 80.0f, 0.0f, 1000.0f, 0.0f, 1760.0f, 12.0f };
    double inSum = 0.0;
    double outSum = 0.0;
    std::ranges::for_each(std::views::iota(0, 9600), [&](int i) {
        const float x = 0.1f * std::sin(2.0f * 3.14159265f * 1760.0f * static_cast<float>(i) / 48000.0f);
        float left = x;
        float right = x;
        eq.process(left, right, settings);
        if (i >= 4800) {
            inSum += static_cast<double>(x) * x;
            outSum += static_cast<double>(left) * left;
        }
    });
    CHECK_THAT(10.0 * std::log10(outSum / inSum), WithinAbs(6.0, 0.1));
}

TEST_CASE("OpenClapper exposes 3-band EQ, main-page Output, and section/per-part locks", "[plugin][ui][locks][eq]") {
    openclapper::core::ThreeBandEq eqBoost, eqCut;
    eqBoost.prepare(48000.0);
    eqCut.prepare(48000.0);
    const openclapper::core::ThreeBandEqSettings boost{ 80.0f, 12.0f, 1000.0f, 0.0f, 7500.0f, 0.0f };
    const openclapper::core::ThreeBandEqSettings cut{ 80.0f, -12.0f, 1000.0f, 0.0f, 7500.0f, 0.0f };
    double rmsBoost = 0.0;
    double rmsCut = 0.0;
    std::ranges::for_each(std::views::iota(0, 4800), [&](int i) {
        const float x = 0.25f * std::sin(2.0f * 3.14159265f * 30.0f * static_cast<float>(i) / 48000.0f);
        float bL = x;
        float bR = x;
        eqBoost.process(bL, bR, boost);
        float cL = x;
        float cR = x;
        eqCut.process(cL, cR, cut);
        if (i >= 2400) {
            rmsBoost += static_cast<double>(bL) * bL;
            rmsCut += static_cast<double>(cL) * cL;
        }
    });
    REQUIRE(10.0 * std::log10(rmsBoost / rmsCut) > 20.0);

    OpenClapperProcessor processor;
    std::ranges::for_each(std::array<const char*, 6>{
        "eq_low_freq", "eq_low_db", "eq_mid_freq", "eq_mid_db", "eq_high_freq", "eq_high_db"},
        [&](const char* id) { REQUIRE(processor.parameters.getParameter(id) != nullptr); });

    std::unique_ptr<juce::AudioProcessorEditor> editor(processor.createEditor());
    REQUIRE(editor != nullptr);
    editor->setVisible(true);
    checkTargets(*editor, *editor);

    performanceValue(processor, openclapper::params::kClickLevel, 0.91f);
    performanceValue(processor, openclapper::params::kPreSpread, 4.0f);
    performanceValue(processor, openclapper::params::kToneQ, 9.5f);
    performanceValue(processor, openclapper::params::kNoiseDecay, 410.0f);
    processor.setParamLocked(openclapper::params::kClickLevel, true);
    processor.setParamLocked(openclapper::params::kPreSpread, true);
    processor.setParamLocked(openclapper::params::kToneQ, true);
    processor.selectPreset(3);
    CHECK(processor.parameters.getRawParameterValue(openclapper::params::kClickLevel)->load() == Catch::Approx(0.91f));
    CHECK(processor.parameters.getRawParameterValue(openclapper::params::kPreSpread)->load() == Catch::Approx(4.0f));
    CHECK(processor.parameters.getRawParameterValue(openclapper::params::kToneQ)->load() == Catch::Approx(9.5f));
    CHECK(processor.parameters.getRawParameterValue(openclapper::params::kNoiseDecay)->load() != Catch::Approx(410.0f));

    juce::MemoryBlock state;
    processor.getStateInformation(state);
    OpenClapperProcessor restored;
    restored.setStateInformation(state.getData(), static_cast<int>(state.getSize()));
    CHECK(restored.isParamLocked(openclapper::params::kPreSpread));
    CHECK(restored.isParamLocked(openclapper::params::kToneQ));
    CHECK(restored.isParamLocked(openclapper::params::kClickLevel));
}

TEST_CASE("Controls with no effect dim, stay editable and say what turns them on", "[plugin][gui]") {
    using namespace openclapper;
    OpenClapperProcessor processor;
    const auto reason = [&](const char* id) { return ui::inactiveReason(processor.parameters, id); };
    // The first factory clap has the room at 0%, one burst, and reverse and rolls off.
    CHECK(reason(params::kReverbGate).contains("room mix"));
    CHECK(reason(params::kPreSpread).contains("Add bursts"));
    CHECK(reason(params::kReverseMix).contains("Reverse timing"));
    CHECK(reason("amp_release").contains("Hold notes"));
    CHECK(reason("roll_hits").contains("Subdivision"));
    CHECK(reason(params::kLimiterCeiling).isEmpty());
    CHECK(reason(params::kReverbMix).isEmpty());

    std::unique_ptr<juce::AudioProcessorEditor> editor(processor.createEditor());
    const auto findControl = [](juce::Component& root, const char* id) {
        return findVisible<juce::Component>(root, [id](const juce::Component& item) { return item.getComponentID() == id; });
    };
    auto* roomGate = findControl(*editor, params::kReverbGate);
    REQUIRE(roomGate != nullptr);
    CHECK(roomGate->getAlpha() == Catch::Approx(openclapper::theme::dimmedAlpha).margin(0.01f));
    auto* gateSlider = findVisible<juce::Slider>(*roomGate, [](const juce::Slider&) { return true; });
    REQUIRE(gateSlider != nullptr);
    CHECK(gateSlider->isEnabled());
    CHECK(gateSlider->getTooltip() == reason(params::kReverbGate));

    performanceValue(processor, params::kReverbMix, 0.3f);
    performanceValue(processor, params::kLimiterEnabled, 0.0f);
    CHECK(reason(params::kReverbGate).isEmpty());
    CHECK(reason(params::kLimiterCeiling).contains("Turn on Limiter"));
    std::unique_ptr<juce::AudioProcessorEditor> reopened(processor.createEditor());
    auto* activeGate = findControl(*reopened, params::kReverbGate);
    REQUIRE(activeGate != nullptr);
    CHECK(activeGate->getAlpha() == Catch::Approx(1.0f));
    CHECK(findControl(*reopened, params::kLimiterCeiling)->getAlpha() == Catch::Approx(openclapper::theme::dimmedAlpha).margin(0.01f));
}

TEST_CASE("The look and feel draws disabled buttons, knobs and combo boxes dimmed", "[plugin][gui]") {
    openclapper::ui::EdmLookAndFeel look;
    const auto light = [&](juce::Component& component, bool enabled, juce::Rectangle<int> area) {
        component.setLookAndFeel(&look);
        component.setEnabled(enabled);
        const auto image = component.createComponentSnapshot(area);
        component.setLookAndFeel(nullptr);
        double total = 0.0;
        std::ranges::for_each(std::views::iota(0, image.getWidth() * image.getHeight()), [&](int pixel) {
            const auto colour = image.getPixelAt(pixel % image.getWidth(), pixel / image.getWidth());
            total += colour.getFloatAlpha() * colour.getPerceivedBrightness();
        });
        return total;
    };
    juce::TextButton button("Undo");
    button.setSize(120, 40);
    const juce::Rectangle<int> buttonEdge(0, 0, 12, 40);
    CHECK(light(button, false, buttonEdge) < light(button, true, buttonEdge) * 0.6);
    juce::ComboBox combo;
    combo.setSize(160, 40);
    const juce::Rectangle<int> comboEdge(0, 0, 8, 40);
    CHECK(light(combo, false, comboEdge) < light(combo, true, comboEdge) * 0.6);
    juce::Slider knob(juce::Slider::RotaryHorizontalVerticalDrag, juce::Slider::NoTextBox);
    knob.setSize(60, 60);
    knob.setValue(0.7 * knob.getMaximum());
    CHECK(light(knob, false, knob.getLocalBounds()) < light(knob, true, knob.getLocalBounds()) * 0.6);
}

TEST_CASE("Cards that had five columns give each slider at least 120 px of travel", "[plugin][gui]") {
    OpenClapperProcessor processor;
    std::unique_ptr<juce::AudioProcessorEditor> editor(processor.createEditor());
    editor->setVisible(true);
    const auto shortTracks = [&](const char* page, const char* idPrefix) {
        click(*editor, page);
        std::vector<std::string> narrow;
        const auto collect = [&](auto&& self, juce::Component& parent) -> void {
            std::ranges::for_each(parent.getChildren(), [&](juce::Component* child) {
                if (!child->isVisible()) return;
                auto* slider = dynamic_cast<juce::Slider*>(child);
                const auto id = parent.getComponentID();
                if (slider != nullptr && id.startsWith(idPrefix)
                    && slider->getLookAndFeel().getSliderLayout(*slider).sliderBounds.getWidth() < 120)
                    narrow.push_back(id.toStdString());
                self(self, *child);
            });
        };
        collect(collect, *editor);
        return narrow;
    };
    CHECK(shortTracks("Layers", "").empty());
    CHECK(shortTracks("Effects", "").empty());
    CHECK(shortTracks("MIDI", "").empty());
}

TEST_CASE("A slider click does not jump and Shift-drag is ten times finer", "[plugin][gui]") {
    OpenClapperProcessor processor;
    std::unique_ptr<juce::AudioProcessorEditor> editor(processor.createEditor());
    editor->setVisible(true);
    click(*editor, "Effects");
    auto* slider = findVisible<juce::Slider>(*editor, [](const juce::Slider& item) {
        return item.getParentComponent()->getComponentID() == openclapper::params::kReverbGate;
    });
    REQUIRE(slider != nullptr);
    const auto track = slider->getLookAndFeel().getSliderLayout(*slider).sliderBounds.toFloat();
    const auto drag = [&](float fromX, float toX, juce::ModifierKeys mods) {
        slider->setValue(500.0, juce::sendNotificationSync);
        const juce::Point<float> down(fromX, track.getCentreY());
        const juce::Point<float> to(toX, track.getCentreY());
        const auto now = juce::Time::getCurrentTime();
        const auto event = [&](juce::Point<float> at) {
            return juce::MouseEvent(juce::Desktop::getInstance().getMainMouseSource(), at,
                mods.withFlags(juce::ModifierKeys::leftButtonModifier), juce::MouseInputSource::defaultPressure,
                juce::MouseInputSource::defaultOrientation, juce::MouseInputSource::defaultRotation,
                juce::MouseInputSource::defaultTiltX, juce::MouseInputSource::defaultTiltY,
                slider, slider, now, down, now, 1, at != down);
        };
        slider->mouseDown(event(down));
        slider->mouseDrag(event(to));
        slider->mouseUp(event(to));
        return slider->getValue() - 500.0;
    };
    CHECK(drag(track.getRight() - 2.0f, track.getRight() - 2.0f, {}) == Catch::Approx(0.0));
    const double normal = drag(track.getX() + 10.0f, track.getX() + 40.0f, {});
    const double fine = drag(track.getX() + 10.0f, track.getX() + 40.0f, juce::ModifierKeys(juce::ModifierKeys::shiftModifier));
    CHECK(normal > 100.0);
    CHECK(fine == Catch::Approx(normal / 10.0).margin(normal * 0.03));
}

TEST_CASE("Layer cards carry Mute and Solo chips and dim the controls a silent layer ignores", "[plugin][gui]") {
    using namespace openclapper;
    OpenClapperProcessor processor;
    std::unique_ptr<juce::AudioProcessorEditor> editor(processor.createEditor());
    editor->setVisible(true);
    const auto chip = [&](const char* title) {
        return findVisible<juce::TextButton>(*editor, [title](const juce::TextButton& button) { return button.getTitle() == title; });
    };
    const auto control = [&](const char* id) {
        return findVisible<juce::Component>(*editor, [id](const juce::Component& item) { return item.getComponentID() == id; });
    };
    REQUIRE(chip("Mute Pre-clap") != nullptr);
    REQUIRE(chip("Solo Transient") != nullptr);
    auto* muteNoise = chip("Mute Noise");
    REQUIRE(muteNoise != nullptr);
    CHECK(muteNoise->getButtonText() == "M");
    CHECK(muteNoise->getHeight() >= 36);
    CHECK(muteNoise->findColour(juce::TextButton::buttonOnColourId) == theme::apricot);
    CHECK(chip("Solo Body")->findColour(juce::TextButton::buttonOnColourId) == theme::violet);

    muteNoise->setToggleState(true, juce::sendNotificationSync);
    REQUIRE(processor.parameters.getRawParameterValue("noise_mute")->load() > 0.5f);
    CHECK(ui::layerState(processor.parameters, 1) == ui::LayerState::muted);
    CHECK(ui::inactiveReason(processor.parameters, params::kNoiseDecay).contains("Noise layer is muted"));
    CHECK(ui::inactiveReason(processor.parameters, params::kNoiseHPF).isEmpty());
    refreshCards(*editor);
    CHECK(control(params::kNoiseDecay)->getAlpha() == Catch::Approx(openclapper::theme::dimmedAlpha).margin(0.01f));
    CHECK(control(params::kNoiseHPF)->getAlpha() == Catch::Approx(1.0f));
    performanceValue(processor, "pre_mute", 1.0f);
    CHECK(ui::inactiveReason(processor.parameters, params::kNoiseHPF).contains("Every layer"));
    performanceValue(processor, "pre_mute", 0.0f);

    chip("Solo Body")->setToggleState(true, juce::sendNotificationSync);
    CHECK(ui::layerState(processor.parameters, 0) == ui::LayerState::audible);
    CHECK(ui::layerState(processor.parameters, 2) == ui::LayerState::notSoloed);
    CHECK(ui::inactiveReason(processor.parameters, params::kClickLevel).contains("Solo Transient"));
    refreshCards(*editor);
    CHECK(control(params::kClickLevel)->getAlpha() == Catch::Approx(openclapper::theme::dimmedAlpha).margin(0.01f));
    CHECK(control(params::kToneLevel)->getAlpha() == Catch::Approx(1.0f));
}

TEST_CASE("The Output card groups the limiter and shows where limited peaks land", "[plugin][gui]") {
    using namespace openclapper;
    OpenClapperProcessor processor;
    std::unique_ptr<juce::AudioProcessorEditor> editor(processor.createEditor());
    editor->setVisible(true);
    const auto control = [&](const char* id) {
        return findVisible<juce::Component>(*editor, [id](const juce::Component& item) { return item.getComponentID() == id; });
    };
    REQUIRE(control(params::kOutputGain) != nullptr);
    const int gainRight = control(params::kOutputGain)->getRight();
    CHECK(control(params::kLimiterEnabled)->getX() > gainRight);
    CHECK(control(params::kLimiterCeiling)->getX() > gainRight);
    CHECK(control(params::kLimiterRelease)->getX() > gainRight);

    auto* ceiling = findVisible<juce::Label>(*editor, [](const juce::Label& label) {
        return label.getText().startsWith("Post-gain ceiling");
    });
    auto* limiter = findVisible<juce::TextButton>(*control(params::kLimiterEnabled), [](const juce::TextButton&) { return true; });
    REQUIRE(ceiling != nullptr);
    REQUIRE(limiter != nullptr);
    CHECK(ceiling->getText() == "Post-gain ceiling +4.0 dB");
    CHECK(limiter->getButtonText() == "Limiter on");
    performanceValue(processor, params::kOutputGain, -3.0f);
    refreshCards(*editor);
    CHECK(ceiling->getText() == "Post-gain ceiling -4.0 dB");
    performanceValue(processor, params::kLimiterEnabled, 0.0f);
    refreshCards(*editor);
    CHECK(ceiling->getText() == "Post-gain ceiling off");
    CHECK(limiter->getButtonText() == "Limiter off");
}

TEST_CASE("The waveform ends with the noise and the hands caption shows the spacing that plays", "[plugin][gui]") {
    using namespace openclapper;
    core::ClapSynthSettings settings;
    settings.noiseAttackMs = 0.0f;
    settings.noiseHoldMs = 0.0f;
    settings.noiseDecayMs = 180.0f;
    settings.toneDecayMs = 90.0f;
    CHECK(ui::waveformDurationMs(settings) == 250);
    settings.toneDecayMs = 40.0f;
    CHECK(ui::waveformDurationMs(settings) == 200);

    settings.preClapCount = 1;
    CHECK(ui::handsCaption(settings) == "1 burst");
    settings.preClapCount = 3;
    settings.preClapSpreadMs = 1.1f;
    CHECK(ui::handsCaption(settings) == "3 bursts, 1.1 ms apart");
    settings.preClapSpreadMs = 4.0f;
    CHECK(core::flamSpacingMs(3, 4.0f) == Catch::Approx(2.5f));
    CHECK(ui::handsCaption(settings) == "3 bursts, 2.5 ms apart (capped)");
}

TEST_CASE("The processor keeps the loudest peak and deepest limiting until the editor reads them", "[plugin][meter]") {
    using namespace openclapper;
    OpenClapperProcessor processor;
    processor.prepareToPlay(48000.0, 4096);
    performanceValue(processor, params::kLimiterCeiling, -12.0f);
    juce::AudioBuffer<float> audio(2, 4096);
    juce::MidiBuffer hit;
    hit.addEvent(juce::MidiMessage::noteOn(1, 69, 1.0f), 0);
    processor.processBlock(audio, hit);
    const float loud = processor.displayPeak.load();
    REQUIRE(loud > 0.0f);
    juce::MidiBuffer none;
    processor.processBlock(audio, none);
    CHECK(processor.displayPeak.load() == Catch::Approx(loud));
    CHECK(processor.displayLimiterGain.load() < 1.0f);
    CHECK(processor.displayPeak.exchange(0.0f) == Catch::Approx(loud));
    CHECK(processor.displayLimiterGain.exchange(1.0f) < 1.0f);
    juce::AudioBuffer<float> silence(2, 4096);
    processor.processBlock(silence, none);
    CHECK(processor.displayPeak.load() < loud);
}

TEST_CASE("Notes outside Trigger zone count as dropped and still notes count as hits", "[plugin][meter]") {
    OpenClapperProcessor processor;
    processor.prepareToPlay(48000.0, 512);
    performanceValue(processor, "key_low", 60);
    juce::AudioBuffer<float> audio(2, 512);
    juce::MidiBuffer low;
    low.addEvent(juce::MidiMessage::noteOn(1, 50, 1.0f), 0);
    processor.processBlock(audio, low);
    CHECK(processor.displayDroppedCount.load() == 1);
    CHECK(processor.displayTriggerCount.load() == 0);
    juce::MidiBuffer inZone;
    inZone.addEvent(juce::MidiMessage::noteOn(1, 69, 1.0f), 0);
    processor.processBlock(audio, inZone);
    CHECK(processor.displayDroppedCount.load() == 1);
    CHECK(processor.displayTriggerCount.load() == 1);
}

TEST_CASE("The output meter holds peaks for 1 s and latches clips until clicked", "[plugin][meter][gui]") {
    openclapper::ui::OutputMeter meter;
    meter.setSize(380, 37);
    meter.update(0.5f, 1.0f, -1.0f, 1000);
    const float held = meter.holdDb();
    CHECK(held == Catch::Approx(juce::Decibels::gainToDecibels(0.5f)));
    meter.update(0.1f, 1.0f, -1.0f, 1500);
    CHECK(meter.holdDb() == Catch::Approx(held));
    meter.update(0.1f, 1.0f, -1.0f, 2100);
    CHECK(meter.holdDb() < held);
    CHECK_FALSE(meter.isClipped());
    meter.update(1.2f, 1.0f, std::nullopt, 2200);
    meter.update(0.1f, 1.0f, std::nullopt, 2300);
    CHECK(meter.isClipped());
    const auto now = juce::Time::getCurrentTime();
    meter.mouseDown(juce::MouseEvent(juce::Desktop::getInstance().getMainMouseSource(), {}, juce::ModifierKeys(),
        juce::MouseInputSource::defaultPressure, juce::MouseInputSource::defaultOrientation,
        juce::MouseInputSource::defaultRotation, juce::MouseInputSource::defaultTiltX,
        juce::MouseInputSource::defaultTiltY, &meter, &meter, now, {}, now, 1, false));
    CHECK_FALSE(meter.isClipped());
}

TEST_CASE("The hit light flashes on hits and dropped notes, then fades", "[plugin][meter][gui]") {
    openclapper::ui::HitLight light(3, 1);
    light.update(3, 1);
    CHECK_FALSE(light.isLit());
    light.update(4, 1);
    CHECK(light.isLit());
    std::ranges::for_each(std::views::iota(0, 7), [&](int) { light.update(4, 1); });
    CHECK_FALSE(light.isLit());
    light.update(4, 2);
    CHECK(light.isLit());
}

TEST_CASE("No two controls overlap on any page and the EQ dials keep their size", "[plugin][gui][layout]") {
    OpenClapperProcessor processor;
    std::unique_ptr<juce::AudioProcessorEditor> editor(processor.createEditor());
    editor->setVisible(true);
    auto* audition = findVisible<juce::TextButton>(*editor, [](const juce::TextButton& button) {
        return button.getButtonText() == "Audition C3";
    });
    REQUIRE(audition != nullptr);
    auto& content = *audition->getParentComponent();
    const auto overlaps = [&](const char* page) {
        click(*editor, page);
        std::vector<std::string> pairs;
        const auto check = [&](auto&& self, juce::Component& parent) -> void {
            const auto& children = parent.getChildren();
            std::ranges::for_each(std::views::iota(0, children.size()), [&](int i) {
                auto* first = children[i];
                if (!first->isVisible()) return;
                std::ranges::for_each(std::views::iota(i + 1, children.size()), [&](int j) {
                    if (children[j]->isVisible() && first->getBounds().intersects(children[j]->getBounds()))
                        pairs.push_back((first->getComponentID() + first->getName() + " / " + children[j]->getComponentID()
                            + children[j]->getName()).toStdString());
                });
                self(self, *first);
            });
        };
        check(check, content);
        return pairs;
    };
    CHECK(overlaps("Clap").empty());
    CHECK(overlaps("Layers").empty());
    CHECK(overlaps("Effects").empty());
    CHECK(overlaps("MIDI").empty());

    click(*editor, "Clap");
    auto* dial = findVisible<juce::Slider>(*editor, [](const juce::Slider& slider) { return slider.isRotary(); });
    REQUIRE(dial != nullptr);
    CHECK(dial->getWidth() >= 44);
    CHECK(dial->getHeight() >= 44);
}

TEST_CASE("Every RangedAudioParameter can be locked, persists in state, and survives preset load", "[plugin][locks]") {
    OpenClapperProcessor reference;
    reference.setCurrentProgram(5);
    std::vector<std::pair<juce::String, float>> preset5Values;
    for (auto* baseParam : reference.getParameters()) {
        auto* ranged = dynamic_cast<juce::RangedAudioParameter*>(baseParam);
        REQUIRE(ranged != nullptr);
        preset5Values.emplace_back(ranged->getParameterID(), ranged->getValue());
    }
    REQUIRE(preset5Values.size() == 86);

    OpenClapperProcessor processor;
    std::vector<std::pair<juce::String, float>> lockedTargets;
    for (const auto& [id, preset5Norm] : preset5Values) {
        INFO("Parameter ID: " << id.toStdString());
        auto* ranged = dynamic_cast<juce::RangedAudioParameter*>(processor.parameters.getParameter(id));
        REQUIRE(ranged != nullptr);
        const float targetNorm = preset5Norm < 0.5f ? 1.0f : 0.0f;
        ranged->setValueNotifyingHost(targetNorm);
        processor.setParamLocked(id, true);
        REQUIRE(processor.isParamLocked(id));
        lockedTargets.emplace_back(id, ranged->getValue());
    }

    juce::MemoryBlock state;
    processor.getStateInformation(state);

    OpenClapperProcessor restored;
    restored.setStateInformation(state.getData(), static_cast<int>(state.getSize()));
    for (const auto& [id, targetNorm] : lockedTargets) {
        INFO("Restored parameter ID: " << id.toStdString());
        CHECK(restored.isParamLocked(id));
        auto* ranged = dynamic_cast<juce::RangedAudioParameter*>(restored.parameters.getParameter(id));
        REQUIRE(ranged != nullptr);
        CHECK(ranged->getValue() == Catch::Approx(targetNorm).margin(1e-4f));
    }

    restored.setCurrentProgram(5);
    for (const auto& [id, targetNorm] : lockedTargets) {
        INFO("Post-preset parameter ID: " << id.toStdString());
        auto* ranged = dynamic_cast<juce::RangedAudioParameter*>(restored.parameters.getParameter(id));
        REQUIRE(ranged != nullptr);
        CHECK(ranged->getValue() == Catch::Approx(targetNorm).margin(1e-4f));
    }
}

TEST_CASE("EQ bands snap to chromatic notes and preserve factory preset and saved state frequencies", "[plugin][eq][notes]") {
    namespace params = openclapper::params;
    OpenClapperProcessor processor;

    auto checkBand = [&](const char* id, int minMidi, int maxMidi, int expectedSpan, const char* lowName,
                         const char* midName, const char* highName, const char* parsedName) {
        auto* param = processor.parameters.getParameter(id);
        REQUIRE(param != nullptr);
        REQUIRE(maxMidi - minMidi == expectedSpan);
        REQUIRE(param->getText(0.0f, 16) == lowName);
        REQUIRE(param->getText(0.5f, 16) == midName);
        REQUIRE(param->getText(1.0f, 16) == highName);

        const float parsedNorm = param->getValueForText(parsedName);
        REQUIRE(param->getText(parsedNorm, 16) == parsedName);
        const float hz = param->convertFrom0to1(parsedNorm);
        const float snapped = param->getNormalisableRange().snapToLegalValue(hz * 1.01f);
        REQUIRE_THAT(snapped, WithinAbs(hz, 0.01f));
    };

    checkBand(params::kEqLowFreq, params::kEqLowMinMidi, params::kEqLowMaxMidi, 24, "A0", "A1", "A2", "G#1");
    checkBand(params::kEqMidFreq, params::kEqMidMinMidi, params::kEqMidMaxMidi, 36, "A3", "D#5", "A6", "E6");
    checkBand(params::kEqHighFreq, params::kEqHighMinMidi, params::kEqHighMaxMidi, 36, "A6", "D#8", "A9", "B8");

    processor.setCurrentProgram(0);
    auto* midParam = dynamic_cast<juce::RangedAudioParameter*>(processor.parameters.getParameter(params::kEqMidFreq));
    auto* highParam = dynamic_cast<juce::RangedAudioParameter*>(processor.parameters.getParameter(params::kEqHighFreq));
    REQUIRE(midParam != nullptr);
    REQUIRE(highParam != nullptr);
    CHECK(midParam->getText(midParam->getValue(), 16) == "B5");
    CHECK(highParam->getText(highParam->getValue(), 16) == "B8");

    midParam->setValueNotifyingHost(midParam->convertTo0to1(440.0f));
    highParam->setValueNotifyingHost(highParam->convertTo0to1(7040.0f));
    juce::MemoryBlock stateBlob;
    processor.getStateInformation(stateBlob);
    OpenClapperProcessor restored;
    restored.setStateInformation(stateBlob.getData(), static_cast<int>(stateBlob.getSize()));
    auto* restoredMid = dynamic_cast<juce::RangedAudioParameter*>(restored.parameters.getParameter(params::kEqMidFreq));
    auto* restoredHigh = dynamic_cast<juce::RangedAudioParameter*>(restored.parameters.getParameter(params::kEqHighFreq));
    CHECK(restoredMid->getText(restoredMid->getValue(), 16) == "A4");
    CHECK(restoredHigh->getText(restoredHigh->getValue(), 16) == "A8");

    const auto noteMenu = suite::eq::noteMenu(params::kEqLowMinMidi, params::kEqLowMaxMidi, 28, 1);
    CHECK(noteMenu.getNumItems() == params::kEqLowMaxMidi - params::kEqLowMinMidi + 1);
    CHECK(suite::eq::midiFromNoteItem(8, 1, params::kEqLowMinMidi, params::kEqLowMaxMidi) == 28);
    CHECK_FALSE(suite::eq::midiFromNoteItem(0, 1, params::kEqLowMinMidi, params::kEqLowMaxMidi).has_value());
}

TEST_CASE("EQ note entry keeps the octave when an accidental crosses it", "[plugin][eq][notes]") {
    CHECK(suite::eq::parseNoteMidi("Cb2") == 35);
    CHECK(suite::eq::parseNoteMidi("B#1") == 36);
    CHECK(suite::eq::parseNoteMidi("C#2") == 37);
}

TEST_CASE("OpenClapper restores and renders MIDI CC output gain at the event sample", "[plugin][midi-cc]") {
    juce::ScopedJuceInitialiser_GUI gui;
    OpenClapperProcessor reference, mapped;
    constexpr int blockSize = 4096;
    constexpr int offset = 512;
    for (auto* processor : { &reference, &mapped }) {
        processor->setRateAndBufferSizeDetails(48000.0, blockSize);
        processor->prepareToPlay(48000.0, blockSize);
    }

    juce::MemoryBlock state;
    reference.getStateInformation(state);
    const auto legacyState = state;
    auto xml = juce::AudioProcessor::getXmlFromBinary(state.getData(), static_cast<int>(state.getSize()));
    REQUIRE(xml != nullptr);
    auto* mappings = xml->createNewChildElement("MidiCcMappings");
    auto* binding = mappings->createNewChildElement("Mapping");
    binding->setAttribute("id", "output_gain");
    binding->setAttribute("cc", 0);
    juce::AudioProcessor::copyXmlToBinary(*xml, state);
    mapped.setStateInformation(state.getData(), static_cast<int>(state.getSize()));
    const auto* hostGain = mapped.parameters.getRawParameterValue("output_gain");
    REQUIRE(hostGain != nullptr);
    const float hostValue = hostGain->load();

    juce::AudioBuffer<float> expected(2, blockSize), actual(2, blockSize);
    juce::MidiBuffer notes, controls;
    notes.addEvent(juce::MidiMessage::noteOn(1, 69, 1.0f), 0);
    controls = notes;
    controls.addEvent(juce::MidiMessage::controllerEvent(9, 0, 0), offset);
    reference.processBlock(expected, notes);
    mapped.processBlock(actual, controls);
    REQUIRE(expected.getMagnitude(0, offset) > 0.0f);
    REQUIRE(expected.getMagnitude(offset, blockSize - offset) > 0.0f);
    CHECK_THAT(actual.getMagnitude(0, offset), WithinAbs(expected.getMagnitude(0, offset), 1.0e-6f));
    // The gain ramps at 5 ms per unit of gain. The drop from the patch gain (+5 dB) ends within 480 samples.
    constexpr int ramp = 480;
    CHECK(actual.getMagnitude(offset + ramp, blockSize - offset - ramp)
          < expected.getMagnitude(offset + ramp, blockSize - offset - ramp) * 0.05f);
    CHECK_THAT(hostGain->load(), WithinAbs(hostValue, 1.0e-6f));

    mapped.getStateInformation(state);
    xml = juce::AudioProcessor::getXmlFromBinary(state.getData(), static_cast<int>(state.getSize()));
    REQUIRE(xml != nullptr);
    const auto* savedMappings = xml->getChildByName("MidiCcMappings");
    REQUIRE(savedMappings != nullptr);
    const auto* savedBinding = savedMappings->getChildByName("Mapping");
    REQUIRE(savedBinding != nullptr);
    CHECK(savedBinding->getStringAttribute("id") == "output_gain");
    CHECK(savedBinding->getIntAttribute("cc", -1) == 0);

    auto* gainParameter = mapped.parameters.getParameter("output_gain");
    REQUIRE(gainParameter != nullptr);
    gainParameter->setValueNotifyingHost(gainParameter->convertTo0to1(-6.0f));
    CHECK_THAT(mapped.midiCc.valueFor("output_gain"), WithinAbs(-6.0f, 1.0e-6f));

    juce::MidiBuffer fixedVolume;
    fixedVolume.addEvent(juce::MidiMessage::controllerEvent(1, 7, 0), 0);
    mapped.processBlock(actual, fixedVolume);
    CHECK(actual.getMagnitude(0, blockSize) < 1.0e-6f);

    mapped.setStateInformation(legacyState.getData(), static_cast<int>(legacyState.getSize()));
    CHECK(mapped.midiCc.assignment("output_gain") == -1);

    mapped.midiCc.assignCc("output_gain", 7);
    fixedVolume.addEvent(juce::MidiMessage::noteOn(1, 69, 1.0f), 0);
    mapped.processBlock(actual, fixedVolume);
    CHECK(actual.getMagnitude(0, blockSize) > 1.0e-6f);
}

TEST_CASE("OpenClapper applies MIDI output gain once to a frozen hit", "[plugin][midi-cc]") {
    juce::ScopedJuceInitialiser_GUI gui;
    using namespace openclapper::params;
    OpenClapperProcessor reference, mapped;
    constexpr int blockSize = 2048;
    mapped.midiCc.assignCc(kOutputGain, 11);
    REQUIRE(mapped.midiCc.applyCc(11, 0));
    const auto hostGain = mapped.parameters.getRawParameterValue(kOutputGain)->load();
    const auto gain = juce::Decibels::decibelsToGain(mapped.midiCc.valueFor(kOutputGain) - hostGain);
    REQUIRE(gain < 1.0f);

    for (auto* processor : { &reference, &mapped }) {
        processor->setRateAndBufferSizeDetails(48000.0, blockSize);
        processor->prepareToPlay(48000.0, blockSize);
        processor->parameters.getParameter(kLockIn)->setValueNotifyingHost(1.0f);
        processor->serviceLockIn();
        REQUIRE(processor->isClapLockedIn());
    }

    juce::AudioBuffer<float> expected(2, blockSize), actual(2, blockSize);
    juce::MidiBuffer notes;
    notes.addEvent(juce::MidiMessage::noteOn(1, 69, 1.0f), 0);
    reference.processBlock(expected, notes);
    mapped.processBlock(actual, notes);
    const float peak = expected.getMagnitude(0, blockSize);
    REQUIRE(peak > 0.0f);
    CHECK_THAT(actual.getMagnitude(0, blockSize), WithinAbs(peak * gain, 1.0e-6f));
}

TEST_CASE("Restored toggles report exactly on or off", "[plugin][state]") {
    OpenClapperProcessor processor;
    std::vector<juce::AudioProcessorParameter*> toggles;
    for (auto* parameter : processor.getParameters())
        if (dynamic_cast<juce::AudioParameterBool*>(parameter) != nullptr) toggles.push_back(parameter);
    REQUIRE_FALSE(toggles.empty());
    for (auto* toggle : toggles) toggle->setValueNotifyingHost(1.0f);
    juce::MemoryBlock saved;
    processor.getStateInformation(saved);
    for (auto* toggle : toggles) toggle->setValueNotifyingHost(0.6f);
    processor.setStateInformation(saved.getData(), static_cast<int>(saved.getSize()));
    for (auto* toggle : toggles) CHECK(toggle->getValue() == 1.0f);
}

TEST_CASE("Program 0 keeps its level at every sample rate", "[plugin][rate]") {
    // A low C (the qhost phrase starts with note 36) and a middle C 0.4 s later, in 512-sample blocks.
    const auto render = [](double rate) {
        OpenClapperProcessor processor;
        processor.setCurrentProgram(0);
        processor.prepareToPlay(rate, 512);
        const int total = static_cast<int>(rate * 0.8);
        const int secondHit = static_cast<int>(rate * 0.4);
        std::vector<float> left;
        for (int done = 0; done < total; done += 512) {
            const int count = std::min(512, total - done);
            juce::AudioBuffer<float> block(2, count);
            block.clear();
            juce::MidiBuffer midi;
            if (done == 0) midi.addEvent(juce::MidiMessage::noteOn(1, 36, static_cast<juce::uint8>(100)), 0);
            if (secondHit >= done && secondHit < done + count)
                midi.addEvent(juce::MidiMessage::noteOn(1, 60, static_cast<juce::uint8>(100)), secondHit - done);
            processor.processBlock(block, midi);
            left.insert(left.end(), block.getReadPointer(0), block.getReadPointer(0) + count);
        }
        return left;
    };
    const auto levelDb = [](const float* samples, size_t count) {
        const double power = std::inner_product(samples, samples + count, samples, 0.0) / static_cast<double>(count);
        return 10.0 * std::log10(power + 1.0e-30);
    };
    const auto reference = render(48000.0);
    const double referenceDb = levelDb(reference.data(), reference.size());
    for (const double rate : { 44100.0, 96000.0, 192000.0 }) {
        const auto audio = render(rate);
        const double audioDb = levelDb(audio.data(), audio.size());
        INFO("rate " << rate << " level " << audioDb << " dB vs " << referenceDb << " dB at 48 kHz");
        CHECK(std::abs(audioDb - referenceDb) < 0.5);
        const auto window = static_cast<size_t>(rate * 0.05);
        for (size_t start = 0; start + window <= audio.size(); start += window) {
            INFO("50 ms window at " << static_cast<double>(start) / rate << " s");
            CHECK(levelDb(audio.data() + start, window) > -100.0);
        }
    }
}

TEST_CASE("The reported tail covers the echo at the slowest tempo", "[plugin][tail]") {
    struct Host : juce::AudioPlayHead {
        PositionInfo position;
        juce::Optional<PositionInfo> getPosition() const override { return position; }
    } host;
    host.position.setBpm(40.0);
    OpenClapperProcessor processor;
    processor.parameters.getParameter(openclapper::params::kEchoMix)->setValueNotifyingHost(1.0f);
    processor.setRateAndBufferSizeDetails(48000, 4800);
    processor.prepareToPlay(48000, 4800);
    processor.setPlayHead(&host);
    juce::AudioBuffer<float> audio(2, 4800);
    juce::MidiBuffer midi;
    // One block first, so that the plugin knows the host tempo.
    processor.processBlock(audio, midi);
    const double tail = processor.getTailLengthSeconds();
    midi.addEvent(juce::MidiMessage::noteOn(1, 69, 1.0f), 0);
    float loudest = 0.0f;
    float afterTail = 0.0f;
    for (int block = 0; block < static_cast<int>((tail + 1.0) * 10.0); ++block) {
        processor.processBlock(audio, midi);
        midi.clear();
        loudest = std::max(loudest, audio.getMagnitude(0, 4800));
        if (block >= static_cast<int>(std::ceil(tail * 10.0))) afterTail = std::max(afterTail, audio.getMagnitude(0, 4800));
    }
    processor.setPlayHead(nullptr);
    CAPTURE(tail);
    REQUIRE(loudest > 0.05f);
    CHECK(afterTail < 0.001f);
}

TEST_CASE("Right-click and Alt-click never trigger openClapper tabs, toolbar buttons, or WavDragButton exports, and output gain menu includes 0.0 dB",
          "[plugin][ui][mouse][menus]") {
    juce::ScopedJuceInitialiser_GUI gui;
    OpenClapperProcessor processor;

    juce::PopupMenu valMenu;
    std::vector<float> vals;
    processor.midiCc.addValueMenuItems(valMenu, openclapper::params::kOutputGain, vals);
    juce::StringArray labels;
    juce::PopupMenu::MenuItemIterator it(valMenu);
    while (it.next())
        labels.add(it.getItem().text);
    CHECK(labels.contains("0.0 dB"));

    std::unique_ptr<juce::AudioProcessorEditor> editor(processor.createEditor());
    REQUIRE(editor != nullptr);
    juce::TextButton* effectsTab = nullptr;
    juce::TextButton* libraryBtn = nullptr;
    const auto walk = [&](auto&& self, juce::Component& parent) -> void {
        for (auto* child : parent.getChildren()) {
            if (auto* btn = dynamic_cast<juce::TextButton*>(child)) {
                if (btn->getButtonText() == "Effects") effectsTab = btn;
                if (btn->getButtonText() == "Library") libraryBtn = btn;
            }
            self(self, *child);
        }
    };
    walk(walk, *editor);
    REQUIRE(effectsTab != nullptr);
    REQUIRE(libraryBtn != nullptr);
    REQUIRE_FALSE(effectsTab->getToggleState());

    const auto now = juce::Time::getCurrentTime();
    const auto fireClick = [&](juce::Component& target, juce::ModifierKeys mods) {
        const auto pt = target.getLocalBounds().getCentre().toFloat();
        const juce::MouseEvent ev(juce::Desktop::getInstance().getMainMouseSource(), pt, mods,
                                  1, 0, 0, 0, 0, &target, &target, now, pt, now, 1, false);
        target.mouseDown(ev);
        target.mouseUp(ev);
    };
    fireClick(*effectsTab, juce::ModifierKeys::rightButtonModifier);
    fireClick(*effectsTab, juce::ModifierKeys::leftButtonModifier | juce::ModifierKeys::altModifier);
    CHECK_FALSE(effectsTab->getToggleState());

    fireClick(*libraryBtn, juce::ModifierKeys::rightButtonModifier);
    bool patchVisible = false;
    const auto findPatch = [&](auto&& self, juce::Component& parent) -> void {
        for (auto* child : parent.getChildren()) {
            if (child->getComponentID() == "patchLibraryOverlay" && child->isVisible()) patchVisible = true;
            self(self, *child);
        }
    };
    findPatch(findPatch, *editor);
    CHECK_FALSE(patchVisible);

    int exports = 0;
    suite::WavDragButton wavBtn;
    wavBtn.setSize(96, 36);
    wavBtn.onPrepareFile = [&] {
        ++exports;
        return juce::File();
    };
    const auto altMods = juce::ModifierKeys::leftButtonModifier | juce::ModifierKeys::altModifier;
    const juce::MouseEvent down(juce::Desktop::getInstance().getMainMouseSource(), { 10.0f, 10.0f }, altMods,
                                1, 0, 0, 0, 0, &wavBtn, &wavBtn, now, { 10.0f, 10.0f }, now, 1, false);
    const juce::MouseEvent drag(juce::Desktop::getInstance().getMainMouseSource(), { 32.0f, 10.0f }, altMods,
                                1, 0, 0, 0, 0, &wavBtn, &wavBtn, now, { 10.0f, 10.0f }, now, 1, false);
    wavBtn.mouseDown(down);
    wavBtn.mouseDrag(drag);
    wavBtn.mouseUp(drag);
    CHECK(exports == 0);
}

TEST_CASE("Every parameter round-trips formatted text, parses plain zero, and ignores Cmd+Z during active text edits",
          "[plugin][parameters][keyboard]") {
    juce::ScopedJuceInitialiser_GUI gui;
    OpenClapperProcessor processor;
    const std::array<float, 5> stops{ 0.0f, 0.25f, 0.5f, 0.75f, 1.0f };
    std::ranges::for_each(processor.getParameters(), [&](juce::AudioProcessorParameter* rawParam) {
        auto* param = dynamic_cast<juce::RangedAudioParameter*>(rawParam);
        REQUIRE(param != nullptr);
        CAPTURE(param->getParameterID());
        const auto defText = param->getText(param->getDefaultValue(), 64);
        CHECK(param->getText(param->getValueForText(defText), 64) == defText);
        std::ranges::for_each(stops, [&](float stop) {
            const auto text = param->getText(stop, 64);
            CAPTURE(stop, text);
            CHECK(param->getText(param->getValueForText(text), 64) == text);
        });
    });

    const auto textAfterParse = [&](const char* id, const juce::String& input) {
        auto* param = processor.parameters.getParameter(id);
        REQUIRE(param != nullptr);
        return param->getText(param->getValueForText(input), 64);
    };
    CHECK(textAfterParse(openclapper::params::kOutputGain, "0") == "0.0 dB");
    CHECK(textAfterParse(openclapper::params::kOutputGain, "-6") == "-6.0 dB");
    CHECK(textAfterParse(openclapper::params::kEqLowDb, "0") == "0.0 dB");
    CHECK(textAfterParse(openclapper::params::kLimiterCeiling, "0") == "0.0 dB");
    CHECK(textAfterParse(openclapper::params::kTonePitchEnv, "0") == "0.0 st");
    CHECK(textAfterParse(openclapper::params::kTonePitchEnv, "-6") == "-6.0 st");
    CHECK(textAfterParse(openclapper::params::kNoiseLevel, "50%") == "50%");
    CHECK(textAfterParse(openclapper::params::kDistTone, "0") == "0%");
    CHECK(textAfterParse(openclapper::params::kToneHPF, "100 Hz") == "100 Hz");
    CHECK(textAfterParse(openclapper::params::kToneLPF, "1.5 kHz") == "1.50 kHz");
    CHECK(textAfterParse(openclapper::params::kReverbGate, "Off") == "Off");
    CHECK(textAfterParse(openclapper::params::kReverbGate, "0") == "Off");
    CHECK(textAfterParse(openclapper::params::kEqLowFreq, "Cb2") == "B1");
    CHECK(textAfterParse("key_low", "C3") == "60");
    CHECK(textAfterParse("key_low", "0") == "0");

    std::unique_ptr<juce::AudioProcessorEditor> editor(processor.createEditor());
    REQUIRE(editor != nullptr);
    auto* gain = processor.parameters.getParameter(openclapper::params::kOutputGain);
    REQUIRE(gain != nullptr);
    const auto initialText = gain->getText(gain->getValue(), 64);
    gain->beginChangeGesture();
    gain->setValueNotifyingHost(gain->convertTo0to1(-5.0f));
    gain->endChangeGesture();

    juce::Label inlineEdit;
    inlineEdit.setEditable(true);
    inlineEdit.setBounds(0, 0, 40, 20);
    editor->addAndMakeVisible(inlineEdit);
    inlineEdit.showEditor();
    REQUIRE(inlineEdit.isBeingEdited());
    CHECK_FALSE(editor->keyPressed(juce::KeyPress('z', juce::ModifierKeys::commandModifier, 0)));
    CHECK(gain->getText(gain->getValue(), 64) == "-5.0 dB");

    inlineEdit.hideEditor(true);
    CHECK(editor->keyPressed(juce::KeyPress('z', juce::ModifierKeys::commandModifier, 0)));
    CHECK(gain->getText(gain->getValue(), 64) == initialText);

    gain->setValueNotifyingHost(gain->getDefaultValue());
    const float defaultGainDb = gain->convertFrom0to1(gain->getDefaultValue());
    processor.midiCc.assignCc(openclapper::params::kOutputGain, 21);
    REQUIRE(processor.midiCc.applyCc(21, 127));
    REQUIRE(processor.midiCc.overrideFor(openclapper::params::kOutputGain).has_value());
    REQUIRE(processor.midiCc.resetParamToDefault(openclapper::params::kOutputGain));
    CHECK_FALSE(processor.midiCc.overrideFor(openclapper::params::kOutputGain).has_value());
    CHECK(juce::approximatelyEqual(processor.midiCc.valueFor(openclapper::params::kOutputGain), defaultGainDb));

    juce::Slider* gainSlider = nullptr;
    const auto findGainSlider = [&](const auto& self, juce::Component& parent) -> void {
        if (gainSlider != nullptr) return;
        std::ranges::for_each(parent.getChildren(), [&](juce::Component* child) {
            if (gainSlider != nullptr) return;
            if (auto* s = dynamic_cast<juce::Slider*>(child);
                parent.getComponentID() == openclapper::params::kOutputGain && s != nullptr) {
                gainSlider = s;
                return;
            }
            self(self, *child);
        });
    };
    findGainSlider(findGainSlider, *editor);
    REQUIRE(gainSlider != nullptr);
    REQUIRE(processor.midiCc.applyCc(21, 127));
    refreshMidiCcControl(*gainSlider, openclapper::params::kOutputGain, processor.parameters, processor.midiCc);
    REQUIRE(processor.midiCc.overrideFor(openclapper::params::kOutputGain).has_value());
    gainSlider->setValue(static_cast<double>(defaultGainDb), juce::sendNotificationSync);
    CHECK_FALSE(processor.midiCc.overrideFor(openclapper::params::kOutputGain).has_value());
}

TEST_CASE("Capture Wave 2 high-resolution renders across tabs, overlays, and sizes", "[plugin][screenshots]") {
    const auto dirPath = juce::SystemStats::getEnvironmentVariable("OPENCLAPPER_WAVE2_RENDERS", {});
    if (dirPath.isEmpty()) SKIP("Set OPENCLAPPER_WAVE2_RENDERS to capture high-res snapshots");
    juce::ScopedJuceInitialiser_GUI gui;
    const juce::File outDir(dirPath);
    REQUIRE(outDir.createDirectory().wasOk());

    OpenClapperProcessor processor;
    std::unique_ptr<juce::AudioProcessorEditor> editor(processor.createEditor());
    REQUIRE(editor != nullptr);
    editor->setVisible(true);

    const auto findBtn = [&](const juce::String& text) -> juce::Button* {
        juce::Button* match = nullptr;
        const auto walk = [&](const auto& self, juce::Component& parent) -> void {
            if (match != nullptr) return;
            std::ranges::for_each(parent.getChildren(), [&](juce::Component* child) {
                if (match != nullptr || !child->isVisible()) return;
                if (auto* btn = dynamic_cast<juce::Button*>(child); btn != nullptr && btn->getButtonText() == text) {
                    match = btn;
                    return;
                }
                self(self, *child);
            });
        };
        walk(walk, *editor);
        return match;
    };
    const auto press = [&](const juce::String& text) {
        auto* btn = findBtn(text);
        REQUIRE(btn != nullptr);
        auto* target = static_cast<juce::Component*>(btn);
        const auto pos = target->getLocalBounds().getCentre().toFloat();
        const auto now = juce::Time::getCurrentTime();
        const juce::MouseEvent ev(juce::Desktop::getInstance().getMainMouseSource(), pos,
                                  juce::ModifierKeys::leftButtonModifier, 1, 0, 0, 0, 0,
                                  target, target, now, pos, now, 1, false);
        target->mouseDown(ev);
        target->mouseUp(ev);
    };
    const auto save = [&](const juce::String& name) {
        refreshCards(*editor);
        checkTargets(*editor, *editor);
        const auto image = editor->createComponentSnapshot(editor->getLocalBounds(), true, 2.0f);
        REQUIRE(image.isValid());
        const auto file = outDir.getChildFile(name);
        file.deleteFile();
        juce::FileOutputStream stream(file);
        REQUIRE(stream.openedOk());
        REQUIRE(juce::PNGImageFormat().writeImageToStream(image, stream));
    };

    const std::array<std::pair<int, int>, 2> sizes{ { { 756, 608 }, { 1080, 868 } } };
    std::ranges::for_each(sizes, [&](const auto& sz) {
        editor->setSize(sz.first, sz.second);
        const auto tag = juce::String(sz.first) + "x" + juce::String(sz.second);
        std::ranges::for_each(std::array<const char*, 4>{ "Clap", "Layers", "Effects", "MIDI" }, [&](const char* tab) {
            press(tab);
            save(juce::String(tab) + "-" + tag + ".png");
        });
        press("Library");
        const auto image = editor->createComponentSnapshot(editor->getLocalBounds(), true, 2.0f);
        REQUIRE(image.isValid());
        const auto file = outDir.getChildFile("Library-" + tag + ".png");
        file.deleteFile();
        juce::FileOutputStream stream(file);
        REQUIRE(stream.openedOk());
        REQUIRE(juce::PNGImageFormat().writeImageToStream(image, stream));
        press("Library");
    });
}

TEST_CASE("Pre-shift, crowd density, palm formant, Granular noise, and Snap click wire through parameters, presets, and engine",
          "[plugin][parameters][corpus]") {
    using namespace openclapper;
    OpenClapperProcessor processor;

    auto* preShift = processor.parameters.getParameter(params::kPreShift);
    auto* crowd = processor.parameters.getParameter(params::kCrowdDensity);
    auto* formant = processor.parameters.getParameter(params::kPalmFormant);
    auto* noiseChoice = dynamic_cast<juce::AudioParameterChoice*>(processor.parameters.getParameter(params::kNoiseType));
    auto* clickChoice = dynamic_cast<juce::AudioParameterChoice*>(processor.parameters.getParameter(params::kClickType));
    REQUIRE(preShift != nullptr);
    REQUIRE(crowd != nullptr);
    REQUIRE(formant != nullptr);
    REQUIRE(noiseChoice != nullptr);
    REQUIRE(clickChoice != nullptr);

    CHECK(preShift->getText(preShift->convertTo0to1(0.0f), 32) == "0.0 ms");
    CHECK(preShift->convertFrom0to1(preShift->getValueForText("0.0 ms")) == Catch::Approx(0.0f));
    CHECK(preShift->getText(preShift->convertTo0to1(85.0f), 32) == "85 ms");
    CHECK(crowd->getText(crowd->convertTo0to1(0.0f), 32) == "0%");
    CHECK(crowd->getText(crowd->convertTo0to1(0.75f), 32) == "75%");
    CHECK(formant->getText(formant->convertTo0to1(0.0f), 32) == "0%");
    CHECK(formant->getText(formant->convertTo0to1(-0.65f), 32) == "-65%");
    CHECK(formant->getText(formant->convertTo0to1(0.65f), 32) == "+65%");

    REQUIRE(noiseChoice->choices.size() == 5);
    CHECK(noiseChoice->choices[4] == "Granular");
    REQUIRE(clickChoice->choices.size() == 4);
    CHECK(clickChoice->choices[3] == "Snap");

    performanceValue(processor, params::kPreShift, 36.5f);
    performanceValue(processor, params::kCrowdDensity, 0.8f);
    performanceValue(processor, params::kPalmFormant, -0.55f);
    performanceValue(processor, params::kNoiseType, 4.0f);
    performanceValue(processor, params::kClickType, 3.0f);

    const auto read = params::readSettings(processor.parameters);
    CHECK(read.synth.preShiftMs == Catch::Approx(36.5f).margin(0.11f));
    CHECK(read.synth.crowdDensity == Catch::Approx(0.8f));
    CHECK(read.synth.palmFormant == Catch::Approx(-0.55f));
    CHECK(read.synth.noiseType == core::NoiseType::Granular);
    CHECK(read.synth.clickType == core::ClickType::Snap);
    CHECK(performanceRender(processor, core::kBaseNote, 1.0f) > 0.05f);

    // Selecting a factory preset resets unlocked corpus parameters to their neutral 0.0f defaults.
    processor.selectPreset(0);
    const auto resetSettings = params::readSettings(processor.parameters);
    CHECK(resetSettings.synth.preShiftMs == Catch::Approx(0.0f));
    CHECK(resetSettings.synth.crowdDensity == Catch::Approx(0.0f));
    CHECK(resetSettings.synth.palmFormant == Catch::Approx(0.0f));
}

TEST_CASE("Layers UI, dimming, waveform duration, hands caption, and hit targets stay valid across pages and sizes",
          "[plugin][gui][corpus]") {
    using namespace openclapper;
    OpenClapperProcessor processor;

    CHECK(ui::inactiveReason(processor.parameters, params::kPreShift).isEmpty());
    CHECK(ui::inactiveReason(processor.parameters, params::kCrowdDensity).isEmpty());
    CHECK(ui::inactiveReason(processor.parameters, params::kPalmFormant).isEmpty());

    performanceValue(processor, "pre_mute", 1.0f);
    CHECK(ui::inactiveReason(processor.parameters, params::kPreShift).contains("Pre-clap layer is muted"));
    CHECK(ui::inactiveReason(processor.parameters, params::kCrowdDensity).contains("Pre-clap layer is muted"));
    CHECK(ui::inactiveReason(processor.parameters, params::kPalmFormant).isEmpty());
    performanceValue(processor, "pre_mute", 0.0f);

    performanceValue(processor, "body_mute", 1.0f);
    CHECK(ui::inactiveReason(processor.parameters, params::kPalmFormant).contains("Body layer is muted"));
    CHECK(ui::inactiveReason(processor.parameters, params::kPreShift).isEmpty());
    performanceValue(processor, "body_mute", 0.0f);

    core::ClapSynthSettings wfSettings;
    wfSettings.noiseAttackMs = 0.0f;
    wfSettings.noiseHoldMs = 0.0f;
    wfSettings.noiseDecayMs = 100.0f;
    wfSettings.toneDecayMs = 30.0f;
    wfSettings.preClapCount = 3;
    wfSettings.preShiftMs = 65.0f;
    CHECK(ui::waveformDurationMs(wfSettings) == 200);
    CHECK(ui::handsCaption(wfSettings) == "3 bursts, -65 ms");
    wfSettings.crowdDensity = 1.0f;
    wfSettings.preClapCount = 5;
    CHECK(ui::handsCaption(wfSettings) == "16 hands, -65 ms");
    wfSettings.preShiftMs = 0.0f;
    CHECK(ui::handsCaption(wfSettings).startsWith("16 hands, "));

    // Render waveform and check all interactive targets >= 44x36 across all pages and sizes with extreme pre-shift & crowd.
    performanceValue(processor, params::kPreShift, 85.0f);
    performanceValue(processor, params::kCrowdDensity, 1.0f);
    performanceValue(processor, params::kPalmFormant, 0.75f);
    performanceValue(processor, params::kNoiseDecay, 20.0f);
    performanceValue(processor, params::kToneDecay, 15.0f);
    performanceValue(processor, params::kNoiseType, 4.0f);
    performanceValue(processor, params::kClickType, 3.0f);

    std::unique_ptr<juce::AudioProcessorEditor> editor(processor.createEditor());
    REQUIRE(editor != nullptr);
    editor->setVisible(true);

    const std::array<std::pair<int, int>, 3> sizes{{ { 756, 608 }, { 1080, 868 }, { 1512, 1215 } }};
    const std::array<const char*, 4> pages{ "Clap", "Layers", "Effects", "MIDI" };
    std::ranges::for_each(sizes, [&](const auto& sz) {
        editor->setSize(sz.first, sz.second);
        std::ranges::for_each(pages, [&](const char* page) {
            click(*editor, page);
            refreshCards(*editor);
            checkTargets(*editor, *editor);
            const auto image = editor->createComponentSnapshot(editor->getLocalBounds());
            REQUIRE(image.isValid());
        });
    });
}
