// Offline tools: WAVE and JSON I/O, tuning/settings <-> JSON, dotted paths, and the renderer.

#include "TestUtil.h"

#include "FloatUtil.h"
#include "Json.h"
#include "Render.h"
#include "TuningIO.h"
#include "WavFile.h"
#include "lufsmaxx/Limiter.h"
#include "lufsmaxx/Tuning.h"

#include <cfloat>
#include <climits>
#include <clocale>
#include <cstring>
#include <fstream>
#include <initializer_list>
#include <iterator>
#include <limits>
#include <set>
#include <sstream>
#include <utility>

using namespace lufsmaxx;
using namespace lufsmaxx::tools;

namespace {

//==============================================================================
// Shared helpers
//==============================================================================
using Bytes = std::vector<std::uint8_t>;

bool has (const std::string& text, const char* part) { return text.find (part) != std::string::npos; }

bool sameBits (float a, float b) { return std::memcmp (&a, &b, sizeof (a)) == 0; }
bool sameBits (double a, double b) { return std::memcmp (&a, &b, sizeof (a)) == 0; }

/** True if the processor currently flushes denormal results to zero. */
bool denormalsAreFlushed()
{
    volatile float smallestNormal = FLT_MIN;
    volatile float half = 0.5f;
    const float product = smallestNormal * half;    // a denormal, unless it is flushed
    return product == 0.0f;
}

/** A file in the working directory that is removed again at the end of the scope. */
struct TempFile
{
    explicit TempFile (std::string name) : path (std::move (name)) {}
    ~TempFile() { std::remove (path.c_str()); }
    TempFile (const TempFile&) = delete;
    TempFile& operator= (const TempFile&) = delete;

    void write (const std::string& text) const
    {
        std::ofstream f (path, std::ios::binary | std::ios::trunc);
        f << text;
    }
    void write (const Bytes& bytes) const
    {
        std::ofstream f (path, std::ios::binary | std::ios::trunc);
        f.write (reinterpret_cast<const char*> (bytes.data()), static_cast<std::streamsize> (bytes.size()));
    }
    Bytes read() const
    {
        std::ifstream f (path, std::ios::binary);
        return Bytes (std::istreambuf_iterator<char> (f), std::istreambuf_iterator<char>());
    }

