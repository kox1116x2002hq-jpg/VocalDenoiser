// SPDX-License-Identifier: Proprietary
#pragma once

#include "Parameters.h"
#include "vd/Engine.h"

#include <juce_audio_processors/juce_audio_processors.h>

class VocalDenoiserProcessor final : public juce::AudioProcessor,
                                     private juce::AsyncUpdater
{
public:
    VocalDenoiserProcessor();
    ~VocalDenoiserProcessor() override;

    void prepareToPlay (double sampleRate, int samplesPerBlock) override;
    void releaseResources() override {}
    bool isBusesLayoutSupported (const BusesLayout& layouts) const override;
    void processBlock (juce::AudioBuffer<float>&, juce::MidiBuffer&) override;
    using AudioProcessor::processBlock;

    juce::AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override { return true; }

    const juce::String getName() const override { return JucePlugin_Name; }
    bool acceptsMidi() const override { return false; }
    bool producesMidi() const override { return false; }
    bool isMidiEffect() const override { return false; }
    double getTailLengthSeconds() const override { return 0.0; }

    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram (int) override {}
    const juce::String getProgramName (int) override { return {}; }
    void changeProgramName (int, const juce::String&) override {}

    void getStateInformation (juce::MemoryBlock& destData) override;
    void setStateInformation (const void* data, int sizeInBytes) override;

    juce::AudioProcessorValueTreeState& state() noexcept { return apvts; }

    // For the editor's status line (read on the message thread, approximate is fine).
    int currentLatencySamples() const noexcept { return getLatencySamples(); }
    double currentSampleRate() const noexcept { return lastSampleRate; }
    bool hasNoiseProfile() const noexcept { return profileAvailable.load(); }

private:
    void handleAsyncUpdate() override;
    void prepareEngine();

    juce::AudioProcessorValueTreeState apvts;
    vdplug::ParameterReader reader;
    vd::Engine engine;

    double lastSampleRate = 48000.0;
    int lastBlockSize = 512;
    std::atomic<int> preparedMode { 0 };
    std::atomic<int> wantedLatency { 0 };
    std::atomic<bool> profileAvailable { false };

    juce::CriticalSection profileLock;      // guards pendingProfile (message thread only)
    std::vector<double> pendingProfile;
    int pendingProfileMode = -1;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (VocalDenoiserProcessor)
};
