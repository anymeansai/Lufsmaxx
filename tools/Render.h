#pragma once
// Offline rendering through the LufsMaxx engine, and the lufsmaxx-render command line.
//
// The engine is driven the way a host drives the plug-in: prepare once, then process block after
// block, with denormal numbers flushed to zero during process. With latency compensation (the
// default) the engine is fed latencySamples() of extra silence at the end and the first
// latencySamples() of output are dropped, so the result lines up with the input sample for sample
// and has the same length.

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <iosfwd>
#include <random>
#include <string>
#include <vector>

#include "FloatUtil.h"
#include "Json.h"
#include "WavFile.h"
#include "lufsmaxx/Settings.h"
#include "lufsmaxx/Tuning.h"

namespace lufsmaxx::tools {

inline constexpr int kDefaultBlockSize = 512;
inline constexpr int kMaxBlockSize = 1 << 20;

/** How the input is cut into process() calls. */
struct BlockPlan
{
    int blockSize = kDefaultBlockSize;  ///< size of every block, or the largest block when `random`
    bool random = false;                ///< pseudo-random sizes from 1 to blockSize
    std::uint32_t seed = 0;             ///< seed of the random sizes
};

/** Hands out the block sizes of a BlockPlan. The same plan always gives the same sequence. */
class BlockSequence
{
public:
    explicit BlockSequence (const BlockPlan& plan) : plan_ (plan), rng_ (plan.seed) {}

    /** Size of the next block, at most `remaining` (which must be at least 1). */
    int next (std::size_t remaining)
    {
        auto n = static_cast<std::size_t> (plan_.blockSize);
        if (plan_.random)
        {
            n = 1 + static_cast<std::size_t> (rng_() % static_cast<std::uint32_t> (plan_.blockSize));
            if (rng_() % 7 == 0)
                n = 1;      // plenty of single-sample blocks: they are the ones that find bugs
        }
        return static_cast<int> (std::min (n, remaining));
    }

private:
    BlockPlan plan_;
    std::mt19937 rng_;
};

/** What a render did. toJson() is the line of facts lufsmaxx-render prints. */
struct RenderFacts
{
    double sampleRate = 0.0;
    int channels = 0;
    long long frames = 0;           ///< frames in the input
    long long framesOut = 0;        ///< frames in the output (equal to `frames`)
    int latency = 0;                ///< what the engine reported, in samples
    bool compensated = true;
    BlockPlan blocks;
    double peakInDb = kSilenceDb;   ///< sample peak of the input, dBFS (kSilenceDb for silence)
    double peakOutDb = kSilenceDb;  ///< sample peak of the output, dBFS
    double renderSeconds = 0.0;     ///< time spent inside the engine
    double realTimeFactor = 0.0;    ///< audio seconds processed per second of that time
    bool outputFinite = true;       ///< false if the engine produced NaN or infinity
    int badChannel = -1;            ///< where the first such sample is (output position)
    long long badFrame = -1;