    std::string path;
};

float randomFiniteFloat (std::mt19937& rng)
{
    for (;;)
    {
        const auto bits = static_cast<std::uint32_t> (rng());
        float f;
        std::memcpy (&f, &bits, sizeof (f));
        if (std::isfinite (f))
            return f;
    }
}

double randomFiniteDouble (std::mt19937& rng)
{
    for (;;)
    {
        const std::uint64_t bits = (static_cast<std::uint64_t> (rng()) << 32) | static_cast<std::uint64_t> (static_cast<std::uint32_t> (rng()));
        double d;
        std::memcpy (&d, &bits, sizeof (d));
        if (std::isfinite (d))
            return d;
    }
}

//==============================================================================
// WAVE files built byte by byte
//==============================================================================
void put16 (Bytes& b, unsigned v)
{
    b.push_back (static_cast<std::uint8_t> (v & 0xFF));
    b.push_back (static_cast<std::uint8_t> ((v >> 8) & 0xFF));
}

void put32 (Bytes& b, std::uint32_t v)
{
    for (int shift = 0; shift < 32; shift += 8)
        b.push_back (static_cast<std::uint8_t> ((v >> shift) & 0xFF));
}

void putId (Bytes& b, const char* id) { b.insert (b.end(), id, id + 4); }
void append (Bytes& b, const Bytes& more) { b.insert (b.end(), more.begin(), more.end()); }

std::uint32_t get32 (const Bytes& b, std::size_t at)
{
    return static_cast<std::uint32_t> (b[at]) | (static_cast<std::uint32_t> (b[at + 1]) << 8)
         | (static_cast<std::uint32_t> (b[at + 2]) << 16) | (static_cast<std::uint32_t> (b[at + 3]) << 24);
}

unsigned get16 (const Bytes& b, std::size_t at) { return static_cast<unsigned> (b[at] | (b[at + 1] << 8)); }

/** One chunk: id, size, payload and the pad byte an odd payload needs. sizeField >= 0 lies about the size. */
Bytes chunk (const char* id, const Bytes& payload, bool pad = true, long long sizeField = -1)
{
    Bytes c;
    putId (c, id);
    put32 (c, sizeField >= 0 ? static_cast<std::uint32_t> (sizeField) : static_cast<std::uint32_t> (payload.size()));
    append (c, payload);
    if (pad && (payload.size() & 1) != 0)
        c.push_back (0);
    return c;
}

Bytes riff (const std::vector<Bytes>& chunks, const char* form = "WAVE", const char* magic = "RIFF")
{
    Bytes body;
    putId (body, form);
    for (const auto& c : chunks)
        append (body, c);

    Bytes file;
    putId (file, magic);
    put32 (file, static_cast<std::uint32_t> (body.size()));
    append (file, body);
    return file;
}

Bytes fmtPlain (int tag, int channels, std::uint32_t rate, int bits, int blockAlign = -1)
{
    const int align = blockAlign >= 0 ? blockAlign : channels * bits / 8;
    Bytes f;
    put16 (f, static_cast<unsigned> (tag));
    put16 (f, static_cast<unsigned> (channels));
    put32 (f, rate);
    put32 (f, rate * static_cast<std::uint32_t> (align));
    put16 (f, static_cast<unsigned> (align));
    put16 (f, static_cast<unsigned> (bits));
    return f;
}

Bytes fmtExtensible (int subTag, int channels, std::uint32_t rate, int bits, int validBits, bool knownGuid = true)
{
    Bytes f = fmtPlain (0xFFFE, channels, rate, bits);
    put16 (f, 22);                                          // cbSize
    put16 (f, static_cast<unsigned> (validBits));
    put32 (f, channels == 1 ? 0x4u : 0x3u);                 // speaker mask
    put16 (f, static_cast<unsigned> (subTag));              // sub-format GUID: tag, then the fixed tail
    const std::uint8_t tail[14] = { 0x00, 0x00, 0x00, 0x00, 0x10, 0x00, 0x80, 0x00, 0x00, 0xAA, 0x00, 0x38, 0x9B, 0x71 };
    f.insert (f.end(), tail, tail + 14);
    if (! knownGuid)
        f.back() = 0x72;
    return f;
}

struct Kind
{
    const char* name;
    int tag;    // 1 PCM, 3 float
    int bits;
};

const Kind kKinds[] = { { "pcm16", 1, 16 }, { "pcm24", 1, 24 }, { "pcm32", 1, 32 }, { "float32", 3, 32 }, { "float64", 3, 64 } };

/** Sample values to store: integer codes for PCM, the values themselves for float. */
std::vector<double> codesFor (const Kind& k)
{
    if (k.tag == 1)
    {
        const double full = std::ldexp (1.0, k.bits - 1);
        return { 0.0, 1.0, -1.0, full - 1.0, -full, std::floor (full * 0.3), -std::floor (full * 0.7), 2.0, -2.0 };
    }
    if (k.bits == 32)
        return { 0.0, -0.0, 1.0, -1.0, static_cast<double> (3.1622777f), static_cast<double> (1e-30f),
                 static_cast<double> (std::numeric_limits<float>::denorm_min()), static_cast<double> (0.1f), static_cast<double> (-FLT_MAX) };
    return { 0.0, -0.0, 1.0, -1.0, 0.1, 3.1622776601683795, 1e-300, -1e-320, 0.7071067811865476 };
}

void putSample (Bytes& b, const Kind& k, double code)
{
    if (k.tag == 1)
    {
        const auto v = static_cast<std::int64_t> (code);
        for (int i = 0; i < k.bits / 8; ++i)
            b.push_back (static_cast<std::uint8_t> ((v >> (8 * i)) & 0xFF));
    }
    else if (k.bits == 32)
    {
        const auto f = static_cast<float> (code);
        std::uint32_t bits;
        std::memcpy (&bits, &f, sizeof (bits));
        put32 (b, bits);
    }
    else
    {
        std::uint64_t bits;
        std::memcpy (&bits, &code, sizeof (bits));
        put32 (b, static_cast<std::uint32_t> (bits & 0xFFFFFFFFu));
        put32 (b, static_cast<std::uint32_t> (bits >> 32));
    }
}

float expectedSample (const Kind& k, double code)
{
    if (k.tag == 1)     return static_cast<float> (code / std::ldexp (1.0, k.bits - 1));
    if (k.bits == 32)   return static_cast<float> (code);
    return narrowToFloat (code);
}

/** Interleaves planar codes into the bytes of a data chunk. */
Bytes interleave (const Kind& k, const std::vector<std::vector<double>>& planar)
{
    Bytes data;
    for (std::size_t i = 0; i < planar[0].size(); ++i)
        for (const auto& channel : planar)
            putSample (data, k, channel[i]);
    return data;
}

std::vector<std::vector<double>> planarCodes (const Kind& k, int channels)
{
    std::vector<std::vector<double>> planar;
    planar.push_back (codesFor (k));
    if (channels == 2)
        planar.emplace_back (planar[0].rbegin(), planar[0].rend());    // a different order, so swapped channels show
    return planar;
}

bool parse (const Bytes& file, AudioBuffer& out, std::string& error, WavFormat* format = nullptr)
{
    // An exactly sized heap copy, so the sanitizer sees any read past the end.
    const Bytes copy (file.begin(), file.end());
    return parseWav (copy.data(), copy.size(), out, error, format);
}

/** A plain valid file of the given kind: fmt, then data. */
Bytes simpleFile (const Kind& k, int channels, std::uint32_t rate = 48000)
{
    return riff ({ chunk ("fmt ", fmtPlain (k.tag, channels, rate, k.bits)), chunk ("data", interleave (k, planarCodes (k, channels))) });
}

void checkDecoded (const Kind& k, int channels, const AudioBuffer& buffer, const char* what)
{
    const auto planar = planarCodes (k, channels);
    CHECK_MSG (buffer.numChannels() == channels, "%s %s", k.name, what);
    CHECK_MSG (buffer.numFrames() == planar[0].size(), "%s %s: %zu frames", k.name, what, buffer.numFrames());
    if (buffer.numChannels() != channels || buffer.numFrames() != planar[0].size())
        return;

    int wrong = 0;
    for (std::size_t ch = 0; ch < planar.size(); ++ch)
        for (std::size_t i = 0; i < planar[ch].size(); ++i)
            if (! sameBits (buffer.channels[ch][i], expectedSample (k, planar[ch][i])))
                ++wrong;
    CHECK_MSG (wrong == 0, "%s %s: %d samples differ", k.name, what, wrong);
}

//==============================================================================
void testWavFormats()
{
    const std::uint32_t rates[] = { 44100, 48000, 88200, 96000, 192000, 8000 };
    int n = 0;
    for (const Kind& k : kKinds)
    {
        for (const int channels : { 1, 2 })
        {
            for (const bool extensible : { false, true })
            {
                const std::uint32_t rate = rates[static_cast<std::size_t> (n++) % 6];
                const Bytes fmt = extensible ? fmtExtensible (k.tag, channels, rate, k.bits, k.bits) : fmtPlain (k.tag, channels, rate, k.bits);
                const Bytes file = riff ({ chunk ("fmt ", fmt), chunk ("data", interleave (k, planarCodes (k, channels))) });

                AudioBuffer buffer;
                WavFormat format;
                std::string error;
                const bool ok = parse (file, buffer, error, &format);
                CHECK_MSG (ok, "%s %d ch ext=%d: %s", k.name, channels, static_cast<int> (extensible), error.c_str());
                if (! ok)
                    continue;

                checkDecoded (k, channels, buffer, extensible ? "extensible" : "plain");
                CHECK (buffer.sampleRate == static_cast<double> (rate));
                CHECK (format.isFloat == (k.tag == 3));
                CHECK (format.extensible == extensible);
                CHECK (format.bitsPerSample == k.bits);
                CHECK (format.validBits == k.bits);
            }
        }
    }

    // Integer full scale lands where it should.
    {
        AudioBuffer buffer;
        std::string error;
        CHECK (parse (simpleFile (kKinds[0], 1), buffer, error));
        CHECK (buffer.channels[0][3] == 32767.0f / 32768.0f);
        CHECK (buffer.channels[0][4] == -1.0f);
    }

    // 24 valid bits in a 32-bit container: left-justified, so the scale is the container's.
    {
        const Kind pcm24 = kKinds[1];
        const Kind pcm32 = kKinds[2];
        auto planar = planarCodes (pcm24, 2);
        auto shifted = planar;
        for (auto& channel : shifted)
            for (auto& code : channel)
                code *= 256.0;

        const Bytes file = riff ({ chunk ("fmt ", fmtExtensible (1, 2, 96000, 32, 24)), chunk ("data", interleave (pcm32, shifted)) });
        AudioBuffer buffer;
        WavFormat format;
        std::string error;
        CHECK_MSG (parse (file, buffer, error, &format), "%s", error.c_str());
        checkDecoded (pcm24, 2, buffer, "24 in 32");
        CHECK (format.bitsPerSample == 32 && format.validBits == 24 && format.extensible && ! format.isFloat);
    }

    // A 64-bit float beyond the float range becomes infinity instead of anything undefined.
    {
        const Kind f64 = kKinds[4];
        const Bytes file = riff ({ chunk ("fmt ", fmtPlain (3, 1, 48000, 64)), chunk ("data", interleave (f64, { { 1e300, -1e300, 0.5 } })) });
        AudioBuffer buffer;
        std::string error;
        CHECK (parse (file, buffer, error));
        CHECK (buffer.numFrames() == 3);
        if (buffer.numFrames() == 3)
        {
            CHECK (std::isinf (buffer.channels[0][0]) && buffer.channels[0][0] > 0.0f);
            CHECK (std::isinf (buffer.channels[0][1]) && buffer.channels[0][1] < 0.0f);
            CHECK (buffer.channels[0][2] == 0.5f);
        }
    }
}

void testWavChunkLayouts()
{
    const Kind pcm16 = kKinds[0];
    const Kind pcm24 = kKinds[1];
    const Kind f32 = kKinds[3];
    const Bytes fmt16 = chunk ("fmt ", fmtPlain (1, 2, 48000, 16));
    const Bytes data16 = chunk ("data", interleave (pcm16, planarCodes (pcm16, 2)));
    const Bytes list = chunk ("LIST", Bytes { 'I', 'N', 'F', 'O', 'I', 'S', 'F', 'T', 2, 0, 0, 0, 'x', 0 });
    const Bytes oddJunk = chunk ("junk", Bytes { 1, 2, 3, 4, 5 });    // 5 bytes + pad

    const auto expectOk = [&] (const Bytes& file, const Kind& k, int channels, const char* what)
    {
        AudioBuffer buffer;
        std::string error;
        const bool ok = parse (file, buffer, error);
        CHECK_MSG (ok, "%s: %s", what, error.c_str());
        if (ok)
            checkDecoded (k, channels, buffer, what);
    };

    CHECK (oddJunk.size() == 8 + 6);
    expectOk (riff ({ data16, fmt16 }), pcm16, 2, "data before fmt");
    expectOk (riff ({ list, fmt16, data16 }), pcm16, 2, "unknown chunk first");
    expectOk (riff ({ fmt16, oddJunk, list, data16 }), pcm16, 2, "odd unknown chunk between");
    expectOk (riff ({ oddJunk, fmt16, oddJunk, data16, oddJunk, list }), pcm16, 2, "unknown chunks everywhere");
    expectOk (riff ({ oddJunk, data16, list, oddJunk, fmt16 }), pcm16, 2, "fmt last");

    // fmt with a cbSize field (18 bytes), and the fact chunk float files carry.
    {
        Bytes fmt18 = fmtPlain (3, 2, 48000, 32);
        put16 (fmt18, 0);
        Bytes fact;
        put32 (fact, 9);
        expectOk (riff ({ chunk ("fmt ", fmt18), chunk ("fact", fact), chunk ("data", interleave (f32, planarCodes (f32, 2))) }), f32, 2, "fmt 18 + fact");
    }

    // Odd-sized data chunk (9 frames of 24-bit mono = 27 bytes): the pad byte must be skipped ...
    {
        const Bytes odd = interleave (pcm24, planarCodes (pcm24, 1));
        CHECK ((odd.size() & 1) == 1);
        expectOk (riff ({ chunk ("fmt ", fmtPlain (1, 1, 44100, 24)), chunk ("data", odd), list }), pcm24, 1, "odd data + chunk after");
        expectOk (riff ({ chunk ("data", odd), chunk ("fmt ", fmtPlain (1, 1, 44100, 24)) }), pcm24, 1, "odd data, fmt after the pad byte");
        // ... and a file that ends without it is still fine.
        expectOk (riff ({ chunk ("fmt ", fmtPlain (1, 1, 44100, 24)), chunk ("data", odd, false) }), pcm24, 1, "odd data, no pad at the end");
    }

    // The size in the RIFF header is not trusted.
    for (const std::uint32_t riffSize : { 0u, 4u, 0xFFFFFFFFu })
    {
        Bytes file = riff ({ fmt16, data16 });
        file[4] = static_cast<std::uint8_t> (riffSize & 0xFF);
        file[5] = static_cast<std::uint8_t> ((riffSize >> 8) & 0xFF);
        file[6] = static_cast<std::uint8_t> ((riffSize >> 16) & 0xFF);
        file[7] = static_cast<std::uint8_t> ((riffSize >> 24) & 0xFF);
        expectOk (file, pcm16, 2, "wrong RIFF size");
    }

    // Only the first data chunk counts; stray bytes after the last chunk are ignored.
    expectOk (riff ({ fmt16, data16, chunk ("data", Bytes (40, 0x55)) }), pcm16, 2, "second data chunk");
    {
        Bytes file = riff ({ fmt16, data16 });
        file.insert (file.end(), { 'T', 'A', 'G', 1, 2 });
        expectOk (file, pcm16, 2, "stray bytes at the end");
    }
    // An optional chunk cut off by the end of the file does not matter once fmt and data are in.
    expectOk (riff ({ fmt16, data16, chunk ("LIST", Bytes (6, 0), true, 1000) }), pcm16, 2, "truncated optional chunk at the end");

    // A partial frame at the end of the data is dropped.
    {
        Bytes data = interleave (pcm16, planarCodes (pcm16, 2));
        data.push_back (0x12);
        data.push_back (0x34);
        expectOk (riff ({ fmt16, chunk ("data", data) }), pcm16, 2, "partial last frame");
    }

    // No audio at all is valid.
    {
        AudioBuffer buffer;
        std::string error;
        CHECK (parse (riff ({ fmt16, chunk ("data", Bytes()) }), buffer, error));
        CHECK (buffer.numChannels() == 2 && buffer.numFrames() == 0);
    }
}

void testWavMalformed()
{
    const Kind pcm16 = kKinds[0];
    const Bytes samples = interleave (pcm16, planarCodes (pcm16, 2));
    const Bytes fmt16 = chunk ("fmt ", fmtPlain (1, 2, 48000, 16));
    const Bytes data16 = chunk ("data", samples);
    const auto withFmt = [&] (const Bytes& fmt) { return riff ({ chunk ("fmt ", fmt), data16 }); };

    Bytes shortExtensible = fmtPlain (0xFFFE, 2, 48000, 16);
    put16 (shortExtensible, 22);
    put16 (shortExtensible, 16);
    put32 (shortExtensible, 3);

    Bytes cutFmt = riff ({ data16 });
    putId (cutFmt, "fmt ");
    put32 (cutFmt, 16);
    cutFmt.insert (cutFmt.end(), 8, 0);

    struct Bad { const char* name; Bytes file; const char* expected; };
    const Bad cases[] = {
        { "empty", Bytes(), "too short" },
        { "11 bytes", Bytes (11, 'R'), "too short" },
        { "RIFX", riff ({ fmt16, data16 }, "WAVE", "RIFX"), "RIFX" },
        { "RF64", riff ({ fmt16, data16 }, "WAVE", "RF64"), "RF64" },
        { "not RIFF", riff ({ fmt16, data16 }, "WAVE", "FORM"), "not a RIFF file" },
        { "not WAVE", riff ({ fmt16, data16 }, "AVI "), "not WAVE" },
        { "header only", riff ({}), "no fmt chunk" },
        { "no fmt", riff ({ data16 }), "no fmt chunk" },
        { "no data", riff ({ fmt16 }), "no data chunk" },
        { "fmt too short", withFmt (Bytes (14, 0)), "too short" },
        { "truncated data", riff ({ fmt16, chunk ("data", Bytes (10, 0), true, 100) }), "truncated" },
        { "data size 0xFFFFFFFF", riff ({ fmt16, chunk ("data", samples, true, 0xFFFFFFFFll) }), "truncated" },
        { "truncated fmt", cutFmt, "truncated" },
        { "optional chunk runs past the end, no data", riff ({ fmt16, chunk ("LIST", Bytes (4, 0), true, 5000), data16 }), "no data chunk (the 'LIST' chunk" },
        { "mu-law", withFmt (fmtPlain (7, 2, 48000, 16)), "unsupported format tag 0x0007" },
        { "8-bit PCM", withFmt (fmtPlain (1, 2, 48000, 8)), "unsupported PCM sample size of 8 bits" },
        { "20-bit PCM", withFmt (fmtPlain (1, 2, 48000, 20, 6)), "unsupported PCM sample size of 20 bits" },
        { "16-bit float", withFmt (fmtPlain (3, 2, 48000, 16)), "unsupported float sample size of 16 bits" },
        { "64-bit PCM", withFmt (fmtPlain (1, 2, 48000, 64)), "unsupported PCM sample size of 64 bits" },
        { "0 channels", withFmt (fmtPlain (1, 0, 48000, 16)), "0 channels" },
        { "3 channels", withFmt (fmtPlain (1, 3, 48000, 16)), "3 channels: only mono and stereo" },
        { "6 channels extensible", withFmt (fmtExtensible (1, 6, 48000, 24, 24)), "6 channels" },
        { "sample rate 0", withFmt (fmtPlain (1, 2, 0, 16)), "sample rate" },
        { "block align", withFmt (fmtPlain (1, 2, 48000, 16, 2)), "block align" },
        { "block align 0", withFmt (fmtPlain (1, 2, 48000, 16, 0)), "block align" },
        { "extensible too short", withFmt (shortExtensible), "extensible fmt chunk is too short" },
        { "extensible unknown GUID", withFmt (fmtExtensible (1, 2, 48000, 16, 16, false)), "sub-format" },
        { "extensible ADPCM", withFmt (fmtExtensible (2, 2, 48000, 16, 16)), "unsupported format tag 0x0002" },
        { "extensible valid bits", withFmt (fmtExtensible (1, 2, 48000, 16, 24)), "valid bits" },
    };

    for (const Bad& bad : cases)
    {
        AudioBuffer buffer;
        buffer.channels.assign (2, std::vector<float> (4, 1.0f));   // must not survive a failed read
        std::string error;
        const bool ok = parse (bad.file, buffer, error);
        CHECK_MSG (! ok, "%s was accepted", bad.name);
        CHECK_MSG (has (error, bad.expected), "%s: message was '%s'", bad.name, error.c_str());
        CHECK_MSG (buffer.channels.empty(), "%s left audio behind", bad.name);
    }

    {
        AudioBuffer buffer;
        std::string error;
        CHECK (! parseWav (nullptr, 0, buffer, error));
        CHECK (! error.empty());
    }

    // Every possible truncation of a good file: an error (never a crash) until fmt and data are complete.
    {
        const Bytes tail = chunk ("LIST", Bytes (11, 7));
        const Bytes file = riff ({ chunk ("junk", Bytes (3, 9)), fmt16, data16, tail });
        const std::size_t complete = file.size() - tail.size();
        int wrong = 0;
        for (std::size_t length = 0; length < file.size(); ++length)
        {
            AudioBuffer buffer;
            std::string error;
            const bool ok = parse (Bytes (file.begin(), file.begin() + static_cast<std::ptrdiff_t> (length)), buffer, error);
            if (ok != (length >= complete) || (! ok && error.empty()) || (ok && buffer.numFrames() != 9))
                ++wrong;
        }
        CHECK_MSG (wrong == 0, "%d truncations of %zu misbehaved", wrong, file.size());
    }

    // Random damage: whatever happens, no crash, and an accepted file is consistent.
    {
        std::vector<Bytes> seeds;
        for (const Kind& k : kKinds)
        {
            seeds.push_back (simpleFile (k, 2));
            seeds.push_back (riff ({ chunk ("junk", Bytes (5, 1)), chunk ("fmt ", fmtExtensible (k.tag, 1, 44100, k.bits, k.bits)),
                                     chunk ("data", interleave (k, planarCodes (k, 1))), chunk ("LIST", Bytes (9, 2)) }));
        }

        std::mt19937 rng (20261202);
        int inconsistent = 0, accepted = 0;
        for (int i = 0; i < 40000; ++i)
        {
            Bytes file = seeds[rng() % seeds.size()];
            const int hits = 1 + static_cast<int> (rng() % 4);
            for (int h = 0; h < hits; ++h)
            {
                const std::size_t span = (rng() % 3 == 0) ? file.size() : std::min<std::size_t> (file.size(), 80);
                file[rng() % span] = static_cast<std::uint8_t> (rng() % 5 == 0 ? rng() % 4 : rng() & 0xFF);
            }
            if (rng() % 4 == 0)
                file.resize (rng() % (file.size() + 1));

            AudioBuffer buffer;
            std::string error;
            if (parse (file, buffer, error))
            {
                ++accepted;
                const bool sane = buffer.numChannels() >= 1 && buffer.numChannels() <= 2 && buffer.sampleRate > 0.0
                               && buffer.numFrames() * static_cast<std::size_t> (buffer.numChannels()) * 2 <= file.size()
                               && (buffer.numChannels() == 1 || buffer.channels[1].size() == buffer.channels[0].size());
                if (! sane) ++inconsistent;
            }
            else if (error.empty() || ! buffer.channels.empty())
            {
                ++inconsistent;
            }
        }
        CHECK_MSG (inconsistent == 0, "%d damaged files gave inconsistent results", inconsistent);
        CHECK (accepted > 100);     // the damage is not so heavy that nothing parses any more
    }
}

void testWavWrite()
{
    AudioBuffer buffer;
    buffer.sampleRate = 96000.0;
    buffer.channels = { { 0.0f, -0.0f, 1.0f, -1.0f, 3.1622777f, 1e-30f, std::numeric_limits<float>::denorm_min(), FLT_MAX },
                        { 0.25f, -0.5f, 0.1f, 1.0f / 3.0f, -2.5f, FLT_MIN, -FLT_MAX, 0.0f } };

    Bytes bytes;
    std::string error;
    CHECK_MSG (encodeWavFloat32 (buffer, bytes, error), "%s", error.c_str());

    // The header, field by field: RIFF, 16-byte fmt (IEEE float, 32 bit), fact, data.
    CHECK (bytes.size() == 12 + 24 + 12 + 8 + 8 * 2 * 4);
    if (bytes.size() == 12 + 24 + 12 + 8 + 8 * 2 * 4)
    {
        CHECK (std::memcmp (bytes.data(), "RIFF", 4) == 0 && get32 (bytes, 4) == bytes.size() - 8);
        CHECK (std::memcmp (bytes.data() + 8, "WAVEfmt ", 8) == 0 && get32 (bytes, 16) == 16);
        CHECK (get16 (bytes, 20) == 3 && get16 (bytes, 22) == 2 && get32 (bytes, 24) == 96000);
        CHECK (get32 (bytes, 28) == 96000 * 8 && get16 (bytes, 32) == 8 && get16 (bytes, 34) == 32);
        CHECK (std::memcmp (bytes.data() + 36, "fact", 4) == 0 && get32 (bytes, 40) == 4 && get32 (bytes, 44) == 8);
        CHECK (std::memcmp (bytes.data() + 48, "data", 4) == 0 && get32 (bytes, 52) == 64);
    }

    const auto expectSame = [] (const AudioBuffer& a, const AudioBuffer& b, const char* what)
    {
        CHECK_MSG (a.sampleRate == b.sampleRate && a.numChannels() == b.numChannels() && a.numFrames() == b.numFrames(), "%s", what);
        if (a.numChannels() != b.numChannels() || a.numFrames() != b.numFrames())
            return;
        int wrong = 0;
        for (std::size_t ch = 0; ch < a.channels.size(); ++ch)
            for (std::size_t i = 0; i < a.channels[ch].size(); ++i)
                if (! sameBits (a.channels[ch][i], b.channels[ch][i]))
                    ++wrong;
        CHECK_MSG (wrong == 0, "%s: %d samples differ", what, wrong);
    };

    AudioBuffer back;
    WavFormat format;
    CHECK_MSG (parse (bytes, back, error, &format), "%s", error.c_str());
    expectSame (buffer, back, "encode -> parse");
    CHECK (format.isFloat && format.bitsPerSample == 32 && ! format.extensible);

    // Through a real file, mono, and with no frames at all.
    {
        TempFile file ("test_tools_tmp_write.wav");
        CHECK_MSG (writeWavFloat32 (file.path, buffer, error), "%s", error.c_str());
        CHECK (file.read() == bytes);
        AudioBuffer fromFile;
        CHECK_MSG (readWav (file.path, fromFile, error, &format), "%s", error.c_str());
        expectSame (buffer, fromFile, "file round trip");

        AudioBuffer mono;
        mono.sampleRate = 44100.0;
        mono.channels = { testutil::noise (1000, 3, 4.0f) };
        CHECK (writeWavFloat32 (file.path, mono, error));
        CHECK (readWav (file.path, fromFile, error));
        expectSame (mono, fromFile, "mono file round trip");

        AudioBuffer nothing;
        nothing.channels = { {}, {} };
        CHECK (writeWavFloat32 (file.path, nothing, error));
        CHECK (readWav (file.path, fromFile, error));
        expectSame (nothing, fromFile, "empty file round trip");
    }

    // What cannot be written says why.
    {
        AudioBuffer bad;
        CHECK (! encodeWavFloat32 (bad, bytes, error) && has (error, "0 channels"));
        bad.channels.assign (3, std::vector<float> (4));
        CHECK (! encodeWavFloat32 (bad, bytes, error) && has (error, "3 channels"));
        bad.channels = { std::vector<float> (4), std::vector<float> (5) };
        CHECK (! encodeWavFloat32 (bad, bytes, error) && has (error, "different lengths"));
        bad.channels = { std::vector<float> (4) };
        for (const double rate : { 44100.5, 0.0, -48000.0, 1e12, std::numeric_limits<double>::quiet_NaN() })
        {
            bad.sampleRate = rate;
            CHECK_MSG (! encodeWavFloat32 (bad, bytes, error) && has (error, "sample rate"), "rate %g", rate);
            CHECK (bytes.empty());
        }
    }

    // File errors name the file.
    {
        AudioBuffer out;
        CHECK (! readWav ("test_tools_no_such_file.wav", out, error));
        CHECK_MSG (has (error, "test_tools_no_such_file.wav") && has (error, "cannot open"), "%s", error.c_str());
        CHECK (! writeWavFloat32 ("test_tools_no_such_dir/out.wav", buffer, error));
        CHECK_MSG (has (error, "test_tools_no_such_dir/out.wav"), "%s", error.c_str());
        CHECK (! readWav (".", out, error));        // a directory: an error, not a crash
        CHECK (! error.empty());

        TempFile file ("test_tools_tmp_bad.wav");
        file.write (std::string ("this is not audio"));
        CHECK (! readWav (file.path, out, error));
        CHECK_MSG (has (error, file.path.c_str()) && has (error, "not a RIFF file"), "%s", error.c_str());
    }
}

//==============================================================================
// JSON
//==============================================================================
/** Nested member lookup that gives a null value, not a crash, when something on the way is missing. */
const Json& member (const Json& j, std::initializer_list<const char*> path)
{
    static const Json none;
    const Json* at = &j;
    for (const char* key : path)
    {
        at = at->find (key);
        if (at == nullptr)
            return none;
    }
    return *at;
}

Json parsed (const std::string& text)
{
    Json j;
    JsonError error;
    const bool ok = Json::parse (text, j, error);
    CHECK_MSG (ok, "'%s': %s", text.c_str(), error.toString().c_str());
    return j;
}

void testJsonParse()
{
    CHECK (parsed ("null").isNull());
    CHECK (parsed ("true").isBool() && parsed ("true").asBool());
    CHECK (parsed ("false").isBool() && ! parsed ("false").asBool());
    CHECK (parsed ("0").asNumber() == 0.0 && ! std::signbit (parsed ("0").asNumber()));
    CHECK (parsed ("-0").asNumber() == 0.0 && std::signbit (parsed ("-0").asNumber()));
    CHECK (parsed ("1.5").asNumber() == 1.5);
    CHECK (parsed ("1e3").asNumber() == 1000.0);
    CHECK (parsed ("1E-3").asNumber() == 0.001);
    CHECK (parsed ("-12.5e+2").asNumber() == -1250.0);
    CHECK (parsed ("123456789012").asNumber() == 123456789012.0);
    CHECK (parsed ("5e-324").asNumber() == 5e-324);     // subnormal: accepted, not "out of range"
    CHECK (parsed (" \t\r\n 7 \n").asNumber() == 7.0);
    CHECK (parsed ("\"\"").isString() && parsed ("\"\"").asString().empty());
    CHECK (parsed ("[]").isArray() && parsed ("[]").size() == 0);
    CHECK (parsed ("{}").isObject() && parsed ("{}").size() == 0);
    CHECK (parsed ("\xEF\xBB\xBF{\"a\": 1}").isObject());       // byte order mark

    // Strings: escapes, \u with and without surrogates, raw UTF-8.
    CHECK (parsed (R"("a\"b\\c\/d\b\f\n\r\t")").asString() == "a\"b\\c/d\b\f\n\r\t");
    CHECK (parsed (R"("\u0041\u00e9\u20AC")").asString() == "A\xC3\xA9\xE2\x82\xAC");
    CHECK (parsed (R"("\ud83d\ude00")").asString() == "\xF0\x9F\x98\x80");
    CHECK (parsed ("\"gr\xC3\xBC\xC3\x9F\"").asString() == "gr\xC3\xBC\xC3\x9F");
    CHECK (parsed (R"("a\u0000b")").asString() == std::string ("a\0b", 3));

    // Structure, order, lookup.
    const Json doc = parsed (R"({ "zeta": [1, 2, {"b": null}], "alpha": "x", "n": -2.5, "t": true, "o": {"k": [[]]} })");
    CHECK (doc.isObject() && doc.size() == 5);
    CHECK (doc.keyAt (0) == "zeta" && doc.keyAt (1) == "alpha" && doc.keyAt (4) == "o");    // file order, not sorted
    CHECK (doc.find ("zeta") != nullptr && doc.find ("zeta")->isArray() && doc.find ("zeta")->size() == 3);
    CHECK (doc.find ("zeta")->at (1).asNumber() == 2.0);
    CHECK (doc.find ("zeta")->at (2).find ("b") != nullptr && doc.find ("zeta")->at (2).find ("b")->isNull());
    CHECK (doc.find ("alpha")->asString() == "x");
    CHECK (doc.find ("n")->asNumber() == -2.5);
    CHECK (doc.contains ("t") && ! doc.contains ("T") && doc.find ("missing") == nullptr);
    CHECK (doc.find ("o")->find ("k")->at (0).isArray());

    // Asking for the wrong thing is harmless.
    CHECK (doc.at (99).isNull() && doc.keyAt (99).empty());
    CHECK (doc.asNumber() == 0.0 && doc.asString().empty() && ! doc.asBool());
    CHECK (Json (3).find ("a") == nullptr && Json (3).size() == 0 && Json ("s").at (0).isNull());

    // Nesting: 200 levels are fine, more is an error and not a stack overflow.
    {
        Json j;
        JsonError error;
        CHECK (Json::parse (std::string (200, '[') + std::string (200, ']'), j, error));
        CHECK (! Json::parse (std::string (100000, '['), j, error));
        CHECK (has (error.message, "levels deep") && error.line == 1 && error.column == 201);
        std::string deepObject;
        for (int i = 0; i < 5000; ++i) deepObject += "{\"a\":";
        CHECK (! Json::parse (deepObject, j, error) && has (error.message, "levels deep"));
    }
}

void testJsonErrors()
{
    struct Bad { const char* text; int line; int column; const char* expected; };
    const Bad cases[] = {
        { "", 1, 1, "end of input" },
        { "   ", 1, 4, "end of input" },
        { "{\"a\": 1,\n  \"b\": tru\n}", 2, 8, "invalid literal" },
        { "[1, 2,\n 3,\n]", 3, 1, "trailing commas" },
        { "{\"a\": 1,}", 1, 9, "trailing commas" },
        { "{\"a\" 1}", 1, 6, "':' expected" },
        { "{a: 1}", 1, 2, "member name" },
        { "{\"a\": 1", 1, 8, "end of input" },
        { "{\"a\":", 1, 6, "end of input" },
        { "{\"a\"", 1, 5, "end of input" },
        { "{", 1, 2, "end of input" },
        { "[1,", 1, 4, "end of input" },
        { "[1", 1, 3, "end of input" },
        { "[1 2]", 1, 4, "',' or ']' expected" },
        { "{\"a\": 1 \"b\": 2}", 1, 9, "',' or '}' expected" },
        { "\"abc", 1, 1, "unterminated string" },
        { "[\"abc\\", 1, 2, "unterminated string" },
        { "\"a\nb\"", 1, 3, "line break" },
        { "\"a\tb\"", 1, 3, "control character" },
        { "\"a\\qb\"", 1, 3, "invalid escape" },
        { "\"\\u12G4\"", 1, 2, "\\u escape" },
        { "\"\\u12\"", 1, 2, "\\u escape" },
        { "\"\\ud83d\"", 1, 2, "surrogate" },
        { "\"\\ud83d\\u0041\"", 1, 2, "surrogate" },
        { "\"\\ude00\"", 1, 2, "surrogate" },
        { "01", 1, 1, "leading zeros" },
        { "-", 1, 1, "digit" },
        { "-x", 1, 1, "digit" },
        { "1.", 1, 1, "decimal point" },
        { "1.e5", 1, 1, "decimal point" },
        { "1e", 1, 1, "exponent" },
        { "1e+", 1, 1, "exponent" },
        { "1e999", 1, 1, "out of range" },
        { "-1e999", 1, 1, "out of range" },
        { ".5", 1, 1, "expected a value" },
        { "+1", 1, 1, "expected a value" },
        { "NaN", 1, 1, "expected a value" },
        { "Infinity", 1, 1, "expected a value" },
        { "nul", 1, 1, "invalid literal" },
        { "True", 1, 1, "expected a value" },
        { "1 2", 1, 3, "after the end" },
        { "{} x", 1, 4, "after the end" },
        { "[]]", 1, 3, "after the end" },
        { "{\"a\": 1, \"a\": 2}", 1, 10, "duplicate member name \"a\"" },
        { "['a']", 1, 2, "expected a value" },
        { "[1, // no comments\n 2]", 1, 5, "expected a value" },
        { "{\"\xC3\xA9\": tru}", 1, 7, "invalid literal" },                 // columns count characters, not bytes
        { "{\r\n  \"a\": x\r\n}", 2, 8, "expected a value" },               // CR LF line ends
        { "\xEF\xBB\xBFx", 1, 1, "expected a value" },                      // the byte order mark is not a column
        { "\t\tx", 1, 3, "expected a value" },
        { "[\n\n\n   1,\n   2 3\n]", 5, 6, "',' or ']' expected" },
        { "{\"a\": [1, {\"b\": [true, fals]}]}", 1, 24, "invalid literal" },
        { "\x01", 1, 1, "byte 0x01" },
    };

    for (const Bad& bad : cases)
    {
        Json j = Json (1);
        JsonError error;
        const bool ok = Json::parse (bad.text, j, error);
        CHECK_MSG (! ok, "'%s' was accepted", bad.text);
        CHECK_MSG (error.line == bad.line && error.column == bad.column, "'%s': reported at %d:%d, expected %d:%d (%s)",
                   bad.text, error.line, error.column, bad.line, bad.column, error.message.c_str());
        CHECK_MSG (has (error.message, bad.expected), "'%s': message was '%s'", bad.text, error.message.c_str());
        CHECK (j.isNull());
    }

    {
        Json j;
        JsonError error;
        CHECK (! Json::parse ("{\"\xC3\xA9\": tru}", j, error));
        CHECK (error.offset == 7);
        CHECK (error.toString() == "line 1, column 7: " + error.message);
    }

    // Every cut-off version of a document is an error with a position; random damage never crashes.
    const std::string good = R"({"name": "t\u00e9st \"q\"", "list": [1, -2.5e-3, true, false, null], "deep": {"a": {"b": [[], {}]}}, "n": 12345.678})";
    {
        int wrong = 0;
        for (std::size_t length = 0; length < good.size(); ++length)
        {
            Json j;
            JsonError error;
            if (Json::parse (std::string (good, 0, length), j, error) || error.line < 1 || error.column < 1 || error.message.empty())
                ++wrong;
        }
        CHECK_MSG (wrong == 0, "%d truncations misbehaved", wrong);

        std::mt19937 rng (7);
        const char alphabet[] = "{}[]\",:\\ \n0123456789.eE+-truefalsn\x01\xC3u";
        int inconsistent = 0;
        for (int i = 0; i < 40000; ++i)
        {
            std::string text = good;
            const int hits = 1 + static_cast<int> (rng() % 3);
            for (int h = 0; h < hits; ++h)
                text[rng() % text.size()] = alphabet[rng() % (sizeof (alphabet) - 1)];
            Json j;
            JsonError error;
            if (Json::parse (text, j, error))
            {
                Json again;     // whatever was accepted must survive its own round trip
                if (! Json::parse (j.dump(), again, error) || again != j) ++inconsistent;
            }
            else if (error.message.empty() || error.line < 1 || error.column < 1 || error.offset > text.size())
            {
                ++inconsistent;
            }
        }
        CHECK_MSG (inconsistent == 0, "%d damaged documents gave inconsistent results", inconsistent);
    }

    // Files: errors come as path:line:column.
    {
        Json j;
        std::string error;
        TempFile file ("test_tools_tmp_parse.json");
        file.write (std::string ("{\n  \"a\": 1,\n  \"b\": tru\n}\n"));
        CHECK (! Json::parseFile (file.path, j, error));
        CHECK_MSG (error.rfind (file.path + ":3:8: ", 0) == 0, "%s", error.c_str());

        file.write (good);
        CHECK_MSG (Json::parseFile (file.path, j, error), "%s", error.c_str());
        CHECK (j == parsed (good));

        CHECK (! Json::parseFile ("test_tools_no_such_file.json", j, error));
        CHECK_MSG (has (error, "test_tools_no_such_file.json") && has (error, "cannot open"), "%s", error.c_str());
    }
}

