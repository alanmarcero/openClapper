#include "ClapSynth.h"
#include <algorithm>
#include <catch2/catch_test_macros.hpp>
#include <cmath>
#include <ranges>

using namespace openclapper::core;

TEST_CASE("midiNoteToHz maps MIDI pitch accurately", "[core][synth]") {
    const float a4 = midiNoteToHz(69);
    REQUIRE(std::abs(a4 - 440.0f) < 0.1f);

    const float a3 = midiNoteToHz(57);
    REQUIRE(std::abs(a4 / a3 - 2.0f) < 0.001f);
}

TEST_CASE("ClapSynth Bandpass body follows its selected noise type", "[core][synth]") {
    ClapSynth whiteSynth;
    ClapSynth pinkSynth;
    whiteSynth.prepare(48000.0);
    pinkSynth.prepare(48000.0);

    ClapSynthSettings whiteSettings;
    whiteSettings.preClapCount = 0;
    whiteSettings.noiseLevel = 0.0f;
    whiteSettings.clickLevel = 0.0f;
    whiteSettings.toneLevel = 0.8f;

    auto pinkSettings = whiteSettings;
    pinkSettings.noiseType = NoiseType::Pink;

    std::vector<float> whiteLeft, whiteRight;
    std::vector<float> pinkLeft, pinkRight;
    whiteSynth.renderBlock(whiteLeft, whiteRight, whiteSettings, 1.0f, 69);
    pinkSynth.renderBlock(pinkLeft, pinkRight, pinkSettings, 1.0f, 69);

    float difference = 0.0f;
    for (size_t i = 0; i < std::min(whiteLeft.size(), pinkLeft.size()); ++i)
        difference += std::abs(whiteLeft[i] - pinkLeft[i]);

    REQUIRE(difference > 1.0f);
}

TEST_CASE("ClapSynth Bandpass body produces bright high-frequency energy when opened", "[core][synth]") {
    ClapSynth darkSynth;
    ClapSynth brightSynth;
    darkSynth.prepare(48000.0);
    brightSynth.prepare(48000.0);

    ClapSynthSettings darkSettings;
    darkSettings.preClapCount = 0;
    darkSettings.noiseLevel = 0.0f;
    darkSettings.clickLevel = 0.0f;
    darkSettings.toneLevel = 0.9f;
    darkSettings.toneHPF = 250.0f;
    darkSettings.toneLPF = 2500.0f;

    auto brightSettings = darkSettings;
    brightSettings.toneLPF = 18000.0f;

    std::vector<float> darkL, darkR, brightL, brightR;
    darkSynth.renderBlock(darkL, darkR, darkSettings, 1.0f, 60);
    brightSynth.renderBlock(brightL, brightR, brightSettings, 1.0f, 60);

    auto highFreqEnergy = [](const std::vector<float>& buf) {
        double energy = 0.0;
        for (size_t i = 1; i < buf.size(); ++i) {
            const double diff = static_cast<double>(buf[i]) - static_cast<double>(buf[i - 1]);
            energy += diff * diff;
        }
        return energy;
    };

    REQUIRE(highFreqEnergy(brightL) > highFreqEnergy(darkL) * 2.0);
}

TEST_CASE("ClapSynth produces valid audio block without NaNs", "[core][synth]") {
    ClapSynth synth;
    synth.prepare(48000.0);

    ClapSynthSettings settings;
    std::vector<float> left;
    std::vector<float> right;

    synth.renderBlock(left, right, settings, 1.0f, 69);

    REQUIRE(!left.empty());
    REQUIRE(left.size() == right.size());

    float maxPeak = 0.0f;
    for (size_t i = 0; i < left.size(); ++i) {
        REQUIRE_FALSE(std::isnan(left[i]));
        REQUIRE_FALSE(std::isnan(right[i]));
        REQUIRE_FALSE(std::isinf(left[i]));
        REQUIRE_FALSE(std::isinf(right[i]));
        maxPeak = std::max(maxPeak, std::max(std::abs(left[i]), std::abs(right[i])));
    }

    REQUIRE(maxPeak > 0.05f); // Must produce an audible signal
}

TEST_CASE("ClapSynth finishes and stops playing after duration", "[core][synth]") {
    ClapSynth synth;
    synth.prepare(48000.0);

    ClapSynthSettings settings;
    settings.noiseDecayMs = 30.0f;
    settings.toneDecayMs = 30.0f;
    synth.trigger(settings, 69, 1.0f);
    REQUIRE(synth.isPlaying());

    // Process until finished
    int maxSamples = 48000;
    while (synth.isPlaying() && --maxSamples > 0) {
        [[maybe_unused]] const auto s = synth.processSample(settings);
    }

    REQUIRE_FALSE(synth.isPlaying());
    REQUIRE(synth.getEnvelopeProgress() >= 1.0f);
}

TEST_CASE("GatedStereoReverb respects gate cutoff", "[core][synth]") {
    GatedStereoReverb reverb;
    reverb.prepare(48000.0);

    // Feed an impulse at t=0
    [[maybe_unused]] const auto initFrame = reverb.process(1.0f, 1.0f, 0.5f, 500.0f, 0.2f, 50.0f, 48000.0);

    // Process until impulse travels through delay tank (~30ms = ~1440 samples)
    float maxTail = 0.0f;
    for (int i = 0; i < 2000; ++i) {
        const auto f = reverb.process(0.0f, 0.0f, 0.5f, 500.0f, 0.2f, 50.0f, 48000.0);
        maxTail = std::max(maxTail, std::max(std::abs(f.left), std::abs(f.right)));
    }
    REQUIRE(maxTail > 0.01f);

    // Advance past the 50 ms gate plus its release.
    StereoFrame gatedFrame = { 0.0f, 0.0f };
    for (int i = 0; i < 8000; ++i) {
        gatedFrame = reverb.process(0.0f, 0.0f, 0.5f, 500.0f, 0.2f, 50.0f, 48000.0);
    }

    REQUIRE(gatedFrame.left == 0.0f);
    REQUIRE(gatedFrame.right == 0.0f);
}

TEST_CASE("ClapSynth renders across all NoiseTypes and ClickTypes without errors", "[core][synth]") {
    ClapSynth synth;
    synth.prepare(48000.0);

    const NoiseType noises[] = { NoiseType::White, NoiseType::Pink, NoiseType::Velvet, NoiseType::LoFi, NoiseType::Granular };
    const ClickType clicks[] = { ClickType::Needle, ClickType::Crack, ClickType::Thump, ClickType::Snap };

    for (auto noise : noises) {
        for (auto click : clicks) {
            ClapSynthSettings settings;
            settings.noiseType = noise;
            settings.clickType = click;
            settings.toneLevel = 0.8f;
            settings.clickLevel = 0.5f;

            std::vector<float> left, right;
            synth.renderBlock(left, right, settings, 1.0f, 69);

            REQUIRE(!left.empty());
            REQUIRE(left.size() == right.size());

            float peak = 0.0f;
            for (size_t i = 0; i < left.size(); ++i) {
                REQUIRE_FALSE(std::isnan(left[i]));
                REQUIRE_FALSE(std::isnan(right[i]));
                peak = std::max(peak, std::max(std::abs(left[i]), std::abs(right[i])));
            }
            REQUIRE(peak > 0.1f);
        }
    }
}

