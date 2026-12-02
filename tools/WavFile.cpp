#include "WavFile.h"

#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <new>
#include <stdexcept>
#include <utility>

#include "FloatUtil.h"

namespace lufsmaxx::tools {

namespace {

constexpr int kFormatPcm = 1;
constexpr int kFormatFloat = 3;
constexpr int kFormatExtensible = 0xFFFE;

// A RIFF file cannot be larger than 4 GB plus its 8-byte header; allow for some trailing bytes.
constexpr long long kMaxFileBytes = 0x100000000LL + (1 << 20);

// Bytes 2..15 of the sub-format GUID of every "wave format tag" sub-format; bytes 0..1 hold the tag.
constexpr std::uint8_t kGuidTail[14] = { 0x00, 0x00, 0x00, 0x00, 0x10, 0x00, 0x80, 0x00, 0x00, 0xAA, 0x00, 0x38, 0x9B, 0x71 };

std::uint16_t le16 (const std::uint8_t* p) noexcept
{
    return static_cast<std::uint16_t> (p[0] | (p[1] << 8));
}

std::uint32_t le32 (const std::uint8_t* p) noexcept
{
    return static_cast<std::uint32_t> (p[0]) | (static_cast<std::uint32_t> (p[1]) << 8)
         | (static_cast<std::uint32_t> (p[2]) << 16) | (static_cast<std::uint32_t> (p[3]) << 24);
}

std::uint64_t le64 (const std::uint8_t* p) noexcept
{
    return static_cast<std::uint64_t> (le32 (p)) | (static_cast<std::uint64_t> (le32 (p + 4)) << 32);
}

bool idIs (const std::uint8_t* p, const char* id) noexcept
{
    return std::memcmp (p, id, 4) == 0;
}

/** A chunk id for messages: the four characters if printable, else hex. */
std::string showId (const std::uint8_t* p)
{
    bool printable = true;
    for (int i = 0; i < 4; ++i)
        printable = printable && p[i] >= 0x20 && p[i] < 0x7F;

    if (printable)
        return "'" + std::string (reinterpret_cast<const char*> (p), 4) + "'";

    char hex[24];
    std::snprintf (hex, sizeof (hex), "0x%02X%02X%02X%02X", static_cast<unsigned> (p[0]), static_cast<unsigned> (p[1]),
                   static_cast<unsigned> (p[2]), static_cast<unsigned> (p[3]));
    return hex;
}

std::string hexTag (int tag)
{
    char hex[16];
    std::snprintf (hex, sizeof (hex), "0x%04X", static_cast<unsigned> (tag));
    return hex;
}

float pcm16 (const std::uint8_t* p) noexcept
{
    const int v = static_cast<std::int16_t> (le16 (p));
    return static_cast<float> (v) * (1.0f / 32768.0f);
}

float pcm24 (const std::uint8_t* p) noexcept
{
    int v = p[0] | (p[1] << 8) | (p[2] << 16);
    if (v & 0x800000)
        v -= 0x1000000;
    return static_cast<float> (v) * (1.0f / 8388608.0f);
}

float pcm32 (const std::uint8_t* p) noexcept
{
    const auto v = static_cast<std::int32_t> (le32 (p));
    return static_cast<float> (static_cast<double> (v) * (1.0 / 2147483648.0));
}

float float32 (const std::uint8_t* p) noexcept
{
    const std::uint32_t bits = le32 (p);
    float v;
    std::memcpy (&v, &bits, sizeof (v));
    return v;
}

float float64 (const std::uint8_t* p) noexcept
{
    const std::uint64_t bits = le64 (p);
    double v;
    std::memcpy (&v, &bits, sizeof (v));
    return narrowToFloat (v);
}

void put16 (std::vector<std::uint8_t>& out, unsigned v)
{
    out.push_back (static_cast<std::uint8_t> (v & 0xFF));
    out.push_back (static_cast<std::uint8_t> ((v >> 8) & 0xFF));
}

void put32 (std::vector<std::uint8_t>& out, std::uint32_t v)
{
    for (int shift = 0; shift < 32; shift += 8)
        out.push_back (static_cast<std::uint8_t> ((v >> shift) & 0xFF));
}

void putId (std::vector<std::uint8_t>& out, const char* id)
{
    out.insert (out.end(), id, id + 4);
}

} // namespace

//==============================================================================
bool parseWav (const std::uint8_t* data, std::size_t size, AudioBuffer& out, std::string& error, WavFormat* format)
{
    out.channels.clear();
    error.clear();
    const auto fail = [&error] (std::string message) { error = std::move (message); return false; };

    if (data == nullptr || size < 12)
        return fail ("too short to be a WAVE file (" + std::to_string (size) + " bytes)");
    if (idIs (data, "RIFX"))
        return fail ("big-endian RIFX files are not supported");
    if (idIs (data, "RF64") || idIs (data, "BW64"))
        return fail ("RF64 files are not supported (use a RIFF/WAVE file under 4 GB)");
    if (! idIs (data, "RIFF"))
        return fail ("not a RIFF file (it starts with " + showId (data) + ")");
    if (! idIs (data + 8, "WAVE"))
        return fail ("a RIFF file, but not WAVE (its form type is " + showId (data + 8) + ")");

    // Find the first fmt and data chunks, wherever they are. The size field of the RIFF header is
    // not trusted: the walk goes by the real size of the file.
    const std::uint8_t* fmt = nullptr;
    const std::uint8_t* audio = nullptr;
    std::size_t fmtSize = 0, audioSize = 0;
    std::string walkStopped;

    std::size_t pos = 12;
    while (size - pos >= 8)
    {
        const std::uint8_t* header = data + pos;
        const std::size_t length = le32 (header + 4);
        const std::size_t available = size - pos - 8;
        const bool isFmt = fmt == nullptr && idIs (header, "fmt ");
        const bool isData = audio == nullptr && idIs (header, "data");

        if (length > available)
        {
            const std::string where = "the " + showId (header) + " chunk at byte " + std::to_string (pos) + " says "
                                    + std::to_string (length) + " bytes but only " + std::to_string (available) + " are left";
            if (isFmt || isData)
                return fail ("truncated file: " + where);
            walkStopped = where;    // an optional chunk: only matters if fmt or data never turned up
            break;
        }

        if (isFmt)  { fmt = header + 8;   fmtSize = length; }
        if (isData) { audio = header + 8; audioSize = length; }

        // Chunks are padded to an even size. A missing pad byte at the very end is tolerated.
        const std::size_t advance = length + (length & 1);
        if (advance > available)
            break;
        pos += 8 + advance;
    }

    const std::string hint = walkStopped.empty() ? std::string() : " (" + walkStopped + ")";
    if (fmt == nullptr)
        return fail ("no fmt chunk" + hint);
    if (audio == nullptr)
        return fail ("no data chunk" + hint);
    if (fmtSize < 16)
        return fail ("the fmt chunk is too short (" + std::to_string (fmtSize) + " bytes, at least 16 expected)");

    int tag = le16 (fmt);
    const int numChannels = le16 (fmt + 2);
    const std::uint32_t sampleRate = le32 (fmt + 4);
    const int blockAlign = le16 (fmt + 12);
    const int bits = le16 (fmt + 14);
    int validBits = bits;
    const bool extensible = tag == kFormatExtensible;

    if (extensible)
    {
        if (fmtSize < 40 || le16 (fmt + 16) < 22)
            return fail ("the extensible fmt chunk is too short (" + std::to_string (fmtSize) + " bytes, 40 expected)");
        if (std::memcmp (fmt + 26, kGuidTail, sizeof (kGuidTail)) != 0)
            return fail ("unsupported sub-format in the extensible header (only PCM and IEEE float are supported)");
        tag = le16 (fmt + 24);
        if (le16 (fmt + 18) != 0)
            validBits = le16 (fmt + 18);
    }

    if (tag != kFormatPcm && tag != kFormatFloat)
        return fail ("unsupported format tag " + hexTag (tag) + " (only PCM, tag 1, and IEEE float, tag 3, are supported)");
    if (numChannels < 1 || numChannels > 2)
        return fail (std::to_string (numChannels) + " channels: only mono and stereo files are supported");
    if (sampleRate == 0)
        return fail ("the sample rate in the header is 0");

    const bool isFloat = tag == kFormatFloat;
    if (isFloat && bits != 32 && bits != 64)
        return fail ("unsupported float sample size of " + std::to_string (bits) + " bits (32 and 64 are supported)");
    if (! isFloat && bits != 16 && bits != 24 && bits != 32)
        return fail ("unsupported PCM sample size of " + std::to_string (bits) + " bits (16, 24 and 32 are supported)");
    if (validBits < 1 || validBits > bits)
        return fail ("the header says " + std::to_string (validBits) + " valid bits in " + std::to_string (bits) + "-bit samples");

    const std::size_t bytesPerSample = static_cast<std::size_t> (bits / 8);
    const std::size_t frameBytes = bytesPerSample * static_cast<std::size_t> (numChannels);
    if (static_cast<std::size_t> (blockAlign) != frameBytes)
        return fail ("inconsistent header: block align is " + std::to_string (blockAlign) + " but " + std::to_string (numChannels)
                     + " channel(s) of " + std::to_string (bits) + " bits need " + std::to_string (frameBytes));

    // A partial frame at the end of the data chunk is ignored.
    const std::size_t frames = audioSize / frameBytes;

    try
    {
        out.channels.assign (static_cast<std::size_t> (numChannels), std::vector<float> (frames));
    }
    catch (const std::bad_alloc&)
    {
        out.channels.clear();
        return fail ("not enough memory for " + std::to_string (frames) + " frames");
    }

    float (*decode) (const std::uint8_t*) noexcept = nullptr;
    if (isFloat) decode = bits == 32 ? float32 : float64;
    else         decode = bits == 16 ? pcm16 : (bits == 24 ? pcm24 : pcm32);

    for (int ch = 0; ch < numChannels; ++ch)
    {
        const std::uint8_t* p = audio + static_cast<std::size_t> (ch) * bytesPerSample;
        float* dst = out.channels[static_cast<std::size_t> (ch)].data();
        for (std::size_t i = 0; i < frames; ++i, p += frameBytes)
            dst[i] = decode (p);
    }

    out.sampleRate = static_cast<double> (sampleRate);
    if (format != nullptr)
    {
        format->isFloat = isFloat;
        format->extensible = extensible;
        format->bitsPerSample = bits;
        format->validBits = validBits;
    }
    return true;
}

bool readWav (const std::string& path, AudioBuffer& out, std::string& error, WavFormat* format)
{
    out.channels.clear();

    std::ifstream file (path, std::ios::binary);
    if (! file)
    {
        error = path + ": cannot open the file for reading";
        return false;
    }

    file.seekg (0, std::ios::end);
    const std::streamoff length = file.tellg();
    file.seekg (0, std::ios::beg);
    if (! file || length < 0)
    {
        error = path + ": cannot read the file (is it a regular file?)";
        return false;
    }
    if (length > kMaxFileBytes)     // also what a directory looks like on some systems
    {
        error = path + ": too large to be a RIFF/WAVE file (" + std::to_string (length) + " bytes)";
        return false;
    }

    std::vector<std::uint8_t> bytes;
    try
    {
        bytes.resize (static_cast<std::size_t> (length));
    }
    catch (const std::bad_alloc&)
    {
        error = path + ": too large to load (" + std::to_string (length) + " bytes)";
        return false;
    }
    catch (const std::length_error&)
    {
        error = path + ": too large to load (" + std::to_string (length) + " bytes)";
        return false;
    }

    if (length > 0)
    {
        file.read (reinterpret_cast<char*> (bytes.data()), length);
        if (file.gcount() != length)
        {
            error = path + ": read error (" + std::to_string (file.gcount()) + " of " + std::to_string (length) + " bytes)";
            return false;
        }
    }

    std::string problem;
    if (! parseWav (bytes.data(), bytes.size(), out, problem, format))
    {
        error = path + ": " + problem;
        return false;
    }
    return true;
}

//==============================================================================
bool encodeWavFloat32 (const AudioBuffer& in, std::vector<std::uint8_t>& bytes, std::string& error)
{
    bytes.clear();
    error.clear();

    const int numChannels = in.numChannels();
    if (numChannels < 1 || numChannels > 2)
    {
        error = std::to_string (numChannels) + " channels: only mono and stereo can be written";
        return false;
    }

    const std::size_t frames = in.numFrames();
    for (const auto& channel : in.channels)
    {
        if (channel.size() != frames)
        {
            error = "the channels have different lengths (" + std::to_string (frames) + " and " + std::to_string (channel.size()) + " frames)";
            return false;
        }
    }

    const std::uint64_t frameBytes = 4u * static_cast<std::uint64_t> (numChannels);
    if (! (in.sampleRate >= 1.0 && in.sampleRate <= 4294967295.0 / static_cast<double> (frameBytes))
        || std::floor (in.sampleRate) != in.sampleRate)
    {
        error = "the sample rate must be a whole number of Hz";
        return false;
    }

    const std::uint64_t headerBytes = 12 + (8 + 16) + (8 + 4) + 8;
    const std::uint64_t dataBytes = static_cast<std::uint64_t> (frames) * frameBytes;
    if (dataBytes > 0xFFFFFFFFull - headerBytes)
    {
        error = "too long for a WAVE file (" + std::to_string (frames) + " frames go over the 4 GB limit)";
        return false;
    }

    const auto sampleRate = static_cast<std::uint32_t> (in.sampleRate);
    bytes.reserve (static_cast<std::size_t> (headerBytes + dataBytes));

    putId (bytes, "RIFF");
    put32 (bytes, static_cast<std::uint32_t> (headerBytes - 8 + dataBytes));
    putId (bytes, "WAVE");

    putId (bytes, "fmt ");
    put32 (bytes, 16);
    put16 (bytes, static_cast<unsigned> (kFormatFloat));
    put16 (bytes, static_cast<unsigned> (numChannels));
    put32 (bytes, sampleRate);
    put32 (bytes, sampleRate * static_cast<std::uint32_t> (frameBytes));
    put16 (bytes, static_cast<unsigned> (frameBytes));
    put16 (bytes, 32);

    putId (bytes, "fact");      // expected next to any non-PCM format: the number of frames
    put32 (bytes, 4);
    put32 (bytes, static_cast<std::uint32_t> (frames));

    putId (bytes, "data");
    put32 (bytes, static_cast<std::uint32_t> (dataBytes));
    for (std::size_t i = 0; i < frames; ++i)
    {
        for (const auto& channel : in.channels)
        {
            std::uint32_t bits;
            std::memcpy (&bits, &channel[i], sizeof (bits));
            put32 (bytes, bits);
        }
    }
    return true;
}

bool writeWavFloat32 (const std::string& path, const AudioBuffer& in, std::string& error)
{
    std::vector<std::uint8_t> bytes;
    std::string problem;
    if (! encodeWavFloat32 (in, bytes, problem))
    {
        error = path + ": " + problem;
        return false;
    }

    std::ofstream file (path, std::ios::binary | std::ios::trunc);
    if (! file)
    {
        error = path + ": cannot open the file for writing";
        return false;
    }

    file.write (reinterpret_cast<const char*> (bytes.data()), static_cast<std::streamsize> (bytes.size()));
    file.flush();
    if (! file)
    {
        error = path + ": write error (disk full?)";
        return false;
    }
    return true;
}

} // namespace lufsmaxx::tools