void testJsonWrite()
{
    Json doc = Json::object();
    doc.set ("name", "x");
    doc.set ("n", 3);
    Json list = Json::array();
    list.push (1);
    list.push (2.5);
    list.push (true);
    list.push (nullptr);
    doc.set ("list", list);
    Json nested = Json::object();
    nested.set ("empty", Json::object());
    nested.set ("none", Json::array());
    Json deep = Json::array();
    deep.push (parsed ("[1, 2]"));
    deep.push (parsed ("[3]"));
    nested.set ("deep", deep);
    doc.set ("nested", nested);

    const char* pretty =
        "{\n"
        "  \"name\": \"x\",\n"
        "  \"n\": 3,\n"
        "  \"list\": [1, 2.5, true, null],\n"
        "  \"nested\": {\n"
        "    \"empty\": {},\n"
        "    \"none\": [],\n"
        "    \"deep\": [\n"
        "      [1, 2],\n"
        "      [3]\n"
        "    ]\n"
        "  }\n"
        "}";
    CHECK_MSG (doc.dump (2) == pretty, "got:\n%s", doc.dump (2).c_str());
    CHECK (doc.dump() == pretty);
    CHECK (doc.dump (-1) == R"({"name":"x","n":3,"list":[1,2.5,true,null],"nested":{"empty":{},"none":[],"deep":[[1,2],[3]]}})");
    CHECK (doc.dump (-1).find ('\n') == std::string::npos);
    CHECK (has (doc.dump (4), "\n    \"name\": \"x\""));

    for (const int indent : { -1, 0, 1, 2, 8 })
        CHECK_MSG (parsed (doc.dump (indent)) == doc, "indent %d", indent);

    // Strings come back byte for byte.
    const std::string awkward = std::string ("quote\" backslash\\ slash/ \b\f\n\r\t \x01\x1f \x7f gr\xC3\xBC\xC3\x9F \xF0\x9F\x98\x80 nul") + '\0' + "end";
    CHECK (Json (awkward).dump() == "\"quote\\\" backslash\\\\ slash/ \\b\\f\\n\\r\\t \\u0001\\u001f \x7f gr\xC3\xBC\xC3\x9F \xF0\x9F\x98\x80 nul\\u0000end\"");
    CHECK (parsed (Json (awkward).dump()).asString() == awkward);
    Json keyed = Json::object();
    keyed.set (awkward, 1);
    CHECK (parsed (keyed.dump()).keyAt (0) == awkward);

    // Building: set replaces, keeps the position, and turns a null into an object; push likewise.
    Json built;
    built.set ("a", 1);
    built.set ("b", 2);
    built.set ("a", "one");
    CHECK (built.dump (-1) == R"({"a":"one","b":2})");
    Json items;
    items.push (1);
    items.push (Json::object()).set ("k", true);    // push and set return the stored value, for building in place
    CHECK (items.dump (-1) == R"([1,{"k":true}])");
    CHECK (Json (std::string ("s")).isString() && Json (std::string_view ("sv")).asString() == "sv");
    CHECK (Json (true).isBool() && Json (1).isNumber() && Json (1.0f).isSinglePrecision() && ! Json (1.0).isSinglePrecision());
    CHECK (Json (7u).asNumber() == 7.0 && Json (static_cast<long long> (-9)).asNumber() == -9.0 && Json (std::size_t { 5 }).asNumber() == 5.0);

    // Equality: deep, member order does not matter, element order does.
    CHECK (parsed (R"({"a": 1, "b": [1, 2]})") == parsed (R"({"b": [1, 2], "a": 1})"));
    CHECK (parsed (R"({"a": 1, "b": [1, 2]})") != parsed (R"({"a": 1, "b": [2, 1]})"));
    CHECK (parsed (R"({"a": 1})") != parsed (R"({"a": 1, "b": 2})"));
    CHECK (parsed (R"({"a": 1})") != parsed (R"({"b": 1})"));
    CHECK (parsed ("1") != parsed ("true") && parsed ("null") == Json() && parsed ("\"1\"") != parsed ("1"));
    CHECK (Json (0.5f) == Json (0.5));
    // Numbers compare by value. 0.1f is 0.100000001490116..., not the double 0.1, although both are
    // written "0.1": a struct's JSON and the same JSON read back from text are equal only as text.
    CHECK (Json (0.1f) != Json (0.1) && Json (0.1f).dump() == Json (0.1).dump());
    CHECK (Json (0.1f) == Json (static_cast<double> (0.1f)));
}

