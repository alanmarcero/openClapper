#include "ClapEngine.h"
#include <algorithm>
#include <catch2/catch_test_macros.hpp>
#include <cmath>
#include <iterator>
#include <numbers>
#include <ranges>

using namespace openclapper::core;

TEST_CASE("ClapEngine responds to MIDI trigger and processes audio", "[core][engine]") {
    ClapEngine engine;
    engine.prepare(48000.0);

    EngineSettings settings;
    Transport transport;
    transport.bpm = 138.0;

    std::vector<MidiTrigger> triggers = {
        { .sampleOffset = 10, .noteNumber = 69, .velocity = 0.9f, .audition = false }
    };

    std::vector<float> left(256, 0.0f);
    std::vector<float> right(256, 0.0f);
    float* channels[2] = { left.data(), right.data() };

    engine.process(settings, transport, triggers, channels, 2, 256);

    REQUIRE(engine.triggerSerial() == 1);
    REQUIRE(engine.currentPeak() > 0.0f);
    REQUIRE(engine.currentClapProgress() < 1.0f);
}

TEST_CASE("ClapEngine responds to MIDI CC 74 brightness sweep", "[core][engine]") {
    ClapEngine engine;
    engine.prepare(48000.0);

    EngineSettings settings;
    Transport transport;
    transport.bpm = 138.0;

    std::vector<MidiTrigger> triggers = {
        { .sampleOffset = 0, .noteNumber = 69, .velocity = 1.0f, .audition = false }
    };
    // CC 74 set to very low brightness (value 10)
    std::vector<MidiCcEvent> ccEvents = {
        { .sampleOffset = 0, .controller = 74, .value = 10 }
    };

    std::vector<float> leftDark(1024, 0.0f);
    std::vector<float> rightDark(1024, 0.0f);
    float* channelsDark[2] = { leftDark.data(), rightDark.data() };

    engine.process(settings, transport, triggers, channelsDark, 2, 1024, ccEvents);
    REQUIRE(engine.currentPeak() > 0.0f);
}

TEST_CASE("Rolls cancel on transport seeks rather than playing stale fills", "[performance]") {
    ClapEngine engine;
    engine.prepare(48000);
    EngineSettings settings;
    settings.rollDivision = 2;
    settings.rollHits = 4;
    Transport transport;
    transport.bpm = 120;
    transport.ppqPosition = 0.0;
    std::array<float, 64> left{}, right{};
    float* channels[]{left.data(), right.data()};
    const MidiTrigger trigger{};
    engine.process(settings, transport, std::span(&trigger, 1), channels, 2, 64);
    transport.ppqPosition = 16.0;
    engine.process(settings, transport, {}, channels, 2, 64);
    REQUIRE(engine.triggerSerial() == 1);
}

TEST_CASE("A new note at a seek starts a fresh roll", "[performance]") {
    ClapEngine engine;
    engine.prepare(48000);
    EngineSettings settings;
    settings.rollDivision = 2;
    settings.rollHits = 4;
    Transport transport;
    transport.bpm = 120;
    transport.ppqPosition = 0.0;
    std::vector<float> left(7000), right(7000);
    float* channels[]{left.data(), right.data()};
    engine.process(settings, transport, {}, channels, 2, 64);
    transport.ppqPosition = 16.0;
    engine.handleMidi(settings, transport, MidiTrigger{});
    engine.process(settings, transport, {}, channels, 2, 7000);
    REQUIRE(engine.triggerSerial() == 2);
}

TEST_CASE("A clap roll after an off-grid MIDI note repeats on the host grid", "[performance]") {
    ClapEngine engine;
    engine.prepare(48000.0);
    EngineSettings settings;
    settings.rollDivision = 2;
    settings.rollHits = 2;
    Transport transport;
    transport.bpm = 120.0;
    transport.ppqPosition = 348.125;
    std::vector<float> left(3000), right(3000);
    float* channels[]{left.data(), right.data()};

    SECTION("buffered MIDI") {
        const std::array<MidiTrigger, 1> triggers{{{0, 60, 1.0f}}};
        engine.process(settings, transport, triggers, channels, 2, 3000);
    }
    SECTION("streamed MIDI") {
        engine.handleMidi(settings, transport, {0, 60, 1.0f});
        engine.process(settings, transport, {}, channels, 2, 3000);
    }
    REQUIRE(engine.triggerSerial() == 1);

    transport.ppqPosition = 348.25;
    engine.process(settings, transport, {}, channels, 2, 1);
    REQUIRE(engine.triggerSerial() == 2);
}