TEST_CASE("ClapSynth flam spread creates stereo differentiation during pre-bursts", "[core][synth]") {
    ClapSynth synth;
    synth.prepare(48000.0);

    ClapSynthSettings wideFlam;
    wideFlam.preClapCount = 4;
    wideFlam.preClapSpreadMs = 15.0f;
    wideFlam.preClapFlamSpread = 1.0f; // maximum stereo spread
    wideFlam.toneLevel = 0.0f;
    wideFlam.noiseLevel = 0.0f;
    wideFlam.clickLevel = 0.0f;

    std::vector<float> left, right;
    synth.renderBlock(left, right, wideFlam, 1.0f, 69);

    // During pre-bursts, left and right channels should not be identical
    float diffSum = 0.0f;
    for (size_t i = 0; i < left.size(); ++i) {
        diffSum += std::abs(left[i] - right[i]);
    }
    REQUIRE(diffSum > 0.01f);
}

TEST_CASE("Pink and lo-fi textures keep independent stereo detail on one-shots and held notes", "[core][synth][stereo]") {
    for (const double rate : {44100.0, 48000.0, 96000.0}) {
        for (int note : {36, 69, 84}) {
            for (const auto type : {NoiseType::Pink, NoiseType::LoFi}) {
                for (bool held : {false, true}) {
                    CAPTURE(rate, note, static_cast<int>(type), held);
                    ClapSynth voice;
                    voice.prepare(rate);
                    ClapSynthSettings sound;
                    sound.noiseType = type;
                    sound.preClapCount = 0;
                    sound.noiseHPF = 50;
                    sound.noiseLPF = 8000;
                    sound.layers[1].solo = true;
                    sound.ampEnabled = held;
                    sound.ampReleaseMs = 60;
                    voice.trigger(sound, note);
                    double ll = 0, rr = 0, lr = 0;
                    const int samples = static_cast<int>(rate * 0.2);
                    for (int i = 0; i < samples; ++i) {
                        if (held && i == samples / 2) voice.noteOff(sound);
                        const auto frame = voice.processSample(sound);
                        ll += frame.left * frame.left;
                        rr += frame.right * frame.right;
                        lr += frame.left * frame.right;
                    }
                    REQUIRE(ll > 1);
                    REQUIRE(rr > 1);
                    REQUIRE(std::abs(lr / std::sqrt(ll * rr)) < 0.25);
                    if (held) REQUIRE_FALSE(voice.isPlaying());
                }
            }
        }
    }
}

TEST_CASE("Flam contacts stay inside the 5 ms grid even if a longer spread is requested", "[core][synth][flam]") {
    for (double rate : {44100.0, 48000.0, 96000.0}) {
        for (int note : {36, 69, 84}) {
            CAPTURE(rate, note);
            ClapSynth voice;
            voice.prepare(rate);
            ClapSynthSettings sound;
            sound.preClapCount = 4;
            sound.preClapJitter = 0;
            sound.preClapSpreadMs = 20;
            sound.preClapDecayMs = 2;
            sound.preClapFlamSpread = 0;
            sound.layers[3].solo = true;
            voice.trigger(sound, note);
            const int earlyEnd = static_cast<int>(std::round(rate * 0.006));
            const int lateStart = static_cast<int>(std::round(rate * 0.012));
            const int lateEnd = lateStart + static_cast<int>(std::round(rate * 0.040));
            double early = 0.0;
            double late = 0.0;
            for (int i = 0; i < lateEnd; ++i) {
                const auto frame = voice.processSample(sound);
                const double energy = frame.left * frame.left + frame.right * frame.right;
                if (i < earlyEnd) early += energy;
                if (i >= lateStart) late += energy;
            }
            REQUIRE(early > 0.01);
            REQUIRE(late < early * 0.08);
        }
    }
}

TEST_CASE("ClapSynth tone pitch follows MIDI notes", "[core][synth]") {
    ClapSynth synth;
    synth.prepare(48000.0);

    ClapSynthSettings lowPitchSettings;
    lowPitchSettings.toneLevel = 1.0f;
    lowPitchSettings.noiseLevel = 0.0f;
    lowPitchSettings.clickLevel = 0.0f;
    lowPitchSettings.preClapCount = 0;
    ClapSynthSettings highPitchSettings = lowPitchSettings;

    std::vector<float> leftLow, rightLow;
    synth.renderBlock(leftLow, rightLow, lowPitchSettings, 1.0f, 36);

    std::vector<float> leftHigh, rightHigh;
    synth.renderBlock(leftHigh, rightHigh, highPitchSettings, 1.0f, 81);

    REQUIRE(!leftLow.empty());
    REQUIRE(!leftHigh.empty());

    // Waveforms with different note/octave pitches must not be identical
    float diffSum = 0.0f;
    const size_t len = std::min(leftLow.size(), leftHigh.size());
    for (size_t i = 0; i < len; ++i) {
        diffSum += std::abs(leftLow[i] - leftHigh[i]);
    }
    REQUIRE(diffSum > 1.0f);
}

TEST_CASE("C3 (MIDI 60) plays the untransposed clap and other notes transpose from it", "[core][synth][pitch]") {
    REQUIRE(kBaseNote == 60);
    const auto render = [](int note, float tracking) {
        ClapSynth synth;
        synth.prepare(48000.0);
        ClapSynthSettings settings;
        settings.preClapCount = 0;
        settings.toneLevel = 0.0f;
        settings.clickLevel = 0.0f;
        settings.noiseDecayMs = 300.0f;
        settings.noiseResonance = 0.85f;
        settings.keyTracking = tracking;
        std::vector<float> left, right;
        synth.renderBlock(left, right, settings, 1.0f, note);
        return left;
    };
    // Zero key tracking plays the root sound, so tracking must change nothing at the base note.
    CHECK(render(kBaseNote, 1.0f) == render(kBaseNote, 0.0f));
    CHECK(render(kBaseNote + 12, 1.0f) != render(kBaseNote + 12, 0.0f));

    // The resonant noise tone sits at the base pitch on C3 and an octave higher on C4.
    const auto energyAt = [](const std::vector<float>& buf, double hz) {
        const double w = 2.0 * std::numbers::pi * hz / 48000.0;
        double cosSum = 0.0, sinSum = 0.0;
        for (size_t i = 480; i < std::min<size_t>(buf.size(), 9600); ++i) {
            cosSum += buf[i] * std::cos(w * static_cast<double>(i));
            sinSum += buf[i] * std::sin(w * static_cast<double>(i));
        }
        return cosSum * cosSum + sinSum * sinSum;
    };
    const auto base = render(kBaseNote, 1.0f);
    const auto octaveUp = render(kBaseNote + 12, 1.0f);
    CHECK(energyAt(base, kBasePitchHz) > energyAt(base, kBasePitchHz * 2.0) * 2.0);
    CHECK(energyAt(octaveUp, kBasePitchHz * 2.0) > energyAt(octaveUp, kBasePitchHz) * 2.0);
}

TEST_CASE("ClapSynth tone pitch sweep changes the body at note onset", "[core][synth][pitch]") {
    const auto renderSweep = [](float pitchEnv) {
        ClapSynth synth;
        synth.prepare(48000.0);
        ClapSynthSettings settings;
        settings.preClapCount = 0;
        settings.toneLevel = 1.0f;
        settings.tonePitchEnv = pitchEnv;
        settings.tonePitchDecayMs = 28.0f;
        settings.noiseLevel = 0.0f;
        settings.clickLevel = 0.0f;
        settings.ampEnabled = false;
        std::vector<float> left, right;
        synth.renderBlock(left, right, settings, 1.0f, 57);
        return left;
    };

    const auto flat = renderSweep(0.0f);
    const auto swept = renderSweep(18.0f);
    REQUIRE(flat.size() == swept.size());
    float difference = 0.0f;
    for (size_t i = 0; i < std::min<size_t>(flat.size(), 2048); ++i)
        difference += std::abs(flat[i] - swept[i]);
    REQUIRE(difference > 1.0f);
}