void testJsonNumbers()
{
    const float inf = std::numeric_limits<float>::infinity();

    // The shortest text that reads back to the same value, as plain decimals where that is short.
    CHECK (Json (0.1f).dump() == "0.1");
    CHECK (Json (0.1).dump() == "0.1");
    CHECK (Json (static_cast<double> (0.1f)).dump() == "0.10000000149011612");   // the same number, as a double
    CHECK (Json (1.0f / 3.0f).dump() == "0.33333334");
    CHECK (Json (1.0 / 3.0).dump() == "0.3333333333333333");
    CHECK (Json (-0.1f).dump() == "-0.1");
    CHECK (Json (0.5f).dump() == "0.5");
    CHECK (Json (100000.0f).dump() == "100000");
    CHECK (Json (20000.0f).dump() == "20000");
    CHECK (Json (16777216.0f).dump() == "16777216");
    CHECK (Json (0.00003f).dump() == "0.00003");
    CHECK (Json (1e-7f).dump() == "1e-07");
    CHECK (Json (3).dump() == "3");
    CHECK (Json (-7).dump() == "-7");
    CHECK (Json (2233848LL).dump() == "2233848");
    CHECK (Json (0.0).dump() == "0");
    CHECK (Json (-0.0f).dump() == "-0");
    CHECK (Json (123456789.0).dump() == "123456789");
    CHECK (Json (1e15).dump() == "1000000000000000");
    CHECK (Json (1e16).dump() == "1e+16");
    CHECK (Json (1e21).dump() == "1e+21");
    CHECK (Json (FLT_MAX).dump() == "3.4028235e+38");
    CHECK (Json (std::numeric_limits<float>::denorm_min()).dump() == "1e-45");
    CHECK (Json (DBL_MAX).dump() == "1.7976931348623157e+308");
    CHECK (Json (std::numeric_limits<double>::denorm_min()).dump() == "5e-324");
    CHECK (Json (9007199254740993.0).dump() == "9007199254740992");
    CHECK (Json::formatNumber (0.25, false) == "0.25" && Json::formatNumber (0.25, true) == "0.25");

    // JSON has no NaN or infinity.
    CHECK (Json (inf).dump() == "null" && Json (-inf).dump() == "null");
    CHECK (Json (std::numeric_limits<double>::quiet_NaN()).dump() == "null");

    // Exactness: float -> text -> float and double -> text -> double, bit for bit.
    const auto floatBack = [] (float f)
    {
        Json j;
        JsonError error;
        return Json::parse (Json (f).dump(), j, error) && j.isNumber() && sameBits (narrowToFloat (j.asNumber()), f);
    };
    const auto doubleBack = [] (double d)
    {
        Json j;
        JsonError error;
        return Json::parse (Json (d).dump(), j, error) && j.isNumber() && sameBits (j.asNumber(), d);
    };

    for (const float f : { 0.0f, -0.0f, 1.0f, -1.0f, 0.1f, 0.2f, 0.3f, 1.0f / 3.0f, FLT_MIN, -FLT_MIN, FLT_MAX, -FLT_MAX, FLT_EPSILON,
                           std::numeric_limits<float>::denorm_min(), 1e-40f, 16777216.0f, 16777215.0f, 8388608.5f, 9.999999e9f,
                           1.0000001f, 0.99999994f, 3.1415927f, 1e10f, 1e-10f, 123456.789f, 5e-5f, 0.00001f, 9.9999997e-6f })
        CHECK_MSG (floatBack (f), "%.9g -> %s", static_cast<double> (f), Json (f).dump().c_str());

    for (const double d : { 0.0, -0.0, 1.0, 0.1, 0.2, 0.1 + 0.2, 1.0 / 3.0, DBL_MIN, DBL_MAX, -DBL_MAX, DBL_EPSILON,
                            std::numeric_limits<double>::denorm_min(), 1e-310, 9007199254740992.0, 9007199254740991.0, 4503599627370496.5,
                            3.141592653589793, 1e22, 1e23, 1e-5, 9.999999999999999e-6, 123456789.123456789, 2.2250738585072011e-308 })
        CHECK_MSG (doubleBack (d), "%.17g -> %s", d, Json (d).dump().c_str());

    std::mt19937 rng (99);
    int floatFailures = 0, doubleFailures = 0, tooLong = 0;
    for (int i = 0; i < 100000; ++i)
    {
        const float f = randomFiniteFloat (rng);
        if (! floatBack (f)) ++floatFailures;
        if (Json (f).dump().size() > 17) ++tooLong;            // nine digits and their trimmings; a double needs up to 24
    }
    for (int i = 0; i < 50000; ++i)
        if (! doubleBack (randomFiniteDouble (rng))) ++doubleFailures;
    // Ordinary magnitudes, where the plain decimal form is used.
    for (int i = 0; i < 50000; ++i)
    {
        const float scale = std::ldexp (1.0f, static_cast<int> (rng() % 40) - 20);
        const float f = (static_cast<float> (rng() % 2000001) - 1000000.0f) * 1e-6f * scale;
        if (! floatBack (f)) ++floatFailures;
        if (! doubleBack (static_cast<double> (f) * 1.0000001)) ++doubleFailures;
    }
    CHECK_MSG (floatFailures == 0, "%d floats did not survive", floatFailures);
    CHECK_MSG (doubleFailures == 0, "%d doubles did not survive", doubleFailures);
    CHECK_MSG (tooLong == 0, "%d floats were written with more digits than a float needs", tooLong);

    CHECK (narrowToFloat (1e39) == inf && narrowToFloat (-1e39) == -inf);
    CHECK (narrowToFloat (static_cast<double> (FLT_MAX)) == FLT_MAX);
    CHECK (narrowToFloat (0x1.fffffefffffffp127) == FLT_MAX);      // just under halfway to 2^128: rounds down
    CHECK (narrowToFloat (0x1.ffffffp127) == inf);                 // halfway: rounds to even, which is out of range
    CHECK (std::isnan (narrowToFloat (std::numeric_limits<double>::quiet_NaN())));
    CHECK (linearToDb (1.0) == 0.0 && linearToDb (0.0) == kSilenceDb && linearToDb (1e-30) == kSilenceDb && linearToDb (-1.0) == kSilenceDb);
    CHECK_NEAR (linearToDb (0.5), -6.0206, 1e-4);

    // A process whose numeric locale uses a decimal comma still reads and writes JSON numbers.
    for (const char* name : { "de_DE.UTF-8", "de_DE.utf8", "de_DE", "fr_FR.UTF-8", "German_Germany.1252" })
    {
        if (std::setlocale (LC_NUMERIC, name) == nullptr)
            continue;
        char probe[16];
        std::snprintf (probe, sizeof (probe), "%.1f", 0.5);
        if (std::strcmp (probe, "0,5") == 0)
        {
            CHECK (Json (0.5).dump() == "0.5");
            CHECK (Json (1.25e-7f).dump() == "1.25e-07");
            CHECK (floatBack (0.1f) && doubleBack (1.0 / 3.0));
            CHECK (parsed ("[0.25, -1.5e3]").at (0).asNumber() == 0.25 && parsed ("[0.25, -1.5e3]").at (1).asNumber() == -1500.0);
        }
        std::setlocale (LC_NUMERIC, "C");
        break;
    }
}

//==============================================================================
// Tuning and settings I/O
//==============================================================================
struct Inner
{
    double fine = 0.125;
    int counts[3] = { 1, 2, 3 };
    bool flags[2] = { true, false };

    template <class V> void visit (V&& v) { v ("fine", fine); v ("counts", counts, 3); v ("flags", flags, 2); }
};

struct Outer
{
    float gain = 1.5f;
    int mode = 2;
    bool on = true;
    float curve[4] = { 0.1f, 0.2f, 0.3f, 0.4f };
    Inner inner;
    Inner other;

    template <class V> void visit (V&& v)
    {
        v ("gain", gain); v ("mode", mode); v ("on", on); v ("curve", curve, 4);
        v.group ("inner", inner); v.group ("other", other);
    }
};

/** Bitwise comparison of two structs, value by value, by visiting both. Returns the first path that differs. */
template <class T> std::string firstDifference (T& a, T& b)
{
    const auto la = collectLeaves (a);
    const auto lb = collectLeaves (b);
    if (la.size() != lb.size())
        return "(different number of values)";

    for (std::size_t i = 0; i < la.size(); ++i)
    {
        if (la[i].path != lb[i].path || la[i].kind != lb[i].kind)
            return la[i].path + " (structure)";
        std::size_t bytes = 0;
        switch (la[i].kind)
        {
            case LeafKind::Float:  bytes = sizeof (float); break;
            case LeafKind::Double: bytes = sizeof (double); break;
            case LeafKind::Int:    bytes = sizeof (int); break;
            case LeafKind::Bool:   bytes = sizeof (bool); break;
        }
        if (std::memcmp (la[i].ptr, lb[i].ptr, bytes) != 0)
            return la[i].path;
    }
    return {};
}

/** Puts a different, awkward value into every field: full-mantissa floats over the whole range, any int. */
template <class T> void scramble (T& obj, std::uint32_t seed)
{
    std::mt19937 rng (seed);
    const float specials[] = { -0.0f, std::numeric_limits<float>::denorm_min(), FLT_MAX, -FLT_MIN, 1.0f / 3.0f, 0.1f, 1e-7f, 16777215.0f };
    std::size_t n = 0;
    for (const LeafRef& leaf : collectLeaves (obj))
    {
        switch (leaf.kind)
        {
            case LeafKind::Float:
                *static_cast<float*> (leaf.ptr) = n < std::size (specials) ? specials[n] : randomFiniteFloat (rng);
                ++n;
                break;
            case LeafKind::Double: *static_cast<double*> (leaf.ptr) = randomFiniteDouble (rng); break;
            case LeafKind::Int:    *static_cast<int*> (leaf.ptr) = static_cast<int> (static_cast<std::uint32_t> (rng())); break;
            case LeafKind::Bool:   *static_cast<bool*> (leaf.ptr) = (rng() & 1) != 0; break;
        }
    }
}

/** struct -> JSON text -> struct. `target` may start out with any values. */
template <class T> bool throughText (const T& source, T& target, int indent, std::string& problem)
{
    const std::string text = toJson (source).dump (indent);
    Json j;
    JsonError error;
    if (! Json::parse (text, j, error))
    {
        problem = error.toString();
        return false;
    }
    std::vector<std::string> errors;
    if (! fromJson (j, target, errors))
    {
        problem = errors.empty() ? "?" : errors.front();
        return false;
    }
    return true;
}

std::string joined (const std::vector<std::string>& lines)
{
    std::string all;
    for (const auto& line : lines)
        all += line + "\n";
    return all;
}

struct AnyField
{
    template <class T> operator T() const;
};

/** Number of fields of an aggregate: the most initialisers it accepts. */
template <class T, class... Fields> constexpr std::size_t fieldCount()
{
    if constexpr (requires { T { std::declval<Fields>()..., AnyField {} }; })
        return fieldCount<T, Fields..., AnyField>();
    else
        return sizeof...(Fields);
}

