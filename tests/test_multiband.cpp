// Tests for MultibandStage (docs/DESIGN.md, "MultibandStage").
//
// Latencies are worked out by hand from the default tunings (see kRates). Tone levels are measured
// by projecting the signal onto the tone's frequency over a window that holds a whole number of
// periods of every tone in it, so the tones do not leak into each other's measurement.

#include "TestUtil.h"

#include "lufsmaxx/MultibandStage.h"

#include <algorithm>
#include <chrono>
#include <limits>

using namespace lufsmaxx;

namespace {

constexpr int kMaxBlock = 512;
constexpr double kTwoPi = 6.283185307179586;

/** latency = max (Lx + Lt + Le, Ls), all from the default tunings (Punch runs after this stage, in
    the engine):
      Lx = (taps - 1) / 2 + partition              1023 taps, 256 partition at 44.1/48k (x2 at 96k)
      Lt = 64 / 2                                  true-peak filter
      Le = 2 * round (0.004 fs)                    envelope bank
      Ls = R (Lb + N/2 + 2 N/4) + D                selector, analysing at fb = fs / R (R = 2 at 96k):
           N = nextPow2 (round (0.04 fb)), Lb = 2 * round (0.004 fb), D = 22 at 96k (decimation filter)
    44.1k: max (767 + 32 + 352, 352 + 1024 + 1024) = 2400
    48k:   max (767 + 32 + 384, 384 + 1024 + 1024) = 2432
    96k:   max (1535 + 32 + 768, 2 (384 + 1024 + 1024) + 22) = 4886 */
struct Rate { double fs; int latency; int lx; int le; int factor; int selectorLe; int decimDelay; };
constexpr Rate kRates[] = { { 44100.0, 2400, 767, 352, 1, 352, 0 }, { 48000.0, 2432, 767, 384, 1, 384, 0 },
                            { 96000.0, 4886, 1535, 768, 2, 384, 22 } };
constexpr int kTruePeakLatency = 32;

/** A selector frame short enough that the band path is the longer one (the index waits instead). */
constexpr float kShortFrameSec = 0.005f;

using Signal = std::vector<std::vector<float>>;     // [channel][sample]

int toSamples (double seconds, double fs) { return static_cast<int> (std::lround (seconds * fs)); }
int length (const Signal& x) { return static_cast<int> (x[0].size()); }
Signal zeros (int numCh, int n) { return Signal (static_cast<size_t> (numCh), std::vector<float> (static_cast<size_t> (n), 0.0f)); }

void addSine (std::vector<float>& x, double freq, double fs, float amp, double phase = 0.0)
{
    const auto s = testutil::sine (static_cast<int> (x.size()), freq, fs, amp, phase);
    for (size_t i = 0; i < x.size(); ++i) x[i] += s[i];
}

/** A dense loop at 120 BPM: kick on every beat, snare on 2 and 4, hats on every 16th, a 55 Hz bass.
    Normalised so the loudest sample is peakDb over the ceiling. */
Signal drumLoop (double fs, int numCh, double seconds, double peakDb, uint32_t seed)
{
    const int total = toSamples (seconds, fs);
    const int sixteenth = toSamples (0.125, fs);
    Signal x = zeros (numCh, total);

    for (int c = 0; c < numCh; ++c)
    {
        std::mt19937 rng (seed + static_cast<uint32_t> (c));
        std::uniform_real_distribution<float> uni (-1.0f, 1.0f);
        auto& ch = x[static_cast<size_t> (c)];
        addSine (ch, 55.0, fs, 0.35f, 0.4 * c);

        for (int step = 0; step * sixteenth < total; ++step)
        {
            const int start = step * sixteenth;
            double phase = 0.0;
            float previous = 0.0f;
            for (int i = start; i < std::min (total, start + 4 * sixteenth); ++i)
            {
                const double t = (i - start) / fs;
                float v = 0.0f;
                if (step % 4 == 0)          // kick: falling pitch, long decay
                {
                    phase += kTwoPi * (50.0 + 110.0 * std::exp (-t / 0.03)) / fs;
                    v += static_cast<float> (std::sin (phase) * std::exp (-t / 0.25));
                }
                if (step % 8 == 4)          // snare: tone and noise
                    v += static_cast<float> ((0.5 * std::sin (kTwoPi * 190.0 * t) + 0.6 * uni (rng)) * std::exp (-t / 0.09));
                const float n = uni (rng);  // hat: differenced noise, very short
                v += static_cast<float> (0.3 * (n - previous) * std::exp (-t / 0.02));
                previous = n;
                ch[static_cast<size_t> (i)] += v;
            }
        }
    }

    double peak = 0.0;
    for (const auto& ch : x) peak = std::max (peak, testutil::maxAbs (ch));
    const auto scale = static_cast<float> (std::pow (10.0, peakDb / 20.0) / peak);
    for (auto& ch : x) for (auto& v : ch) v *= scale;
    return x;
}

Signal noiseSignal (double fs, int numCh, double seconds, float amp, uint32_t seed)
{
    Signal x;
    for (int c = 0; c < numCh; ++c)
        x.push_back (testutil::noise (toSamples (seconds, fs), seed + static_cast<uint32_t> (c), amp));
    return x;
}

MultibandStage::Controls allOff() { return MultibandStage::Controls {}; }

/** Processes x[begin, end) in place: one call for the whole range when blockSeed is 0 (far more than
    maxBlockSize, so the stage must split it), else random blocks. Counts allocations and checks the
    meters after every call. */
void processRange (MultibandStage& st, Signal& x, int begin, int end, uint32_t blockSeed,
                   long* allocations = nullptr, bool* metersOk = nullptr)
{
    const auto call = [&] (int offset, int n)
    {
        float* ptr[2] = { x.front().data() + offset, x.back().data() + offset };
        testutil::AllocGuard guard;
        st.process (ptr, n);
        if (allocations != nullptr) *allocations += guard.count();
        if (metersOk != nullptr)
        {
            for (int b = 0; b < kNumBands; ++b)
                *metersOk = *metersOk && std::isfinite (st.bandReductionDb (b)) && st.bandReductionDb (b) >= 0.0f;
            *metersOk = *metersOk && st.speed() >= 0.0f && st.speed() <= 1.0f;
        }
    };

    if (blockSeed == 0)
        call (begin, end - begin);
    else
        testutil::forRandomBlocks (end - begin, kMaxBlock, blockSeed, [&] (int offset, int n) { call (begin + offset, n); });
}

Signal run (const Rate& r, const Signal& in, const MultibandStage::Controls& c, uint32_t blockSeed = 0, bool* metersOk = nullptr,
            const MultibandTuning& tuning = MultibandTuning {})
{
    MultibandStage st;
    st.prepare (r.fs, static_cast<int> (in.size()), kMaxBlock, tuning);
    st.setControls (c);
    Signal x = in;
    processRange (st, x, 0, length (x), blockSeed, nullptr, metersOk);
    return x;
}

/** Amplitude of the component at freq in x[from, from + count). */
double amplitude (const std::vector<float>& x, int from, int count, double freq, double fs)
{
    double re = 0.0, im = 0.0;
    for (int i = 0; i < count; ++i)
    {
        const double ph = kTwoPi * freq * (from + i) / fs;
        re += x[static_cast<size_t> (from + i)] * std::cos (ph);
        im += x[static_cast<size_t> (from + i)] * std::sin (ph);
    }
    return 2.0 * std::sqrt (re * re + im * im) / count;
}

/** How much the tone at freq came down (dB), over the last `window` input samples that have reached
    the output. */
double reductionDb (const Rate& r, const std::vector<float>& in, const std::vector<float>& out, double freq, int window)
{
    const int from = static_cast<int> (in.size()) - r.latency - window;
    return testutil::toDb (amplitude (in, from, window, freq, r.fs) / amplitude (out, from + r.latency, window, freq, r.fs));
}

//======================================================================================================

/** An impulse comes out exactly latency() later, whatever the controls; latency() never moves. */
void testLatency (const Rate& r, int numCh)
{
    MultibandStage::Controls peaky;    peaky.truePeak = true;
    MultibandStage::Controls apart;    apart.stereoIndSustain = 1.0f; apart.stereoIndTransient = 1.0f;
    MultibandStage::Controls slow;     slow.character = 10.0f; slow.style = 3;
    MultibandStage::Controls fast;     fast.character = 0.0f; fast.style = 0;
    const MultibandStage::Controls cases[] = { allOff(), peaky, apart, slow, fast };

    MultibandStage st;
    st.prepare (r.fs, numCh, kMaxBlock, MultibandTuning {});
    CHECK_MSG (st.latency() == r.latency, "fs %.0f: latency %d, expected %d", r.fs, st.latency(), r.latency);

    const int at = 1000;
    for (const auto& c : cases)
    {
        st.setControls (c);
        st.reset();
        CHECK (st.latency() == r.latency);

        Signal x = zeros (numCh, at + r.latency + 2000);
        for (auto& ch : x) ch[at] = 0.2f;      // under the ceiling: nothing to limit
        processRange (st, x, 0, length (x), 5);

        for (const auto& ch : x)
        {
            const auto peak = std::max_element (ch.begin(), ch.end(), [] (float a, float b) { return std::abs (a) < std::abs (b); });
            const int where = static_cast<int> (peak - ch.begin());
            double rest = 0.0;
            for (int i = 0; i < length (x); ++i) if (i != where) rest = std::max (rest, static_cast<double> (std::abs (ch[static_cast<size_t> (i)])));
            CHECK_MSG (where == at + r.latency && *peak >= 0.2f - 1.0e-5f && rest < 1.0e-5,
                       "fs %.0f, %d ch: peak %.4f at %d, rest %.2g", r.fs, numCh, static_cast<double> (*peak), where - at, rest);
        }
    }
}

/** Below the ceiling with everything off the stage is a delay: output = input, latency() late. */
void testTransparent (const Rate& r, int numCh)
{
    Signal in = noiseSignal (r.fs, numCh, 1.0, 0.3f, 3);
    for (int c = 0; c < numCh; ++c)
    {
        addSine (in[static_cast<size_t> (c)], 100.0, r.fs, 0.25f, 0.5 * c);
        addSine (in[static_cast<size_t> (c)], 3000.0, r.fs, 0.2f);
    }

    MultibandStage st;
    st.prepare (r.fs, numCh, kMaxBlock, MultibandTuning {});
    Signal out = in;
    processRange (st, out, 0, length (out), 9);

    double worst = 0.0;
    for (int c = 0; c < numCh; ++c)
        for (int i = r.latency; i < length (in); ++i)
            worst = std::max (worst, static_cast<double> (std::abs (out[static_cast<size_t> (c)][static_cast<size_t> (i)]
                                                                     - in[static_cast<size_t> (c)][static_cast<size_t> (i - r.latency)])));
    CHECK_MSG (worst < 1.0e-5, "fs %.0f, %d ch: largest difference %.3g", r.fs, numCh, worst);
    for (int b = 0; b < kNumBands; ++b) CHECK (st.bandReductionDb (b) == 0.0f);
}

/** Four hot tones, one per band: every one comes down, none comes up, and the meters stay >= 0. */
void testNoBoost (const Rate& r, int numCh)
{
    const double freqs[kNumBands] = { 50.0, 400.0, 2500.0, 12000.0 };   // all multiples of 50 Hz
    Signal in = zeros (numCh, toSamples (1.5, r.fs));
    for (int c = 0; c < numCh; ++c)
        for (int b = 0; b < kNumBands; ++b)
            addSine (in[static_cast<size_t> (c)], freqs[b], r.fs, 0.8f, 0.7 * b + 0.3 * c);

    bool metersOk = true;
    const Signal out = run (r, in, allOff(), 11, &metersOk);
    CHECK (metersOk);

    const int window = 20 * toSamples (1.0 / 50.0, r.fs);
    double least = 1.0e9;
    for (int c = 0; c < numCh; ++c)
        for (int b = 0; b < kNumBands; ++b)
        {
            const double db = reductionDb (r, in[static_cast<size_t> (c)], out[static_cast<size_t> (c)], freqs[b], window);
            CHECK_MSG (db > -0.01, "fs %.0f, ch %d, %.0f Hz: %.3f dB of boost", r.fs, c, freqs[b], -db);
            least = std::min (least, db);
        }
    CHECK_MSG (least > 0.5, "fs %.0f, %d ch: a tone came down only %.3f dB", r.fs, numCh, least);
}

/** Overshoot of the stage on hot material. A sample counts as over when it passes the ceiling by
    more than float rounding (the allocator lands the sum exactly on the ceiling). */
constexpr double kRounding = 1.0e-5;
struct Overshoot { double worst = 1.0; long over = 0; long total = 0; };

void measure (const Rate& r, const Signal& out, Overshoot& o)
{
    for (const auto& ch : out)
        for (int i = r.latency; i < length (out); ++i)
        {
            const double v = std::abs (ch[static_cast<size_t> (i)]);
            o.worst = std::max (o.worst, v);
            o.over += v > 1.0 + kRounding ? 1 : 0;
            ++o.total;
        }
}

/** Selector tuning for the alignment tests: style Hard pins the index to 0 (the fastest candidate,
    which is the demand itself), and style Open, which nothing ever scores clean enough for, to K-1. */
MultibandTuning pinnedTuning (float frameSec)
{
    MultibandTuning t;
    t.selector.frameSec = frameSec;
    t.selector.toleranceDbAtZero = -1.0e9f;
    t.selector.toleranceDbPerUnit = 0.0f;
    t.selector.slowPenaltyDbPerStep = -1.0e6f;
    t.selector.capBase[3] = 0.0f;
    t.selector.capPerCharacter[3] = 0.0f;
    t.selector.capSlope = 0.0f;
    // No repair pass: it would keep the output inside the ceiling whatever the alignment, and
    // testFastestIsExact() is there to see the bands meet their own gains.
    t.repairOvershoot = 0.0f;
    return t;
}

/** With the index held at 0 the gain is the demand itself, so the output must sit inside the
    ceiling exactly, linked or not, without the repair pass: this pins the bands to their gains
    sample for sample. Run with the demand waiting for the index (default frame) and the index
    waiting for the demand. */
void testFastestIsExact (const Rate& r, int numCh, float frameSec)
{
    MultibandStage::Controls hard;
    hard.style = 3;

    MultibandStage st;
    st.prepare (r.fs, numCh, kMaxBlock, pinnedTuning (frameSec));
    st.setControls (hard);
    Signal x = noiseSignal (r.fs, numCh, 1.0, 2.0f, 23);
    processRange (st, x, 0, length (x), 0);

    Overshoot o;
    measure (r, x, o);
    CHECK_MSG (o.worst <= 1.0 + kRounding && st.speed() == 0.0f, "fs %.0f, %d ch, frame %.3f s: peak %.7f, speed %.3f",
               r.fs, numCh, static_cast<double> (frameSec), o.worst, static_cast<double> (st.speed()));
}

/** The index that blends a gain describes the same input sample as the gain. The style switches from
    Open (index K-1) to Hard (index 0) mid-way; the first Hard decision comes from the frame centred
    on input sample vc, so the index change must be centred on the output sample that carries vc.
    Before it the output is bit for bit the all-slow output, after it the all-fast output. */
void testIndexAlignment (const Rate& r, int numCh, float frameSec)
{
    const int frame = nextPow2 (toSamples (frameSec, r.fs / r.factor));     // base-rate samples
    const int hop = r.factor * frame / 4;                                    // full-rate samples
    const int ls = r.factor * (r.selectorLe + frame / 2 + 2 * (frame / 4)) + r.decimDelay;
    const int latency = std::max (ls, r.lx + kTruePeakLatency + r.le);

    const Signal in = noiseSignal (r.fs, numCh, 1.0, 2.0f, 71);
    const int switchAt = toSamples (0.5, r.fs) + 37;
    const int n0 = (switchAt / hop + 1) * hop;          // the first Hard decision is held from here
    // It is the decision of the frame that ended one hop earlier; its centre, as an input sample:
    const int vc = n0 - hop - r.factor * (frame / 2 + r.selectorLe) - r.decimDelay;
    const int mid = vc + latency;

    MultibandStage::Controls open, hard;
    open.style = 0;
    hard.style = 3;

    // speedAround: the index in force for output samples mid-1 and mid, read through speed() with
    // one-sample calls there.
    const auto render = [&] (const MultibandStage::Controls& first, const MultibandStage::Controls& second, float* speedAround)
    {
        MultibandStage st;
        st.prepare (r.fs, numCh, kMaxBlock, pinnedTuning (frameSec));
        CHECK_MSG (st.latency() == latency, "fs %.0f, frame %d: latency %d, expected %d", r.fs, frame, st.latency(), latency);
        Signal x = in;
        st.setControls (first);
        processRange (st, x, 0, switchAt, 3);
        st.setControls (second);
        processRange (st, x, switchAt, mid - 1, 4);
        for (int k = 0; k < 2; ++k)
        {
            processRange (st, x, mid - 1 + k, mid + k, 0);
            speedAround[k] = st.speed();
        }
        processRange (st, x, mid + 1, length (x), 5);
        return x;
    };

    float unused[2], around[2];
    const Signal slow = render (open, open, unused);
    const Signal fast = render (hard, hard, unused);
    const Signal switched = render (open, hard, around);

    // The index crosses its midpoint (speed 0.5) exactly at the output sample that carries vc ...
    CHECK_MSG (around[0] > 0.5f && around[1] < 0.5f, "fs %.0f, %d ch, frame %d: speed %.4f, %.4f around %d",
               r.fs, numCh, frame, static_cast<double> (around[0]), static_cast<double> (around[1]), mid);

    // ... and the output follows it: the smoother spreads the change over 2H+1 samples around mid.
    for (size_t c = 0; c < in.size(); ++c)
    {
        bool before = true, after = true;
        int differ = 0;
        for (int i = switchAt; i < mid - hop; ++i) before = before && switched[c][static_cast<size_t> (i)] == slow[c][static_cast<size_t> (i)];
        for (int i = mid + hop + 1; i < length (in); ++i) after = after && switched[c][static_cast<size_t> (i)] == fast[c][static_cast<size_t> (i)];

        // Slow and fast must differ right at both edges, or a misplaced switch would go unseen.
        for (int i = 1; i <= 32; ++i)
            differ += (slow[c][static_cast<size_t> (mid - hop - i)] != fast[c][static_cast<size_t> (mid - hop - i)] ? 1 : 0)
                    + (slow[c][static_cast<size_t> (mid + hop + i)] != fast[c][static_cast<size_t> (mid + hop + i)] ? 1 : 0);

        CHECK_MSG (before && after && differ > 48, "fs %.0f, %d ch, frame %d: before %d, after %d, differ %d",
                   r.fs, numCh, frame, static_cast<int> (before), static_cast<int> (after), differ);
    }
}

/** Hot material: the stage's own output stays inside the ceiling, whatever the smoothing and the
    linking do to the band gains. The envelopes lower bands that pulled the sum back (the allocator
    counted on those), so without the final repair a drum loop driven 20 dB into the stage came out
    well over the ceiling and left the work to the catch limiter. */
void testHot()
{
    MultibandTuning repaired;
    repaired.repairOvershoot = 1.0f;     // what this test is about

    MultibandStage::Controls slowest;
    slowest.character = 10.0f;
    slowest.style = 0;
    MultibandStage::Controls partLinked;
    partLinked.stereoIndTransient = 0.6f;
    partLinked.stereoIndSustain = 0.2f;

    struct Case { const char* name; MultibandStage::Controls controls; };
    const Case cases[] = { { "default controls", allOff() }, { "Character 10, Open", slowest }, { "part-linked", partLinked } };

    double worstDb = -100.0;
    for (const Case& k : cases)
        for (const Rate& r : kRates)
            for (int numCh : { 1, 2 })
            {
                Overshoot noise, drums, driven;
                measure (r, run (r, noiseSignal (r.fs, numCh, 1.5, 2.0f, 21), k.controls, 0, nullptr, repaired), noise);
                measure (r, run (r, drumLoop (r.fs, numCh, 1.5, 10.0, 31), k.controls, 0, nullptr, repaired), drums);
                measure (r, run (r, drumLoop (r.fs, numCh, 1.5, 20.0, 7), k.controls, 0, nullptr, repaired), driven);
                const double worst = std::max ({ noise.worst, drums.worst, driven.worst });
                CHECK_MSG (worst <= 1.0 + 1.0e-6, "%s, fs %.0f, %d ch: peak %.7f (noise %.7f, drums +10 %.7f, drums +20 %.7f)",
                           k.name, r.fs, numCh, worst, noise.worst, drums.worst, driven.worst);
                worstDb = std::max (worstDb, testutil::toDb (worst));
            }

    std::printf ("hot: noise +6 dB, drum loop +10 and +20 dB, three control sets: worst %.6f dB re the ceiling\n", worstDb);
}

/** tuning.repairOvershoot 0 skips the repair pass. The stage's own output may then pass the ceiling
    (the drum loop driven 20 dB in, part-linked, does), but the catch limiter that follows it in
    the engine still lets no sample past 1. In between, each band's gain is the linear blend of 1 and
    its repaired gain, and the output, linear in the gains, is the same blend of the two outputs. */
void testRepairSwitch()
{
    MultibandStage::Controls partLinked;
    partLinked.stereoIndTransient = 0.6f;
    partLinked.stereoIndSustain = 0.2f;

    const auto tuned = [] (float amount)
    {
        MultibandTuning t;
        t.repairOvershoot = amount;
        return t;
    };

    double worstUnrepairedDb = -100.0, worstCaught = 0.0;
    for (const Rate& r : kRates)
        for (int numCh : { 1, 2 })
        {
            const Signal in = drumLoop (r.fs, numCh, 1.5, 20.0, 7);
            bool metersOk = true;
            const Signal none = run (r, in, partLinked, 0, nullptr, tuned (0.0f));
            const Signal half = run (r, in, partLinked, 19, &metersOk, tuned (0.5f));
            const Signal full = run (r, in, partLinked, 0, nullptr, tuned (1.0f));
            CHECK (metersOk);

            Overshoot unrepaired, repaired;
            measure (r, none, unrepaired);
            measure (r, full, repaired);
            CHECK_MSG (repaired.worst <= 1.0 + 1.0e-6, "fs %.0f, %d ch: repaired peak %.7f", r.fs, numCh, repaired.worst);
            CHECK_MSG (unrepaired.worst > 1.1, "fs %.0f, %d ch: without the repair the peak is only %.4f", r.fs, numCh, unrepaired.worst);
            worstUnrepairedDb = std::max (worstUnrepairedDb, testutil::toDb (unrepaired.worst));

            double blendError = 0.0;
            for (int c = 0; c < numCh; ++c)
                for (int i = 0; i < length (in); ++i)
                {
                    const auto at = [&] (const Signal& x) { return static_cast<double> (x[static_cast<size_t> (c)][static_cast<size_t> (i)]); };
                    blendError = std::max (blendError, std::abs (at (half) - 0.5 * (at (none) + at (full))));
                }
            CHECK_MSG (blendError < 1.0e-5, "fs %.0f, %d ch: repair 0.5 is %.3g off the mean of 0 and 1", r.fs, numCh, blendError);

            // The catch limiter after the unrepaired stage, as the engine wires them.
            CatchLimiter catcher;
            catcher.prepare (r.fs, numCh, kMaxBlock, CatchTuning {});
            Signal caught = none;
            testutil::forRandomBlocks (length (caught), kMaxBlock, 23, [&] (int offset, int n)
            {
                float* ptr[2] = { caught.front().data() + offset, caught.back().data() + offset };
                catcher.process (ptr, n);
            });
            for (const auto& ch : caught)
                worstCaught = std::max (worstCaught, testutil::maxAbs (ch));
            CHECK_MSG (worstCaught <= 1.0, "fs %.0f, %d ch: %.7f after the catch limiter", r.fs, numCh, worstCaught);
        }

    std::printf ("repair off: drum loop +20 dB, part-linked: stage up to %.2f dB over the ceiling, %.6f after the catch limiter\n",
                 worstUnrepairedDb, worstCaught);
}

/** A loud 60 Hz tone and a quiet 3 kHz tone: only the low band comes down. */
void testSeparation (const Rate& r, int numCh)
{
    Signal in = zeros (numCh, toSamples (1.5, r.fs));
    for (auto& ch : in)
    {
        addSine (ch, 60.0, r.fs, 3.0f);
        addSine (ch, 3000.0, r.fs, 0.1f);
    }

    const Signal out = run (r, in, allOff());
    const int window = 24 * toSamples (1.0 / 60.0, r.fs);
    const double low = reductionDb (r, in[0], out[0], 60.0, window);
    const double high = reductionDb (r, in[0], out[0], 3000.0, window);
    CHECK_MSG (low > 6.0 && std::abs (high) < 0.1, "fs %.0f, %d ch: 60 Hz down %.2f dB, 3 kHz down %.3f dB", r.fs, numCh, low, high);
}

/** A loud tone in the left channel only: at link 1 the right channel's same band comes down with it,
    at independence 1 it is left alone. */
void testStereoLink (const Rate& r)
{
    Signal in = zeros (2, toSamples (1.5, r.fs));
    addSine (in[0], 400.0, r.fs, 3.0f);
    addSine (in[1], 500.0, r.fs, 0.2f);         // same band (120 Hz .. 1 kHz), far under the ceiling
    const int window = 40 * toSamples (1.0 / 100.0, r.fs);

    MultibandStage::Controls apart;
    apart.stereoIndSustain = 1.0f;
    apart.stereoIndTransient = 1.0f;

    const Signal linkedOut = run (r, in, allOff());
    const Signal apartOut = run (r, in, apart);
    const double linkedLeft = reductionDb (r, in[0], linkedOut[0], 400.0, window);
    const double linkedRight = reductionDb (r, in[1], linkedOut[1], 500.0, window);
    const double apartLeft = reductionDb (r, in[0], apartOut[0], 400.0, window);
    const double apartRight = reductionDb (r, in[1], apartOut[1], 500.0, window);

    CHECK_MSG (linkedLeft > 6.0 && linkedRight > 6.0, "fs %.0f linked: left %.2f, right %.2f dB", r.fs, linkedLeft, linkedRight);
    CHECK_MSG (apartLeft > 6.0 && std::abs (apartRight) < 0.01, "fs %.0f apart: left %.2f, right %.3f dB", r.fs, apartLeft, apartRight);
}

/** Random blocks, one call far over maxBlockSize and a second pass after reset() give bit-identical
    output across control changes, with every option in use; no allocation in process(). */
void testBlocks (const Rate& r, int numCh)
{
    Signal in = drumLoop (r.fs, numCh, 1.5, 8.0, 41);
    const Signal hiss = noiseSignal (r.fs, numCh, 1.5, 0.5f, 43);
    for (size_t c = 0; c < in.size(); ++c)
        for (size_t i = 0; i < in[c].size(); ++i) in[c][i] += hiss[c][i];
    const int switchAt = toSamples (0.7, r.fs) + 101;

    MultibandStage::Controls first;
    first.truePeak = true;
    first.stereoIndSustain = 0.3f; first.stereoIndTransient = 0.7f; first.character = 6.0f; first.style = 2;
    MultibandStage::Controls second;
    second.character = 1.0f; second.style = 0; second.stereoIndTransient = 1.0f;

    MultibandStage st;
    st.prepare (r.fs, numCh, kMaxBlock, MultibandTuning {});

    const auto pass = [&] (uint32_t seedA, uint32_t seedB, long* allocations)
    {
        Signal x = in;
        st.reset();
        st.setControls (first);
        processRange (st, x, 0, switchAt, seedA, allocations);
        st.setControls (second);
        processRange (st, x, switchAt, length (x), seedB, allocations);
        return x;
    };

    long allocations = 0;
    const Signal whole = pass (0, 0, nullptr);
    const Signal blocks = pass (7, 8, &allocations);
    const Signal again = pass (0, 0, nullptr);

    bool same = true, finite = true;
    for (int c = 0; c < numCh; ++c)
    {
        same = same && testutil::identical (whole[static_cast<size_t> (c)], blocks[static_cast<size_t> (c)])
                    && testutil::identical (whole[static_cast<size_t> (c)], again[static_cast<size_t> (c)]);
        for (float v : whole[static_cast<size_t> (c)]) finite = finite && std::isfinite (v);
    }
    CHECK_MSG (same, "fs %.0f, %d ch", r.fs, numCh);
    CHECK (finite);
    CHECK (allocations == 0);
}

/** Silence gives exact silence. Loud material, then huge, infinite and NaN samples, then silence:
    the output stays finite and ends in exact silence. */
void testSilenceAndExtremes (const Rate& r, int numCh)
{
    MultibandStage::Controls c;
    c.truePeak = true;

    MultibandStage st;
    st.prepare (r.fs, numCh, kMaxBlock, MultibandTuning {});
    st.setControls (c);

    Signal quiet = zeros (numCh, toSamples (0.5, r.fs));
    processRange (st, quiet, 0, length (quiet), 13);
    bool silent = true;
    for (const auto& ch : quiet) for (float v : ch) silent = silent && v == 0.0f;
    CHECK (silent);

    Signal x = noiseSignal (r.fs, numCh, 2.0, 4.0f, 51);
    const float extremes[] = { 1.0e30f, std::numeric_limits<float>::max(), -std::numeric_limits<float>::max(),
                               std::numeric_limits<float>::infinity(), -std::numeric_limits<float>::infinity(),
                               std::numeric_limits<float>::quiet_NaN(), 0.0f };
    for (auto& ch : x)
    {
        for (int i = toSamples (0.3, r.fs); i < toSamples (0.35, r.fs); ++i)
            ch[static_cast<size_t> (i)] = extremes[i % 7];
        std::fill (ch.begin() + toSamples (0.35, r.fs), ch.end(), 0.0f);
    }

    bool metersOk = true;
    processRange (st, x, 0, length (x), 17, nullptr, &metersOk);
    CHECK (metersOk);

    bool finite = true, endsSilent = true;
    for (const auto& ch : x)
        for (int i = 0; i < length (x); ++i)
        {
            finite = finite && std::isfinite (ch[static_cast<size_t> (i)]);
            if (i >= toSamples (1.5, r.fs)) endsSilent = endsSilent && ch[static_cast<size_t> (i)] == 0.0f;
        }
    CHECK_MSG (finite && endsSilent, "fs %.0f, %d ch", r.fs, numCh);
}

/** One line: cost per second of hot stereo audio at 48 and 192 kHz. */
void printTiming()
{
    double us[2] = {};
    const double rates[2] = { 48000.0, 192000.0 };
    for (int k = 0; k < 2; ++k)
    {
        const double seconds = 5.0;
        Signal x = drumLoop (rates[k], 2, seconds, 10.0, 61);
        MultibandStage st;
        st.prepare (rates[k], 2, kMaxBlock, MultibandTuning {});

        const auto start = std::chrono::steady_clock::now();
        for (int offset = 0; offset < length (x); offset += kMaxBlock)
        {
            float* ptr[2] = { x[0].data() + offset, x[1].data() + offset };
            st.process (ptr, std::min (kMaxBlock, length (x) - offset));
        }
        us[k] = 1.0e6 * std::chrono::duration<double> (std::chrono::steady_clock::now() - start).count() / seconds;
    }

    std::printf ("timing: stereo, drum loop +10 dB: %.0f us per second of audio at 48 kHz, %.0f us at 192 kHz\n", us[0], us[1]);
}

} // namespace

