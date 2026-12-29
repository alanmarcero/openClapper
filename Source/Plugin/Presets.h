#pragma once

#include <juce_audio_processors/juce_audio_processors.h>
#include <utility>
#include <vector>

namespace openclapper::presets {

// Original 56 dance claps plus 32 corpus-calibrated house, pop, dubstep, synthwave, crowd, world, and pre-shifted claps.
inline constexpr int kFactoryProgramCount = 88;

struct FactoryPreset {
    const char* name;
    std::vector<std::pair<juce::String, float>> values;
};

const std::vector<FactoryPreset>& factoryPresets();
void apply(const FactoryPreset& preset, juce::AudioProcessorValueTreeState& state,
           const juce::StringArray& lockedIds = {});

} // namespace openclapper::presets
