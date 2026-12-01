#pragma once

#include <vector>

#include "lufsmaxx/BandAllocator.h"
#include "lufsmaxx/CatchLimiter.h"
#include "lufsmaxx/Crossover.h"
#include "lufsmaxx/Envelope.h"
#include "lufsmaxx/PsychoModel.h"
#include "lufsmaxx/Punch.h"
#include "lufsmaxx/Settings.h"
#include "lufsmaxx/SpeedSelector.h"

namespace lufsmaxx {

struct MultibandTuning
{
    CrossoverTuning crossover;
    SpeedFamilyTuning family;
    SelectorTuning selector;
    PsychoTuning psycho;
    AllocatorTuning allocator;
    LinkTuning link;
    PunchTuning punch;
    TruePeakTuning truePeak;        ///< for the band-sum true-peak check

    template <class V> void visit (V&& v)
    {
        v.group ("crossover", crossover); v.group ("family", family); v.group ("selector", selector);
        v.group ("psycho", psycho); v.group ("allocator", allocator); v.group ("link", link);
        v.group ("punch", punch); v.group ("truePeak", truePeak);
    }
};

/** The four-band limiter stage. Input and output in the unity-ceiling domain.
    See docs/DESIGN.md, "MultibandStage". Fixed latency, block-size invariant, no allocation in process(). */
class MultibandStage
{
public:
    struct Controls
    {
        float character = 2.0f;
        int style = 1;
        float stereoIndTransient = 0.0f;
        float stereoIndSustain = 0.0f;
        bool truePeak = false;
        bool punchOn = false;
        float punch = 0.0f;
    };

    void prepare (double sampleRate, int numChannels, int maxBlockSize, const MultibandTuning& tuning);
    void reset();
    int latency() const noexcept;
    void setControls (const Controls& c) noexcept;
    void process (float* const* io, int numSamples) noexcept;

    /** Largest gain reduction (dB) of band b in the last process() call (max over channels). */
    float bandReductionDb (int band) const noexcept;
    /** Mean selector index in the last process() call, 0 (fastest) .. 1 (slowest). */
    float speed() const noexcept;

private:
    std::vector<float> state_;      // implementer: replace with real members
    int latency_ = 0;
};

} // namespace lufsmaxx
