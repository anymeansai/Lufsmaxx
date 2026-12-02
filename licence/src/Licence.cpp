// Licence keys, licence text, base64/hex and the Ed25519 check for licences signed by the
// AnyMeans Audio store. The formats are the store's; see Licence.h.
//
// The functions that decide (verifySignature, check) work on fixed-size buffers and views of the
// caller's text, so they cannot run out of memory. The functions that return strings or vectors
// catch a failed allocation and report it as "not valid".

#include "lufsmaxx/Licence.h"

#include "monocypher-ed25519.h"

#include <cstddef>

namespace lufsmaxx::licence {

namespace {

// --- The store's format ------------------------------------------------------------------------
constexpr std::size_t kKeyLength = 20;
constexpr std::size_t kKeyGroupLength = 5;          // display form: groups of five separated by dashes
constexpr std::string_view kVersion = "AMLIC1";
constexpr char kFieldSeparator = '|';
constexpr std::size_t kNumFields = 5;
constexpr std::size_t kSignatureLength = 64;        // bytes in an Ed25519 signature
constexpr std::string_view kStorePublicKeyHex = "7acdbd078095b8d36a9c91dfaa2166c820fbb382bc71d8659bfd1153231e2307";

// --- Characters --------------------------------------------------------------------------------
// Plain ASCII ranges, so nothing depends on the locale the host has set.

constexpr bool isUpper (char c) noexcept { return c >= 'A' && c <= 'Z'; }
constexpr bool isLower (char c) noexcept { return c >= 'a' && c <= 'z'; }
constexpr bool isDigit (char c) noexcept { return c >= '0' && c <= '9'; }

/** Value of a hexadecimal digit, or -1. */
constexpr int hexValue (char c) noexcept
{
    if (isDigit (c)) return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

/** Value of a character of the standard base64 alphabet, or -1. */
constexpr int base64Value (char c) noexcept
{
    if (isUpper (c)) return c - 'A';
    if (isLower (c)) return c - 'a' + 26;
    if (isDigit (c)) return c - '0' + 52;
    if (c == '+') return 62;
    if (c == '/') return 63;
    return -1;
}

// --- Hex ---------------------------------------------------------------------------------------

/** Decodes hex into out, which must have room for hex.size() / 2 bytes. False if hex is not valid. */
constexpr bool decodeHex (std::string_view hex, std::uint8_t* out) noexcept
{
    if (hex.size() % 2 != 0)
        return false;

    for (std::size_t i = 0; i < hex.size(); i += 2)
    {
        const int high = hexValue (hex[i]);
        const int low = hexValue (hex[i + 1]);
        if (high < 0 || low < 0)
            return false;
        out[i / 2] = static_cast<std::uint8_t> (high * 16 + low);
    }
    return true;
}

// The key is written above exactly as the store publishes it and converted when this file is
// compiled. It can therefore never be left zeroed by a start-up step that failed, which matters:
// an all-zero key is one of the small-order keys that verifySignature() has to refuse.
struct ParsedKey
{
    PublicKey key {};
    bool valid = false;
};

constexpr ParsedKey parseKey (std::string_view hex) noexcept
{
    ParsedKey parsed;
    parsed.valid = hex.size() == 2 * parsed.key.size() && decodeHex (hex, parsed.key.data());
    return parsed;
}

constexpr ParsedKey kStorePublicKey = parseKey (kStorePublicKeyHex);
static_assert (kStorePublicKey.valid, "the store's public key must be 64 hexadecimal digits");

// --- Base64 ------------------------------------------------------------------------------------

/** The characters of a base64 text that carry data, once the text's overall shape has been checked. */
struct Base64Shape
{
    std::string_view data;          // the text without its padding
    std::size_t numBytes = 0;       // what data decodes to
    bool valid = false;
};

Base64Shape base64Shape (std::string_view text) noexcept
{
    Base64Shape shape;

    // At most two '=' can end the text. A third one is left in place and fails as a character.
    std::size_t padding = 0;
    while (padding < 2 && padding < text.size() && text[text.size() - 1 - padding] == '=')
        ++padding;

    // Padding is all or nothing: if there is any, it fills the last group of four.
    if (padding != 0 && text.size() % 4 != 0)
        return shape;

    shape.data = text.substr (0, text.size() - padding);

    // One character on its own holds six bits: not a whole byte.
    const std::size_t tail = shape.data.size() % 4;
    if (tail == 1)
        return shape;

    shape.numBytes = shape.data.size() / 4 * 3 + (tail == 0 ? 0 : tail - 1);
    shape.valid = true;
    return shape;
}

/** Decodes shape.data into out, which must have room for shape.numBytes. False if a character is
    not in the alphabet or the last character has bits set that belong to no byte. */
bool decodeBase64 (const Base64Shape& shape, std::uint8_t* out) noexcept
{
    const std::string_view data = shape.data;
    std::uint32_t bits = 0;         // sextets collected for the group being read
    std::size_t numSextets = 0;
    std::size_t written = 0;

    for (const char c : data)
    {
        const int value = base64Value (c);
        if (value < 0)
            return false;

        bits = (bits << 6) | static_cast<std::uint32_t> (value);
        if (++numSextets == 4)
        {
            out[written++] = static_cast<std::uint8_t> ((bits >> 16) & 0xff);
            out[written++] = static_cast<std::uint8_t> ((bits >> 8) & 0xff);
            out[written++] = static_cast<std::uint8_t> (bits & 0xff);
            bits = 0;
            numSextets = 0;
        }
    }

    if (numSextets == 2)            // 12 bits: one byte, then four bits that must be zero
    {
        if ((bits & 0xf) != 0)
            return false;
        out[written++] = static_cast<std::uint8_t> ((bits >> 4) & 0xff);
    }
    else if (numSextets == 3)       // 18 bits: two bytes, then two bits that must be zero
    {
        if ((bits & 0x3) != 0)
            return false;
        out[written++] = static_cast<std::uint8_t> ((bits >> 10) & 0xff);
        out[written++] = static_cast<std::uint8_t> ((bits >> 2) & 0xff);
    }

    return written == shape.numBytes;
}

// --- Licence keys ------------------------------------------------------------------------------

using KeyChars = std::array<char, kKeyLength>;

bool normaliseKeyInto (std::string_view text, KeyChars& key) noexcept
{
    std::size_t length = 0;

    for (char c : text)
    {
        if (c == '-' || c == ' ')
            continue;

        if (isLower (c))
            c = static_cast<char> (c - 'a' + 'A');
        else if (! isUpper (c) && ! isDigit (c))
            return false;

        if (length == key.size())
            return false;
        key[length++] = c;
    }

    return length == key.size();
}

std::string_view viewOf (const KeyChars& key) noexcept { return { key.data(), key.size() }; }

// --- Licence text ------------------------------------------------------------------------------

/** The fields of a licence text as views into that text. */
struct Fields
{
    std::string_view version, productId, key, machineId, signedAt;
};

bool splitLicence (std::string_view text, Fields& fields) noexcept
{
    std::array<std::string_view, kNumFields> parts;
    std::size_t numParts = 0;
    std::size_t start = 0;

    for (;;)
    {
        const std::size_t end = text.find (kFieldSeparator, start);
        const std::string_view part = text.substr (start, end == std::string_view::npos ? end : end - start);

        if (numParts == parts.size() || part.empty())
            return false;
        parts[numParts++] = part;

        if (end == std::string_view::npos)
            break;
        start = end + 1;
    }

    if (numParts != parts.size() || parts[0] != kVersion)
        return false;

    fields = { parts[0], parts[1], parts[2], parts[3], parts[4] };
    return true;
}

// --- Signature ---------------------------------------------------------------------------------

/** The bytes of a text for Monocypher, which must not be handed a null pointer. */
const std::uint8_t* bytesOf (std::string_view text) noexcept
{
    static constexpr std::uint8_t kNoBytes[1] = { 0 };
    return text.data() != nullptr ? reinterpret_cast<const std::uint8_t*> (text.data()) : kNoBytes;
}

/** True for a public key that is one of the eight points of small order on the curve.
    Multiplying such a key by anything stays inside those eight points, so the verification
    equation loses the term that ties a signature to the message: the "signature" made of the
    neutral point and a zero scalar then passes for every message. A real key never passes it
    (that would take a hash that is zero modulo the group order), so that is the test. */
bool hasSmallOrder (const PublicKey& key) noexcept
{
    static constexpr std::array<std::uint8_t, kSignatureLength> kNeutralSignature { 1 };    // R = neutral point, S = 0
    return crypto_ed25519_check (kNeutralSignature.data(), key.data(), bytesOf ({}), 0) == 0;
}

} // namespace

// === Licence keys ==================================================================================

std::optional<std::string> normaliseKey (std::string_view text) noexcept
{
    KeyChars key {};
    if (! normaliseKeyInto (text, key))
        return std::nullopt;

    try
    {
        return std::string (viewOf (key));
    }
    catch (...)
    {
        return std::nullopt;
    }
}

std::string formatKey (std::string_view key20) noexcept
{
    try
    {
        KeyChars key {};
        if (! normaliseKeyInto (key20, key))
            return std::string (key20);

        std::string formatted;
        formatted.reserve (kKeyLength + kKeyLength / kKeyGroupLength - 1);
        for (std::size_t i = 0; i < key.size(); ++i)
        {
            if (i != 0 && i % kKeyGroupLength == 0)
                formatted += '-';
            formatted += key[i];
        }
        return formatted;
    }
    catch (...)
    {
        return {};
    }
}

// === Licence text ==================================================================================

std::optional<Licence> parseLicence (std::string_view text) noexcept
{
    Fields fields;
    if (! splitLicence (text, fields))
        return std::nullopt;

    try
    {
        return Licence { std::string (fields.version),
                         std::string (fields.productId),
                         std::string (fields.key),
                         std::string (fields.machineId),
                         std::string (fields.signedAt) };
    }
    catch (...)
    {
        return std::nullopt;
    }
}

// === Encodings =====================================================================================

std::optional<std::vector<std::uint8_t>> base64Decode (std::string_view text) noexcept
{
    const Base64Shape shape = base64Shape (text);
    if (! shape.valid)
        return std::nullopt;

    try
    {
        std::vector<std::uint8_t> bytes (shape.numBytes);
        if (! decodeBase64 (shape, bytes.data()))
            return std::nullopt;
        return bytes;
    }
    catch (...)
    {
        return std::nullopt;
    }
}

std::optional<std::vector<std::uint8_t>> hexDecode (std::string_view text) noexcept
{
    if (text.size() % 2 != 0)
        return std::nullopt;

    try
    {
        std::vector<std::uint8_t> bytes (text.size() / 2);
        if (! decodeHex (text, bytes.data()))
            return std::nullopt;
        return bytes;
    }
    catch (...)
    {
        return std::nullopt;
    }
}

// === Signature =====================================================================================

const PublicKey& storePublicKey() noexcept
{
    return kStorePublicKey.key;
}

bool verifySignature (std::string_view licenceText, std::string_view signatureBase64, const PublicKey& key) noexcept
{
    // The length is checked before anything is decoded, so text of any size costs nothing here.
    const Base64Shape shape = base64Shape (signatureBase64);
    std::array<std::uint8_t, kSignatureLength> signature {};
    if (! shape.valid || shape.numBytes != signature.size() || ! decodeBase64 (shape, signature.data()))
        return false;

    if (hasSmallOrder (key))
        return false;

    return crypto_ed25519_check (signature.data(), key.data(), bytesOf (licenceText), licenceText.size()) == 0;
}

// === Activation check ==============================================================================

Status check (std::string_view licenceText,
              std::string_view signatureBase64,
              std::string_view expectedProductId,
              std::string_view enteredKey,
              std::string_view thisMachineId,
              const PublicKey& key) noexcept
{
    // Nothing in the text is looked at until the signature over all of it has verified.
    if (! verifySignature (licenceText, signatureBase64, key))
        return Status::BadSignature;

    Fields fields;
    if (! splitLicence (licenceText, fields))
        return Status::BadFormat;

    // No field of a parsed licence is empty, so an empty ID on our side cannot match.
    if (fields.productId != expectedProductId)
        return Status::WrongProduct;

    KeyChars entered {};
    if (! normaliseKeyInto (enteredKey, entered) || fields.key != viewOf (entered))
        return Status::WrongKey;

    if (fields.machineId != thisMachineId)
        return Status::WrongMachine;

    return Status::Valid;
}

const char* describe (Status status) noexcept
{
    switch (status)
    {
        case Status::Valid:         return "The licence is valid.";
        case Status::BadFormat:     return "The licence is not in the expected format.";
        case Status::BadSignature:  return "The licence signature is not valid.";
        case Status::WrongProduct:  return "The licence is for a different product.";
        case Status::WrongKey:      return "The licence is for a different licence key.";
        case Status::WrongMachine:  return "The licence is for a different computer.";
    }
    return "The licence could not be checked.";
}

} // namespace lufsmaxx::licence