TEST_CASE("ClapSynth body filters isolate low and high content independently", "[core][synth][filter]") {
    const auto renderBody = [](float highpass, float lowpass) {
        ClapSynth synth;
        synth.prepare(48000.0);
        ClapSynthSettings settings;
        settings.preClapCount = 0;
        settings.toneLevel = 1.0f;
        settings.toneHPF = highpass;
        settings.toneLPF = lowpass;
        settings.toneDecayMs = 600.0f;
        settings.noiseLevel = 0.0f;
        settings.clickLevel = 0.0f;
        std::vector<float> left, right;
        synth.renderBlock(left, right, settings, 1.0f, 81);
        float energy = 0.0f;
        for (size_t i = 0; i < std::min<size_t>(left.size(), 12000); ++i)
            energy += left[i] * left[i];
        return energy;
    };

    const float fullBand = renderBody(20.0f, 20000.0f);
    const float highPassed = renderBody(4000.0f, 20000.0f);
    const float lowPassed = renderBody(20.0f, 250.0f);
    REQUIRE(fullBand > 0.1f);
    REQUIRE(highPassed < fullBand * 0.45f);
    REQUIRE(lowPassed < fullBand * 0.45f);
}

TEST_CASE("ClapSynth transient decay controls the crack tail", "[core][synth][transient]") {
    const auto renderTail = [](float decayMs) {
        ClapSynth synth;
        synth.prepare(48000.0);
        ClapSynthSettings settings;
        settings.preClapCount = 0;
        settings.toneLevel = 0.0f;
        settings.noiseLevel = 0.0f;
        settings.clickType = ClickType::Crack;
        settings.clickLevel = 1.0f;
        settings.clickDecayMs = decayMs;
        std::vector<float> left, right;
        synth.renderBlock(left, right, settings, 1.0f, 69);
        float energy = 0.0f;
        const size_t start = 500;
        const size_t end = std::min(left.size(), size_t{1500});
        for (size_t i = start; i < end; ++i)
            energy += left[i] * left[i];
        return energy;
    };

    REQUIRE(renderTail(0.5f) < renderTail(8.0f) * 0.02f);
}

TEST_CASE("Full ADSR follows attack decay sustain and a complete twenty second release", "[performance]") {
    ClapSynth envelope, reference;
    envelope.prepare(1000);
    reference.prepare(1000);
    ClapSynthSettings settings;
    settings.preClapCount = 0;
    settings.layers[0].solo = true;
    settings.ampEnabled = true;
    settings.ampAttackMs = 100;
    settings.ampDecayMs = 100;
    settings.ampSustain = 0.25f;
    settings.ampReleaseMs = 20000;
    auto unity = settings;
    unity.ampAttackMs = unity.ampDecayMs = 0;
    unity.ampSustain = 1;
    envelope.trigger(settings, 43);
    reference.trigger(unity, 43);
    for (int sample = 0; sample < 250; ++sample) {
        const float actual = envelope.processSample(settings).left;
        const float raw = reference.processSample(unity).left;
        float gain = 0.25f;
        if (sample < 100) gain = static_cast<float>(sample) / 100.0f;
        else if (sample < 200) gain = 1.0f - 0.75f * static_cast<float>(sample - 100) / 100.0f;
        REQUIRE(std::abs(actual - raw * gain) < 0.00001f);
    }
    envelope.noteOff(settings);
    for (int sample = 0; sample < 20000; ++sample) {
        const float actual = envelope.processSample(settings).left;
        const float raw = reference.processSample(unity).left;
        const float gain = 0.25f * (1.0f - static_cast<float>(sample) / 20000.0f);
        REQUIRE(std::abs(actual - raw * gain) < 0.00001f);
        REQUIRE(envelope.isPlaying());
    }
    REQUIRE(std::abs(envelope.processSample(settings).left) < 0.00001f);
    REQUIRE_FALSE(envelope.isPlaying());
}

TEST_CASE("ClapSynth impact punch adds low-mid chest slam and sustained stadium tails", "[core][synth][impact]") {
    const auto renderEnergy = [](float impactPunch, float noiseDecayMs) {
        ClapSynth synth;
        synth.prepare(48000.0);
        ClapSynthSettings settings;
        settings.impactPunch = impactPunch;
        settings.toneDecayMs = 150.0f;
        settings.noiseDecayMs = noiseDecayMs;
        settings.noiseCurve = 0.1f;
        std::vector<float> left, right;
        synth.renderBlock(left, right, settings, 1.0f, 69);
        double energy = 0.0;
        for (float s : left) {
            REQUIRE(std::isfinite(s));
            energy += static_cast<double>(s) * s;
        }
        return std::pair{ energy, left.size() };
    };

    const auto [lightEnergy, lightLen] = renderEnergy(0.0f, 180.0f);
    const auto [heavyEnergy, heavyLen] = renderEnergy(0.85f, 450.0f);
    REQUIRE(heavyLen > lightLen);
    REQUIRE(heavyEnergy > lightEnergy * 1.4);
}

TEST_CASE("Moderate body resonance dies with the strike", "[core][synth][tone]") {
    const auto render = [](float q) {
        ClapSynth synth;
        synth.prepare(48000.0);
        ClapSynthSettings settings;
        settings.preClapCount = 0;
        settings.noiseLevel = 0.0f;
        settings.clickLevel = 0.0f;
        settings.impactPunch = 0.0f;
        settings.toneLevel = 1.0f;
        settings.toneQ = q;
        settings.toneDecayMs = 80.0f;
        settings.toneHPF = 80.0f;
        settings.toneLPF = 12000.0f;
        std::vector<float> left, right;
        synth.renderBlock(left, right, settings, 1.0f, 69);
        for (float sample : left) REQUIRE(std::isfinite(sample));
        return left;
    };
    const auto salience = [](const std::vector<float>& buffer, int start, int end) {
        start = std::min(start, static_cast<int>(buffer.size()));
        end = std::min(end, static_cast<int>(buffer.size()));
        if (end - start < 64) return 0.0;
        double mean = 0.0;
        for (int i = start; i < end; ++i) mean += buffer[i];
        mean /= (end - start);
        double power = 0.0;
        double best = 0.0;
        for (int i = start; i < end; ++i) {
            const double value = buffer[i] - mean;
            power += value * value;
        }
        for (int lag = 20; lag < 280; ++lag) {
            double sum = 0.0;
            for (int i = start; i + lag < end; ++i)
                sum += (buffer[i] - mean) * (buffer[i + lag] - mean);
            best = std::max(best, sum);
        }
        return power > 1.0e-8 ? best / power : 0.0;
    };

    const auto moderate = render(1.4f);
    const auto resonant = render(9.0f);
    const double earlyModerate = salience(moderate, 0, 1800);
    const double earlyResonant = salience(resonant, 0, 1800);
    const double lateModerate = salience(moderate, 3600, 7000);
    REQUIRE(earlyResonant > earlyModerate);
    REQUIRE(lateModerate < 0.45);
}

TEST_CASE("A full noise curve settles instead of falling off a shelf", "[core][synth][envelope]") {
    ClapSynth synth;
    synth.prepare(48000.0);
    ClapSynthSettings settings;
    settings.preClapCount = 0;
    settings.toneLevel = 0.0f;
    settings.clickLevel = 0.0f;
    settings.layers[1].solo = true;
    settings.noiseLevel = 1.0f;
    settings.noiseHoldMs = 10.0f;
    settings.noiseDecayMs = 260.0f;
    settings.noiseCurve = 1.0f;
    settings.noiseHPF = 180.0f;
    settings.noiseLPF = 9000.0f;
    std::vector<float> left, right;
    synth.renderBlock(left, right, settings, 1.0f, 69);

    constexpr int window = 96;
    std::vector<float> envelope;
    for (size_t i = 0; i + window <= left.size(); i += window) {
        double energy = 0.0;
        for (int k = 0; k < window; ++k) energy += static_cast<double>(left[i + k]) * left[i + k];
        envelope.push_back(static_cast<float>(std::sqrt(energy / window)));
    }
    const float peak = *std::max_element(envelope.begin(), envelope.end());
    REQUIRE(peak > 0.02f);
    float worstDropDb = 0.0f;
    for (size_t i = 2; i + 4 < envelope.size(); ++i) {
        if (envelope[i] < peak * 0.18f) continue;
        const float drop = 20.0f * std::log10((envelope[i] + 1.0e-8f) / (envelope[i + 4] + 1.0e-8f));
        worstDropDb = std::max(worstDropDb, drop);
    }
    REQUIRE(worstDropDb < 9.0f);
}

