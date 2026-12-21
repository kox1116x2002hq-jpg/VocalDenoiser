// SPDX-License-Identifier: Proprietary
// Offline processor: runs the plugin's DSP engine on a WAV file.
//
//   vd_process in.wav out.wav [name=value ...] [--block=N] [--learn=SECONDS] [--no-compensate]
//
// Parameter names are the fields of vd::Params (e.g. denoiseOn=1 reductionDb=18 humBase=hz60).
// By default the output is shifted back by the engine latency so that it lines up with the input.
#include "WavIO.h"
#include "vd/Engine.h"

#include <cstdio>
#include <cstdlib>
#include <functional>
#include <map>
#include <string>

namespace {

using Setter = std::function<void (vd::Params&, const std::string&)>;

std::map<std::string, Setter> makeSetters()
{
    auto f = [] (float vd::Params::*m) { return [m] (vd::Params& p, const std::string& v) { p.*m = std::stof (v); }; };
    auto b = [] (bool vd::Params::*m) { return [m] (vd::Params& p, const std::string& v) { p.*m = v == "1" || v == "true" || v == "on"; }; };
    auto i = [] (int vd::Params::*m) { return [m] (vd::Params& p, const std::string& v) { p.*m = std::stoi (v); }; };

    std::map<std::string, Setter> s;
    s["inputGainDb"] = f (&vd::Params::inputGainDb);
    s["outputGainDb"] = f (&vd::Params::outputGainDb);
    s["mix"] = f (&vd::Params::mix);
    s["delta"] = b (&vd::Params::delta);
    s["stereoLink"] = f (&vd::Params::stereoLink);
    s["latencyMode"] = [] (vd::Params& p, const std::string& v) {
        p.latencyMode = v == "quality" ? vd::LatencyMode::quality : v == "balanced" ? vd::LatencyMode::balanced : vd::LatencyMode::low; };

    s["declipOn"] = b (&vd::Params::declipOn);
    s["clipLevelAuto"] = b (&vd::Params::clipLevelAuto);
    s["clipLevelDb"] = f (&vd::Params::clipLevelDb);
    s["clipToleranceDb"] = f (&vd::Params::clipToleranceDb);
    s["maxClipMs"] = f (&vd::Params::maxClipMs);
    s["declipHeadroomDb"] = f (&vd::Params::declipHeadroomDb);

    s["lowCutOn"] = b (&vd::Params::lowCutOn);
    s["lowCutHz"] = f (&vd::Params::lowCutHz);
    s["lowCutSlope"] = i (&vd::Params::lowCutSlope);
    s["plosiveAmountDb"] = f (&vd::Params::plosiveAmountDb);
    s["plosiveCrossoverHz"] = f (&vd::Params::plosiveCrossoverHz);
    s["plosiveThresholdDb"] = f (&vd::Params::plosiveThresholdDb);
    s["plosiveAttackMs"] = f (&vd::Params::plosiveAttackMs);
    s["plosiveReleaseMs"] = f (&vd::Params::plosiveReleaseMs);

    s["humOn"] = b (&vd::Params::humOn);
    s["humBase"] = [] (vd::Params& p, const std::string& v) {
        p.humBase = v == "hz50" ? vd::HumBase::hz50 : v == "hz60" ? vd::HumBase::hz60 : v == "manual" ? vd::HumBase::manual : vd::HumBase::autoDetect; };
    s["humManualHz"] = f (&vd::Params::humManualHz);
    s["humHarmonics"] = i (&vd::Params::humHarmonics);
    s["humReductionDb"] = f (&vd::Params::humReductionDb);
    s["humQ"] = f (&vd::Params::humQ);
    s["humTaper"] = f (&vd::Params::humTaper);

    s["feedbackOn"] = b (&vd::Params::feedbackOn);
    s["feedbackSensitivity"] = f (&vd::Params::feedbackSensitivity);
    s["feedbackMaxNotches"] = i (&vd::Params::feedbackMaxNotches);
    s["feedbackDepthDb"] = f (&vd::Params::feedbackDepthDb);
    s["feedbackHoldS"] = f (&vd::Params::feedbackHoldS);
    s["feedbackTracking"] = b (&vd::Params::feedbackTracking);

    s["declickOn"] = b (&vd::Params::declickOn);
    s["declickSensitivity"] = f (&vd::Params::declickSensitivity);
    s["maxClickMs"] = f (&vd::Params::maxClickMs);
    s["clickMode"] = [] (vd::Params& p, const std::string& v) {
        p.clickMode = v == "click" ? vd::ClickMode::click : v == "crackle" ? vd::ClickMode::crackle : vd::ClickMode::mouth; };

    s["denoiseOn"] = b (&vd::Params::denoiseOn);
    s["noiseEstimation"] = [] (vd::Params& p, const std::string& v) {
        p.noiseEstimation = v == "learned" ? vd::NoiseEstimation::learned : vd::NoiseEstimation::adaptive; };
    s["reductionDb"] = f (&vd::Params::reductionDb);
    s["sensitivityDb"] = f (&vd::Params::sensitivityDb);
    s["smoothing"] = f (&vd::Params::smoothing);
    s["attackMs"] = f (&vd::Params::attackMs);
    s["releaseMs"] = f (&vd::Params::releaseMs);
    s["bandLowHz"] = f (&vd::Params::bandLowHz);
    s["bandHighHz"] = f (&vd::Params::bandHighHz);
    return s;
}

} // namespace