    Json toJson() const;
};

/** Sample peak over all channels, linear. Non-finite samples are skipped. */
double peakOf (const AudioBuffer& buffer) noexcept;

/** Finds the first NaN or infinity. Returns false if there is none. */
bool findNonFinite (const AudioBuffer& buffer, int& channel, long long& frame) noexcept;

/** Renders `in` through any engine with the interface of lufsmaxx::Limiter:
        void prepare (double sampleRate, int numChannels, int maxBlockSize);
        void reset();
        int latencySamples() const;
        void process (float* const* io, int numSamples, const Settings&);

    compensate: feed `latency` frames of silence after the input and drop the first `latency`
    frames of output, so `out` is aligned with `in`. Without it `out` is the raw engine output for
    the input alone: delayed by the latency, its end cut off. Either way `out` is as long as `in`. */
template <class Engine>
bool renderThrough (Engine& engine, const Settings& settings, const AudioBuffer& in, const BlockPlan& plan,
                    bool compensate, AudioBuffer& out, RenderFacts& facts, std::string& error)
{
    facts = RenderFacts();
    out.channels.clear();
    out.sampleRate = in.sampleRate;

    const int numChannels = in.numChannels();
    if (numChannels < 1 || numChannels > kMaxChannels)
    {
        error = std::to_string (numChannels) + " channels: the engine takes 1 or " + std::to_string (kMaxChannels);
        return false;
    }
    const std::size_t frames = in.numFrames();
    for (const auto& channel : in.channels)
    {
        if (channel.size() != frames)
        {
            error = "the input channels have different lengths";
            return false;
        }
    }
    if (! (in.sampleRate > 0.0) || ! std::isfinite (in.sampleRate))
    {
        error = "the input has no valid sample rate";
        return false;
    }
    if (plan.blockSize < 1 || plan.blockSize > kMaxBlockSize)
    {
        error = "the block size must be between 1 and " + std::to_string (kMaxBlockSize) + " samples";
        return false;
    }

    int badChannel = -1;
    long long badFrame = -1;
    if (findNonFinite (in, badChannel, badFrame))
    {
        error = "the input has a NaN or infinite sample (channel " + std::to_string (badChannel + 1)
              + ", frame " + std::to_string (badFrame) + ")";
        return false;
    }

    engine.prepare (in.sampleRate, numChannels, plan.blockSize);
    engine.reset();
    const int latency = engine.latencySamples();
    if (latency < 0)
    {
        error = "the engine reports a negative latency (" + std::to_string (latency) + " samples)";
        return false;
    }

    // The input, followed by `lead` frames of silence that push the delayed tail out of the engine.
    const std::size_t lead = compensate ? static_cast<std::size_t> (latency) : 0;
    const std::size_t total = frames + lead;
    std::vector<std::vector<float>> work (static_cast<std::size_t> (numChannels));
    for (std::size_t ch = 0; ch < work.size(); ++ch)
    {
        work[ch].assign (total, 0.0f);
        std::copy (in.channels[ch].begin(), in.channels[ch].end(), work[ch].begin());
    }

    BlockSequence blocks (plan);
    float* io[kMaxChannels] = {};
    const auto started = std::chrono::steady_clock::now();
    {
        const ScopedFlushDenormals likeThePlugin;   // the plug-in's process call runs in this mode
        for (std::size_t pos = 0; pos < total;)
        {
            const int n = blocks.next (total - pos);
            for (std::size_t ch = 0; ch < work.size(); ++ch)
                io[ch] = work[ch].data() + pos;
            engine.process (io, n, settings);
            pos += static_cast<std::size_t> (n);
        }
    }
    const std::chrono::duration<double> elapsed = std::chrono::steady_clock::now() - started;

    for (auto& channel : work)
        channel.erase (channel.begin(), channel.begin() + static_cast<std::ptrdiff_t> (lead));
    out.channels = std::move (work);

    facts.sampleRate = in.sampleRate;
    facts.channels = numChannels;
    facts.frames = static_cast<long long> (frames);
    facts.framesOut = static_cast<long long> (out.numFrames());
    facts.latency = latency;
    facts.compensated = compensate;
    facts.blocks = plan;
    facts.peakInDb = linearToDb (peakOf (in));
    facts.peakOutDb = linearToDb (peakOf (out));
    facts.renderSeconds = elapsed.count();
    facts.realTimeFactor = (static_cast<double> (total) / in.sampleRate) / std::max (elapsed.count(), 1e-9);
    facts.outputFinite = ! findNonFinite (out, facts.badChannel, facts.badFrame);
    return true;
}

/** Everything one render needs. The defaults are the engine's defaults (the tuning is fittedTuning()). */
struct RenderOptions
{
    Settings settings;
    Tuning tuning = fittedTuning();
    BlockPlan blocks;
    bool compensate = true;
};

/** renderThrough() for an engine that also takes a tuning, as lufsmaxx::Limiter does:
        void setTuning (const Tuning&);
    The tuning is handed over first, because the engine reads it in prepare(). */
template <class Engine>
bool renderWith (Engine& engine, const AudioBuffer& in, const RenderOptions& options, AudioBuffer& out, RenderFacts& facts,
                 std::string& error)
{
    engine.setTuning (options.tuning);
    return renderThrough (engine, options.settings, in, options.blocks, options.compensate, out, facts, error);
}

/** Sample rates the engine is specified for. */
inline constexpr double kMinSampleRate = 44100.0;
inline constexpr double kMaxSampleRate = 192000.0;

/** Renders `in` through lufsmaxx::Limiter at the buffer's sample rate and channel count. */
bool render (const AudioBuffer& in, const RenderOptions& options, AudioBuffer& out, RenderFacts& facts, std::string& error);

/** The lufsmaxx-render program: `args` are the command-line arguments without the program name.
    Results go to `out`, messages to `err`. Returns the exit status: 0 success, 1 failure,
    2 bad command line. */
int runRenderCli (const std::vector<std::string>& args, std::ostream& out, std::ostream& err);

} // namespace lufsmaxx::tools