void testVisitorBasics()
{
    Outer outer;
    CHECK (toJson (outer).dump (-1) ==
           R"({"gain":1.5,"mode":2,"on":true,"curve":[0.1,0.2,0.3,0.4],)"
           R"("inner":{"fine":0.125,"counts":[1,2,3],"flags":[true,false]},)"
           R"("other":{"fine":0.125,"counts":[1,2,3],"flags":[true,false]}})");

    // Flattening: dotted paths in declaration order, array elements by index.
    const auto list = listTunables (outer);
    const char* paths[] = { "gain", "mode", "on", "curve.0", "curve.1", "curve.2", "curve.3",
                            "inner.fine", "inner.counts.0", "inner.counts.1", "inner.counts.2", "inner.flags.0", "inner.flags.1",
                            "other.fine", "other.counts.0", "other.counts.1", "other.counts.2", "other.flags.0", "other.flags.1" };
    CHECK (list.size() == std::size (paths));
    for (std::size_t i = 0; i < list.size() && i < std::size (paths); ++i)
        CHECK_MSG (list[i].path == paths[i], "%zu: %s", i, list[i].path.c_str());
    if (list.size() == std::size (paths))
    {
        CHECK (list[0].kind == LeafKind::Float && list[0].value == 1.5);
        CHECK (list[1].kind == LeafKind::Int && list[1].value == 2.0);
        CHECK (list[2].kind == LeafKind::Bool && list[2].value == 1.0);
        CHECK (list[4].kind == LeafKind::Float && list[4].value == static_cast<double> (0.2f));
        CHECK (list[7].kind == LeafKind::Double && list[7].value == 0.125);
        CHECK (list[10].kind == LeafKind::Int && list[10].value == 3.0);
        CHECK (list[12].kind == LeafKind::Bool && list[12].value == 0.0);
    }
    CHECK (listTunables (outer, "tuning")[3].path == "tuning.curve.0");
    CHECK (tunablesToJson (outer).dump (-1).rfind (R"({"gain":1.5,"mode":2,"on":true,"curve.0":0.1,)", 0) == 0);
    CHECK (std::string (leafKindName (LeafKind::Float)) == "float" && std::string (leafKindName (LeafKind::Bool)) == "bool");

    // setByPath on plain, nested and array fields, with both ways of writing an index.
    std::string error;
    CHECK (setByPath (outer, "gain", 2.25, error) && outer.gain == 2.25f);
    CHECK (setByPath (outer, "mode", -4, error) && outer.mode == -4);
    CHECK (setByPath (outer, "on", 0, error) && ! outer.on);
    CHECK (setByPath (outer, "on", true, error) && outer.on);
    CHECK (setByPath (outer, "curve.3", 0.75, error) && outer.curve[3] == 0.75f && outer.curve[2] == 0.3f);
    CHECK (setByPath (outer, "curve[0]", -1, error) && outer.curve[0] == -1.0f);
    CHECK (setByPath (outer, "inner.fine", 1e-300, error) && outer.inner.fine == 1e-300);
    CHECK (setByPath (outer, "inner.counts.2", 9, error) && outer.inner.counts[2] == 9);
    CHECK (setByPath (outer, "inner.counts[1]", 8, error) && outer.inner.counts[1] == 8 && outer.inner.counts[0] == 1);
    CHECK (setByPath (outer, "other.flags.1", 1, error) && outer.other.flags[1] && outer.other.flags[0]);
    CHECK (setByPath (outer, "other.flags[0]", 0, error) && ! outer.other.flags[0]);
    CHECK (outer.other.counts[2] == 3 && outer.other.fine == 0.125);    // the neighbours are untouched
    CHECK (setByPath (outer, "gain", 0.1, error) && sameBits (outer.gain, 0.1f));

    double value = 0.0;
    CHECK (getByPath (outer, "inner.counts[1]", value) && value == 8.0);
    CHECK (getByPath (outer, "curve.3", value) && value == 0.75);
    CHECK (getByPath (outer, "on", value) && value == 1.0);
    CHECK (! getByPath (outer, "curve", value) && ! getByPath (outer, "nope", value) && ! getByPath (outer, "", value));

    // What cannot be set says why, and changes nothing.
    Outer before = outer;
    const auto refused = [&] (const char* path, double v, const char* expected)
    {
        std::string why;
        const bool ok = setByPath (outer, path, v, why);
        CHECK_MSG (! ok, "%s = %g was accepted", path, v);
        CHECK_MSG (has (why, expected), "%s: message was '%s'", path, why.c_str());
        CHECK_MSG (firstDifference (outer, before).empty(), "%s changed something", path);
    };
    refused ("nope", 1, "unknown path 'nope'");
    refused ("", 1, "unknown path");
    refused ("gain.0", 1, "unknown path");
    refused ("curve.4", 1, "unknown path 'curve.4'");
    refused ("curve.-1", 1, "unknown path");
    refused ("inner.counts.3", 1, "unknown path");
    refused ("inner", 1, "'inner' is a group of 6 values");
    refused ("curve", 1, "'curve' is a group of 4 values, not a single value (for example curve.0)");
    refused ("mode", 1.5, "mode: expected a whole number, got 1.5");
    refused ("mode", 3e9, "whole number");
    refused ("inner.counts.0", -0.25, "inner.counts.0: expected a whole number");
    refused ("on", 2, "on: expected true or false");
    refused ("on", 0.5, "true or false");
    refused ("gain", 1e39, "gain: the value is out of range for a 32-bit float");
    refused ("gain", std::numeric_limits<double>::quiet_NaN(), "finite");
    refused ("inner.fine", std::numeric_limits<double>::infinity(), "finite");

    // Values as text, the way --set gets them.
    CHECK (setByPathFromText (outer, "on", "false", error) && ! outer.on);
    CHECK (setByPathFromText (outer, "on", "true", error) && outer.on);
    CHECK (setByPathFromText (outer, "on", "off", error) && ! outer.on);
    CHECK (setByPathFromText (outer, "on", "on", error) && outer.on);
    CHECK (setByPathFromText (outer, "on", "0", error) && ! outer.on);
    CHECK (setByPathFromText (outer, "on", "1", error) && outer.on);
    CHECK (setByPathFromText (outer, "gain", "1e-3", error) && outer.gain == 1e-3f);
    CHECK (setByPathFromText (outer, "gain", "-0.25", error) && outer.gain == -0.25f);
    CHECK (setByPathFromText (outer, "gain", "+3", error) && outer.gain == 3.0f);
    CHECK (setByPathFromText (outer, "mode", "17", error) && outer.mode == 17);
    CHECK (setByPathFromText (outer, "inner.counts[0]", "-5", error) && outer.inner.counts[0] == -5);
    CHECK (setByPathFromText (outer, "inner.fine", "0.1", error) && outer.inner.fine == 0.1);

    before = outer;
    const auto refusedText = [&] (const char* path, const char* text, const char* expected)
    {
        std::string why;
        const bool ok = setByPathFromText (outer, path, text, why);
        CHECK_MSG (! ok, "%s = '%s' was accepted", path, text);
        CHECK_MSG (has (why, expected), "%s = '%s': message was '%s'", path, text, why.c_str());
        CHECK_MSG (firstDifference (outer, before).empty(), "%s = '%s' changed something", path, text);
    };
    refusedText ("gain", "abc", "gain: 'abc' is not a number");
    refusedText ("gain", "", "is not a number");
    refusedText ("gain", "1.5x", "is not a number");
    refusedText ("gain", " 1.5", "is not a number");
    refusedText ("gain", "1,5", "is not a number");
    refusedText ("gain", "nan", "is not a number");
    refusedText ("gain", "inf", "is not a number");
    refusedText ("gain", "true", "is not a number");
    refusedText ("gain", "1e999", "finite");
    refusedText ("gain", "--1", "is not a number");
    refusedText ("mode", "0x10", "is not a number");
    refusedText ("mode", "2.5", "whole number");
    refusedText ("on", "yes", "on: 'yes' is not true or false");
    refusedText ("on", "2", "true or false");
    refusedText ("nope", "1", "unknown path 'nope'");
    refusedText ("inner", "1", "group");

    // JSON -> struct: keys that are missing keep their value.
    Outer partial;
    std::vector<std::string> errors;
    CHECK (fromJson (parsed (R"({"inner": {"counts": [7, 8, 9]}, "on": false})"), partial, errors) && errors.empty());
    CHECK (partial.inner.counts[0] == 7 && partial.inner.counts[2] == 9 && ! partial.on);
    {
        Outer expected;
        expected.inner.counts[0] = 7; expected.inner.counts[1] = 8; expected.inner.counts[2] = 9;
        expected.on = false;
        CHECK_MSG (firstDifference (partial, expected).empty(), "%s", firstDifference (partial, expected).c_str());
    }
    CHECK (fromJson (parsed ("{}"), partial, errors) && errors.empty());
    CHECK (partial.inner.counts[0] == 7);       // an empty object changes nothing

    // Unknown keys: every one is reported, with its path, and nothing is applied.
    Outer untouched;
    errors.clear();
    CHECK (! fromJson (parsed (R"({"gain": 9, "bogus": 1, "inner": {"finee": 3, "fine": 4}, "other": {"x": {"y": 1}}})"), untouched, errors));
    CHECK_MSG (errors.size() == 3, "%s", joined (errors).c_str());
    CHECK (has (joined (errors), "bogus: unknown key\n"));
    CHECK (has (joined (errors), "inner.finee: unknown key\n"));
    CHECK (has (joined (errors), "other.x: unknown key\n"));
    {
        Outer fresh;
        CHECK (firstDifference (untouched, fresh).empty());     // gain 9 and inner.fine 4 were not applied either
    }

    // Wrong types, each with its path.
    const auto rejected = [] (const char* text, const char* expected)
    {
        Outer target, fresh;
        std::vector<std::string> problems;
        const bool ok = fromJson (parsed (text), target, problems);
        CHECK_MSG (! ok, "%s was accepted", text);
        CHECK_MSG (has (joined (problems), expected), "%s: errors were '%s'", text, joined (problems).c_str());
        CHECK (firstDifference (target, fresh).empty());
    };
    rejected (R"({"gain": "loud"})", "gain: expected a number, found a string");
    rejected (R"({"gain": null})", "gain: expected a number, found null");
    rejected (R"({"gain": [1]})", "gain: expected a number, found an array");
    rejected (R"({"gain": 1e39})", "gain: the number is out of range for a 32-bit float");
    rejected (R"({"mode": 1.5})", "mode: expected a whole number, found 1.5");
    rejected (R"({"mode": 3e9})", "mode: expected a whole number, found 3000000000");
    rejected (R"({"mode": true})", "mode: expected a whole number, found a boolean");
    rejected (R"({"on": 1})", "on: expected true or false, found a number");
    rejected (R"({"on": "true"})", "on: expected true or false, found a string");
    rejected (R"({"curve": [1, 2, 3]})", "curve: expected an array of 4 values, found an array of 3");
    rejected (R"({"curve": [1, 2, 3, 4, 5]})", "curve: expected an array of 4 values, found an array of 5");
    rejected (R"({"curve": 5})", "curve: expected an array of 4 values, found a number");
    rejected (R"({"curve": [1, "x", 3, null]})", "curve.1: expected a number, found a string");
    rejected (R"({"curve": [1, "x", 3, null]})", "curve.3: expected a number, found null");
    rejected (R"({"inner": 3})", "inner: expected an object, found a number");
    rejected (R"({"inner": {"flags": [true, 0]}})", "inner.flags.1: expected true or false, found a number");
    rejected (R"({"other": {"counts": [1, 2.5, 3]}})", "other.counts.1: expected a whole number, found 2.5");
    rejected (R"({"inner": {"fine": "x"}})", "inner.fine: expected a number, found a string");
    rejected ("[1, 2]", "top level: expected an object, found an array");
    rejected ("3", "top level: expected an object, found a number");

    // Whole numbers written with a fraction of zero are whole numbers; -0 is fine for a float.
    Outer lenient;
    errors.clear();
    CHECK (fromJson (parsed (R"({"mode": 4.0, "gain": -0, "inner": {"counts": [1e2, -3, 0]}})"), lenient, errors));
    CHECK (lenient.mode == 4 && lenient.inner.counts[0] == 100 && sameBits (lenient.gain, -0.0f));

    // Round trip of a struct with every kind of field, bit for bit.
    for (std::uint32_t seed = 1; seed <= 20; ++seed)
    {
        Outer source, target;
        scramble (source, seed);
        std::string problem;
        CHECK_MSG (throughText (source, target, seed % 2 == 0 ? 2 : -1, problem), "%s", problem.c_str());
        CHECK_MSG (firstDifference (source, target).empty(), "seed %u: %s differs", seed, firstDifference (source, target).c_str());
    }
}

void testTuningIO()
{
    Tuning defaults;
    const auto leaves = collectLeaves (defaults);
    CHECK_MSG (leaves.size() >= 50, "only %zu tunables", leaves.size());

    // Paths are unique, non-empty, and include what the structs declare.
    std::set<std::string> unique;
    for (const auto& leaf : leaves)
        unique.insert (leaf.path);
    CHECK (unique.size() == leaves.size() && unique.count ("") == 0);
    CHECK (unique.count ("gainSmoothSec") == 1);
    CHECK (unique.count ("multiband.crossover.freqHz.0") == 1 && unique.count ("multiband.crossover.freqHz.2") == 1);
    CHECK (unique.count ("softClip.kneePoly.9") == 1 && unique.count ("softClip.kneePoly.10") == 0);
    CHECK (unique.count ("multiband") == 0 && unique.count ("multiband.crossover.freqHz") == 0);

    // listTunables agrees with the struct.
    const auto list = listTunables (defaults);
    CHECK (list.size() == leaves.size());
    double value = 0.0;
    CHECK (getByPath (defaults, "gainSmoothSec", value) && value == static_cast<double> (defaults.gainSmoothSec));
    CHECK (getByPath (defaults, "multiband.crossover.freqHz.1", value) && value == static_cast<double> (defaults.multiband.crossover.freqHz[1]));
    CHECK (getByPath (defaults, "multiband.family.count", value) && value == static_cast<double> (defaults.multiband.family.count));
    for (std::size_t i = 0; i < list.size() && i < leaves.size(); ++i)
        if (list[i].path != leaves[i].path || list[i].value != leaves[i].get() || list[i].kind != leaves[i].kind)
            CHECK_MSG (false, "listTunables disagrees at %s", leaves[i].path.c_str());

    const Json flat = tunablesToJson (defaults);
    CHECK (flat.isObject() && flat.size() == leaves.size());
    CHECK (flat.find ("multiband.crossover.freqHz.1") != nullptr
           && flat.find ("multiband.crossover.freqHz.1")->asNumber() == static_cast<double> (defaults.multiband.crossover.freqHz[1]));

    // The JSON mirrors the struct: groups are objects, arrays are arrays, in declaration order.
    const Json j = toJson (defaults);
    CHECK (j.isObject() && j.keyAt (0) == "dc" && j.keyAt (j.size() - 1) == "gainSmoothSec");
    CHECK (member (j, { "multiband", "crossover" }).isObject());
    const Json& freq = member (j, { "multiband", "crossover", "freqHz" });
    CHECK (freq.isArray() && freq.size() == 3 && freq.at (2).asNumber() == static_cast<double> (defaults.multiband.crossover.freqHz[2]));
    CHECK (member (j, { "softClip", "kneePoly" }).isArray() && member (j, { "softClip", "kneePoly" }).size() == 10);
    CHECK (member (j, { "gainSmoothSec" }).dump() == Json::formatNumber (static_cast<double> (defaults.gainSmoothSec), true));

    // Defaults -> text -> a tuning that started out different: every field is back, bit for bit.
    for (const int indent : { 2, -1 })
    {
        Tuning target;
        scramble (target, 5);
        CHECK (! firstDifference (target, defaults).empty());
        std::string problem;
        CHECK_MSG (throughText (defaults, target, indent, problem), "%s", problem.c_str());
        CHECK_MSG (firstDifference (target, defaults).empty(), "%s differs", firstDifference (target, defaults).c_str());
    }

    // Arbitrary values in every field (full-mantissa floats, denormals, -0, FLT_MAX, any int).
    for (std::uint32_t seed = 1; seed <= 25; ++seed)
    {
        Tuning source, target;
        scramble (source, seed);
        std::string problem;
        CHECK_MSG (throughText (source, target, seed % 2 == 0 ? 2 : -1, problem), "seed %u: %s", seed, problem.c_str());
        CHECK_MSG (firstDifference (source, target).empty(), "seed %u: %s differs", seed, firstDifference (source, target).c_str());

        // ... and the text itself is stable: writing what was read gives the same text.
        CHECK (toJson (target).dump() == toJson (source).dump());
    }

    // Unknown keys anywhere are errors with their path; the tuning is not touched.
    {
        Json withTypos = toJson (defaults);
        withTypos.set ("bogus", 1);
        Json* multiband = withTypos.find ("multiband");
        Json* crossover = multiband != nullptr ? multiband->find ("crossover") : nullptr;
        Json* lift = withTypos.find ("lift");
        CHECK (crossover != nullptr && lift != nullptr);
        if (crossover == nullptr || lift == nullptr)
            return;
        crossover->set ("freqHZ", parsed ("[1, 2, 3]"));
        lift->set ("attackSec", 123.0);     // a valid change next to the typos

        Tuning target;
        std::vector<std::string> errors;
        CHECK (! fromJson (withTypos, target, errors));
        CHECK_MSG (errors.size() == 2, "%s", joined (errors).c_str());
        CHECK (has (joined (errors), "bogus: unknown key\n"));
        CHECK (has (joined (errors), "multiband.crossover.freqHZ: unknown key\n"));
        CHECK (firstDifference (target, defaults).empty());
    }

    // A partial file changes only what it names.
    {
        Tuning target, expected;
        std::vector<std::string> errors;
        CHECK (fromJson (parsed (R"({"multiband": {"crossover": {"freqHz": [100, 900.5, 5000]}, "family": {"count": 12}}, "gainSmoothSec": 0.05})"), target, errors));
        CHECK (target.multiband.crossover.freqHz[0] == 100.0f && target.multiband.crossover.freqHz[1] == 900.5f && target.multiband.crossover.freqHz[2] == 5000.0f);
        CHECK (target.multiband.family.count == 12 && target.gainSmoothSec == 0.05f);
        expected.multiband.crossover.freqHz[0] = 100.0f;
        expected.multiband.crossover.freqHz[1] = 900.5f;
        expected.multiband.crossover.freqHz[2] = 5000.0f;
        expected.multiband.family.count = 12;
        expected.gainSmoothSec = 0.05f;
        CHECK_MSG (firstDifference (target, expected).empty(), "%s differs", firstDifference (target, expected).c_str());
    }

    // setByPath on the real thing: nested, array element, int.
    {
        Tuning t, expected;
        std::string error;
        CHECK_MSG (setByPath (t, "multiband.crossover.freqHz.1", 900.0, error), "%s", error.c_str());
        CHECK_MSG (setByPath (t, "softClip.kneePoly[3]", 0.125, error), "%s", error.c_str());
        CHECK_MSG (setByPath (t, "multiband.family.count", 12, error), "%s", error.c_str());
        CHECK_MSG (setByPathFromText (t, "gainSmoothSec", "0.5", error), "%s", error.c_str());
        expected.multiband.crossover.freqHz[1] = 900.0f;
        expected.softClip.kneePoly[3] = 0.125f;
        expected.multiband.family.count = 12;
        expected.gainSmoothSec = 0.5f;
        CHECK_MSG (firstDifference (t, expected).empty(), "%s differs", firstDifference (t, expected).c_str());

        CHECK (! setByPath (t, "multiband.crossover.freqHz", 1.0, error) && has (error, "group of 3 values"));
        CHECK (! setByPath (t, "multiband.crossover.freqHz.3", 1.0, error) && has (error, "unknown path"));
        CHECK (! setByPath (t, "multiband.family.count", 2.5, error) && has (error, "whole number"));
        CHECK (! setByPath (t, "settings.gainDb", 1.0, error) && has (error, "unknown path"));
        CHECK (firstDifference (t, expected).empty());

        // Every path the list hands out can be set, and reads back.
        Tuning all;
        int failed = 0;
        for (const Tunable& item : listTunables (all))
        {
            const double v = item.kind == LeafKind::Bool ? 1.0 - item.value : item.value + 1.0;
            double back = 0.0;
            if (! setByPath (all, item.path, v, error) || ! getByPath (all, item.path, back)
                || back != (item.kind == LeafKind::Float ? static_cast<double> (static_cast<float> (v)) : v))
                ++failed;
        }
        CHECK_MSG (failed == 0, "%d listed paths could not be set", failed);
    }

    // Files.
    {
        TempFile file ("test_tools_tmp_tuning.json");
        Tuning source, target;
        scramble (source, 77);
        file.write (toJson (source).dump());
        std::string error;
        CHECK_MSG (loadFromFile (file.path, target, error), "%s", error.c_str());
        CHECK (firstDifference (source, target).empty());

        file.write (std::string ("{\n  \"lift\": {\n    \"attackSec\": 0.5,\n    \"attackSec\": 0.6\n  }\n}\n"));
        Tuning kept;
        CHECK (! loadFromFile (file.path, kept, error));
        CHECK_MSG (error.rfind (file.path + ":4:5: duplicate member name", 0) == 0, "%s", error.c_str());

        file.write (std::string (R"({"lift": {"atackSec": 0.5}, "dc": {"timeConstantSec": "slow"}})"));
        CHECK (! loadFromFile (file.path, kept, error));
        CHECK_MSG (has (error, (file.path + ": lift.atackSec: unknown key").c_str()), "%s", error.c_str());
        CHECK_MSG (has (error, (file.path + ": dc.timeConstantSec: expected a number, found a string").c_str()), "%s", error.c_str());
        CHECK (firstDifference (kept, defaults).empty());

        CHECK (! loadFromFile ("test_tools_no_such_file.json", kept, error) && has (error, "cannot open"));
    }
}