TEST_CASE("Flam bursts use uncorrelated per-hand noise streams and equal-power panning", "[core][synth][flam]") {
    ClapSynth synth;
    synth.prepare(48000.0);

    ClapSynthSettings settings;
    settings.preClapCount = 1;
    settings.preClapSpreadMs = 0.0f;
    settings.preClapDecayMs = 25.0f;
    settings.preClapJitter = 0.0f;
    settings.preClapFlamSpread = 0.0f;
    settings.preClapLevel = 1.0f;
    settings.toneLevel = 0.0f;
    settings.clickLevel = 0.0f;
    settings.impactPunch = 0.0f;
    settings.noiseLevel = 1.0f;
    settings.noiseAttackMs = 0.0f;

    synth.trigger(settings, 69, 1.0f);
    double dot = 0.0;
    double normNoise = 0.0;
    double normFlamCenter = 0.0;
    std::ranges::for_each(std::views::iota(0, 1200), [&](int) {
        std::array<StereoFrame, 4> comp{};
        [[maybe_unused]] const auto mix = synth.processSample(settings, nullptr, &comp);
        dot += static_cast<double>(comp[1].left) * comp[3].left;
        normNoise += static_cast<double>(comp[1].left) * comp[1].left;
        normFlamCenter += static_cast<double>(comp[3].left) * comp[3].left
            + static_cast<double>(comp[3].right) * comp[3].right;
    });

    REQUIRE(normNoise > 1.0e-5);
    REQUIRE(normFlamCenter > 1.0e-5);
    const double correlation = std::abs(dot) / std::sqrt(normNoise * (normFlamCenter * 0.5));
    REQUIRE(correlation < 0.15);

    auto pannedSettings = settings;
    pannedSettings.preClapFlamSpread = 1.0f;
    ClapSynth pannedSynth;
    pannedSynth.prepare(48000.0);
    pannedSynth.trigger(pannedSettings, 69, 1.0f);
    double normFlamPanned = 0.0;
    std::ranges::for_each(std::views::iota(0, 1200), [&](int) {
        std::array<StereoFrame, 4> comp{};
        [[maybe_unused]] const auto mix = pannedSynth.processSample(pannedSettings, nullptr, &comp);
        normFlamPanned += static_cast<double>(comp[3].left) * comp[3].left
            + static_cast<double>(comp[3].right) * comp[3].right;
    });

    const double powerRatioDb = std::abs(10.0 * std::log10(normFlamPanned / normFlamCenter));
    REQUIRE(powerRatioDb < 1.2);
}

TEST_CASE("ClapSynth body knock bloom and chest thump produce wide detuned stereo", "[core][synth][stereo]") {
    ClapSynth synth;
    synth.prepare(48000.0);

    ClapSynthSettings settings;
    settings.preClapCount = 0;
    settings.noiseLevel = 0.0f;
    settings.clickLevel = 0.0f;
    settings.toneLevel = 0.9f;
    settings.toneQ = 4.0f;
    settings.impactPunch = 0.7f;
    settings.layers[0].solo = true;

    std::vector<float> left, right;
    synth.renderBlock(left, right, settings, 1.0f, 69);

    double midEnergy = 0.0;
    double sideEnergy = 0.0;
    std::ranges::for_each(std::views::iota(size_t{0}, left.size()), [&](size_t i) {
        const double mid = 0.5 * (static_cast<double>(left[i]) + right[i]);
        const double side = 0.5 * (static_cast<double>(left[i]) - right[i]);
        midEnergy += mid * mid;
        sideEnergy += side * side;
    });

    REQUIRE(midEnergy > 0.01);
    REQUIRE(sideEnergy > midEnergy * 0.08);
}

TEST_CASE("Coupled 2-pole palm-cavity modal resonators decouple decay time from bandwidth", "[core][synth][tone]") {
    const auto renderPalmMode = [](float decayMs, float q) {
        ClapSynth synth;
        synth.prepare(48000.0);
        ClapSynthSettings settings;
        settings.preClapCount = 0;
        settings.noiseLevel = 0.0f;
        settings.clickLevel = 0.0f;
        settings.impactPunch = 0.0f;
        settings.toneLevel = 1.0f;
        settings.toneQ = q;
        settings.toneDecayMs = decayMs;
        settings.toneHPF = 80.0f;
        settings.toneLPF = 520.0f;

        std::vector<float> left, right;
        synth.renderBlock(left, right, settings, 1.0f, kBaseNote - 12); // 220 Hz body
        const auto dftPower = [&](double freqHz) {
            const size_t start = std::min<size_t>(3840, left.size());
            const size_t end = std::min<size_t>(10560, left.size());
            if (end <= start) return 0.0;
            double re = 0.0;
            double im = 0.0;
            std::ranges::for_each(std::views::iota(start, end), [&](size_t i) {
                const double angle = 2.0 * std::numbers::pi * freqHz * static_cast<double>(i) / 48000.0;
                re += static_cast<double>(left[i]) * std::cos(angle);
                im -= static_cast<double>(left[i]) * std::sin(angle);
            });
            return (re * re + im * im) / static_cast<double>(end - start);
        };
        return std::pair{ dftPower(220.0), dftPower(390.0) };
    };

    const auto [shortMode220, shortOffBand] = renderPalmMode(25.0f, 8.5f);
    const auto [longMode220, longOffBand] = renderPalmMode(450.0f, 8.5f);
    (void)shortOffBand;
    REQUIRE(longMode220 > longOffBand * 6.0);
    REQUIRE(longMode220 > shortMode220 * 50.0);
}

