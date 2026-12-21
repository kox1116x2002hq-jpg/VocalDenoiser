// SPDX-License-Identifier: Proprietary
// Host-visible parameters (IDs are stable: changing one breaks saved projects).
#pragma once

#include "vd/Params.h"

#include <juce_audio_processors/juce_audio_processors.h>

namespace vdplug {

juce::AudioProcessorValueTreeState::ParameterLayout createLayout();

// Reads the current parameter values into the engine's plain struct (real-time safe).
class ParameterReader
{
public:
    explicit ParameterReader (juce::AudioProcessorValueTreeState& state);
    ~ParameterReader();
    vd::Params read() const noexcept;

private:
    struct Ptrs;
    std::unique_ptr<Ptrs> p;
};

} // namespace vdplug