void testSettingsIO()
{
    // Field names exactly as in Settings.h, in that order, and none forgotten.
    const char* names[] = { "gainDb", "outputDb", "truePeak", "character", "style", "liftOn", "liftDb", "softClipOn", "softClipMix",
                            "softClipShape", "punchOn", "punch", "stereoIndTransient", "stereoIndSustain", "dcFilter", "delta", "bypass" };
    const Settings defaults;
    const Json j = toJson (defaults);
    CHECK (j.size() == std::size (names));
    for (std::size_t i = 0; i < j.size() && i < std::size (names); ++i)
        CHECK_MSG (j.keyAt (i) == names[i], "%zu: %s", i, j.keyAt (i).c_str());
    CHECK_MSG (j.size() == fieldCount<Settings>(),
               "lufsmaxx::Settings has %zu fields but visitSettings() in tools/TuningIO.h covers %zu: add the new ones there",
               fieldCount<Settings>(), j.size());

    // Types and defaults.
    CHECK (member (j, { "gainDb" }).dump() == "0" && member (j, { "outputDb" }).dump() == "-0.1");
    CHECK (member (j, { "truePeak" }).isBool() && ! member (j, { "truePeak" }).asBool());
    CHECK (member (j, { "style" }).isNumber() && member (j, { "style" }).asNumber() == 1.0);
    CHECK (member (j, { "character" }).asNumber() == 2.0 && member (j, { "bypass" }).isBool());

    // The names address the right fields.
    {
        Settings s;
        std::string error;
        const auto set = [&] (const char* path, double v) { const bool ok = setByPath (s, path, v, error); CHECK_MSG (ok, "%s: %s", path, error.c_str()); };
        set ("gainDb", 1); set ("outputDb", -2); set ("truePeak", 1); set ("character", 3); set ("style", 3);
        set ("liftOn", 1); set ("liftDb", 4); set ("softClipOn", 1); set ("softClipMix", 0.5); set ("softClipShape", 2);
        set ("punchOn", 1); set ("punch", 1.5); set ("stereoIndTransient", 0.25); set ("stereoIndSustain", 0.75);
        set ("dcFilter", 1); set ("delta", 1); set ("bypass", 1);
        CHECK (s.gainDb == 1.0f && s.outputDb == -2.0f && s.truePeak && s.character == 3.0f && s.style == 3);
        CHECK (s.liftOn && s.liftDb == 4.0f && s.softClipOn && s.softClipMix == 0.5f && s.softClipShape == 2);
        CHECK (s.punchOn && s.punch == 1.5f && s.stereoIndTransient == 0.25f && s.stereoIndSustain == 0.75f);
        CHECK (s.dcFilter && s.delta && s.bypass);

        CHECK (! setByPath (s, "style", 1.5, error) && has (error, "whole number"));
        CHECK (! setByPath (s, "truePeak", 3, error) && has (error, "true or false"));
        CHECK (! setByPath (s, "gain", 1, error) && has (error, "unknown path 'gain'"));
        CHECK (setByPathFromText (s, "bypass", "false", error) && ! s.bypass);
        CHECK (setByPathFromText (s, "gainDb", "6.5", error) && s.gainDb == 6.5f);
    }

    // Round trips and errors, exactly like a tuning.
    for (std::uint32_t seed = 1; seed <= 20; ++seed)
    {
        Settings source, target;
        scramble (source, seed);
        std::string problem;
        CHECK_MSG (throughText (source, target, seed % 2 == 0 ? 2 : -1, problem), "%s", problem.c_str());
        CHECK_MSG (firstDifference (source, target).empty(), "seed %u: %s differs", seed, firstDifference (source, target).c_str());
    }
    {
        Settings target, fresh;
        std::vector<std::string> errors;
        CHECK (fromJson (parsed (R"({"gainDb": 6, "truePeak": true})"), target, errors));
        CHECK (target.gainDb == 6.0f && target.truePeak && target.outputDb == -0.1f && target.style == 1);

        Settings untouched;
        CHECK (! fromJson (parsed (R"({"gainDb": 3, "gain_db": 6, "style": "tight"})"), untouched, errors));
        CHECK (has (joined (errors), "gain_db: unknown key\n") && has (joined (errors), "style: expected a whole number, found a string\n"));
        CHECK (firstDifference (untouched, fresh).empty());
    }
}

//==============================================================================
// Rendering
//==============================================================================
/** Stands in for the engine: a pure delay of `latency` samples with a gain, and a record of how it was driven. */
struct FakeEngine
{
    explicit FakeEngine (int latencySamplesToReport, float gainToApply = 0.5f) : latency (latencySamplesToReport), gain (gainToApply) {}

    void prepare (double sampleRate, int numChannels, int maxBlockSize)
    {
        ++prepareCalls;
        preparedRate = sampleRate;
        preparedChannels = numChannels;
        preparedMaxBlock = maxBlockSize;
        lines.assign (static_cast<std::size_t> (numChannels), std::vector<float> (static_cast<std::size_t> (std::max (latency, 0)), 0.0f));
        pos = 0;
    }

    void setTuning (const Tuning& tuningToUse)
    {
        ++setTuningCalls;
        tuningCameFirst = prepareCalls == 0;
        tuning = tuningToUse;
    }

    void reset() { ++resetCalls; }
    int latencySamples() const { return latency; }

    void process (float* const* io, int n, const Settings& settings)
    {
        blockSizes.push_back (n);
        if (n < 1 || n > preparedMaxBlock)
            badBlock = true;
        if (denormalsAreFlushed())
            ++flushedBlocks;
        lastGainDb = settings.gainDb;

        for (int i = 0; i < n; ++i)
        {
            for (std::size_t ch = 0; ch < lines.size(); ++ch)
            {
                float x = io[ch][i];
                if (fed >= silenceFrom && x != 0.0f)
                    nonSilentPadding = true;
                x *= settings.bypass ? 1.0f : gain;
                if (latency > 0)
                    std::swap (x, lines[ch][pos]);
                if (fed == poisonAt && static_cast<int> (ch) == poisonChannel)
                    x = std::numeric_limits<float>::quiet_NaN();
                io[ch][i] = x;
            }
            if (latency > 0)
                pos = (pos + 1) % static_cast<std::size_t> (latency);
            ++fed;
        }
    }

    int latency;
    float gain;
    long long silenceFrom = LLONG_MAX;  ///< frames fed from here on must be silence
    long long poisonAt = -1;            ///< emit a NaN at this output frame ...
    int poisonChannel = 0;              ///< ... in this channel

    int prepareCalls = 0, resetCalls = 0, setTuningCalls = 0, preparedChannels = 0, preparedMaxBlock = 0;
    bool tuningCameFirst = false;       ///< setTuning() was called before prepare()
    Tuning tuning;
    std::size_t flushedBlocks = 0;      ///< process() calls that ran with denormals flushed to zero
    double preparedRate = 0.0;
    float lastGainDb = -1.0f;
    long long fed = 0;
    bool badBlock = false, nonSilentPadding = false;
    std::vector<int> blockSizes;
    std::vector<std::vector<float>> lines;
    std::size_t pos = 0;
};

AudioBuffer testSignal (double sampleRate, int channels, int frames, std::uint32_t seed, float amp)
{
    AudioBuffer buffer;
    buffer.sampleRate = sampleRate;
    for (int ch = 0; ch < channels; ++ch)
        buffer.channels.push_back (testutil::noise (frames, seed + static_cast<std::uint32_t> (ch), amp));
    return buffer;
}

bool identicalBuffers (const AudioBuffer& a, const AudioBuffer& b)
{
    if (a.sampleRate != b.sampleRate || a.channels.size() != b.channels.size())
        return false;
    for (std::size_t ch = 0; ch < a.channels.size(); ++ch)
        if (! testutil::identical (a.channels[ch], b.channels[ch]))
            return false;
    return true;
}

double peakDb (const AudioBuffer& buffer)
{
    double peak = 0.0;
    for (const auto& channel : buffer.channels)
        peak = std::max (peak, testutil::maxAbs (channel));
    return linearToDb (peak);
}

void testBlockSequence()
{
    BlockPlan fixed;
    fixed.blockSize = 64;
    BlockSequence a (fixed);
    CHECK (a.next (1000) == 64 && a.next (64) == 64 && a.next (63) == 63 && a.next (1) == 1);

    BlockPlan random;
    random.blockSize = 100;
    random.random = true;
    random.seed = 42;
    BlockSequence b (random), c (random);
    random.seed = 43;
    BlockSequence d (random);
    int smallest = INT_MAX, largest = 0, ones = 0, differ = 0;
    std::set<int> seen;
    for (int i = 0; i < 20000; ++i)
    {
        const int n = b.next (1u << 30);
        if (n != c.next (1u << 30)) { CHECK (false); break; }
        if (n != d.next (1u << 30)) ++differ;
        smallest = std::min (smallest, n);
        largest = std::max (largest, n);
        ones += n == 1 ? 1 : 0;
        seen.insert (n);
    }
    CHECK (smallest == 1 && largest == 100 && seen.size() == 100);     // every size from 1 to the maximum turns up
    CHECK (ones > 2000);                                                // with plenty of single samples
    CHECK (differ > 10000);                                             // another seed, another sequence
    CHECK (b.next (5) <= 5 && b.next (1) == 1);
}