TEST_CASE("True Velvet noise maintains jittered grid regularity and flat spectrum", "[core][synth][velvet]") {
    const auto measureVelvet = [](double rate) {
        ClapSynth synth;
        synth.prepare(rate);
        ClapSynthSettings settings;
        settings.noiseType = NoiseType::Velvet;
        settings.preClapCount = 0;
        settings.layers[1].solo = true;
        settings.ampEnabled = true;
        settings.ampAttackMs = 0.0f;
        settings.ampSustain = 1.0f;
        settings.impactPunch = 0.0f;
        settings.noiseHPF = 10.0f;
        // The same band at both rates. The level per Hz stays the same, so a band that grows with the rate gets louder.
        settings.noiseLPF = 20000.0f;
        settings.noiseLevel = 1.0f;
        synth.trigger(settings, 69, 1.0f);

        const int warmup = static_cast<int>(rate * 0.01);
        std::ranges::for_each(std::views::iota(0, warmup), [&](int) {
            [[maybe_unused]] const auto f = synth.processSample(settings);
        });

        const int windowSamples = static_cast<int>(rate * 0.002);
        constexpr int numWindows = 200;
        std::vector<double> windowEnergies(numWindows, 0.0);
        std::vector<float> signal;
        signal.reserve(static_cast<size_t>(windowSamples * numWindows));
        double totalPower = 0.0;
        std::ranges::for_each(std::views::iota(0, numWindows), [&](int w) {
            double e = 0.0;
            std::ranges::for_each(std::views::iota(0, windowSamples), [&](int) {
                const auto frame = synth.processSample(settings);
                signal.push_back(frame.left);
                e += static_cast<double>(frame.left) * frame.left;
            });
            e /= static_cast<double>(windowSamples);
            windowEnergies[static_cast<size_t>(w)] = e;
            totalPower += e;
        });
        const double meanPower = totalPower / numWindows;
        double varPower = 0.0;
        std::ranges::for_each(windowEnergies, [&](double e) {
            const double d = e - meanPower;
            varPower += d * d;
        });
        const double cv = std::sqrt(varPower / numWindows) / std::max(1.0e-12, meanPower);
        return std::tuple{ meanPower, cv, signal };
    };

    const auto [power48k, cv48k, sig48k] = measureVelvet(48000.0);
    const auto [power96k, cv96k, sig96k] = measureVelvet(96000.0);
    (void)sig48k;
    const double rateDiffDb = std::abs(10.0 * std::log10(power96k / power48k));
    REQUIRE(rateDiffDb < 1.0);
    REQUIRE(cv48k < 0.14);
    REQUIRE(cv96k < 0.12);

    constexpr int nfft = 4096;
    double lowBand = 0.0;
    double highBand = 0.0;
    int lowCount = 0;
    int highCount = 0;
    std::ranges::for_each(std::views::iota(1, nfft / 2), [&](int k) {
        const double freq = 96000.0 * static_cast<double>(k) / nfft;
        if (freq < 1000.0 || freq > 16000.0) return;
        double re = 0.0;
        double im = 0.0;
        std::ranges::for_each(std::views::iota(0, nfft), [&](int n) {
            const double angle = 2.0 * std::numbers::pi * static_cast<double>(k * n) / nfft;
            re += static_cast<double>(sig96k[static_cast<size_t>(n)]) * std::cos(angle);
            im -= static_cast<double>(sig96k[static_cast<size_t>(n)]) * std::sin(angle);
        });
        const double p = re * re + im * im;
        if (freq < 4000.0) {
            lowBand += p;
            ++lowCount;
        }
        if (freq >= 8000.0) {
            highBand += p;
            ++highCount;
        }
    });
    const double tiltDb = std::abs(10.0 * std::log10((highBand / highCount) / (lowBand / lowCount)));
    REQUIRE(tiltDb < 2.0);
}

TEST_CASE("Needle and Crack transients synthesize minimum-phase Gabor chirps without IIR smear", "[core][synth][transient]") {
    const auto renderClick = [](ClickType type, float freqHz, float decayMs) {
        ClapSynth synth;
        synth.prepare(48000.0);
        ClapSynthSettings settings;
        settings.preClapCount = 0;
        settings.layers[2].solo = true;
        settings.clickType = type;
        settings.clickFreqHz = freqHz;
        settings.clickDecayMs = decayMs;
        settings.clickLevel = 1.0f;
        std::vector<float> left, right;
        synth.renderBlock(left, right, settings, 1.0f, 69);
        return left;
    };

    std::ranges::for_each(std::array{ ClickType::Needle, ClickType::Crack }, [&](ClickType type) {
        const auto click = renderClick(type, 4500.0f, 0.6f);
        const size_t windowEnd = static_cast<size_t>(std::ceil(48000.0 * 0.0018));
        const size_t halfWindow = windowEnd / 2;
        double firstHalfEnergy = 0.0;
        double secondHalfEnergy = 0.0;
        double postWindowEnergy = 0.0;
        std::ranges::for_each(std::views::iota(size_t{0}, click.size()), [&](size_t i) {
            const double e = static_cast<double>(click[i]) * click[i];
            if (i < halfWindow) firstHalfEnergy += e;
            if (i >= halfWindow && i <= windowEnd) secondHalfEnergy += e;
            if (i > windowEnd) postWindowEnergy += e;
        });
        REQUIRE(firstHalfEnergy > 1.0e-4);
        REQUIRE(firstHalfEnergy > secondHalfEnergy * 2.5);
        REQUIRE(postWindowEnergy == 0.0);
    });
}

TEST_CASE("The click keeps its onset peak and energy at every sample rate", "[core][synth][transient][rate]") {
    const auto renderClick = [](double rate, ClickType type) {
        ClapSynth synth;
        synth.prepare(rate);
        ClapSynthSettings settings;
        settings.preClapCount = 0;
        settings.layers[2].solo = true;
        settings.clickType = type;
        settings.clickFreqHz = 3400.0f;
        settings.clickDecayMs = 0.35f;
        settings.clickLevel = 1.0f;
        std::vector<float> left, right;
        synth.renderBlock(left, right, settings, 1.0f, 60);
        return left;
    };
    // Divide by the rate, so the sample count does not change the energy.
    const auto peakAndEnergyDb = [](const std::vector<float>& click, double rate) {
        float peak = 0.0f;
        double energy = 0.0;
        for (const float sample : click) {
            peak = std::max(peak, std::abs(sample));
            energy += static_cast<double>(sample) * sample;
        }
        return std::pair{ 20.0 * std::log10(peak), 10.0 * std::log10(energy / rate) };
    };
    std::ranges::for_each(std::array{ ClickType::Needle, ClickType::Crack }, [&](ClickType type) {
        const auto [referencePeak, referenceEnergy] = peakAndEnergyDb(renderClick(48000.0, type), 48000.0);
        for (const double rate : { 96000.0, 192000.0 }) {
            const auto [peak, energy] = peakAndEnergyDb(renderClick(rate, type), rate);
            INFO("type " << static_cast<int>(type) << ", rate " << rate << ": peak " << peak << " dB, energy " << energy
                 << " dB; at 48 kHz " << referencePeak << " dB and " << referenceEnergy << " dB");
            CHECK(std::abs(peak - referencePeak) < 1.0);
            CHECK(std::abs(energy - referenceEnergy) < 0.5);
        }
    });
}