TEST_CASE("Independent notes retain simultaneous rolls inside one MIDI block", "[performance]") {
    ClapEngine engine;
    engine.prepare(48000);
    EngineSettings settings;
    settings.rollDivision = 2;
    settings.rollHits = 2;
    Transport transport;
    transport.bpm = 120;
    std::array<MidiTrigger, 2> triggers{{{0, 60, 1.0f}, {1000, 69, 1.0f}}};
    std::vector<float> left(8000), right(8000);
    float* channels[]{left.data(), right.data()};
    engine.process(settings, transport, triggers, channels, 2, 8000);
    REQUIRE(engine.triggerSerial() == 4);
}

TEST_CASE("Streaming MIDI preserves delayed pre-clap effect timing", "[performance]") {
    ClapEngine streamed, buffered;
    streamed.prepare(48000);
    buffered.prepare(48000);
    EngineSettings settings;
    settings.effects.reverbGateMs = 20;
    settings.effects.reverbMix = 1;
    Transport transport;
    transport.bpm = 120;
    std::vector<float> leftA(12000), rightA(12000), leftB(12000), rightB(12000);
    float* channelsA[]{leftA.data(), rightA.data()};
    float* channelsB[]{leftB.data(), rightB.data()};
    const MidiTrigger trigger{};
    streamed.handleMidi(settings, transport, trigger);
    streamed.process(settings, transport, {}, channelsA, 2, 12000);
    buffered.process(settings, transport, std::span(&trigger, 1), channelsB, 2, 12000);
    float difference = 0;
    for (size_t sample = 0; sample < leftA.size(); ++sample)
        difference = std::max(difference, std::abs(leftA[sample] - leftB[sample]));
    REQUIRE(difference < 0.000001f);
}

TEST_CASE("Switching rolls Off cancels a pending fill", "[performance]") {
    ClapEngine engine;
    engine.prepare(48000);
    EngineSettings settings;
    settings.rollDivision = 2;
    settings.rollHits = 4;
    Transport transport;
    std::vector<float> left(24000), right(24000);
    float* channels[]{left.data(), right.data()};
    const MidiTrigger trigger{};
    engine.process(settings, transport, std::span(&trigger, 1), channels, 2, 64);
    settings.rollDivision = 0;
    engine.process(settings, transport, {}, channels, 2, 24000);
    REQUIRE(engine.triggerSerial() == 1);
}

TEST_CASE("A driven clap does not sit off centre or explode", "[core][engine][quality]") {
    ClapEngine engine;
    engine.prepare(48000.0);
    EngineSettings settings;
    settings.synth.preClapCount = 3;
    settings.synth.toneLevel = 0.6f;
    settings.synth.noiseLevel = 0.85f;
    settings.synth.clickLevel = 0.4f;
    settings.synth.impactPunch = 0.4f;
    settings.effects.distType = DistortionType::Tape;
    settings.effects.distDrive = 0.7f;
    settings.effects.distMix = 1.0f;
    settings.effects.distTone = 0.2f;
    settings.effects.compressor.mix = 0.0f;
    settings.effects.reverbMix = 0.0f;
    settings.effects.limiter.enabled = false;
    settings.effects.outputGainDb = 0.0f;

    constexpr int samples = 24000;
    std::vector<float> left(samples), right(samples);
    float* channels[]{left.data(), right.data()};
    Transport transport;
    const MidiTrigger trigger{};
    engine.process(settings, transport, std::span(&trigger, 1), channels, 2, samples);

    double mean = 0.0;
    float peak = 0.0f;
    for (int i = 0; i < samples; ++i) {
        REQUIRE(std::isfinite(left[i]));
        REQUIRE(std::isfinite(right[i]));
        mean += static_cast<double>(left[i]) + right[i];
        peak = std::max(peak, std::max(std::abs(left[i]), std::abs(right[i])));
    }
    mean /= static_cast<double>(samples) * 2.0;
    REQUIRE(peak > 0.02f);
    REQUIRE(std::abs(mean) < 2.0e-4);
}

