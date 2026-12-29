#pragma once

#include <juce_audio_processors/juce_audio_processors.h>
#include <utility>
#include <vector>

namespace openclapper::presets {

// 128 sample-calibrated factory claps across Uplifting, Trance, Club, Psy, Progressive, Pre-Shifted, Crowd & Ensemble, and Classic Trance.
inline constexpr int kFactoryProgramCount = 128;

struct FactoryPreset {
    const char* name;
    std::vector<std::pair<juce::String, float>> values;
};

const std::vector<FactoryPreset>& factoryPresets();
void apply(const FactoryPreset& preset, juce::AudioProcessorValueTreeState& state,
           const juce::StringArray& lockedIds = {});

} // namespace openclapper::presets