TEST_CASE("ImpactPunch applies fast 2 ms log-domain transient compression and oversampled ADAA saturation", "[core][synth][impact]") {
    ClapSynth drySynth;
    ClapSynth punchSynth;
    drySynth.prepare(48000.0);
    punchSynth.prepare(48000.0);

    ClapSynthSettings drySettings;
    drySettings.preClapCount = 0;
    drySettings.layers[1].solo = true;
    drySettings.ampEnabled = true;
    drySettings.ampAttackMs = 0.0f;
    drySettings.ampSustain = 1.0f;
    drySettings.noiseHPF = 20.0f;
    drySettings.noiseLPF = 18000.0f;
    drySettings.noiseLevel = 1.0f;
    drySettings.impactPunch = 0.0f;

    auto punchSettings = drySettings;
    punchSettings.impactPunch = 1.0f;

    drySynth.trigger(drySettings, 69, 1.0f);
    punchSynth.trigger(punchSettings, 69, 1.0f);

    double dryEarly = 0.0;
    double dryMid = 0.0;
    double punchEarly = 0.0;
    double punchMid = 0.0;
    std::ranges::for_each(std::views::iota(0, 320), [&](int i) {
        const float d = drySynth.processSample(drySettings).left;
        const float p = punchSynth.processSample(punchSettings).left;
        if (i >= 8 && i < 44) {
            dryEarly += static_cast<double>(d) * d;
            punchEarly += static_cast<double>(p) * p;
        }
        if (i >= 120 && i < 260) {
            dryMid += static_cast<double>(d) * d;
            punchMid += static_cast<double>(p) * p;
        }
    });

    const double dryGainRatio = (dryEarly / 36.0) / std::max(1.0e-12, dryMid / 140.0);
    const double punchGainRatio = (punchEarly / 36.0) / std::max(1.0e-12, punchMid / 140.0);
    REQUIRE(punchGainRatio > dryGainRatio * 1.28);

    // Verify 2x oversampled ADAA suppresses midrange foldback aliasing vs 1x tanh on a 6850 Hz tone
    // (7th harmonic 47950 Hz aliases to 50 Hz; 5th harmonic 34250 Hz aliases to 13750 Hz).
    ImpactSaturator sat;
    constexpr int N = 4096;
    constexpr double sr = 48000.0;
    constexpr double testHz = 6850.0;
    std::vector<double> outOversampled(N, 0.0);
    std::vector<double> outNaive(N, 0.0);
    std::ranges::for_each(std::views::iota(0, N + 256), [&](int n) {
        const float x = 0.95f * static_cast<float>(std::sin(2.0 * std::numbers::pi * testHz * static_cast<double>(n) / sr));
        const float yOs = sat.process(x, x, 1.0f, 2.2f, sr).left;
        const float yNaive = std::tanh(x * 2.23f) / std::tanh(2.23f);
        if (n >= 256) {
            outOversampled[static_cast<size_t>(n - 256)] = yOs;
            outNaive[static_cast<size_t>(n - 256)] = yNaive;
        }
    });
    const auto binPower = [&](const std::vector<double>& sig, double freqHz) {
        double re = 0.0;
        double im = 0.0;
        std::ranges::for_each(std::views::iota(0, N), [&](int n) {
            const double w = 0.5 - 0.5 * std::cos(2.0 * std::numbers::pi * static_cast<double>(n) / (N - 1));
            const double angle = 2.0 * std::numbers::pi * freqHz * static_cast<double>(n) / sr;
            re += sig[static_cast<size_t>(n)] * w * std::cos(angle);
            im -= sig[static_cast<size_t>(n)] * w * std::sin(angle);
        });
        return re * re + im * im;
    };
    const double aliasNaive = binPower(outNaive, 48000.0 - 5.0 * testHz);
    const double aliasOversampled = binPower(outOversampled, 48000.0 - 5.0 * testHz);
    REQUIRE(aliasOversampled < aliasNaive * 0.02);
}

TEST_CASE("GatedStereoReverb eliminates comb pitch warble and tracks exact RT60 with HF damping", "[core][synth][reverb]") {
    constexpr double sr = 48000.0;
    GatedStereoReverb reverb;
    reverb.prepare(sr);

    constexpr int warmup = 48000;
    constexpr int N = 192000;
    std::vector<double> steadyOut(N, 0.0);
    std::ranges::for_each(std::views::iota(0, warmup + N), [&](int n) {
        const float s = 0.5f * static_cast<float>(std::sin(2.0 * std::numbers::pi * 1000.0 * static_cast<double>(n) / sr));
        const auto out = reverb.process(s, s, 0.85f, 1600.0f, 0.1f, 0.0f, sr);
        if (n >= warmup) {
            steadyOut[static_cast<size_t>(n - warmup)] = out.left;
        }
    });

    const auto dftAt = [&](double freqHz) {
        double re = 0.0;
        double im = 0.0;
        std::ranges::for_each(std::views::iota(0, N), [&](int n) {
            const double w = 0.5 - 0.5 * std::cos(2.0 * std::numbers::pi * static_cast<double>(n) / (N - 1));
            const double angle = 2.0 * std::numbers::pi * freqHz * static_cast<double>(n) / sr;
            re += steadyOut[static_cast<size_t>(n)] * w * std::cos(angle);
            im -= steadyOut[static_cast<size_t>(n)] * w * std::sin(angle);
        });
        return re * re + im * im;
    };
    const double carrierPower = dftAt(1000.0);
    double sidebandPower = 0.0;
    std::ranges::for_each(std::array{ 999.09, 999.27, 1000.73, 1000.91, 1001.46, 1001.82 }, [&](double f) {
        sidebandPower = std::max(sidebandPower, dftAt(f));
    });
    REQUIRE(carrierPower > 1.0);
    REQUIRE(sidebandPower < carrierPower * 1.0e-3);

    const auto measureTail = [&](float damp) {
        GatedStereoReverb r;
        r.prepare(sr);
        [[maybe_unused]] const auto first = r.process(1.0f, 1.0f, 1.0f, 600.0f, damp, 0.0f, sr);
        double eEarly = 0.0;
        double eLate = 0.0;
        double hfLate = 0.0;
        float prev = 0.0f;
        std::ranges::for_each(std::views::iota(1, 24000), [&](int n) {
            const auto f = r.process(0.0f, 0.0f, 1.0f, 600.0f, damp, 0.0f, sr);
            const double p = static_cast<double>(f.left) * f.left + static_cast<double>(f.right) * f.right;
            if (n >= 3840 && n < 8640) eEarly += p;
            if (n >= 13440 && n < 18240) {
                eLate += p;
                const double diff = static_cast<double>(f.left) - prev;
                hfLate += diff * diff;
            }
            prev = f.left;
        });
        return std::tuple{ eEarly, eLate, hfLate };
    };

    const auto [eEarly0, eLate0, hfUndamped] = measureTail(0.0f);
    const auto [eEarlyD, eLateD, hfDamped] = measureTail(0.75f);
    (void)eEarlyD;
    (void)eLateD;
    const double dropDb = 10.0 * std::log10(eEarly0 / std::max(1.0e-20, eLate0));
    REQUIRE(dropDb > 16.0);
    REQUIRE(dropDb < 24.0);
    REQUIRE(hfDamped < hfUndamped * 0.15);
}

TEST_CASE("ClapSynth noise resonance adds a pitched tone to the noise layer", "[core][synth]") {
    constexpr double sr = 48000.0;
    auto renderToneRatio = [&](float resonance, int midiNote) {
        ClapSynth synth;
        synth.prepare(sr);
        ClapSynthSettings s;
        s.preClapCount = 0;
        s.toneLevel = 0.0f;
        s.clickLevel = 0.0f;
        s.noiseLevel = 0.9f;
        s.noiseDecayMs = 300.0f;
        s.noiseResonance = resonance;

        std::vector<float> left, right;
        synth.renderBlock(left, right, s, 1.0f, midiNote);

        const double targetHz = kBasePitchHz * std::exp2((midiNote - kBaseNote) / 12.0);
        const double w = 2.0 * std::numbers::pi * targetHz / sr;
        double cosSum = 0.0, sinSum = 0.0, totalEnergy = 0.0;
        const size_t start = 480;
        const size_t count = std::min<size_t>(left.size(), 9600) - start;
        for (size_t i = start; i < start + count; ++i) {
            const double x = left[i];
            totalEnergy += x * x;
            cosSum += x * std::cos(w * static_cast<double>(i));
            sinSum += x * std::sin(w * static_cast<double>(i));
        }
        const double toneEnergy = 2.0 * (cosSum * cosSum + sinSum * sinSum) / static_cast<double>(count);
        return toneEnergy / std::max(1.0e-12, totalEnergy);
    };

    const double dryRatio = renderToneRatio(0.0f, kBaseNote);
    const double resonantRatio = renderToneRatio(0.85f, kBaseNote);
    const double shiftedRatio = renderToneRatio(0.85f, kBaseNote + 7);

    REQUIRE(resonantRatio > dryRatio * 4.0);
    REQUIRE(shiftedRatio > dryRatio * 4.0);
}

