// SPDX-License-Identifier: Proprietary
// Helpers for the plugin state (project save / restore). Message thread only.
#pragma once

#include <juce_data_structures/juce_data_structures.h>

#include <vector>

namespace vdplug {

// Sets the value of the parameter child <PARAM id="paramId" value="..."/> that
// AudioProcessorValueTreeState::copyState() writes. Returns false if there is no such child.
bool setParamValue (juce::ValueTree& state, const juce::String& paramId, float value);

// Builds the <NoiseProfile> child from a profile.
juce::ValueTree encodeNoiseProfile (const std::vector<double>& profile, int mode);

// Decodes and validates a <NoiseProfile> child: Base64 must decode to a non-empty whole
// number of doubles, equal in count to the "bins" property, every value finite and >= 0.
// On failure out is left empty and false is returned.
bool decodeNoiseProfile (const juce::ValueTree& np, std::vector<double>& out, int& mode);

} // namespace vdplug
