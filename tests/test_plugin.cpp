// SPDX-License-Identifier: Proprietary
// Plugin-level tests: state save / restore (Learn, noise profile, corrupt data) and reading the
// state while the audio thread runs. Self-contained like test_dsp.cpp.
#include "PluginProcessor.h"
#include "StateCodec.h"

#include <juce_events/juce_events.h>

#include <atomic>
#include <cmath>
#include <cstdio>
#include <limits>
#include <memory>
#include <random>
#include <string>
#include <thread>

namespace {

int failures = 0;

void check (bool ok, const std::string& name)
{
    std::printf ("[%s] %s\n", ok ? "PASS" : "FAIL", name.c_str());
    if (! ok) ++failures;
}

std::unique_ptr<VocalDenoiserProcessor> makeProcessor()
{
    std::unique_ptr<VocalDenoiserProcessor> p (dynamic_cast<VocalDenoiserProcessor*> (createPluginFilter()));
    p->setPlayConfigDetails (2, 2, 48000.0, 512);
    p->prepareToPlay (48000.0, 512);
    p->state().getParameter ("denoiseOn")->setValueNotifyingHost (1.0f);   // Learn works inside Denoise
    return p;
}

void setParam (VocalDenoiserProcessor& p, const char* id, float normalised)
{
    p.state().getParameter (id)->setValueNotifyingHost (normalised);
}

void processNoise (VocalDenoiserProcessor& p, int blocks, std::mt19937& rng)
{
    std::normal_distribution<float> g (0.0f, 0.05f);
    juce::AudioBuffer<float> buf (2, 512);
    juce::MidiBuffer midi;
    for (int b = 0; b < blocks; ++b)
    {
        for (int c = 0; c < 2; ++c)
            for (int i = 0; i < 512; ++i)
                buf.setSample (c, i, g (rng));
        p.processBlock (buf, midi);
    }
}

std::unique_ptr<juce::XmlElement> stateXml (VocalDenoiserProcessor& p)
{
    juce::MemoryBlock mb;
    p.getStateInformation (mb);
    return juce::AudioProcessor::getXmlFromBinary (mb.getData(), (int) mb.getSize());
}

float learnValueIn (const juce::XmlElement& xml)
{
    for (auto* e : xml.getChildWithTagNameIterator ("PARAM"))
        if (e->getStringAttribute ("id") == "learn")
            return (float) e->getDoubleAttribute ("value", -1.0);
    return -1.0f;
}

void restore (VocalDenoiserProcessor& p, const juce::XmlElement& xml)
{
    juce::MemoryBlock mb;
    juce::AudioProcessor::copyXmlToBinary (xml, mb);
    p.setStateInformation (mb.getData(), (int) mb.getSize());
}

} // namespace

int main()
{
    juce::ScopedJuceInitialiser_GUI juceInit;
    std::mt19937 rng (7);

    // 1. Learn held on while saving: saved and restored as off (also for old projects).
    {
        auto p = makeProcessor();
        setParam (*p, "learn", 1.0f);
        auto xml = stateXml (*p);
        check (xml != nullptr && std::abs (learnValueIn (*xml)) < 1e-6f, "Saved state stores learn = 0 in its PARAM child");

        // A v0.1 project that stored learn = 1.
        for (auto* e : xml->getChildWithTagNameIterator ("PARAM"))
            if (e->getStringAttribute ("id") == "learn")
                e->setAttribute ("value", 1.0);
        auto q = makeProcessor();
        restore (*q, *xml);
        check (q->state().getRawParameterValue ("learn")->load() < 0.5f, "Restoring a project saved with learn = 1 starts with learn off");
    }

    // 2. A learned profile survives save / restore.
    {
        auto p = makeProcessor();
        setParam (*p, "learn", 1.0f);
        processNoise (*p, 40, rng);
        setParam (*p, "learn", 0.0f);
        processNoise (*p, 4, rng);
        auto xml = stateXml (*p);
        const bool saved = xml != nullptr && xml->getChildByName ("NoiseProfile") != nullptr;
        auto q = makeProcessor();
        if (xml) restore (*q, *xml);
        check (p->hasNoiseProfile() && saved && q->hasNoiseProfile(), "Learned noise profile is saved and restored");
    }

    // 3. Corrupt / mismatched noise profiles are ignored without crashing (run under ASan/UBSan).
    {
        auto base = makeProcessor();
        auto good = stateXml (*base);
        struct Case { const char* name; juce::String data; int bins; };
        juce::MemoryBlock three (3), fourDoubles (4 * sizeof (double));
        const double nan = std::numeric_limits<double>::quiet_NaN();
        juce::MemoryBlock withNan (&nan, sizeof nan);
        const Case cases[] = {
            { "empty data", "", 1 },
            { "not Base64", "!!!***not base64***", 1 },
            { "size not a multiple of 8", three.toBase64Encoding(), 1 },
            { "bins mismatch", fourDoubles.toBase64Encoding(), 5 },
            { "bins zero", fourDoubles.toBase64Encoding(), 0 },
            { "NaN value", withNan.toBase64Encoding(), 1 },
        };
        bool allIgnored = true;
        for (const auto& c : cases)
        {
            auto xml = std::make_unique<juce::XmlElement> (*good);
            auto* np = xml->createNewChildElement ("NoiseProfile");
            np->setAttribute ("mode", 0);
            np->setAttribute ("bins", c.bins);
            np->setAttribute ("data", c.data);
            auto q = makeProcessor();
            restore (*q, *xml);
            const bool ignored = ! q->hasNoiseProfile();
            if (! ignored) std::printf ("    not ignored: %s\n", c.name);
            allIgnored = allIgnored && ignored;
        }
        check (allIgnored, "Corrupt noise profile data (6 cases) is ignored safely");

        std::vector<double> out;
        int mode = -1;
        juce::ValueTree np ("NoiseProfile");
        np.setProperty ("mode", 0, nullptr);
        np.setProperty ("bins", 1, nullptr);
        np.setProperty ("data", "", nullptr);
        check (! vdplug::decodeNoiseProfile (np, out, mode) && out.empty(), "decodeNoiseProfile rejects empty data");
    }

    // 4. getStateInformation from another thread while the audio thread learns and processes.
    {
        auto p = makeProcessor();
        std::atomic<bool> stop { false };
        std::atomic<int> saves { 0 };
        std::thread saver ([&] {
            while (! stop.load())
            {
                juce::MemoryBlock mb;
                p->getStateInformation (mb);
                ++saves;
            }
        });
        for (int cycle = 0; cycle < 30; ++cycle)
        {
            setParam (*p, "learn", 1.0f);
            processNoise (*p, 6, rng);
            setParam (*p, "learn", 0.0f);
            processNoise (*p, 2, rng);
        }
        stop = true;
        saver.join();
        check (saves.load() > 0 && p->hasNoiseProfile(), "Saving state while the audio thread learns (" + std::to_string (saves.load()) + " saves)");
    }

    std::printf ("%s: %d failure(s)\n", failures ? "FAILED" : "OK", failures);
    return failures ? 1 : 0;
}