void testRenderDriver()
{
    const int frames = 30000;
    const AudioBuffer in = testSignal (48000.0, 2, frames, 21, 2.0f);
    const Settings settings;

    const auto plan = [] (int blockSize, bool random = false, std::uint32_t seed = 0)
    {
        BlockPlan p;
        p.blockSize = blockSize;
        p.random = random;
        p.seed = seed;
        return p;
    };

    for (const int latency : { 0, 1, 4801, 100000 })
    {
        for (const bool compensate : { true, false })
        {
            const BlockPlan plans[] = { plan (1), plan (7), plan (512), plan (kMaxBlockSize), plan (512, true, 1), plan (1024, true, 2) };
            for (const BlockPlan& p : plans)
            {
                FakeEngine engine (latency);
                engine.silenceFrom = frames;
                AudioBuffer out;
                RenderFacts facts;
                std::string error;
                const bool ok = renderThrough (engine, settings, in, p, compensate, out, facts, error);
                CHECK_MSG (ok, "%s", error.c_str());
                if (! ok)
                    continue;

                // The output is as long as the input, and with compensation it is the input, in place.
                CHECK (out.numChannels() == 2 && out.numFrames() == static_cast<std::size_t> (frames) && out.sampleRate == 48000.0);
                const int shift = compensate ? 0 : latency;
                int wrong = 0;
                for (std::size_t ch = 0; ch < 2; ++ch)
                    for (int i = 0; i < frames; ++i)
                        if (! sameBits (out.channels[ch][static_cast<std::size_t> (i)],
                                        i >= shift ? in.channels[ch][static_cast<std::size_t> (i - shift)] * 0.5f : 0.0f))
                            ++wrong;
                CHECK_MSG (wrong == 0, "latency %d, compensate %d, block %d%s: %d samples are not where they belong",
                           latency, static_cast<int> (compensate), p.blockSize, p.random ? " random" : "", wrong);

                // The engine was driven as a host would: prepared once, blocks within the maximum,
                // the input followed by exactly `latency` frames of silence (or by nothing).
                CHECK (engine.prepareCalls == 1 && engine.resetCalls == 1);
                CHECK (engine.preparedRate == 48000.0 && engine.preparedChannels == 2 && engine.preparedMaxBlock == p.blockSize);
                CHECK (! engine.badBlock && ! engine.nonSilentPadding);
                CHECK (engine.fed == frames + (compensate ? latency : 0));

                // process() ran in the plug-in's floating-point mode, every time, and the mode is
                // back to normal afterwards.
                CHECK (engine.flushedBlocks == (ScopedFlushDenormals::supported ? engine.blockSizes.size() : 0));
                CHECK (! denormalsAreFlushed());
                if (! p.random)
                {
                    bool allFull = true;
                    for (std::size_t i = 0; i + 1 < engine.blockSizes.size(); ++i)
                        allFull = allFull && engine.blockSizes[i] == p.blockSize;
                    CHECK (allFull);
                }
                else
                {
                    CHECK (std::set<int> (engine.blockSizes.begin(), engine.blockSizes.end()).size() > 5);
                }

                CHECK (facts.sampleRate == 48000.0 && facts.channels == 2 && facts.frames == frames && facts.framesOut == frames);
                CHECK (facts.latency == latency && facts.compensated == compensate);
                CHECK (facts.blocks.blockSize == p.blockSize && facts.blocks.random == p.random && facts.blocks.seed == p.seed);
                CHECK (facts.peakInDb == peakDb (in) && facts.peakOutDb == peakDb (out));
                CHECK (facts.outputFinite && facts.renderSeconds >= 0.0 && facts.realTimeFactor > 0.0);
            }
        }
    }

    // The settings reach the engine; mono works; an empty input still flushes the latency.
    {
        FakeEngine engine (100);
        Settings s;
        s.gainDb = 7.0f;
        s.bypass = true;
        AudioBuffer mono = testSignal (44100.0, 1, 1000, 5, 1.0f);
        AudioBuffer out;
        RenderFacts facts;
        std::string error;
        CHECK (renderThrough (engine, s, mono, plan (64), true, out, facts, error));
        CHECK (engine.lastGainDb == 7.0f && engine.preparedChannels == 1 && engine.preparedRate == 44100.0);
        CHECK (identicalBuffers (out, mono));       // bypass in the fake engine: gain 1

        FakeEngine again (100);
        AudioBuffer nothing;
        nothing.channels = { {}, {} };
        CHECK (renderThrough (again, s, nothing, plan (64), true, out, facts, error));
        CHECK (out.numChannels() == 2 && out.numFrames() == 0 && again.fed == 100);
        CHECK (facts.frames == 0 && facts.peakInDb == kSilenceDb && facts.peakOutDb == kSilenceDb);
    }

    // With a tuning: the engine gets it once, before prepare(), value for value, and the rest of
    // the options arrive as well.
    {
        FakeEngine engine (4800);
        RenderOptions options;
        scramble (options.tuning, 11);
        options.settings.gainDb = 4.0f;
        options.blocks = plan (100, true, 9);
        options.compensate = false;
        AudioBuffer mono = testSignal (96000.0, 1, 6000, 5, 1.0f);
        AudioBuffer out;
        RenderFacts facts;
        std::string error;
        CHECK (renderWith (engine, mono, options, out, facts, error));
        CHECK (engine.setTuningCalls == 1 && engine.tuningCameFirst && engine.prepareCalls == 1);
        CHECK_MSG (firstDifference (engine.tuning, options.tuning).empty(), "%s differs", firstDifference (engine.tuning, options.tuning).c_str());
        Tuning defaults;
        CHECK (! firstDifference (engine.tuning, defaults).empty());
        CHECK (engine.lastGainDb == 4.0f && engine.preparedMaxBlock == 100 && engine.preparedRate == 96000.0);
        CHECK (! facts.compensated && facts.blocks.random && facts.blocks.seed == 9 && facts.latency == 4800);
        CHECK (engine.fed == 6000 && out.numFrames() == 6000);
        CHECK (out.channels[0][4799] == 0.0f && sameBits (out.channels[0][4800], mono.channels[0][0] * 0.5f));
    }

    // What cannot be rendered says why, and the engine is not touched.
    {
        const auto refused = [&] (const AudioBuffer& buffer, const BlockPlan& p, const char* expected)
        {
            FakeEngine engine (10);
            AudioBuffer out;
            RenderFacts facts;
            std::string error;
            const bool ok = renderThrough (engine, settings, buffer, p, true, out, facts, error);
            CHECK_MSG (! ok && has (error, expected), "expected '%s', got '%s'", expected, error.c_str());
            CHECK (engine.prepareCalls == 0 && out.channels.empty());
        };

        AudioBuffer bad;
        refused (bad, plan (512), "0 channels");
        bad.channels.assign (3, std::vector<float> (8));
        refused (bad, plan (512), "3 channels");
        bad.channels = { std::vector<float> (8), std::vector<float> (9) };
        refused (bad, plan (512), "different lengths");
        bad = testSignal (48000.0, 2, 100, 1, 1.0f);
        refused (bad, plan (0), "block size");
        refused (bad, plan (-5), "block size");
        refused (bad, plan (kMaxBlockSize + 1), "block size");
        bad.sampleRate = 0.0;
        refused (bad, plan (512), "sample rate");
        bad.sampleRate = 48000.0;
        bad.channels[1][17] = std::numeric_limits<float>::quiet_NaN();
        bad.channels[0][40] = std::numeric_limits<float>::infinity();
        refused (bad, plan (512), "NaN or infinite sample (channel 2, frame 17)");

        FakeEngine negative (-3);
        AudioBuffer out;
        RenderFacts facts;
        std::string error;
        CHECK (! renderThrough (negative, settings, testSignal (48000.0, 1, 10, 1, 1.0f), plan (4), true, out, facts, error));
        CHECK (has (error, "negative latency"));
    }

    // An engine that produces a NaN: the render completes, and the facts say where it is in the output.
    {
        FakeEngine engine (50);
        engine.poisonAt = 50 + 123;     // engine time; 123 in the compensated output
        engine.poisonChannel = 1;
        AudioBuffer out;
        RenderFacts facts;
        std::string error;
        CHECK (renderThrough (engine, settings, testSignal (48000.0, 2, 1000, 1, 1.0f), plan (32), true, out, facts, error));
        CHECK (! facts.outputFinite && facts.badChannel == 1 && facts.badFrame == 123);
        CHECK (std::isfinite (facts.peakOutDb));
    }
}

int latencyOf (double sampleRate, int channels)
{
    Limiter limiter;
    limiter.prepare (sampleRate, channels, kDefaultBlockSize);
    return limiter.latencySamples();
}

void testRenderEngine()
{
    const float ceiling = std::pow (10.0f, -0.1f / 20.0f);

    for (const double fs : { 44100.0, 48000.0, 96000.0 })
    {
        for (const int channels : { 1, 2 })
        {
            const int frames = static_cast<int> (fs) / 4;
            const int latency = latencyOf (fs, channels);
            CHECK (latency >= 0);

            // Alignment: impulses below the threshold come out at the index they went in at, once the
            // engine's latency is compensated. One sits three samples before the end: it only comes
            // out because the engine is fed silence after the input.
            {
                AudioBuffer in;
                in.sampleRate = fs;
                in.channels.assign (static_cast<std::size_t> (channels), std::vector<float> (static_cast<std::size_t> (frames), 0.0f));
                const auto middle = static_cast<std::size_t> (frames / 2);
                const auto late = static_cast<std::size_t> (frames - 3);
                for (auto& channel : in.channels)
                {
                    channel[middle] = 0.5f;
                    channel[late] = -0.25f;
                }

                RenderOptions options;
                AudioBuffer out;
                RenderFacts facts;
                std::string error;
                const bool ok = render (in, options, out, facts, error);
                CHECK_MSG (ok, "%s", error.c_str());
                if (! ok)
                    continue;

                CHECK (out.numChannels() == channels && out.numFrames() == in.numFrames() && out.sampleRate == fs);
                CHECK (facts.latency == latency && facts.compensated && facts.frames == frames && facts.channels == channels);
                CHECK (facts.sampleRate == fs && facts.outputFinite);
                CHECK (facts.peakInDb == peakDb (in) && facts.peakOutDb == peakDb (out));
                CHECK_NEAR (facts.peakInDb, -6.0206, 1e-3);

                for (const auto& channel : out.channels)
                {
                    std::size_t loudest = 0, loudestLate = late - 50;
                    for (std::size_t i = 0; i < channel.size(); ++i)
                    {
                        if (std::abs (channel[i]) > std::abs (channel[loudest])) loudest = i;
                        if (i >= late - 50 && std::abs (channel[i]) > std::abs (channel[loudestLate])) loudestLate = i;
                    }
                    CHECK_MSG (loudest == middle, "%.0f Hz, %d ch: impulse in at %zu, out at %zu (latency %d)", fs, channels, middle, loudest, latency);
                    CHECK_MSG (loudestLate == late, "%.0f Hz, %d ch: late impulse in at %zu, out at %zu", fs, channels, late, loudestLate);
                    CHECK_NEAR (testutil::toDb (std::abs (channel[middle])), testutil::toDb (0.5 * ceiling), 1.0);
                    CHECK_NEAR (testutil::toDb (std::abs (channel[late])), testutil::toDb (0.25 * ceiling), 1.0);
                    CHECK (channel[middle] > 0.0f && channel[late] < 0.0f);
                }

                // Without compensation the same output arrives `latency` samples later.
                options.compensate = false;
                AudioBuffer raw;
                CHECK (render (in, options, raw, facts, error));
                CHECK (raw.numFrames() == in.numFrames() && ! facts.compensated && facts.latency == latency);
                int wrong = 0;
                for (std::size_t ch = 0; ch < raw.channels.size(); ++ch)
                    for (std::size_t i = 0; i + static_cast<std::size_t> (latency) < raw.channels[ch].size(); ++i)
                        if (! sameBits (raw.channels[ch][i + static_cast<std::size_t> (latency)], out.channels[ch][i]))
                            ++wrong;
                CHECK_MSG (wrong == 0, "%d samples of the uncompensated render are not the compensated one, delayed", wrong);
            }

            // Bypass is the dry signal: with compensation, the output is the input.
            {
                AudioBuffer in = testSignal (fs, channels, frames, 31, 1.5f);
                for (auto& channel : in.channels)
                    std::fill (channel.begin(), channel.begin() + frames / 3, 0.0f);

                RenderOptions options;
                options.settings.bypass = true;
                AudioBuffer out;
                RenderFacts facts;
                std::string error;
                CHECK_MSG (render (in, options, out, facts, error), "%s", error.c_str());
                double worst = 0.0;
                if (out.numFrames() == in.numFrames() && out.numChannels() == in.numChannels())
                    for (std::size_t ch = 0; ch < in.channels.size(); ++ch)
                        for (std::size_t i = 0; i < in.channels[ch].size(); ++i)
                            worst = std::max (worst, static_cast<double> (std::abs (out.channels[ch][i] - in.channels[ch][i])));
                else
                    worst = 1e9;
                CHECK_MSG (worst <= 1e-6, "%.0f Hz, %d ch: bypassed output differs from the input by %g", fs, channels, worst);
            }
        }
    }

    // The way the input is cut into blocks does not change a single bit of the output.
    for (const int channels : { 1, 2 })
    {
        const int frames = 12000;
        AudioBuffer in = testSignal (48000.0, channels, frames, 41, 2.0f);         // +6 dBFS noise: it limits
        const auto tone = testutil::sine (frames, 80.0, 48000.0, 1.5f);
        for (std::size_t ch = 0; ch < in.channels.size(); ++ch)
            for (std::size_t i = 4000; i < 8000; ++i)
                in.channels[ch][i] = tone[i] * (ch == 0 ? 1.0f : 0.5f);

        RenderOptions options;
        options.settings.gainDb = 3.0f;
        options.settings.outputDb = -6.0f;

        AudioBuffer reference;
        RenderFacts facts;
        std::string error;
        CHECK_MSG (render (in, options, reference, facts, error), "%s", error.c_str());
        CHECK (reference.numFrames() == in.numFrames());

        // The settings got through: nothing above the -6 dB ceiling that was asked for.
        CHECK (facts.peakInDb > 5.0);
        CHECK_MSG (facts.peakOutDb <= -6.0 + 1e-4, "peak out %.4f dBFS with a ceiling of -6", facts.peakOutDb);
        CHECK (facts.peakOutDb > -30.0);

        struct Cut { int block; bool random; std::uint32_t seed; };
        for (const Cut cut : { Cut { 1, false, 0 }, Cut { 32, false, 0 }, Cut { 480, false, 0 }, Cut { 4096, false, 0 }, Cut { 65536, false, 0 },
                               Cut { 512, true, 1 }, Cut { 512, true, 2 }, Cut { 37, true, 3 } })
        {
            options.blocks.blockSize = cut.block;
            options.blocks.random = cut.random;
            options.blocks.seed = cut.seed;
            AudioBuffer out;
            CHECK_MSG (render (in, options, out, facts, error), "%s", error.c_str());
            CHECK_MSG (identicalBuffers (out, reference), "%d ch, block %d%s (seed %u): the output changed",
                       channels, cut.block, cut.random ? " random" : "", cut.seed);
        }
    }

    // Sample rates the engine is not specified for are refused, not guessed at.
    {
        RenderOptions options;
        AudioBuffer out;
        RenderFacts facts;
        std::string error;
        CHECK (! render (testSignal (8000.0, 1, 100, 1, 0.5f), options, out, facts, error) && has (error, "8000 Hz is outside"));
        CHECK (! render (testSignal (384000.0, 1, 100, 1, 0.5f), options, out, facts, error) && has (error, "outside the engine's range"));
        CHECK (render (testSignal (192000.0, 1, 100, 1, 0.5f), options, out, facts, error));
        CHECK (render (testSignal (44100.0, 1, 100, 1, 0.5f), options, out, facts, error));
    }
}

//==============================================================================
// The command line, in process
//==============================================================================
struct CliResult
{
    int status = 0;
    std::string out, err;
};

CliResult cli (const std::vector<std::string>& args)
{
    std::ostringstream out, err;
    CliResult result;
    result.status = runRenderCli (args, out, err);
    result.out = out.str();
    result.err = err.str();
    return result;
}

