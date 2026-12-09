// Tests for Crossover: the linear-phase 4-band split.
//
// Expectations come from the contract (bands add up to the delayed input, linear phase, fixed
// latency) and from the tuning itself (band edges, transition width). magnitude() is checked
// against sines measured through process(), not against itself.

#include "lufsmaxx/Crossover.h"

#include <array>
#include <chrono>
#include <cstring>

#include "TestUtil.h"

using namespace lufsmaxx;

namespace {

using Signal = std::vector<float>;
using BandSet = std::array<std::vector<Signal>, kNumBands>;     // [band][channel]

constexpr int kMaxBlock = 512;

/** Pointer tables for one process() call. */
struct BlockIo
{
    BlockIo() { for (int b = 0; b < kNumBands; ++b) bands[b] = y[b]; }
    BlockIo (const BlockIo&) = delete;
    BlockIo& operator= (const BlockIo&) = delete;

    const float* x[kMaxChannels] = {};
    float* y[kNumBands][kMaxChannels] = {};
    float* const* bands[kNumBands] = {};
};

/** Feeds `in` (one signal per channel) through the crossover. maxBlock 0: one call for
    everything; otherwise random block sizes up to maxBlock. */
BandSet run (Crossover& xo, const std::vector<Signal>& in, int maxBlock, uint32_t seed = 1)
{
    const size_t channels = in.size();
    const int total = static_cast<int> (in[0].size());

    BandSet out;
    for (auto& band : out)
        band.assign (channels, Signal (static_cast<size_t> (total), 123.0f));   // must all be overwritten

    BlockIo io;
    const auto block = [&] (int offset, int n)
    {
        for (size_t ch = 0; ch < channels; ++ch)
        {
            io.x[ch] = in[ch].data() + offset;
            for (size_t b = 0; b < out.size(); ++b)
                io.y[b][ch] = out[b][ch].data() + offset;
        }
        xo.process (io.x, io.bands, n);
    };

    if (maxBlock == 0)
        block (0, total);
    else
        testutil::forRandomBlocks (total, maxBlock, seed, block);
    return out;
}

bool identical (const BandSet& a, const BandSet& b)
{
    for (size_t band = 0; band < a.size(); ++band)
        for (size_t ch = 0; ch < a[band].size(); ++ch)
            if (! testutil::identical (a[band][ch], b[band][ch]))
                return false;
    return true;
}

/** Largest |sum of the four bands - input delayed by `latency`| over the whole signal. */
double reconstructionError (const BandSet& out, const Signal& in, size_t ch, int latency)
{
    const size_t delay = static_cast<size_t> (latency);
    double worst = 0.0;
    for (size_t n = 0; n < in.size(); ++n)
    {
        float sum = 0.0f;
        for (const auto& band : out)
            sum += band[ch][n];
        const float want = n >= delay ? in[n - delay] : 0.0f;
        worst = std::max (worst, static_cast<double> (std::abs (sum - want)));
    }
    return worst;
}

/** Largest magnitude in [begin, end) over all bands and channels; infinity if anything is not finite. */
double peak (const BandSet& out, int begin, int end)
{
    double worst = 0.0;
    for (const auto& band : out)
        for (const auto& channel : band)
            for (int n = begin; n < end; ++n)
            {
                const double v = std::abs (static_cast<double> (channel[static_cast<size_t> (n)]));
                worst = std::isfinite (v) ? std::max (worst, v) : HUGE_VAL;
            }
    return worst;
}

/** Amplitude of the component at w radians per sample in y[0 .. n): least-squares fit of
    a cos + b sin, which is exact for any window length. */
double amplitudeAt (const float* y, int n, double w)
{
    double cc = 0.0, ss = 0.0, cs = 0.0, yc = 0.0, ys = 0.0;
    for (int i = 0; i < n; ++i)
    {
        const double c = std::cos (w * i), s = std::sin (w * i);
        cc += c * c;  ss += s * s;  cs += c * s;
        yc += y[i] * c;  ys += y[i] * s;
    }
    const double det = cc * ss - cs * cs;
    return std::hypot ((yc * ss - ys * cs) / det, (ys * cc - yc * cs) / det);
}

//==============================================================================================
// Bands add up to the delayed input; any block split gives the same bits; reset() restores the
// fresh state; channels do not influence each other. Latency is C + P for N = 1024 r - 1 taps.
void testSplit (double fs, int channels)
{
    const CrossoverTuning tuning;
    Crossover xo;
    xo.prepare (fs, channels, kMaxBlock, tuning);

    const int factor = rateFactor (fs);
    const int latency = xo.latency();
    CHECK_MSG (latency == (1024 * factor - 2) / 2 + 256 * factor, "fs %.0f: latency %d", fs, latency);

    std::vector<Signal> in;
    for (int ch = 0; ch < channels; ++ch)
        in.push_back (testutil::noise (5 * latency + 777, 11u + static_cast<uint32_t> (ch)));

    const BandSet whole = run (xo, in, 0);
    for (size_t ch = 0; ch < in.size(); ++ch)
    {
        const double err = reconstructionError (whole, in[ch], ch, latency);
        CHECK_MSG (err < 1.0e-5, "fs %.0f, %d ch: band sum is off by %.3g", fs, channels, err);
    }

    xo.reset();
    CHECK_MSG (identical (whole, run (xo, in, 700, 5)), "fs %.0f, %d ch: random blocks differ", fs, channels);
    xo.reset();
    CHECK_MSG (identical (whole, run (xo, in, 1)), "fs %.0f, %d ch: single-sample blocks differ", fs, channels);

    for (size_t ch = 0; channels == 2 && ch < 2; ++ch)
    {
        Crossover mono;
        mono.prepare (fs, 1, kMaxBlock, tuning);
        const BandSet alone = run (mono, { in[ch] }, 333, 9);
        bool same = true;
        for (size_t b = 0; b < alone.size(); ++b)
            same = same && testutil::identical (alone[b][0], whole[b][ch]);
        CHECK_MSG (same, "fs %.0f: channel %d is not independent", fs, static_cast<int> (ch));
    }
}

// process() must not touch the heap, whatever the block size.
void testNoAllocation()
{
    Crossover xo;
    xo.prepare (48000.0, 2, kMaxBlock, CrossoverTuning());

    const Signal in = testutil::noise (4096, 3);
    Signal out[kNumBands][kMaxChannels];
    BlockIo io;
    for (int ch = 0; ch < kMaxChannels; ++ch)
    {
        io.x[ch] = in.data();
        for (int b = 0; b < kNumBands; ++b)
        {
            out[b][ch].assign (in.size(), 0.0f);
            io.y[b][ch] = out[b][ch].data();
        }
    }

    testutil::AllocGuard guard;
    for (int n : { 1, 7, 255, 256, 257, 512, 4096 })
        xo.process (io.x, io.bands, n);
    CHECK (guard.count() == 0);
}

// An impulse comes out at latency(), and every band's response is symmetric about that point.
void testImpulse (double fs)
{
    Crossover xo;
    xo.prepare (fs, 1, kMaxBlock, CrossoverTuning());
    const int latency = xo.latency();
    const int centre = (1024 * rateFactor (fs) - 2) / 2;    // the FIR reaches this far either side

    Signal impulse (static_cast<size_t> (2 * latency + 1), 0.0f);
    impulse[0] = 1.0f;
    const BandSet out = run (xo, { impulse }, 300, 2);

    for (size_t b = 0; b < out.size(); ++b)
    {
        const Signal& h = out[b][0];
        double asymmetry = 0.0, outside = 0.0;
        for (int m = 1; m <= latency; ++m)
        {
            const double early = h[static_cast<size_t> (latency - m)], late = h[static_cast<size_t> (latency + m)];
            asymmetry = std::max (asymmetry, std::abs (early - late));
            if (m > centre)
                outside = std::max ({ outside, std::abs (early), std::abs (late) });
        }
        CHECK_MSG (asymmetry < 2.0e-6, "fs %.0f band %d: asymmetry %.3g", fs, static_cast<int> (b), asymmetry);
        CHECK_MSG (outside < 2.0e-6, "fs %.0f band %d: %.3g outside the FIR", fs, static_cast<int> (b), outside);
    }

    // The band sum is the impulse itself, at latency() and nowhere else.
    CHECK (reconstructionError (out, impulse, 0, latency) < 1.0e-5);
}

// Shape of the bands with the default tuning, and magnitude() against measured sines.
void testResponse (double fs)
{
    const CrossoverTuning tuning;
    Crossover xo;
    xo.prepare (fs, 1, kMaxBlock, tuning);

    // Neighbouring bands cross within 6 % of the nominal edge: just below it the lower band
    // is the louder one, just above it the upper band.
    for (int i = 0; i < 3; ++i)
    {
        const float edge = tuning.freqHz[i];
        CHECK_MSG (xo.magnitude (i, 0.94f * edge) > xo.magnitude (i + 1, 0.94f * edge), "fs %.0f edge %d", fs, i);
        CHECK_MSG (xo.magnitude (i, 1.06f * edge) < xo.magnitude (i + 1, 1.06f * edge), "fs %.0f edge %d", fs, i);
    }

    // Pass bands and stop bands. Band 0 is probed at 10 Hz, not 30 Hz: with the default tuning
    // the flat part of the lowest low-pass ends at 120 Hz / 2^0.75 = 71 Hz, while the window
    // of a 1023-tap FIR smears the response over about +-128 Hz, so the band never quite
    // reaches unity (-0.06 dB at 0 Hz, -0.24 dB at 30 Hz at 48 kHz). What it misses is in
    // band 1: the sum is still exact.
    const double low10 = testutil::toDb (xo.magnitude (0, 10.0f));
    const double low30 = testutil::toDb (xo.magnitude (0, 30.0f));
    const double low4k = testutil::toDb (xo.magnitude (0, 4000.0f));
    const double top15k = testutil::toDb (xo.magnitude (3, 15000.0f));
    const double top100 = testutil::toDb (xo.magnitude (3, 100.0f));
    CHECK_MSG (std::abs (low10) < 0.1, "fs %.0f: band 0 at 10 Hz is %.3f dB", fs, low10);
    CHECK_MSG (std::abs (low30) < 0.3, "fs %.0f: band 0 at 30 Hz is %.3f dB", fs, low30);
    CHECK_MSG (low4k < -40.0, "fs %.0f: band 0 at 4 kHz is %.1f dB", fs, low4k);
    CHECK_MSG (std::abs (top15k) < 0.1, "fs %.0f: band 3 at 15 kHz is %.3f dB", fs, top15k);
    CHECK_MSG (top100 < -40.0, "fs %.0f: band 3 at 100 Hz is %.1f dB", fs, top100);

    // magnitude() against a sine measured through process(), within 0.1 dB. The small floor
    // covers bands that are far down in their stop band, where rounding noise is all there is.
    const double tenthDb = std::pow (10.0, 0.1 / 20.0) - 1.0;
    const float amplitude = 0.5f;
    const int settle = 3 * xo.latency();                    // the start of the sine has left the FIRs
    const int window = static_cast<int> (0.2 * fs);
    for (double hz : { 50.0, 120.0, 1000.0, 6000.0, 12000.0 })
    {
        xo.reset();
        const BandSet out = run (xo, { testutil::sine (settle + window, hz, fs, amplitude) }, kMaxBlock, 4);
        for (size_t b = 0; b < out.size(); ++b)
        {
            const double measured = amplitudeAt (out[b][0].data() + settle, window, 2.0 * 3.141592653589793 * hz / fs) / amplitude;
            const double predicted = xo.magnitude (static_cast<int> (b), static_cast<float> (hz));
            CHECK_MSG (std::abs (measured - predicted) <= tenthDb * predicted + 1.0e-5,
                       "fs %.0f band %d at %.0f Hz: measured %.6g, magnitude() %.6g", fs, static_cast<int> (b), hz, measured, predicted);
        }
    }
}

// Silence gives exact silence, also after signal; absurd levels stay finite.
void testSilenceAndExtremes()
{
    Crossover xo;
    xo.prepare (48000.0, 2, kMaxBlock, CrossoverTuning());
    const int quiet = 3 * xo.latency();     // by then the FIRs and the spectrum delay line are empty
    const int burst = 3000;

    // noise | silence | far too loud noise | silence | denormal-sized noise
    Signal in (static_cast<size_t> (3 * burst + 4 * quiet), 0.0f);
    const int starts[3] = { 0, burst + 2 * quiet, 2 * burst + 4 * quiet };
    const float levels[3] = { 1.0f, 1.0e15f, 1.0e-38f };
    for (int i = 0; i < 3; ++i)
    {
        const Signal part = testutil::noise (burst, 21u + static_cast<uint32_t> (i), levels[i]);
        std::copy (part.begin(), part.end(), in.begin() + starts[i]);
    }

    CHECK (peak (run (xo, { Signal (2000, 0.0f), Signal (2000, 0.0f) }, kMaxBlock), 0, 2000) == 0.0);

    const BandSet out = run (xo, { in, in }, kMaxBlock, 6);
    CHECK (std::isfinite (peak (out, 0, static_cast<int> (in.size()))));
    CHECK (peak (out, burst + quiet, starts[1]) == 0.0);
    CHECK (peak (out, starts[1] + burst + quiet, starts[2]) == 0.0);
    CHECK (peak (out, starts[2] + quiet, static_cast<int> (in.size())) < 1.0e-30);
}

// Tunings other than the default: one partition, many partitions, and values that need
// clamping. The contract holds for all of them.
void testOtherTunings()
{
    struct Case { int taps48k, partition48k; float edges[3]; float widthOct; int wantLatency; };
    const Case cases[] = {
        { 255, 256, { 120.0f, 1000.0f, 6000.0f }, 1.5f, 127 + 256 },    // FIR shorter than a partition
        { 1023, 64, { 200.0f, 2000.0f, 8000.0f }, 0.5f, 511 + 64 },     // 16 partitions
        { 100, 100, { 5000.0f, 20.0f, 1.0e6f }, 0.0f, 50 + 128 },       // even taps, odd partition, edges out of order
    };

    for (const Case& c : cases)
    {
        CrossoverTuning tuning;
        tuning.taps48k = c.taps48k;
        tuning.partition48k = c.partition48k;
        tuning.widthOct = c.widthOct;
        std::copy (c.edges, c.edges + 3, tuning.freqHz);

        Crossover xo;
        xo.prepare (48000.0, 1, kMaxBlock, tuning);
        CHECK_MSG (xo.latency() == c.wantLatency, "taps %d: latency %d", c.taps48k, xo.latency());

        const Signal in = testutil::noise (4000, 31);
        const BandSet whole = run (xo, { in }, 0);
        CHECK (reconstructionError (whole, in, 0, xo.latency()) < 1.0e-5);
        xo.reset();
        CHECK (identical (whole, run (xo, { in }, 200, 7)));

        // Edges are kept ascending: an edge below its lower neighbour is raised to it, which
        // leaves the band between them empty.
        if (c.edges[1] < c.edges[0])
            CHECK (testutil::maxAbs (whole[1][0]) == 0.0 && xo.magnitude (1, 3000.0f) == 0.0f);
    }
}

// The partition size is a tuning field like the others.
void testTuningField()
{
    struct Find
    {
        const int* partition = nullptr;
        void operator() (const char* name, int& v) { if (std::strcmp (name, "partition48k") == 0) partition = &v; }
        void operator() (const char*, float&) {}
        void operator() (const char*, float*, int) {}
    };
    CrossoverTuning tuning;
    Find find;
    tuning.visit (find);
    CHECK (find.partition == &tuning.partition48k && tuning.partition48k == 256);
}

void reportSpeed()
{
    Crossover xo;
    xo.prepare (48000.0, 2, kMaxBlock, CrossoverTuning());
    const int blocks = 1000;
    const Signal in = testutil::noise (blocks * kMaxBlock, 41);
    Signal out[kNumBands][kMaxChannels];
    BlockIo io;
    for (int b = 0; b < kNumBands; ++b)
        for (int ch = 0; ch < kMaxChannels; ++ch)
        {
            out[b][ch].assign (static_cast<size_t> (kMaxBlock), 0.0f);
            io.y[b][ch] = out[b][ch].data();
        }

    double sink = 0.0;
    const auto begin = std::chrono::steady_clock::now();
    for (int i = 0; i < blocks; ++i)
    {
        io.x[0] = io.x[1] = in.data() + i * kMaxBlock;
        xo.process (io.x, io.bands, kMaxBlock);
        sink += out[1][1][0];
    }
    const double seconds = std::chrono::duration<double> (std::chrono::steady_clock::now() - begin).count();
    CHECK (std::isfinite (sink));
    std::printf ("info: Crossover at 48 kHz, stereo, %d-sample blocks: %.1f ns per sample per channel\n",
                 kMaxBlock, 1.0e9 * seconds / (2.0 * blocks * kMaxBlock));
}

} // namespace

int main()
{
    for (double fs : { 44100.0, 48000.0, 96000.0, 192000.0 })
        for (int channels : { 1, 2 })
            testSplit (fs, channels);

    testNoAllocation();

    for (double fs : { 44100.0, 48000.0, 96000.0 })
    {
        testImpulse (fs);
        testResponse (fs);
    }

    testSilenceAndExtremes();
    testOtherTunings();
    testTuningField();
    reportSpeed();

    return testutil::finish ("test_crossover");
}