TEST_CASE("A reversed clap ends on the beat it swells into", "[core][engine][reverse]") {
    const auto render = [](ReverseSyncMode mode) {
        ClapEngine engine;
        engine.prepare(48000.0);
        EngineSettings settings;
        settings.synth.noiseDecayMs = 30.0f;
        settings.synth.toneDecayMs = 20.0f;
        settings.zeroLatency = true;
        settings.effects.distMix = 0.0f;
        settings.effects.reverbMix = 0.0f;
        settings.effects.compressor.mix = 0.0f;
        settings.effects.limiter.enabled = false;
        settings.effects.reverseMode = mode;
        settings.effects.reverseMix = 1.0f;
        Transport transport;
        transport.bpm = 138.0;
        transport.ppqPosition = 0.0;
        const MidiTrigger trigger{};
        std::vector<float> left(24000, 0.0f), right(24000, 0.0f);
        float* channels[]{ left.data(), right.data() };
        engine.process(settings, transport, std::span(&trigger, 1), channels, 2, 24000);
        return left;
    };
    const auto reversed = render(ReverseSyncMode::BeatEnd);
    const auto forward = render(ReverseSyncMode::Off);
    int lastReversed = 0;
    for (int index = 0; index < static_cast<int>(reversed.size()); ++index)
        if (std::abs(reversed[static_cast<size_t>(index)] - forward[static_cast<size_t>(index)]) > 1.0e-6f) lastReversed = index;
    const double beatSample = 48000.0 * 60.0 / 138.0;
    CHECK(std::abs(lastReversed - beatSample) < 48.0);
}

TEST_CASE("A choked clap fades out instead of stopping in one sample", "[core][engine]") {
    // A loud clap with a long noise tail, then a quiet clap in the same choke group 100 ms later.
    ClapEngine engine;
    engine.prepare(48000.0);
    EngineSettings settings;
    settings.chokeGroup = 1;
    settings.zeroLatency = true;
    settings.synth.noiseDecayMs = 600.0f;
    settings.effects.distMix = 0.0f;
    settings.effects.reverbMix = 0.0f;
    settings.effects.compressor.mix = 0.0f;
    settings.effects.limiter.enabled = false;
    const std::vector<MidiTrigger> triggers{ { .sampleOffset = 0, .noteNumber = 69, .velocity = 1.0f },
                                             { .sampleOffset = 4800, .noteNumber = 69, .velocity = 0.02f } };
    std::vector<float> left(9600, 0.0f);
    std::vector<float> right(9600, 0.0f);
    float* channels[2] = { left.data(), right.data() };
    engine.process(settings, Transport{}, triggers, channels, 2, 9600);

    const auto rms = [&left](int from, int to) {
        double sum = 0.0;
        for (int index = from; index < to; ++index) sum += static_cast<double>(left[index]) * left[index];
        return std::sqrt(sum / (to - from));
    };
    const double before = rms(4800 - 72, 4800);
    REQUIRE(before > 1.0e-3);
    CHECK(rms(4800, 4800 + 72) > 0.5 * before);
    CHECK(rms(4800 + 192, 4800 + 480) < 0.2 * before);
}

