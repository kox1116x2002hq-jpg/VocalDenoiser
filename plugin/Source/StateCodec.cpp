// SPDX-License-Identifier: Proprietary
#include "StateCodec.h"

#include <cmath>
#include <cstring>

namespace vdplug {

bool setParamValue (juce::ValueTree& state, const juce::String& paramId, float value)
{
    for (int i = 0; i < state.getNumChildren(); ++i)
    {
        auto child = state.getChild (i);
        if (child.hasType ("PARAM") && child["id"].toString() == paramId)
        {
            child.setProperty ("value", value, nullptr);
            return true;
        }
    }
    return false;
}

juce::ValueTree encodeNoiseProfile (const std::vector<double>& profile, int mode)
{
    juce::ValueTree np ("NoiseProfile");
    juce::MemoryBlock mb (profile.data(), profile.size() * sizeof (double));
    np.setProperty ("mode", mode, nullptr);
    np.setProperty ("bins", (int) profile.size(), nullptr);
    np.setProperty ("data", mb.toBase64Encoding(), nullptr);
    return np;
}

bool decodeNoiseProfile (const juce::ValueTree& np, std::vector<double>& out, int& mode)
{
    out.clear();
    if (! np.isValid() || ! np.hasProperty ("data") || ! np.hasProperty ("bins") || ! np.hasProperty ("mode"))
        return false;

    const int bins = (int) np["bins"];
    if (bins <= 0 || bins > (1 << 20))
        return false;

    juce::MemoryBlock mb;
    if (! mb.fromBase64Encoding (np["data"].toString()))
        return false;

    const size_t size = mb.getSize();
    if (size < sizeof (double) || size % sizeof (double) != 0 || size / sizeof (double) != (size_t) bins)
        return false;

    std::vector<double> prof ((size_t) bins);
    std::memcpy (prof.data(), mb.getData(), size);   // size > 0 and prof.data() != nullptr here
    for (double v : prof)
        if (! std::isfinite (v) || v < 0.0)
            return false;

    mode = (int) np["mode"];
    out = std::move (prof);
    return true;
}

} // namespace vdplug