TEST_CASE("NoiseType::Granular delivers high-crest decorrelated room rattle normalized across sample rates", "[core][synth][granular]") {
    const auto measureNoise = [](NoiseType type, double rate) {
        ClapSynth synth;
        synth.prepare(rate);
        ClapSynthSettings settings;
        settings.noiseType = type;
        settings.preClapCount = 0;
        settings.layers[1].solo = true;
        settings.ampEnabled = true;
        settings.ampAttackMs = 0.0f;
        settings.ampSustain = 1.0f;
        settings.impactPunch = 0.0f;
        settings.noiseHPF = 350.0f;
        settings.noiseLPF = 9500.0f;
        settings.noiseLevel = 1.0f;
        synth.trigger(settings, kBaseNote, 1.0f);

        const int warmup = static_cast<int>(rate * 0.02);
        std::ranges::for_each(std::views::iota(0, warmup), [&](int) {
            [[maybe_unused]] const auto f = synth.processSample(settings);
        });

        const int count = static_cast<int>(rate * 0.45);
        float peakL = 0.0f;
        double sumLL = 0.0;
        double sumRR = 0.0;
        double sumLR = 0.0;
        std::ranges::for_each(std::views::iota(0, count), [&](int) {
            const auto frame = synth.processSample(settings);
            peakL = std::max(peakL, std::abs(frame.left));
            sumLL += static_cast<double>(frame.left) * frame.left;
            sumRR += static_cast<double>(frame.right) * frame.right;
            sumLR += static_cast<double>(frame.left) * frame.right;
        });
        const double rmsL = std::sqrt(sumLL / static_cast<double>(count));
        const double crest = static_cast<double>(peakL) / std::max(1.0e-12, rmsL);
        const double corr = std::abs(sumLR) / std::max(1.0e-12, std::sqrt(sumLL * sumRR));
        return std::tuple{ rmsL * rmsL, crest, corr };
    };

    const auto [whitePow48, whiteCrest48, whiteCorr48] = measureNoise(NoiseType::White, 48000.0);
    (void)whitePow48;
    (void)whiteCorr48;
    const auto [granPow44, granCrest44, granCorr44] = measureNoise(NoiseType::Granular, 44100.0);
    const auto [granPow48, granCrest48, granCorr48] = measureNoise(NoiseType::Granular, 48000.0);
    const auto [granPow96, granCrest96, granCorr96] = measureNoise(NoiseType::Granular, 96000.0);
    (void)granCrest44;
    (void)granCrest96;

    REQUIRE(granPow48 > 1.0e-5);
    REQUIRE(granCrest48 > whiteCrest48 * 1.25);
    REQUIRE(granCorr44 < 0.20);
    REQUIRE(granCorr48 < 0.20);
    REQUIRE(granCorr96 < 0.20);
    CHECK(std::abs(10.0 * std::log10(granPow44 / granPow48)) < 1.2);
    CHECK(std::abs(10.0 * std::log10(granPow96 / granPow48)) < 1.2);
}

TEST_CASE("ClickType::Snap synthesizes a 1.85-3.4 kHz high-Q cavity pop with a 0.65 ms skin snap across sample rates", "[core][synth][transient][snap]") {
    const auto renderSnap = [](double rate, float clickFreqHz) {
        ClapSynth synth;
        synth.prepare(rate);
        ClapSynthSettings settings;
        settings.preClapCount = 0;
        settings.layers[2].solo = true;
        settings.clickType = ClickType::Snap;
        settings.clickFreqHz = clickFreqHz;
        settings.clickDecayMs = 1.6f;
        settings.clickLevel = 1.0f;
        std::vector<float> left, right;
        synth.renderBlock(left, right, settings, 1.0f, kBaseNote);
        return left;
    };

    const auto bandPower = [](const std::vector<float>& buf, double rate, double lowHz, double highHz, size_t startSample) {
        const size_t n = std::min<size_t>(buf.size(), startSample + static_cast<size_t>(rate * 0.012));
        if (n <= startSample) return 0.0;
        double sum = 0.0;
        int bins = 0;
        std::ranges::for_each(std::views::iota(0, 24), [&](int step) {
            const double freq = lowHz + (highHz - lowHz) * (static_cast<double>(step) + 0.5) / 24.0;
            double re = 0.0;
            double im = 0.0;
            std::ranges::for_each(std::views::iota(startSample, n), [&](size_t i) {
                const double angle = 2.0 * std::numbers::pi * freq * static_cast<double>(i) / rate;
                re += static_cast<double>(buf[i]) * std::cos(angle);
                im -= static_cast<double>(buf[i]) * std::sin(angle);
            });
            sum += re * re + im * im;
            ++bins;
        });
        return sum / std::max(1, bins);
    };

    const auto snapLow = renderSnap(48000.0, 1100.0f);
    const auto snapMid = renderSnap(48000.0, 4500.0f);
    const auto snapHigh = renderSnap(48000.0, 11500.0f);

    // After the 0.65 ms skin snap (~32 samples at 48 kHz), the high-Q cavity pop dominates 1.85-3.4 kHz.
    const double cavityPower = bandPower(snapMid, 48000.0, 1850.0, 3400.0, 36);
    const double subCavityPower = bandPower(snapMid, 48000.0, 400.0, 1200.0, 36);
    const double airPower = bandPower(snapMid, 48000.0, 6500.0, 11000.0, 36);
    REQUIRE(cavityPower > subCavityPower * 4.0);
    REQUIRE(cavityPower > airPower * 4.0);

    // Crisp 0.65 ms skin snap concentrates upper-band contact energy in the first 0.75 ms vs after 1.5 ms.
    const double earlySkinHf = bandPower(snapMid, 48000.0, 4800.0, 8000.0, 0);
    const double lateSkinHf = bandPower(snapMid, 48000.0, 4800.0, 8000.0, 72);
    REQUIRE(earlySkinHf > lateSkinHf * 6.0);

    // Click Freq tunes the cavity centroid inside 1.85-3.4 kHz.
    const double lowUpperRatio = bandPower(snapLow, 48000.0, 2650.0, 3400.0, 36)
        / std::max(1.0e-12, bandPower(snapLow, 48000.0, 1850.0, 2400.0, 36));
    const double highUpperRatio = bandPower(snapHigh, 48000.0, 2650.0, 3400.0, 36)
        / std::max(1.0e-12, bandPower(snapHigh, 48000.0, 1850.0, 2400.0, 36));
    REQUIRE(highUpperRatio > lowUpperRatio * 3.0);

    // Onset peak and rate-normalized energy hold across 48 kHz, 96 kHz, and 192 kHz.
    const auto peakAndEnergy = [](const std::vector<float>& buf, double rate) {
        float peak = 0.0f;
        double energy = 0.0;
        std::ranges::for_each(buf, [&](float s) {
            peak = std::max(peak, std::abs(s));
            energy += static_cast<double>(s) * s;
        });
        return std::pair{ 20.0 * std::log10(std::max(1.0e-12f, peak)), 10.0 * std::log10(std::max(1.0e-20, energy / rate)) };
    };
    const auto [refPeak, refEnergy] = peakAndEnergy(snapMid, 48000.0);
    const auto [peak96, energy96] = peakAndEnergy(renderSnap(96000.0, 4500.0f), 96000.0);
    const auto [peak192, energy192] = peakAndEnergy(renderSnap(192000.0, 4500.0f), 192000.0);
    CHECK(std::abs(peak96 - refPeak) < 1.0);
    CHECK(std::abs(energy96 - refEnergy) < 0.6);
    CHECK(std::abs(peak192 - refPeak) < 1.0);
    CHECK(std::abs(energy192 - refEnergy) < 0.6);
}

