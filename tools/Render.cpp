#include "Render.h"

#include <cstdio>
#include <cstdlib>
#include <ostream>

#include "TuningIO.h"
#include "lufsmaxx/Limiter.h"
#include "lufsmaxx/Version.h"

namespace lufsmaxx::tools {

//==============================================================================
double peakOf (const AudioBuffer& buffer) noexcept
{
    float peak = 0.0f;
    for (const auto& channel : buffer.channels)
    {
        for (const float v : channel)
        {
            const float a = std::fabs (v);
            if (a > peak && std::isfinite (a))
                peak = a;
        }
    }
    return static_cast<double> (peak);
}

bool findNonFinite (const AudioBuffer& buffer, int& channel, long long& frame) noexcept
{
    // The earliest frame wins, whichever channel it is in.
    bool found = false;
    for (std::size_t ch = 0; ch < buffer.channels.size(); ++ch)
    {
        const auto& samples = buffer.channels[ch];
        for (std::size_t i = 0; i < samples.size(); ++i)
        {
            if (std::isfinite (samples[i]))
                continue;
            if (! found || static_cast<long long> (i) < frame)
            {
                found = true;
                channel = static_cast<int> (ch);
                frame = static_cast<long long> (i);
            }
            break;
        }
    }
    return found;
}

Json RenderFacts::toJson() const
{
    Json j = Json::object();
    j.set ("sample_rate", sampleRate);
    j.set ("channels", channels);
    j.set ("frames", frames);
    j.set ("latency", latency);
    j.set ("compensated", compensated);
    j.set ("block", blocks.blockSize);
    j.set ("random_blocks", blocks.random);
    j.set ("peak_in_dbfs", peakInDb);
    j.set ("peak_out_dbfs", peakOutDb);
    j.set ("realtime_factor", std::round (realTimeFactor * 100.0) / 100.0);
    j.set ("render_seconds", std::round (renderSeconds * 1e6) / 1e6);
    j.set ("dsp_version", dspVersion());
    return j;
}

bool render (const AudioBuffer& in, const RenderOptions& options, AudioBuffer& out, RenderFacts& facts, std::string& error)
{
    if (! (in.sampleRate >= kMinSampleRate && in.sampleRate <= kMaxSampleRate))
    {
        error = "a sample rate of " + Json::formatNumber (in.sampleRate, false) + " Hz is outside the engine's range of "
              + Json::formatNumber (kMinSampleRate, false) + " to " + Json::formatNumber (kMaxSampleRate, false) + " Hz";
        return false;
    }

    Limiter limiter;
    return renderWith (limiter, in, options, out, facts, error);
}

//==============================================================================
namespace {

const char* const kProgram = "lufsmaxx-render";

const char* const kUsage =
    "lufsmaxx-render: render a WAVE file through the LufsMaxx engine, offline.\n"
    "\n"
    "Usage:\n"
    "  lufsmaxx-render --in dry.wav --out out.wav [options]\n"
    "  lufsmaxx-render --print-tuning | --print-settings | --list-tunables [options]\n"
    "\n"
    "Options:\n"
    "  --in FILE             input: RIFF/WAVE, PCM 16/24/32-bit or float 32/64-bit, mono or stereo\n"
    "  --out FILE            output: 32-bit float WAVE, same sample rate, channels and length\n"
    "  --settings FILE       user settings as JSON; keys left out keep their defaults\n"
    "  --tuning FILE         tuning constants as JSON; keys left out keep their defaults\n"
    "                        (the fitted tuning, measure/fit/fitted-tuning.json)\n"
    "  --set PATH=VALUE      set one value by dotted path, after the files; may be repeated\n"
    "                          tuning:    --set multiband.crossover.freqHz.1=900\n"
    "                          settings:  --set settings.gainDb=6 --set settings.truePeak=true\n"
    "  --block N             process in blocks of N samples (default 512)\n"
    "  --random-blocks SEED  process in pseudo-random block sizes from 1 to N\n"
    "  --no-compensate       write the raw engine output: delayed by the latency, end cut off\n"
    "  --print-tuning        print the tuning as JSON and exit (the fitted defaults, unless --tuning\n"
    "                        or --set change them)\n"
    "  --print-settings      the same for the settings\n"
    "  --list-tunables       print every tuning value as one flat {\"dotted.path\": value} object\n"
    "  --quiet               no progress messages on stderr\n"
    "  --help                this text\n"
    "\n"
    "The output is latency-compensated unless --no-compensate is given: the engine gets extra\n"
    "silence at the end and its first `latency` output samples are dropped, so out.wav lines up\n"
    "with the input sample for sample. The engine runs as it does in the plug-in: one prepare,\n"
    "then block after block, with denormal numbers flushed to zero.\n"
    "\n"
    "After a render, stdout holds one line of JSON: sample_rate, channels, frames, latency\n"
    "(samples), compensated, block, random_blocks, peak_in_dbfs, peak_out_dbfs (sample peak;\n"
    "-400 means silence), realtime_factor, render_seconds, dsp_version.\n"
    "\n"
    "Exit status: 0 success, 1 failure, 2 bad command line.\n";

struct Cli
{
    std::string in, out, settingsFile, tuningFile;
    std::vector<std::string> sets;
    BlockPlan blocks;
    bool compensate = true;
    bool printTuning = false, printSettings = false, listTunables = false;
    bool quiet = false, help = false;
};

/** A whole string as a non-negative integer no larger than `max`. */
bool parseUnsigned (const std::string& text, unsigned long long max, unsigned long long& value)
{
    if (text.empty() || text.size() > 19)
        return false;
    value = 0;
    for (const char c : text)
    {
        if (c < '0' || c > '9')
            return false;
        value = value * 10 + static_cast<unsigned long long> (c - '0');
    }
    return value <= max;
}

bool parseArgs (const std::vector<std::string>& args, Cli& cli, std::string& problem)
{
    for (std::size_t i = 0; i < args.size(); ++i)
    {
        // "--name value" or "--name=value"
        std::string name = args[i];
        std::string inlineValue;
        bool hasInline = false;
        if (name.rfind ("--", 0) == 0)
        {
            const auto eq = name.find ('=');
            if (eq != std::string::npos)
            {
                inlineValue = name.substr (eq + 1);
                name.erase (eq);
                hasInline = true;
            }
        }

        const auto value = [&] (std::string& into)
        {
            if (hasInline)
            {
                into = inlineValue;
                return true;
            }
            if (i + 1 >= args.size())
            {
                problem = name + " needs a value";
                return false;
            }
            into = args[++i];
            return true;
        };
        const auto flag = [&] (bool& into, bool to)
        {
            if (hasInline)
            {
                problem = name + " does not take a value";
                return false;
            }
            into = to;
            return true;
        };

        std::string text;
        if (name == "--in")                 { if (! value (cli.in)) return false; }
        else if (name == "--out")           { if (! value (cli.out)) return false; }
        else if (name == "--settings")      { if (! value (cli.settingsFile)) return false; }
        else if (name == "--tuning")        { if (! value (cli.tuningFile)) return false; }
        else if (name == "--set")
        {
            if (! value (text)) return false;
            const auto eq = text.find ('=');
            if (eq == std::string::npos || eq == 0)
            {
                problem = "--set needs PATH=VALUE, got '" + text + "'";
                return false;
            }
            cli.sets.push_back (text);
        }
        else if (name == "--block")
        {
            unsigned long long n = 0;
            if (! value (text)) return false;
            if (! parseUnsigned (text, static_cast<unsigned long long> (kMaxBlockSize), n) || n < 1)
            {
                problem = "--block needs a whole number from 1 to " + std::to_string (kMaxBlockSize) + ", got '" + text + "'";
                return false;
            }
            cli.blocks.blockSize = static_cast<int> (n);
        }
        else if (name == "--random-blocks")
        {
            unsigned long long seed = 0;
            if (! value (text)) return false;
            if (! parseUnsigned (text, 0xFFFFFFFFull, seed))
            {
                problem = "--random-blocks needs a seed from 0 to 4294967295, got '" + text + "'";
                return false;
            }
            cli.blocks.random = true;
            cli.blocks.seed = static_cast<std::uint32_t> (seed);
        }
        else if (name == "--no-compensate") { if (! flag (cli.compensate, false)) return false; }
        else if (name == "--print-tuning")  { if (! flag (cli.printTuning, true)) return false; }
        else if (name == "--print-settings"){ if (! flag (cli.printSettings, true)) return false; }
        else if (name == "--list-tunables") { if (! flag (cli.listTunables, true)) return false; }
        else if (name == "--quiet")         { if (! flag (cli.quiet, true)) return false; }
        else if (name == "--help" || name == "-h") { cli.help = true; }
        else
        {
            problem = "unknown option '" + args[i] + "'";
            return false;
        }
    }
    return true;
}

std::string fixed (double value, int decimals)
{
    char text[64];
    std::snprintf (text, sizeof (text), "%.*f", decimals, value);
    return text;
}

std::string showDb (double db)
{
    if (db <= kSilenceDb)
        return "silence";
    char text[64];
    std::snprintf (text, sizeof (text), "%+.2f dBFS", db);
    return text;
}

} // namespace

int runRenderCli (const std::vector<std::string>& args, std::ostream& out, std::ostream& err)
{
    const auto say = [&err] (const std::string& message) { err << kProgram << ": " << message << '\n'; };

    Cli cli;
    std::string problem;
    if (! parseArgs (args, cli, problem))
    {
        say (problem);
        say ("try --help");
        return 2;
    }
    if (cli.help)
    {
        out << kUsage;
        return 0;
    }

    const int printModes = (cli.printTuning ? 1 : 0) + (cli.printSettings ? 1 : 0) + (cli.listTunables ? 1 : 0);
    if (printModes > 1)
    {
        say ("--print-tuning, --print-settings and --list-tunables cannot be combined");
        return 2;
    }
    if (printModes == 0 && (cli.in.empty() || cli.out.empty()))
    {
        say ("--in and --out are both needed");
        say ("try --help");
        return 2;
    }

    // Defaults, then the files, then the single overrides in the order given.
    RenderOptions options;
    options.blocks = cli.blocks;
    options.compensate = cli.compensate;

    if (! cli.settingsFile.empty() && ! loadFromFile (cli.settingsFile, options.settings, problem))
    {
        err << problem << '\n';
        return 1;
    }
    if (! cli.tuningFile.empty() && ! loadFromFile (cli.tuningFile, options.tuning, problem))
    {
        err << problem << '\n';
        return 1;
    }

    static const std::string settingsPrefix = "settings.";
    for (const std::string& assignment : cli.sets)
    {
        const auto eq = assignment.find ('=');
        const std::string path = assignment.substr (0, eq);
        const std::string value = assignment.substr (eq + 1);
        const bool ok = path.compare (0, settingsPrefix.size(), settingsPrefix) == 0
                          ? setByPathFromText (options.settings, path.substr (settingsPrefix.size()), value, problem)
                          : setByPathFromText (options.tuning, path, value, problem);
        if (! ok)
        {
            say ("--set " + assignment + ": " + problem);
            return 2;
        }
    }

    if (cli.printTuning)   { out << toJson (options.tuning).dump (2) << '\n'; return 0; }
    if (cli.printSettings) { out << toJson (options.settings).dump (2) << '\n'; return 0; }
    if (cli.listTunables)  { out << tunablesToJson (options.tuning).dump (2) << '\n'; return 0; }

    AudioBuffer dry;
    WavFormat format;
    if (! readWav (cli.in, dry, problem, &format))
    {
        say (problem);
        return 1;
    }
    if (! cli.quiet)
        say (cli.in + ": " + Json::formatNumber (dry.sampleRate, false) + " Hz, " + std::to_string (dry.numChannels()) + " ch, "
             + std::to_string (dry.numFrames()) + " frames (" + fixed (static_cast<double> (dry.numFrames()) / dry.sampleRate, 2) + " s), "
             + std::to_string (format.bitsPerSample) + "-bit " + (format.isFloat ? "float" : "PCM"));

    AudioBuffer wet;
    RenderFacts facts;
    if (! render (dry, options, wet, facts, problem))
    {
        say (cli.in + ": " + problem);
        return 1;
    }

    if (! writeWavFloat32 (cli.out, wet, problem))
    {
        say (problem);
        return 1;
    }

    if (! cli.quiet)
    {
        say ("latency " + std::to_string (facts.latency) + " samples (" + fixed (1000.0 * facts.latency / facts.sampleRate, 2) + " ms), "
             + (facts.compensated ? "compensated" : "not compensated") + ", "
             + (facts.blocks.random ? "random blocks up to " : "blocks of ") + std::to_string (facts.blocks.blockSize));
        say (cli.out + ": peak in " + showDb (facts.peakInDb) + ", out " + showDb (facts.peakOutDb) + ", "
             + fixed (facts.realTimeFactor, 1) + "x real time");
    }

    if (! facts.outputFinite)
    {
        say ("the engine produced a NaN or infinite sample (channel " + std::to_string (facts.badChannel + 1) + ", frame "
             + std::to_string (facts.badFrame) + "); " + cli.out + " was written as it is");
        return 1;
    }

    out << facts.toJson().dump (-1) << '\n';
    out.flush();
    return 0;
}

} // namespace lufsmaxx::tools