namespace {

/** Punch's drive. Without a maximum (the default tuning) Punch changes nothing here, bit for bit. With
    one: the bands wait Ld (latency max (Lx + Lt + Ld + Le, Ls)); a loud 60 Hz tone on the left lifts a
    quiet 3 kHz tone on the right (linked, unlimited), the left tone stays limited, everything stays
    inside the ceiling, amount 0 is bit-exact with Punch off, and random blocks give the same bits. */
void testDrive (const Rate& r)
{
    Signal in = zeros (2, toSamples (1.2, r.fs));
    addSine (in[0], 60.0, r.fs, 3.16f);
    addSine (in[1], 3000.0, r.fs, 0.0316f);
    const int window = 30 * toSamples (1.0 / 60.0, r.fs);

    MultibandStage::Controls off;
    MultibandStage::Controls on;
    on.punchOn = true;
    on.punch = 1.0f;
    MultibandStage::Controls none = on;
    none.punch = 0.0f;

    CHECK (testutil::identical (run (r, in, on)[1], run (r, in, off)[1]));

    MultibandTuning t;
    t.punch.driveMaxDb = 6.0f;
    t.punch.driveLookaheadSec = 0.03f;
    const int ld = toSamples (0.03, r.fs);
    const int expected = std::max (r.lx + kTruePeakLatency + ld + r.le, r.latency);     // r.latency = max (Lx + Lt + Le, Ls)

    MultibandStage st;
    st.prepare (r.fs, 2, kMaxBlock, t);
    CHECK_MSG (st.latency() == expected, "fs %.0f: latency %d, expected %d", r.fs, st.latency(), expected);

    bool metersOk = true;
    const Signal plain = run (r, in, off, 0, nullptr, t);
    const Signal driven = run (r, in, on, 0, &metersOk, t);
    const Signal chopped = run (r, in, on, 21, nullptr, t);
    CHECK (metersOk);
    CHECK (testutil::identical (driven[0], chopped[0]) && testutil::identical (driven[1], chopped[1]));
    const Signal zeroAmount = run (r, in, none, 0, nullptr, t);
    CHECK (testutil::identical (zeroAmount[0], plain[0]) && testutil::identical (zeroAmount[1], plain[1]));

    const int from = length (in) - st.latency() - window;
    const double lift = testutil::toDb (amplitude (driven[1], from + st.latency(), window, 3000.0, r.fs)
                                        / amplitude (plain[1], from + st.latency(), window, 3000.0, r.fs));
    const double loud = reductionDb ({ r.fs, st.latency(), 0, 0, 0, 0, 0 }, in[0], driven[0], 60.0, window);
    CHECK_MSG (lift > 1.0 && lift <= 6.0 + 1.0e-3, "fs %.0f: the quiet right tone rises %.2f dB", r.fs, lift);
    CHECK_MSG (loud > 8.0, "fs %.0f: the loud left tone comes down only %.2f dB", r.fs, loud);

    double peak = 0.0;
    for (const auto& ch : driven) peak = std::max (peak, testutil::maxAbs (ch));
    CHECK_MSG (peak <= 1.0 + kRounding, "fs %.0f: peak %.7f", r.fs, peak);
}

} // namespace

int main()
{
    for (const Rate& r : kRates)
    {
        for (int numCh : { 1, 2 })
        {
            testLatency (r, numCh);
            testTransparent (r, numCh);
            testNoBoost (r, numCh);
            testSeparation (r, numCh);
            for (float frameSec : { MultibandTuning {}.selector.frameSec, kShortFrameSec })
            {
                testFastestIsExact (r, numCh, frameSec);
                testIndexAlignment (r, numCh, frameSec);
            }
            testBlocks (r, numCh);
            testSilenceAndExtremes (r, numCh);
        }
        testStereoLink (r);
        testDrive (r);
    }

    testHot();
    testRepairSwitch();
    printTiming();
    return testutil::finish ("test_multiband");
}
