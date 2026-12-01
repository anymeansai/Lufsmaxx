#pragma once

namespace lufsmaxx {

inline constexpr int kMaxChannels = 2;
inline constexpr int kNumBands = 4;

/** Everything the user can set. Plain data: the plug-in fills one of these per audio block. */
struct Settings
{
    float gainDb = 0.0f;            ///< 0..20 dB. Drives the signal into the limiter (lowers the threshold).
    float outputDb = -0.1f;         ///< -20..0 dBFS. Output ceiling.
    bool truePeak = false;          ///< Limit inter-sample peaks as well as sample peaks.
    float character = 2.0f;         ///< 0..10. Low = fast and loud, high = slow and smooth.
    int style = 1;                  ///< 0 Open, 1 Balanced, 2 Tight, 3 Hard: how slow the smoothing may get.

    bool liftOn = false;            ///< Low-level lift (upward compression).
    float liftDb = 0.0f;            ///< 0..10 dB of lift for quiet material.

    bool softClipOn = false;
    float softClipMix = 0.0f;       ///< 0..1
    int softClipShape = 1;          ///< 0 Low, 1 Mid, 2 High drive.

    bool punchOn = false;           ///< Transient emphasis.
    float punch = 0.0f;             ///< 0..2 (0..200 %)

    float stereoIndTransient = 0.0f; ///< 0..1. 0 = channels linked, 1 = independent, for transients.
    float stereoIndSustain = 0.0f;   ///< 0..1. Same for sustained material.

    bool dcFilter = false;
    bool delta = false;             ///< Output only what the processing changed.
    bool bypass = false;            ///< Latency-compensated dry signal.
};

} // namespace lufsmaxx