TEST_CASE("preShiftMs shifts main impact, builds crescendo bursts, and ramps filtered pre-scoop air into Pre-clap", "[core][synth][preshift]") {
    REQUIRE(ClapSynth::kMaxHands == 16);

    ClapSynth synth;
    synth.prepare(48000.0);
    ClapSynthSettings shifted;
    shifted.preShiftMs = 40.0f;
    shifted.preClapCount = 5;
    shifted.crowdDensity = 0.6f;
    shifted.preClapLevel = 0.9f;
    shifted.preClapDecayMs = 6.0f;
    synth.trigger(shifted, kBaseNote, 1.0f);

    int mainHitSample = -1;
    double bodyBeforeMain = 0.0;
    double bodyAfterMain = 0.0;
    double preEarly = 0.0;
    double preLateLead = 0.0;
    std::ranges::for_each(std::views::iota(0, 3200), [&](int i) {
        bool mainStarted = false;
        std::array<StereoFrame, 4> comp{};
        [[maybe_unused]] const auto mix = synth.processSample(shifted, &mainStarted, &comp);
        if (mainStarted) mainHitSample = i;
        const double bodyE = static_cast<double>(comp[0].left) * comp[0].left + static_cast<double>(comp[1].left) * comp[1].left
            + static_cast<double>(comp[2].left) * comp[2].left;
        const double preE = static_cast<double>(comp[3].left) * comp[3].left + static_cast<double>(comp[3].right) * comp[3].right;
        if (i < 1920) bodyBeforeMain += bodyE;
        if (i >= 1920 && i < 2600) bodyAfterMain += bodyE;
        if (i < 640) preEarly += preE;
        if (i >= 1280 && i < 1920) preLateLead += preE;
    });

    REQUIRE(mainHitSample == 1920);
    REQUIRE(bodyBeforeMain == 0.0);
    REQUIRE(bodyAfterMain > 0.01);
    REQUIRE(preLateLead > preEarly * 1.8);

    // Even with zero discrete bursts, preShiftMs adds the aspirated pre-scoop air ramp into Pre-clap peaking at mainStartSamples_.
    ClapSynth scoopSynth;
    scoopSynth.prepare(48000.0);
    ClapSynthSettings scoopOnly;
    scoopOnly.preClapCount = 0;
    scoopOnly.preShiftMs = 45.0f;
    scoopOnly.preClapLevel = 1.0f;
    scoopOnly.layers[3].solo = true;
    scoopSynth.trigger(scoopOnly, kBaseNote, 1.0f);

    double scoopFirstThird = 0.0;
    double scoopFinalThird = 0.0;
    std::ranges::for_each(std::views::iota(0, 2160), [&](int i) {
        const auto frame = scoopSynth.processSample(scoopOnly);
        const double e = static_cast<double>(frame.left) * frame.left + static_cast<double>(frame.right) * frame.right;
        if (i < 720) scoopFirstThird += e;
        if (i >= 1440) scoopFinalThird += e;
    });
    REQUIRE(scoopFinalThird > 1.0e-5);
    REQUIRE(scoopFinalThird > scoopFirstThird * 6.0);
}

TEST_CASE("crowdDensity scales staggered ensemble hands up to 16 with wide Haas stereo and varied formants", "[core][synth][crowd]") {
    ClapSynthSettings base;
    base.preClapCount = 5;
    base.crowdDensity = 0.0f;
    REQUIRE(totalHandCount(base) == 5);
    base.crowdDensity = 1.0f;
    REQUIRE(totalHandCount(base) == ClapSynth::kMaxHands);

    const auto renderCrowd = [](float crowd) {
        ClapSynth synth;
        synth.prepare(48000.0);
        ClapSynthSettings s;
        s.preClapCount = 2;
        s.preClapSpreadMs = 2.0f;
        s.preClapDecayMs = 4.0f;
        s.preClapFlamSpread = 0.0f;
        s.preClapLevel = 0.9f;
        s.crowdDensity = crowd;
        s.layers[3].solo = true;
        std::vector<float> left, right;
        synth.renderBlock(left, right, s, 1.0f, kBaseNote);
        return std::pair{ left, right };
    };

    const auto [tightL, tightR] = renderCrowd(0.0f);
    const auto [crowdL, crowdR] = renderCrowd(1.0f);

    double tightSide = 0.0;
    std::ranges::for_each(std::views::iota(size_t{ 0 }, tightL.size()), [&](size_t i) {
        const double side = 0.5 * (static_cast<double>(tightL[i]) - tightR[i]);
        tightSide += side * side;
    });

    double crowdMid = 0.0;
    double crowdSide = 0.0;
    double crowdRattleWindow = 0.0;
    double tightRattleWindow = 0.0;
    std::ranges::for_each(std::views::iota(size_t{ 0 }, crowdL.size()), [&](size_t i) {
        const double mid = 0.5 * (static_cast<double>(crowdL[i]) + crowdR[i]);
        const double side = 0.5 * (static_cast<double>(crowdL[i]) - crowdR[i]);
        crowdMid += mid * mid;
        crowdSide += side * side;
        if (i >= 520 && i < 1680) crowdRattleWindow += static_cast<double>(crowdL[i]) * crowdL[i] + static_cast<double>(crowdR[i]) * crowdR[i];
        if (i >= 520 && i < 1680 && i < tightL.size()) {
            tightRattleWindow += static_cast<double>(tightL[i]) * tightL[i] + static_cast<double>(tightR[i]) * tightR[i];
        }
    });

    REQUIRE(tightSide < 1.0e-10);
    REQUIRE(crowdMid > 1.0e-4);
    REQUIRE(crowdSide > crowdMid * 0.12);
    REQUIRE(crowdRattleWindow > tightRattleWindow * 8.0 + 1.0e-5);
}

TEST_CASE("palmFormant shifts dual-cavity body resonances between cupped and flat palm voicings while 0 leaves legacy output intact", "[core][synth][formant]") {
    const auto renderBody = [](float formant) {
        ClapSynth synth;
        synth.prepare(48000.0);
        ClapSynthSettings settings;
        settings.preClapCount = 0;
        settings.layers[0].solo = true;
        settings.toneLevel = 0.9f;
        settings.toneQ = 2.4f;
        settings.toneDecayMs = 180.0f;
        settings.toneHPF = 120.0f;
        settings.toneLPF = 18000.0f;
        settings.impactPunch = 0.0f;
        settings.palmFormant = formant;
        std::vector<float> left, right;
        synth.renderBlock(left, right, settings, 1.0f, kBaseNote);
        return left;
    };

    const auto cupped = renderBody(-1.0f);
    const auto neutralA = renderBody(0.0f);
    const auto neutralB = renderBody(0.0f);
    const auto flat = renderBody(1.0f);
    REQUIRE(neutralA == neutralB);
    REQUIRE(cupped != neutralA);
    REQUIRE(flat != neutralA);

    const auto bandEnergy = [](const std::vector<float>& sig, double lowHz, double highHz) {
        const size_t n = std::min<size_t>(sig.size(), 4096);
        double total = 0.0;
        std::ranges::for_each(std::views::iota(0, 16), [&](int step) {
            const double freq = lowHz + (highHz - lowHz) * (static_cast<double>(step) + 0.5) / 16.0;
            double re = 0.0;
            double im = 0.0;
            std::ranges::for_each(std::views::iota(size_t{ 0 }, n), [&](size_t i) {
                const double angle = 2.0 * std::numbers::pi * freq * static_cast<double>(i) / 48000.0;
                re += static_cast<double>(sig[i]) * std::cos(angle);
                im -= static_cast<double>(sig[i]) * std::sin(angle);
            });
            total += re * re + im * im;
        });
        return total;
    };

    const double cuppedRatio = bandEnergy(cupped, 1750.0, 2300.0) / std::max(1.0e-12, bandEnergy(cupped, 850.0, 1250.0));
    const double neutralRatio = bandEnergy(neutralA, 1750.0, 2300.0) / std::max(1.0e-12, bandEnergy(neutralA, 850.0, 1250.0));
    const double flatRatio = bandEnergy(flat, 1750.0, 2300.0) / std::max(1.0e-12, bandEnergy(flat, 850.0, 1250.0));

    REQUIRE(cuppedRatio < neutralRatio * 0.65);
    REQUIRE(flatRatio > neutralRatio * 1.5);
}
