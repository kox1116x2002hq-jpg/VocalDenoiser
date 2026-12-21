// SPDX-License-Identifier: Proprietary
#include "PluginEditor.h"

VocalDenoiserEditor::VocalDenoiserEditor (VocalDenoiserProcessor& p)
    : AudioProcessorEditor (p), proc (p), generic (p)
{
    addAndMakeVisible (generic);
    addAndMakeVisible (status);
    status.setJustificationType (juce::Justification::centredLeft);
    setResizable (true, true);
    setResizeLimits (420, 360, 1200, 1400);
    setSize (520, 720);
    timerCallback();
    startTimerHz (4);
}

void VocalDenoiserEditor::paint (juce::Graphics& g)
{
    g.fillAll (getLookAndFeel().findColour (juce::ResizableWindow::backgroundColourId));
}

void VocalDenoiserEditor::resized()
{
    auto r = getLocalBounds();
    status.setBounds (r.removeFromTop (28).reduced (8, 2));
    generic.setBounds (r);
}

void VocalDenoiserEditor::timerCallback()
{
    const int lat = proc.currentLatencySamples();
    const double ms = 1000.0 * lat / juce::jmax (1.0, proc.currentSampleRate());
    status.setText (juce::String ("Latency: ") + juce::String (lat) + " samples (" + juce::String (ms, 1) + " ms)"
                        + "   Noise profile: " + (proc.hasNoiseProfile() ? "learned" : "none"),
                    juce::dontSendNotification);
}
