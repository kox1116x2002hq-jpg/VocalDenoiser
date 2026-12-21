// SPDX-License-Identifier: Proprietary
// Plain parameter values shared by the DSP engine, the plugin and the command-line tool.
// Ranges and defaults follow the design document (section 2).
#pragma once

namespace vd {

enum class LatencyMode { low = 0, balanced = 1, quality = 2 };     // STFT 512 / 1024 / 2048 at 48 kHz
enum class HumBase { autoDetect = 0, hz50 = 1, hz60 = 2, manual = 3 };
enum class ClickMode { mouth = 0, click = 1, crackle = 2 };
enum class NoiseEstimation { adaptive = 0, learned = 1 };

struct Params
{
    // Global
    float inputGainDb = 0.0f;          // -24 .. +24
    float outputGainDb = 0.0f;         // -24 .. +24
    float mix = 1.0f;                  // 0 .. 1
    LatencyMode latencyMode = LatencyMode::low;
    bool delta = false;                // listen to what was removed
    float stereoLink = 1.0f;           // 0 .. 1

    // Declip (system E: 01)
    bool declipOn = false;
    bool clipLevelAuto = true;
    float clipLevelDb = -6.0f;         // -24 .. 0 dBFS when not auto
    float clipToleranceDb = 0.01f;     // 0 .. 1 dB
    float maxClipMs = 2.0f;            // 0.1 .. 8 ms
    float declipHeadroomDb = -6.0f;    // -12 .. 0 dB

    // Low band: low cut + plosive / wind suppression (system C: 02, 11)
    bool lowCutOn = true;
    float lowCutHz = 80.0f;            // 20 .. 300
    int lowCutSlope = 24;              // 12 / 24 / 48 dB/oct
    float plosiveAmountDb = 9.0f;      // 0 .. 24
    float plosiveCrossoverHz = 150.0f; // 60 .. 300
    float plosiveThresholdDb = -30.0f; // -60 .. 0
    float plosiveAttackMs = 1.0f;      // 0.1 .. 10
    float plosiveReleaseMs = 120.0f;   // 20 .. 500

    // Hum / buzz (system A: 06, 07, 08)
    bool humOn = false;
    HumBase humBase = HumBase::autoDetect;
    float humManualHz = 100.0f;        // 40 .. 120
    int humHarmonics = 8;              // 1 .. 40
    float humReductionDb = 30.0f;      // 0 .. 60
    float humQ = 30.0f;                // 5 .. 100
    float humTaper = 0.5f;             // 0 .. 1

    // Feedback / tone suppression (system A: 12, 13)
    bool feedbackOn = false;
    float feedbackSensitivity = 0.5f;  // 0 .. 1
    int feedbackMaxNotches = 6;        // 1 .. 12
    float feedbackDepthDb = 18.0f;     // 0 .. 30
    float feedbackHoldS = 10.0f;       // 0.5 .. 60
    bool feedbackTracking = false;

    // Declick (system D: 03, 04, 10)
    bool declickOn = false;
    float declickSensitivity = 0.5f;   // 0 .. 1
    float maxClickMs = 8.0f;           // 0.1 .. 8
    ClickMode clickMode = ClickMode::mouth;

    // Broadband denoise (system B: 05, 17, 18, 19)
    bool denoiseOn = false;
    NoiseEstimation noiseEstimation = NoiseEstimation::adaptive;
    bool learn = false;
    float reductionDb = 12.0f;         // 0 .. 40
    float sensitivityDb = 0.0f;        // -20 .. +20
    float smoothing = 0.5f;            // 0 .. 1
    float attackMs = 5.0f;             // 1 .. 50
    float releaseMs = 150.0f;          // 20 .. 1000
    float bandLowHz = 20.0f;           // 20 .. 20000
    float bandHighHz = 20000.0f;       // 20 .. 20000
};

} // namespace vd