TEST_CASE("An output gain step ramps instead of jumping", "[core][engine][gain]") {
    // Both engines play the same clap. One steps from 0 dB to +12 dB after 512 samples.
    const float boost = std::pow(10.0f, 12.0f / 20.0f);
    const auto render = [](float laterGainDb) {
        ClapEngine engine;
        engine.prepare(48000.0);
        EngineSettings settings;
        settings.effects.limiter.enabled = false;
        const MidiTrigger trigger{};
        Transport transport;
        std::vector<float> left(2048), right(2048);
        float* first[]{ left.data(), right.data() };
        float* second[]{ left.data() + 512, right.data() + 512 };
        engine.process(settings, transport, std::span(&trigger, 1), first, 2, 512);
        settings.effects.outputGainDb = laterGainDb;
        engine.process(settings, transport, {}, second, 2, 1536);
        return left;
    };
    const auto steady = render(0.0f);
    const auto stepped = render(12.0f);
    REQUIRE(std::abs(steady[512]) > 1.0e-4f);
    for (size_t i = 512; i < 520; ++i) CHECK(std::abs(stepped[i]) <= 1.1f * std::abs(steady[i]));
    // The ramp from 1 to 3.98 ends after 716 samples.
    REQUIRE(std::abs(steady[1400]) > 1.0e-4f);
    for (size_t i = 1400; i < 1408; ++i) CHECK(std::abs(stepped[i] - steady[i] * boost) < 1.0e-5f);
}

TEST_CASE("ClapEngine renders 24 overlapping voices cleanly without stealing", "[core][engine][polyphony]") {
    REQUIRE(ClapEngine::kMaxVoices == 24);
    ClapEngine engine;
    engine.prepare(48000.0);

    EngineSettings settings;
    settings.zeroLatency = true;
    settings.synth.ampEnabled = true;
    settings.synth.ampAttackMs = 0.0f;
    settings.synth.ampDecayMs = 0.0f;
    settings.synth.ampSustain = 1.0f;
    settings.synth.ampReleaseMs = 0.0f;
    settings.effects.reverbMix = 0.0f;
    settings.effects.distMix = 0.0f;
    settings.effects.compressor.mix = 0.0f;
    settings.effects.limiter.enabled = false;

    std::vector<MidiTrigger> noteOns;
    noteOns.reserve(ClapEngine::kMaxVoices);
    std::ranges::transform(std::views::iota(0, static_cast<int>(ClapEngine::kMaxVoices)),
                           std::back_inserter(noteOns),
                           [](int i) { return MidiTrigger{ .sampleOffset = i, .noteNumber = 48 + i, .velocity = 0.8f }; });

    constexpr int blockSamples = 1024;
    std::vector<float> left(blockSamples, 0.0f), right(blockSamples, 0.0f);
    float* channels[2] = { left.data(), right.data() };
    engine.process(settings, Transport{}, noteOns, channels, 2, blockSamples);

    REQUIRE(engine.triggerSerial() == ClapEngine::kMaxVoices);
    REQUIRE(std::ranges::all_of(left, [](float s) { return std::isfinite(s); }));
    REQUIRE(std::ranges::all_of(right, [](float s) { return std::isfinite(s); }));
    REQUIRE(engine.currentPeak() > 0.01f);

    // Release the 23 newer notes; only the oldest voice remains if all 24 fit without stealing.
    std::vector<MidiTrigger> releaseNewer;
    releaseNewer.reserve(ClapEngine::kMaxVoices - 1);
    std::ranges::transform(std::views::iota(1, static_cast<int>(ClapEngine::kMaxVoices)),
                           std::back_inserter(releaseNewer),
                           [](int i) { return MidiTrigger{ .sampleOffset = 0, .noteNumber = 48 + i, .noteOff = true }; });
    engine.process(settings, Transport{}, releaseNewer, channels, 2, blockSamples);
    engine.process(settings, Transport{}, {}, channels, 2, blockSamples);

    REQUIRE(std::ranges::all_of(left, [](float s) { return std::isfinite(s); }));
    REQUIRE(std::ranges::all_of(right, [](float s) { return std::isfinite(s); }));
    REQUIRE(engine.currentPeak() > 1.0e-3f);

    const std::array<MidiTrigger, 1> releaseOldest{ { { .sampleOffset = 0, .noteNumber = 48, .noteOff = true } } };
    engine.process(settings, Transport{}, releaseOldest, channels, 2, blockSamples);
    engine.process(settings, Transport{}, {}, channels, 2, blockSamples);
    REQUIRE(engine.currentPeak() < 1.0e-6f);
}
