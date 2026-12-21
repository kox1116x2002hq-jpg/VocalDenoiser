// SPDX-License-Identifier: Proprietary
// v1 editor: JUCE's generic parameter editor plus a status line (latency, noise profile).
// A custom UI with spectrum and noise-profile display is planned for a later step.
#pragma once

#include "PluginProcessor.h"

#include <juce_audio_processors/juce_audio_processors.h>

class VocalDenoiserEditor final : public juce::AudioProcessorEditor, private juce::Timer
{
public:
    explicit VocalDenoiserEditor (VocalDenoiserProcessor&);
    void paint (juce::Graphics&) override;
    void resized() override;

private:
    void timerCallback() override;

    VocalDenoiserProcessor& proc;
    juce::GenericAudioProcessorEditor generic;
    juce::Label status;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (VocalDenoiserEditor)
};
