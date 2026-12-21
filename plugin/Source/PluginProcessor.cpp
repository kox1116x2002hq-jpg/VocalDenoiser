// SPDX-License-Identifier: Proprietary
#include "PluginProcessor.h"
#include "PluginEditor.h"

VocalDenoiserProcessor::VocalDenoiserProcessor()
    : AudioProcessor (BusesProperties()
                          .withInput ("Input", juce::AudioChannelSet::stereo(), true)
                          .withOutput ("Output", juce::AudioChannelSet::stereo(), true)),
      apvts (*this, nullptr, "VocalDenoiser", vdplug::createLayout()),
      reader (apvts)
{
}

VocalDenoiserProcessor::~VocalDenoiserProcessor()
{
    cancelPendingUpdate();
}

bool VocalDenoiserProcessor::isBusesLayoutSupported (const BusesLayout& layouts) const
{
    const auto in = layouts.getMainInputChannelSet(), out = layouts.getMainOutputChannelSet();
    if (in != out)
        return false;
    return out == juce::AudioChannelSet::mono() || out == juce::AudioChannelSet::stereo();
}

void VocalDenoiserProcessor::prepareEngine()
{
    // Called with the audio callback stopped (prepareToPlay, or suspended processing).
    const auto p = reader.read();
    std::vector<double> keep;
    if (engine.denoiser().hasLearnedProfile() && (int) engine.denoiser().mode() == (int) p.latencyMode)
        keep = engine.denoiser().learnedProfile();

    engine.setParams (p);
    engine.prepare (lastSampleRate, lastBlockSize, juce::jmax (1, getTotalNumOutputChannels()));
    preparedMode = (int) p.latencyMode;

    {
        const juce::ScopedLock sl (profileLock);
        if (! pendingProfile.empty() && pendingProfileMode == (int) p.latencyMode
            && (int) pendingProfile.size() == engine.denoiser().numBins())
            keep = pendingProfile;
    }
    if (! keep.empty())
        engine.denoiser().setLearnedProfile (keep, 1);
    profileAvailable = engine.denoiser().hasLearnedProfile();

    const int lat = engine.latencyFor (p);
    wantedLatency = lat;
    setLatencySamples (lat);
}

void VocalDenoiserProcessor::prepareToPlay (double sampleRate, int samplesPerBlock)
{
    lastSampleRate = sampleRate;
    lastBlockSize = juce::jmax (1, samplesPerBlock);
    prepareEngine();
}

void VocalDenoiserProcessor::handleAsyncUpdate()
{
    // Latency mode changes need new STFT buffers: rebuild with the audio callback held off.
    if (reader.read().latencyMode != (vd::LatencyMode) preparedMode.load())
    {
        suspendProcessing (true);
        prepareEngine();
        suspendProcessing (false);
    }
    else if (wantedLatency.load() != getLatencySamples())
    {
        setLatencySamples (wantedLatency.load());
    }
}

void VocalDenoiserProcessor::processBlock (juce::AudioBuffer<float>& buffer, juce::MidiBuffer&)
{
    juce::ScopedNoDenormals noDenormals;

    const int numCh = juce::jmin (buffer.getNumChannels(), getTotalNumOutputChannels(), vd::kMaxChannels);
    const int n = buffer.getNumSamples();
    for (int c = getTotalNumInputChannels(); c < buffer.getNumChannels(); ++c)
        buffer.clear (c, 0, n);

    auto p = reader.read();
    bool needUpdate = false;
    if ((int) p.latencyMode != preparedMode.load())
    {
        p.latencyMode = (vd::LatencyMode) preparedMode.load();   // keep running until rebuilt
        needUpdate = true;
    }
    engine.setParams (p);

    // Turning a look-ahead stage on or off changes the latency; tell the host from the
    // message thread.
    const int lat = engine.latencyFor (p);
    if (lat != wantedLatency.load())
    {
        wantedLatency = lat;
        needUpdate = true;
    }
    if (needUpdate)
        triggerAsyncUpdate();

    if (n > 0 && numCh > 0)
        engine.process (buffer.getArrayOfWritePointers(), numCh, n);

    profileAvailable = engine.denoiser().hasLearnedProfile();
}

juce::AudioProcessorEditor* VocalDenoiserProcessor::createEditor()
{
    return new VocalDenoiserEditor (*this);
}

void VocalDenoiserProcessor::getStateInformation (juce::MemoryBlock& destData)
{
    auto st = apvts.copyState();
    st.setProperty ("learn", false, nullptr);   // never restore a project in "learning" state
    st.removeChild (st.getChildWithName ("NoiseProfile"), nullptr);

    if (engine.denoiser().hasLearnedProfile())
    {
        const auto& prof = engine.denoiser().learnedProfile();
        juce::MemoryBlock mb (prof.data(), prof.size() * sizeof (double));
        juce::ValueTree np ("NoiseProfile");
        np.setProperty ("mode", (int) engine.denoiser().mode(), nullptr);
        np.setProperty ("bins", (int) prof.size(), nullptr);
        np.setProperty ("data", mb.toBase64Encoding(), nullptr);
        st.appendChild (np, nullptr);
    }

    if (auto xml = st.createXml())
        copyXmlToBinary (*xml, destData);
}

void VocalDenoiserProcessor::setStateInformation (const void* data, int sizeInBytes)
{
    auto xml = getXmlFromBinary (data, sizeInBytes);
    if (xml == nullptr || ! xml->hasTagName (apvts.state.getType()))
        return;

    auto st = juce::ValueTree::fromXml (*xml);
    const auto np = st.getChildWithName ("NoiseProfile");
    if (np.isValid())
    {
        juce::MemoryBlock mb;
        if (mb.fromBase64Encoding (np["data"].toString()))
        {
            std::vector<double> prof (mb.getSize() / sizeof (double));
            std::memcpy (prof.data(), mb.getData(), prof.size() * sizeof (double));
            const juce::ScopedLock sl (profileLock);
            pendingProfile = std::move (prof);
            pendingProfileMode = (int) np["mode"];
        }
        st.removeChild (np, nullptr);
    }
    apvts.replaceState (st);

    // Apply the restored profile right away if the engine is already running.
    suspendProcessing (true);
    prepareEngine();
    suspendProcessing (false);
}

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter()
{
    return new VocalDenoiserProcessor();
}
