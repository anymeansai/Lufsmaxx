#pragma once

#include "lufsmaxx/CatchLimiter.h"
#include "lufsmaxx/DcBlocker.h"
#include "lufsmaxx/Lift.h"
#include "lufsmaxx/MultibandStage.h"
#include "lufsmaxx/SoftClip.h"

namespace lufsmaxx {

/** Every constant that shapes the sound, in one place.
    Defaults are generic engineering values; the fitted values are in fittedTuning() (see measure/fit/).
    Each struct has visit() so tools can read and write tunings as JSON. */
struct Tuning
{
    DcTuning dc;
    LiftTuning lift;
    SoftClipTuning softClip;
    MultibandTuning multiband;
    CatchTuning catchLimiter;
    float gainSmoothSec = 0.02f;    ///< smoothing of Gain and Output changes
    float bypassFadeSec = 0.01f;    ///< crossfade when Bypass or Delta is switched

    template <class V> void visit (V&& v)
    {
        v.group ("dc", dc); v.group ("lift", lift); v.group ("softClip", softClip);
        v.group ("multiband", multiband); v.group ("catchLimiter", catchLimiter);
        // gainSmoothSec stays the last entry: tools and their tests rely on the order.
        v ("bypassFadeSec", bypassFadeSec);
        v ("gainSmoothSec", gainSmoothSec);
    }
};

/** The tuning fitted to the reference renders (measure/fit/fitted-tuning.json, baked into
    dsp/src/FittedTuning.cpp by measure/fit/bake.py). Limiter starts from it; setTuning() replaces it.
    Module tests and anything that constructs Tuning{} get the generic struct defaults instead. */
const Tuning& fittedTuning() noexcept;

} // namespace lufsmaxx