int main (int argc, char** argv)
{
    if (argc < 3)
    {
        std::fprintf (stderr, "usage: vd_process in.wav out.wav [name=value ...] [--block=N] [--learn=SECONDS] [--no-compensate]\n");
        return 2;
    }

    try
    {
        auto in = vdtools::readWav (argv[1]);
        vd::Params p;
        int block = 512;
        double learnSeconds = 0.0;
        bool compensate = true;
        const auto setters = makeSetters();

        for (int a = 3; a < argc; ++a)
        {
            const std::string arg = argv[a];
            if (arg.rfind ("--block=", 0) == 0) { block = std::max (1, std::atoi (arg.c_str() + 8)); continue; }
            if (arg.rfind ("--learn=", 0) == 0) { learnSeconds = std::atof (arg.c_str() + 8); continue; }
            if (arg == "--no-compensate") { compensate = false; continue; }
            const auto eq = arg.find ('=');
            const auto it = eq == std::string::npos ? setters.end() : setters.find (arg.substr (0, eq));
            if (it == setters.end()) { std::fprintf (stderr, "unknown argument: %s\n", arg.c_str()); return 2; }
            it->second (p, arg.substr (eq + 1));
        }

        const int nch = std::min<int> ((int) in.ch.size(), vd::kMaxChannels);
        vd::Engine eng;
        eng.setParams (p);
        eng.prepare (in.sampleRate, block, nch);

        // Optional learn pass over the first seconds (as the plugin's Learn switch would).
        if (learnSeconds > 0.0)
        {
            vd::Params lp = p;
            lp.learn = true;
            lp.denoiseOn = true;
            eng.setParams (lp);
            auto tmp = in;
            const int n = std::min (tmp.numSamples(), (int) (learnSeconds * in.sampleRate));
            for (int s = 0; s < n; s += block)
            {
                float* ptr[vd::kMaxChannels];
                for (int c = 0; c < nch; ++c) ptr[c] = tmp.ch[(size_t) c].data() + s;
                eng.process (ptr, nch, std::min (block, n - s));
            }
            // Releasing Learn commits the profile at the next STFT frame.
            lp.learn = false;
            eng.setParams (lp);
            std::vector<std::vector<float>> sil ((size_t) nch, std::vector<float> ((size_t) eng.denoiser().latencySamples(), 0.0f));
            float* sp[vd::kMaxChannels];
            for (int c = 0; c < nch; ++c) sp[c] = sil[(size_t) c].data();
            eng.process (sp, nch, (int) sil[0].size());
            if (! eng.denoiser().hasLearnedProfile())
                std::fprintf (stderr, "warning: learn pass produced no profile\n");
            eng.setParams (p);
            eng.reset();   // keeps the learned profile
        }

        const int lat = eng.latencySamples();
        const int total = in.numSamples();
        auto out = in;
        out.ch.resize ((size_t) nch);
        for (auto& c : out.ch) c.resize ((size_t) total + (size_t) lat, 0.0f);

        for (int s = 0; s < total + lat; s += block)
        {
            const int n = std::min (block, total + lat - s);
            float* ptr[vd::kMaxChannels];
            for (int c = 0; c < nch; ++c) ptr[c] = out.ch[(size_t) c].data() + s;
            eng.process (ptr, nch, n);
        }

        if (compensate)
            for (auto& c : out.ch) c.erase (c.begin(), c.begin() + lat);
        else
            for (auto& c : out.ch) c.resize ((size_t) total);

        vdtools::writeWav (argv[2], out);
        std::printf ("latency_samples=%d latency_ms=%.2f clips_repaired=%d clicks_repaired=%d feedback_notches=%d hum_base_hz=%.0f\n",
                     lat, 1000.0 * lat / in.sampleRate, eng.restorer().repairedClips(), eng.restorer().repairedClicks(),
                     eng.feedback().activeNotches(), eng.hum().detectedBaseHz());
    }
    catch (const std::exception& e)
    {
        std::fprintf (stderr, "error: %s\n", e.what());
        return 1;
    }
    return 0;
}
