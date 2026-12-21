// SPDX-License-Identifier: Proprietary
// Minimal WAV reader / writer for the command-line tools and tests (PCM 16/24/32, float 32).
#pragma once

#include <cstdint>
#include <cstring>
#include <fstream>
#include <stdexcept>
#include <string>
#include <vector>

namespace vdtools {

struct Audio
{
    double sampleRate = 48000.0;
    std::vector<std::vector<float>> ch;   // ch[channel][sample]
    int numSamples() const { return ch.empty() ? 0 : (int) ch[0].size(); }
};

inline Audio readWav (const std::string& path)
{
    std::ifstream f (path, std::ios::binary);
    if (! f) throw std::runtime_error ("cannot open " + path);
    std::vector<char> d ((std::istreambuf_iterator<char> (f)), {});
    if (d.size() < 12 || std::memcmp (d.data(), "RIFF", 4) != 0 || std::memcmp (d.data() + 8, "WAVE", 4) != 0)
        throw std::runtime_error ("not a WAV file: " + path);

    auto u16 = [&] (size_t o) { uint16_t v; std::memcpy (&v, d.data() + o, 2); return v; };
    auto u32 = [&] (size_t o) { uint32_t v; std::memcpy (&v, d.data() + o, 4); return v; };

    int fmt = 0, chans = 0, bits = 0;
    double sr = 0;
    size_t o = 12;
    Audio a;
    while (o + 8 <= d.size())
    {
        const uint32_t sz = u32 (o + 4);
        if (std::memcmp (d.data() + o, "fmt ", 4) == 0)
        {
            fmt = u16 (o + 8);
            chans = u16 (o + 10);
            sr = u32 (o + 12);
            bits = u16 (o + 22);
            if (fmt == 0xFFFE) fmt = u16 (o + 32);   // WAVE_FORMAT_EXTENSIBLE sub-format
        }
        else if (std::memcmp (d.data() + o, "data", 4) == 0)
        {
            const size_t bytes = std::min<size_t> (sz, d.size() - (o + 8));
            const int bps = bits / 8;
            const size_t frames = bytes / (size_t) (bps * chans);
            a.sampleRate = sr;
            a.ch.assign ((size_t) chans, std::vector<float> (frames));
            const char* p = d.data() + o + 8;
            for (size_t i = 0; i < frames; ++i)
                for (int c = 0; c < chans; ++c, p += bps)
                {
                    float v = 0.0f;
                    if (fmt == 3 && bits == 32) std::memcpy (&v, p, 4);
                    else if (fmt == 1 && bits == 16) { int16_t s; std::memcpy (&s, p, 2); v = s / 32768.0f; }
                    else if (fmt == 1 && bits == 24)
                    {
                        int32_t s = (uint8_t) p[0] | ((uint8_t) p[1] << 8) | ((int8_t) p[2] << 16);
                        v = s / 8388608.0f;
                    }
                    else if (fmt == 1 && bits == 32) { int32_t s; std::memcpy (&s, p, 4); v = (float) (s / 2147483648.0); }
                    else throw std::runtime_error ("unsupported WAV format");
                    a.ch[(size_t) c][i] = v;
                }
            return a;
        }
        o += 8 + sz + (sz & 1);
    }
    throw std::runtime_error ("no data chunk in " + path);
}

// Writes 32-bit float WAV.
inline void writeWav (const std::string& path, const Audio& a)
{
    const uint16_t chans = (uint16_t) a.ch.size();
    const uint32_t frames = (uint32_t) a.numSamples();
    const uint32_t dataBytes = frames * chans * 4;
    std::ofstream f (path, std::ios::binary);
    if (! f) throw std::runtime_error ("cannot write " + path);
    auto w32 = [&] (uint32_t v) { f.write (reinterpret_cast<const char*> (&v), 4); };
    auto w16 = [&] (uint16_t v) { f.write (reinterpret_cast<const char*> (&v), 2); };
    f.write ("RIFF", 4); w32 (36 + dataBytes); f.write ("WAVE", 4);
    f.write ("fmt ", 4); w32 (16); w16 (3); w16 (chans); w32 ((uint32_t) a.sampleRate);
    w32 ((uint32_t) a.sampleRate * chans * 4); w16 ((uint16_t) (chans * 4)); w16 (32);
    f.write ("data", 4); w32 (dataBytes);
    for (uint32_t i = 0; i < frames; ++i)
        for (uint16_t c = 0; c < chans; ++c)
            f.write (reinterpret_cast<const char*> (&a.ch[c][i]), 4);
}

} // namespace vdtools
