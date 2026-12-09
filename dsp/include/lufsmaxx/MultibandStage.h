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
#include "lufsmaxx/util/DelayLine.h"

namespace lufsmaxx {

struct MultibandTuning
{
    CrossoverTuning crossover;
    SpeedFamilyTuning family;
    SelectorTuning selector;
    PsychoTuning psycho;
    AllocatorTuning allocator;
    LinkTuning link;
    PunchTuning punch;              ///< for the engine's Punch stage, which runs after this one (kept here so tuning files keep their paths), and for its drive, which runs in here
    TruePeakTuning truePeak;        ///< for the band-sum true-peak check
    float selectorLinkBelow = 0.005f; ///< the selector analyses the channels as one while both stereo independences are below this
    /** How much of the per-sample repair pass (step 6 in MultibandStage.cpp) is applied, 0..1: each
        band's gain is 1 + repairOvershoot (repaired gain - 1). 1 keeps the stage's output inside the
        ceiling; 0 skips the pass, which has no envelope, and leaves the overshoot to the catch limiter. */
    float repairOvershoot = 1.0f;

    template <class V> void visit (V&& v)
    {
        v.group ("crossover", crossover); v.group ("family", family); v.group ("selector", selector);
        v.group ("psycho", psycho); v.group ("allocator", allocator); v.group ("link", link);
        v.group ("punch", punch); v.group ("truePeak", truePeak);
        v ("selectorLinkBelow", selectorLinkBelow); v ("repairOvershoot", repairOvershoot);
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
        bool punchOn = false;       ///< Punch's drive (tuning.punch.drive*), with the engine's Punch switch
        float punch = 0.0f;         ///< and amount (0..2)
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
    // How the pieces fit together (the derivation of the latency is in MultibandStage.cpp):
    //
    //   in ----------+-> SpeedSelector ----------------------------------------------> [index delay] --+
    //                +-> Crossover -> [Lt] -> [Ld] x drive -> BandAllocator -> StereoLinker -> BandAllocator again
    //                |      |                    ^       ^          -> [demand delay] -> EnvelopeBank -> blend -> gain
    //                |      +-> band sum -> TruePeakDetector -> ceiling -> [Ld]       (per band and channel)
    //                |             +-> PunchDrive (linked, Ld late)
    //                +-> TransientDetector -> [Lx + Lt + Ld] -> StereoLinker weight
    //
    //   Bands, late by Lt + Ld + demand delay + Le, times the gains -> repair allocation -> summed -> out.
    //
    // Ld is the drive's look-ahead (0 while tuning.punch.driveMaxDb is 0, and then nothing of the
    // drive runs). The drive boosts all bands before the allocator sees them, so a band that is
    // limited takes its boost straight back and the others keep it.
    //
    // The second allocation (stereo only) runs on the bands as the linked demands leave them and adds
    // what linking took outside the ceiling. The repair allocation runs on the bands as the blended
    // gains leave them: the envelopes also lower bands that pulled the sum back, which can push the
    // sum past the ceiling again, and the repair takes that back out per sample, in the bands that
    // push. The ceiling travels to it through ceilingDelay_. Only one of the index delay and the demand delay is ever
    // non-zero: whichever path is ready first waits for the other.

    /** One chunk of at most maxBlock_ samples, starting at `offset`. */
    void processChunk (float* const* io, int offset, int numSamples) noexcept;
    /** Passes the stored controls on to the parts that use them. */
    void applyControls() noexcept;

    MultibandTuning tuning_;
    Controls controls_;

    SpeedSelector selector_;
    Crossover crossover_;
    TransientDetector transient_;
    TruePeakDetector truePeak_[kMaxChannels];   ///< on the band sum; runs with True Peak off too, so switching finds it current
    DelayLine sumAlign_[kMaxChannels];          ///< band sum, late by the detector's latency
    DelayLine bandAlign_[kNumBands][kMaxChannels];  ///< bands for the allocator, late by the detector's latency
    DelayLine demandDelay_[kNumBands][kMaxChannels];///< demand, late by the index path's lead (often 0 the other way)
    DelayLine bandDelay_[kNumBands][kMaxChannels];  ///< bands, late by demand delay + Le, to meet their gains
    DelayLine ceilingDelay_[kMaxChannels];      ///< 1 - ceiling, late by demand delay + Le, for the repair (zeros = ceiling 1)
    DelayLine indexDelay_;                      ///< index, late by the band path's lead
    DelayLine weightDelay_;                     ///< transient weight, late by Lx + Lt + Ld, to meet the demand
    PunchDrive drive_;                          ///< Punch's boost of the bands before the allocator
    DelayLine driveBandDelay_[kNumBands][kMaxChannels]; ///< bands, late by Ld, to meet the drive
    DelayLine driveCeilingDelay_[kMaxChannels]; ///< 1 - ceiling, late by Ld with them (zeros = ceiling 1)
    std::vector<EnvelopeBank> banks_;           ///< [band * numChannels_ + channel]
    std::vector<float> scratch_;                ///< rows of maxBlock_, see processChunk()

    int numChannels_ = 0;
    int maxBlock_ = 0;
    int numCandidates_ = 0;         ///< K of the family
    int latency_ = 0;

    // Controls as used by processChunk().
    bool truePeakOn_ = false;
    float sustainLink_ = 1.0f;      ///< 1 - stereoIndSustain
    float transientLink_ = 1.0f;    ///< 1 - stereoIndTransient

    // Meters of the last process() call.
    float bandGr_[kNumBands] = {};
    float speed_ = 0.0f;
};

} // namespace lufsmaxx
