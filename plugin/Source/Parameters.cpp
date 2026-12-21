// SPDX-License-Identifier: Proprietary
#include "Parameters.h"

namespace vdplug {

namespace {

using APF = juce::AudioParameterFloat;
using APB = juce::AudioParameterBool;
using APC = juce::AudioParameterChoice;
using NR = juce::NormalisableRange<float>;

juce::ParameterID pid (const char* id) { return { id, 1 }; }

NR range (float lo, float hi, float step = 0.0f, float centre = 0.0f)
{
    NR r (lo, hi, step);
    if (centre > 0.0f) r.setSkewForCentre (centre);
    return r;
}

std::unique_ptr<APF> flt (const char* id, const char* name, NR r, float def, const char* unit = "")
{
    return std::make_unique<APF> (pid (id), name, r, def, juce::AudioParameterFloatAttributes().withLabel (unit));
}

std::unique_ptr<APB> bln (const char* id, const char* name, bool def)
{
    return std::make_unique<APB> (pid (id), name, def);
}

std::unique_ptr<APC> chc (const char* id, const char* name, juce::StringArray items, int def)
{
    return std::make_unique<APC> (pid (id), name, items, def);
}

} // namespace

juce::AudioProcessorValueTreeState::ParameterLayout createLayout()
{
    const vd::Params d;   // defaults live in one place: vd::Params
    juce::AudioProcessorValueTreeState::ParameterLayout l;

    using G = juce::AudioProcessorParameterGroup;
    auto global = std::make_unique<G> ("global", "Global", "|");
    global->addChild (flt ("inputGain", "Input Gain", range (-24, 24, 0.1f), d.inputGainDb, "dB"),
                      flt ("outputGain", "Output Gain", range (-24, 24, 0.1f), d.outputGainDb, "dB"),
                      flt ("mix", "Mix", range (0, 100, 0.1f), d.mix * 100, "%"),
                      chc ("latencyMode", "Latency Mode", { "Low", "Balanced", "Quality" }, (int) d.latencyMode),
                      bln ("delta", "Delta (Listen Removed)", d.delta),
                      flt ("stereoLink", "Stereo Link", range (0, 100, 1), d.stereoLink * 100, "%"));

    auto declip = std::make_unique<G> ("declip", "Declip", "|");
    declip->addChild (bln ("declipOn", "Declip Enable", d.declipOn),
                      bln ("clipLevelAuto", "Clip Level Auto", d.clipLevelAuto),
                      flt ("clipLevel", "Clip Level", range (-24, 0, 0.1f), d.clipLevelDb, "dBFS"),
                      flt ("clipTolerance", "Clip Tolerance", range (0, 1, 0.001f, 0.1f), d.clipToleranceDb, "dB"),
                      flt ("maxClip", "Max Clip Length", range (0.1f, 8, 0.1f), d.maxClipMs, "ms"),
                      flt ("declipHeadroom", "Declip Headroom", range (-12, 0, 0.1f), d.declipHeadroomDb, "dB"));

    auto low = std::make_unique<G> ("lowband", "Low Cut / Plosive", "|");
    low->addChild (bln ("lowCutOn", "Low Cut Enable", d.lowCutOn),
                   flt ("lowCutFreq", "Low Cut Frequency", range (20, 300, 1, 80), d.lowCutHz, "Hz"),
                   chc ("lowCutSlope", "Low Cut Slope", { "12 dB/oct", "24 dB/oct", "48 dB/oct" }, 1),
                   flt ("plosiveAmount", "Plosive/Wind Amount", range (0, 24, 0.1f), d.plosiveAmountDb, "dB"),
                   flt ("plosiveXover", "Plosive Crossover", range (60, 300, 1), d.plosiveCrossoverHz, "Hz"),
                   flt ("plosiveThreshold", "Plosive Threshold", range (-60, 0, 0.1f), d.plosiveThresholdDb, "dBFS"),
                   flt ("plosiveAttack", "Plosive Attack", range (0.1f, 10, 0.1f, 1), d.plosiveAttackMs, "ms"),
                   flt ("plosiveRelease", "Plosive Release", range (20, 500, 1, 120), d.plosiveReleaseMs, "ms"));

    auto hum = std::make_unique<G> ("hum", "Hum / Buzz", "|");
    hum->addChild (bln ("humOn", "Hum Enable", d.humOn),
                   chc ("humBase", "Hum Base Frequency", { "Auto", "50 Hz", "60 Hz", "Manual" }, (int) d.humBase),
                   flt ("humManual", "Hum Manual Frequency", range (40, 120, 0.1f), d.humManualHz, "Hz"),
                   std::make_unique<juce::AudioParameterInt> (pid ("humHarmonics"), "Hum Harmonics", 1, 40, d.humHarmonics),
                   flt ("humReduction", "Hum Reduction", range (0, 60, 0.1f), d.humReductionDb, "dB"),
                   flt ("humQ", "Hum Width (Q)", range (5, 100, 0.1f, 30), d.humQ),
                   flt ("humTaper", "High Harmonic Taper", range (0, 100, 1), d.humTaper * 100, "%"));

    auto fb = std::make_unique<G> ("feedback", "Howling / Tone", "|");
    fb->addChild (bln ("feedbackOn", "Howling Enable", d.feedbackOn),
                  flt ("feedbackSens", "Howling Sensitivity", range (0, 100, 1), d.feedbackSensitivity * 100, "%"),
                  std::make_unique<juce::AudioParameterInt> (pid ("feedbackMax"), "Max Notches", 1, 12, d.feedbackMaxNotches),
                  flt ("feedbackDepth", "Notch Depth", range (0, 30, 0.1f), d.feedbackDepthDb, "dB"),
                  flt ("feedbackHold", "Notch Hold", range (0.5f, 60, 0.1f, 10), d.feedbackHoldS, "s"),
                  bln ("feedbackTracking", "Tone Tracking", d.feedbackTracking));

    auto click = std::make_unique<G> ("declick", "Declick", "|");
    click->addChild (bln ("declickOn", "Declick Enable", d.declickOn),
                     flt ("declickSens", "Declick Sensitivity", range (0, 100, 1), d.declickSensitivity * 100, "%"),
                     flt ("maxClick", "Max Click Length", range (0.1f, 8, 0.1f), d.maxClickMs, "ms"),
                     chc ("clickMode", "Click Mode", { "Mouth", "Click", "Crackle" }, (int) d.clickMode));

    auto dn = std::make_unique<G> ("denoise", "Broadband Denoise", "|");
    dn->addChild (bln ("denoiseOn", "Denoise Enable", d.denoiseOn),
                  chc ("noiseEstimation", "Noise Estimation", { "Adaptive", "Learned" }, (int) d.noiseEstimation),
                  bln ("learn", "Learn", false),
                  flt ("reduction", "Reduction", range (0, 40, 0.1f), d.reductionDb, "dB"),
                  flt ("sensitivity", "Sensitivity", range (-20, 20, 0.1f), d.sensitivityDb, "dB"),
                  flt ("smoothing", "Smoothing", range (0, 100, 1), d.smoothing * 100, "%"),
                  flt ("attack", "Attack", range (1, 50, 0.1f, 10), d.attackMs, "ms"),
                  flt ("release", "Release", range (20, 1000, 1, 200), d.releaseMs, "ms"),
                  flt ("bandLow", "Band Low Limit", range (20, 20000, 1, 1000), d.bandLowHz, "Hz"),
                  flt ("bandHigh", "Band High Limit", range (20, 20000, 1, 1000), d.bandHighHz, "Hz"));

    l.add (std::move (global), std::move (declip), std::move (low), std::move (hum), std::move (fb), std::move (click), std::move (dn));
    return l;
}

struct ParameterReader::Ptrs
{
    std::atomic<float>* v[64] {};
    int n = 0;
};

namespace {
const char* const kIds[] = {
    "inputGain", "outputGain", "mix", "latencyMode", "delta", "stereoLink",                       // 0-5
    "declipOn", "clipLevelAuto", "clipLevel", "clipTolerance", "maxClip", "declipHeadroom",        // 6-11
    "lowCutOn", "lowCutFreq", "lowCutSlope", "plosiveAmount", "plosiveXover", "plosiveThreshold",  // 12-17
    "plosiveAttack", "plosiveRelease",                                                             // 18-19
    "humOn", "humBase", "humManual", "humHarmonics", "humReduction", "humQ", "humTaper",           // 20-26
    "feedbackOn", "feedbackSens", "feedbackMax", "feedbackDepth", "feedbackHold", "feedbackTracking", // 27-32
    "declickOn", "declickSens", "maxClick", "clickMode",                                           // 33-36
    "denoiseOn", "noiseEstimation", "learn", "reduction", "sensitivity", "smoothing", "attack",    // 37-43
    "release", "bandLow", "bandHigh"                                                               // 44-46
};
}

ParameterReader::ParameterReader (juce::AudioProcessorValueTreeState& state) : p (std::make_unique<Ptrs>())
{
    for (auto* id : kIds)
    {
        auto* v = state.getRawParameterValue (id);
        jassert (v != nullptr);
        p->v[p->n++] = v;
    }
}

ParameterReader::~ParameterReader() = default;

vd::Params ParameterReader::read() const noexcept
{
    auto f = [this] (int i) { return p->v[i]->load (std::memory_order_relaxed); };
    auto b = [&f] (int i) { return f (i) >= 0.5f; };
    auto n = [&f] (int i) { return (int) std::lround (f (i)); };

    vd::Params r;
    r.inputGainDb = f (0);
    r.outputGainDb = f (1);
    r.mix = f (2) / 100.0f;
    r.latencyMode = (vd::LatencyMode) n (3);
    r.delta = b (4);
    r.stereoLink = f (5) / 100.0f;

    r.declipOn = b (6);
    r.clipLevelAuto = b (7);
    r.clipLevelDb = f (8);
    r.clipToleranceDb = f (9);
    r.maxClipMs = f (10);
    r.declipHeadroomDb = f (11);

    r.lowCutOn = b (12);
    r.lowCutHz = f (13);
    r.lowCutSlope = n (14) == 0 ? 12 : n (14) == 1 ? 24 : 48;
    r.plosiveAmountDb = f (15);
    r.plosiveCrossoverHz = f (16);
    r.plosiveThresholdDb = f (17);
    r.plosiveAttackMs = f (18);
    r.plosiveReleaseMs = f (19);

    r.humOn = b (20);
    r.humBase = (vd::HumBase) n (21);
    r.humManualHz = f (22);
    r.humHarmonics = n (23);
    r.humReductionDb = f (24);
    r.humQ = f (25);
    r.humTaper = f (26) / 100.0f;

    r.feedbackOn = b (27);
    r.feedbackSensitivity = f (28) / 100.0f;
    r.feedbackMaxNotches = n (29);
    r.feedbackDepthDb = f (30);
    r.feedbackHoldS = f (31);
    r.feedbackTracking = b (32);

    r.declickOn = b (33);
    r.declickSensitivity = f (34) / 100.0f;
    r.maxClickMs = f (35);
    r.clickMode = (vd::ClickMode) n (36);

    r.denoiseOn = b (37);
    r.noiseEstimation = (vd::NoiseEstimation) n (38);
    r.learn = b (39);
    r.reductionDb = f (40);
    r.sensitivityDb = f (41);
    r.smoothing = f (42) / 100.0f;
    r.attackMs = f (43);
    r.releaseMs = f (44);
    r.bandLowHz = f (45);
    r.bandHighHz = f (46);
    return r;
}

} // namespace vdplug