void testCli()
{
    // --help, --print-tuning, --print-settings, --list-tunables
    {
        const CliResult help = cli ({ "--help" });
        CHECK (help.status == 0 && has (help.out, "Usage:") && has (help.out, "--random-blocks") && help.err.empty());

        const CliResult tuning = cli ({ "--print-tuning" });
        CHECK (tuning.status == 0 && tuning.err.empty());
        CHECK (tuning.out == toJson (fittedTuning()).dump (2) + "\n");     // pretty, one value per line, newline at the end
        CHECK (parsed (tuning.out).isObject() && parsed (tuning.out).keyAt (0) == "dc");
        Tuning fromCli, defaults = fittedTuning(), structDefaults;
        scramble (fromCli, 3);
        std::vector<std::string> errors;
        CHECK (fromJson (parsed (tuning.out), fromCli, errors));
        CHECK (firstDifference (fromCli, defaults).empty());       // what it prints is exactly the engine's (fitted) tuning
        CHECK (! firstDifference (defaults, structDefaults).empty());   // which is not the struct defaults

        const CliResult settings = cli ({ "--print-settings" });
        CHECK (settings.status == 0 && settings.err.empty());
        CHECK (settings.out == toJson (Settings()).dump (2) + "\n");
        CHECK (has (settings.out, "\"outputDb\": -0.1"));
        Settings settingsFromCli, defaultSettings;
        scramble (settingsFromCli, 4);
        CHECK (fromJson (parsed (settings.out), settingsFromCli, errors));
        CHECK (firstDifference (settingsFromCli, defaultSettings).empty());

        const CliResult list = cli ({ "--list-tunables" });
        CHECK (list.status == 0 && parsed (list.out).size() == listTunables (fittedTuning()).size());
        CHECK (parsed (list.out).contains ("multiband.crossover.freqHz.1"));

        // --set applies to what is printed; "settings." addresses the settings.
        const CliResult changed = cli ({ "--print-tuning", "--set", "multiband.crossover.freqHz.1=900", "--set=softClip.kneePoly[2]=0.5",
                                        "--set", "settings.gainDb=6" });
        CHECK (changed.status == 0);
        Tuning expected = fittedTuning();
        expected.multiband.crossover.freqHz[1] = 900.0f;
        expected.softClip.kneePoly[2] = 0.5f;
        CHECK (changed.out == toJson (expected).dump (2) + "\n");
        Tuning changedFromCli;
        CHECK (fromJson (parsed (changed.out), changedFromCli, errors));
        CHECK_MSG (firstDifference (changedFromCli, expected).empty(), "%s differs", firstDifference (changedFromCli, expected).c_str());

        const CliResult changedSettings = cli ({ "--set", "settings.gainDb=6", "--set", "settings.truePeak=true", "--set", "settings.style=3",
                                                "--print-settings" });
        Settings expectedSettings;
        expectedSettings.gainDb = 6.0f;
        expectedSettings.truePeak = true;
        expectedSettings.style = 3;
        CHECK (changedSettings.status == 0 && changedSettings.out == toJson (expectedSettings).dump (2) + "\n");
    }

    // A full render through files.
    TempFile dry ("test_tools_tmp_dry.wav"), wet ("test_tools_tmp_wet.wav"), wet2 ("test_tools_tmp_wet2.wav");
    TempFile settingsFile ("test_tools_tmp_settings.json"), tuningFile ("test_tools_tmp_tuning2.json");
    const int frames = 9000;
    AudioBuffer in = testSignal (48000.0, 2, frames, 51, 2.0f);
    for (auto& channel : in.channels)
        std::fill (channel.begin(), channel.begin() + 3000, 0.0f);
    std::string error;
    CHECK (writeWavFloat32 (dry.path, in, error));

    {
        const CliResult run = cli ({ "--in", dry.path, "--out", wet.path, "--block", "64", "--quiet" });
        CHECK_MSG (run.status == 0, "%s", run.err.c_str());
        CHECK_MSG (run.err.empty(), "--quiet still printed: %s", run.err.c_str());

        // stdout: exactly one line, and it is the JSON facts.
        CHECK (! run.out.empty() && run.out.back() == '\n' && std::count (run.out.begin(), run.out.end(), '\n') == 1);
        const Json facts = parsed (run.out);
        CHECK (facts.isObject());
        for (const char* key : { "sample_rate", "channels", "frames", "latency", "compensated", "block", "random_blocks",
                                 "peak_in_dbfs", "peak_out_dbfs", "realtime_factor", "render_seconds", "dsp_version" })
            CHECK_MSG (facts.contains (key), "no \"%s\" in %s", key, run.out.c_str());
        if (facts.contains ("sample_rate") && facts.contains ("peak_in_dbfs") && facts.contains ("realtime_factor"))
        {
            CHECK (facts.find ("sample_rate")->asNumber() == 48000.0 && facts.find ("channels")->asNumber() == 2.0);
            CHECK (facts.find ("frames")->asNumber() == frames && facts.find ("latency")->asNumber() == latencyOf (48000.0, 2));
            CHECK (facts.find ("compensated")->asBool() && facts.find ("block")->asNumber() == 64.0 && ! facts.find ("random_blocks")->asBool());
            CHECK (facts.find ("peak_in_dbfs")->asNumber() == peakDb (in));
            CHECK (facts.find ("realtime_factor")->asNumber() > 0.0 && facts.find ("dsp_version")->isString());
        }

        // The file is what render() gives, bit for bit, and as long as the input.
        RenderOptions options;
        AudioBuffer expected, fromFile;
        RenderFacts expectedFacts;
        CHECK (render (in, options, expected, expectedFacts, error));
        CHECK_MSG (readWav (wet.path, fromFile, error), "%s", error.c_str());
        CHECK (fromFile.numFrames() == in.numFrames() && identicalBuffers (fromFile, expected));
        if (facts.contains ("peak_out_dbfs"))
            CHECK (facts.find ("peak_out_dbfs")->asNumber() == peakDb (fromFile));

        // Other ways of cutting the blocks: the very same file.
        const Bytes reference = wet.read();
        const CliResult random = cli ({ "--in=" + dry.path, "--out=" + wet2.path, "--random-blocks", "7", "--quiet" });
        CHECK_MSG (random.status == 0, "%s", random.err.c_str());
        CHECK (wet2.read() == reference);
        CHECK (parsed (random.out).find ("random_blocks")->asBool() && parsed (random.out).find ("block")->asNumber() == 512.0);
        const CliResult big = cli ({ "--in", dry.path, "--out", wet2.path, "--block=5000", "--random-blocks=8", "--quiet" });
        CHECK (big.status == 0 && wet2.read() == reference);
        const CliResult one = cli ({ "--in", dry.path, "--out", wet2.path, "--block", "1", "--quiet" });
        CHECK (one.status == 0 && wet2.read() == reference);

        // Without --quiet the progress goes to stderr and stdout is still only the facts.
        const CliResult chatty = cli ({ "--in", dry.path, "--out", wet2.path });
        CHECK (chatty.status == 0 && has (chatty.err, "lufsmaxx-render: ") && has (chatty.err, "latency") && has (chatty.err, "48000 Hz"));
        CHECK (std::count (chatty.out.begin(), chatty.out.end(), '\n') == 1 && parsed (chatty.out).isObject());
        CHECK (wet2.read() == reference);

        // --no-compensate: same length, and the facts say so.
        const CliResult raw = cli ({ "--in", dry.path, "--out", wet2.path, "--no-compensate", "--quiet" });
        CHECK (raw.status == 0 && ! parsed (raw.out).find ("compensated")->asBool());
        CHECK (readWav (wet2.path, fromFile, error) && fromFile.numFrames() == in.numFrames());
        const auto latency = static_cast<std::size_t> (latencyOf (48000.0, 2));
        bool delayed = fromFile.numChannels() == 2;
        for (std::size_t ch = 0; delayed && ch < 2; ++ch)
            for (std::size_t i = 0; i + latency < expected.channels[ch].size(); ++i)
                delayed = delayed && sameBits (fromFile.channels[ch][i + latency], expected.channels[ch][i]);
        CHECK (delayed);

        // Settings from a file, from --set, and both (the single values win).
        settingsFile.write (std::string (R"({"bypass": true, "gainDb": 3})"));
        const CliResult bypassed = cli ({ "--in", dry.path, "--out", wet2.path, "--settings", settingsFile.path, "--quiet" });
        CHECK_MSG (bypassed.status == 0, "%s", bypassed.err.c_str());
        CHECK (readWav (wet2.path, fromFile, error) && fromFile.numFrames() == in.numFrames());
        double worst = 0.0;
        for (std::size_t ch = 0; ch < 2 && fromFile.numFrames() == in.numFrames(); ++ch)
            for (std::size_t i = 0; i < in.channels[ch].size(); ++i)
                worst = std::max (worst, static_cast<double> (std::abs (fromFile.channels[ch][i] - in.channels[ch][i])));
        CHECK_MSG (worst <= 1e-6, "bypass from the settings file: output differs from the input by %g", worst);

        const CliResult overridden = cli ({ "--in", dry.path, "--out", wet2.path, "--settings", settingsFile.path,
                                           "--set", "settings.bypass=false", "--set", "settings.gainDb=0", "--quiet" });
        CHECK (overridden.status == 0 && wet2.read() == reference);

        options.settings.outputDb = -12.0f;
        options.settings.gainDb = 2.0f;
        CHECK (render (in, options, expected, expectedFacts, error));
        const CliResult quieter = cli ({ "--in", dry.path, "--out", wet2.path, "--set", "settings.outputDb=-12", "--set", "settings.gainDb=2", "--quiet" });
        CHECK (quieter.status == 0 && readWav (wet2.path, fromFile, error) && identicalBuffers (fromFile, expected));
        CHECK (parsed (quieter.out).find ("peak_out_dbfs")->asNumber() <= -12.0 + 1e-4);

        // A tuning file is accepted (and the engine's own fitted tuning written out changes nothing,
        // while the struct defaults written out do change the output).
        tuningFile.write (toJson (fittedTuning()).dump());
        const CliResult tuned = cli ({ "--in", dry.path, "--out", wet2.path, "--tuning", tuningFile.path, "--quiet" });
        CHECK_MSG (tuned.status == 0, "%s", tuned.err.c_str());
        CHECK (wet2.read() == reference);
        tuningFile.write (toJson (Tuning()).dump());
        const CliResult structDefaults = cli ({ "--in", dry.path, "--out", wet2.path, "--tuning", tuningFile.path, "--quiet" });
        CHECK_MSG (structDefaults.status == 0, "%s", structDefaults.err.c_str());
        CHECK (wet2.read() != reference);

        // 24-bit PCM in, 32-bit float out, in place of the input file if asked.
        const Kind pcm24 = kKinds[1];
        std::vector<std::vector<double>> codes (2, std::vector<double> (4000));
        std::mt19937 rng (5);
        for (auto& channel : codes)
            for (auto& code : channel)
                code = static_cast<double> (static_cast<int> (rng() % 16000000) - 8000000);
        wet2.write (riff ({ chunk ("LIST", Bytes (7, 0)), chunk ("fmt ", fmtExtensible (1, 2, 44100, 24, 24)), chunk ("data", interleave (pcm24, codes)) }));
        const CliResult pcm = cli ({ "--in", wet2.path, "--out", wet2.path });
        CHECK_MSG (pcm.status == 0, "%s", pcm.err.c_str());
        CHECK (has (pcm.err, "24-bit PCM") && parsed (pcm.out).find ("sample_rate")->asNumber() == 44100.0);
        WavFormat format;
        CHECK (readWav (wet2.path, fromFile, error, &format) && fromFile.numFrames() == 4000 && format.isFloat && fromFile.sampleRate == 44100.0);
    }

    // Bad command lines: status 2, a message, nothing on stdout.
    {
        const auto usageError = [] (const std::vector<std::string>& args, const char* expected)
        {
            const CliResult r = cli (args);
            CHECK_MSG (r.status == 2, "status %d for '%s'", r.status, expected);
            CHECK_MSG (has (r.err, expected), "expected '%s', got '%s'", expected, r.err.c_str());
            CHECK (r.out.empty());
        };
        usageError ({}, "--in and --out are both needed");
        usageError ({ "--in", dry.path }, "--in and --out are both needed");
        usageError ({ "--out", wet2.path }, "--in and --out are both needed");
        usageError ({ "--bogus" }, "unknown option '--bogus'");
        usageError ({ "stray.wav" }, "unknown option 'stray.wav'");
        usageError ({ "--in" }, "--in needs a value");
        usageError ({ "--in", dry.path, "--out", wet2.path, "--block" }, "--block needs a value");
        usageError ({ "--in", dry.path, "--out", wet2.path, "--block", "0" }, "--block needs a whole number from 1 to");
        usageError ({ "--in", dry.path, "--out", wet2.path, "--block", "abc" }, "--block needs a whole number");
        usageError ({ "--in", dry.path, "--out", wet2.path, "--block", "-64" }, "--block needs a whole number");
        usageError ({ "--in", dry.path, "--out", wet2.path, "--block", "99999999999999999999999" }, "--block needs a whole number");
        usageError ({ "--in", dry.path, "--out", wet2.path, "--random-blocks", "x" }, "--random-blocks needs a seed");
        usageError ({ "--in", dry.path, "--out", wet2.path, "--random-blocks", "4294967296" }, "--random-blocks needs a seed");
        usageError ({ "--in", dry.path, "--out", wet2.path, "--quiet=1" }, "--quiet does not take a value");
        usageError ({ "--print-tuning", "--print-settings" }, "cannot be combined");
        usageError ({ "--print-tuning", "--set", "nope=1" }, "--set nope=1: unknown path 'nope'");
        usageError ({ "--print-tuning", "--set", "settings.nope=1" }, "unknown path 'nope'");
        usageError ({ "--print-tuning", "--set", "gainSmoothSec" }, "--set needs PATH=VALUE");
        usageError ({ "--print-tuning", "--set", "=1" }, "--set needs PATH=VALUE");
        usageError ({ "--print-tuning", "--set", "gainSmoothSec=fast" }, "gainSmoothSec: 'fast' is not a number");
        usageError ({ "--print-tuning", "--set", "gainSmoothSec=" }, "is not a number");
        usageError ({ "--print-tuning", "--set", "multiband.family.count=2.5" }, "whole number");
        usageError ({ "--print-tuning", "--set", "multiband.crossover=1" }, "is a group of");
        usageError ({ "--print-settings", "--set", "settings.truePeak=maybe" }, "is not true or false");
        usageError ({ "--print-settings", "--set", "gainDb=6" }, "unknown path 'gainDb'");     // settings need their prefix
    }

    // Things that go wrong at run time: status 1, a message that names the file, nothing on stdout.
    {
        const auto failure = [] (const std::vector<std::string>& args, const char* expected)
        {
            const CliResult r = cli (args);
            CHECK_MSG (r.status == 1, "status %d for '%s'", r.status, expected);
            CHECK_MSG (has (r.err, expected), "expected '%s', got '%s'", expected, r.err.c_str());
            CHECK (r.out.empty());
        };
        failure ({ "--in", "test_tools_no_such_file.wav", "--out", wet2.path }, "test_tools_no_such_file.wav: cannot open");
        failure ({ "--in", dry.path, "--out", "test_tools_no_such_dir/out.wav" }, "test_tools_no_such_dir/out.wav: cannot open");
        failure ({ "--in", dry.path, "--out", wet2.path, "--tuning", "test_tools_no_such_file.json" }, "test_tools_no_such_file.json: cannot open");

        tuningFile.write (std::string ("{\n  \"lift\": {\n    \"attackSec\": 0.5,\n  }\n}\n"));
        failure ({ "--in", dry.path, "--out", wet2.path, "--tuning", tuningFile.path }, (tuningFile.path + ":4:3: ").c_str());
        failure ({ "--print-tuning", "--tuning", tuningFile.path }, "trailing commas");

        tuningFile.write (std::string (R"({"lift": {"atackSec": 0.5}})"));
        failure ({ "--in", dry.path, "--out", wet2.path, "--tuning", tuningFile.path }, (tuningFile.path + ": lift.atackSec: unknown key").c_str());

        settingsFile.write (std::string (R"({"gainDb": "loud", "gain": 3})"));
        failure ({ "--in", dry.path, "--out", wet2.path, "--settings", settingsFile.path }, (settingsFile.path + ": gainDb: expected a number, found a string").c_str());
        failure ({ "--in", dry.path, "--out", wet2.path, "--settings", settingsFile.path }, (settingsFile.path + ": gain: unknown key").c_str());

        // A tuning file handed to --settings (and the other way round) is caught by its keys.
        tuningFile.write (toJson (Tuning()).dump());
        failure ({ "--print-settings", "--settings", tuningFile.path }, "unknown key");

        wet2.write (std::string ("RIFFxxxxWAVEnope"));
        failure ({ "--in", wet2.path, "--out", wet.path }, (wet2.path + ": no fmt chunk").c_str());

        AudioBuffer slow = testSignal (8000.0, 1, 100, 1, 0.5f);
        CHECK (writeWavFloat32 (wet2.path, slow, error));
        failure ({ "--in", wet2.path, "--out", wet.path }, "8000 Hz is outside the engine's range");

        slow = testSignal (48000.0, 2, 100, 1, 0.5f);
        slow.channels[0][5] = std::numeric_limits<float>::quiet_NaN();
        CHECK (writeWavFloat32 (wet2.path, slow, error));
        failure ({ "--in", wet2.path, "--out", wet.path }, "NaN or infinite sample (channel 1, frame 5)");
    }
}

} // namespace

int main()
{
    testWavFormats();
    testWavChunkLayouts();
    testWavMalformed();
    testWavWrite();

    testJsonParse();
    testJsonErrors();
    testJsonWrite();
    testJsonNumbers();

    testVisitorBasics();
    testTuningIO();
    testSettingsIO();

    testBlockSequence();
    testRenderDriver();
    testRenderEngine();
    testCli();

    return testutil::finish ("test_tools");
}
