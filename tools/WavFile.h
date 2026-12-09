#pragma once
// RIFF/WAVE reading and writing for the offline tools.
//
// Reads PCM 16/24/32-bit and IEEE float 32/64-bit, with plain or WAVE_FORMAT_EXTENSIBLE headers,
// chunks in any order, mono or stereo, into planar float buffers. Writes 32-bit float.
// Bad input gives `false` and a message; nothing here throws on file contents.

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace lufsmaxx::tools {

/** Planar float audio. Every channel has the same length. */
struct AudioBuffer
{
    double sampleRate = 48000.0;
    std::vector<std::vector<float>> channels;

    int numChannels() const noexcept            { return static_cast<int> (channels.size()); }
    std::size_t numFrames() const noexcept      { return channels.empty() ? 0 : channels.front().size(); }
};

/** What the header of a file said. The samples themselves are always converted to float:
    PCM is scaled by 1 / 2^(bits - 1), so integer full scale maps to -1 .. just under +1. */
struct WavFormat
{
    bool isFloat = false;       ///< IEEE float, otherwise integer PCM
    bool extensible = false;    ///< the header was WAVE_FORMAT_EXTENSIBLE
    int bitsPerSample = 0;      ///< size of one stored sample: 16, 24, 32 or 64
    int validBits = 0;          ///< meaningful bits (differs from bitsPerSample only in extensible files)
};

/** Decodes a complete WAVE file held in memory. */
bool parseWav (const std::uint8_t* data, std::size_t size, AudioBuffer& out, std::string& error,
               WavFormat* format = nullptr);

/** Reads a WAVE file. `error` starts with the path. */
bool readWav (const std::string& path, AudioBuffer& out, std::string& error, WavFormat* format = nullptr);

/** Encodes as 32-bit float WAVE (1 or 2 channels, whole-number sample rate, under 4 GB). */
bool encodeWavFloat32 (const AudioBuffer& in, std::vector<std::uint8_t>& bytes, std::string& error);

/** Writes a 32-bit float WAVE file. `error` starts with the path. */
bool writeWavFloat32 (const std::string& path, const AudioBuffer& in, std::string& error);

} // namespace lufsmaxx::tools
