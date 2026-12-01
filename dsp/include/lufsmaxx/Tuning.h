#pragma once

#include "lufsmaxx/CatchLimiter.h"
#include "lufsmaxx/DcBlocker.h"
#include "lufsmaxx/Lift.h"
#include "lufsmaxx/MultibandStage.h"
#include "lufsmaxx/SoftClip.h"

namespace lufsmaxx {

/** Every constant that shapes the sound, in one place.
    Defaults are generic engineering values; fitted values replace them (see measure/).
    Each struct has visit() so tools can read and write tunings as JSON. */
struct Tuning
{
    DcTuning dc;
    LiftTuning lift;
    SoftClipTuning softClip;
    MultibandTuning multiband;
    CatchTuning catchLimiter;
    float gainSmoothSec = 0.02f;    ///< smoothing of Gain and Output changes

    template <class V> void visit (V&& v)
    {
        v.group ("dc", dc); v.group ("lift", lift); v.group ("softClip", softClip);
        v.group ("multiband", multiband); v.group ("catchLimiter", catchLimiter);
        v ("gainSmoothSec", gainSmoothSec);
    }
};

} // namespace lufsmaxx
