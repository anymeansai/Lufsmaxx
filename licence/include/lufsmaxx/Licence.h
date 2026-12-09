#pragma once

// Reads and verifies the signed licences issued by the AnyMeans Audio store.
//
// The store sells licence keys of 20 characters (A-Z, 0-9), shown as XXXXX-XXXXX-XXXXX-XXXXX.
// Activating a key on a computer returns a signed licence in two parts:
//
//   licence text   AMLIC1|<productId>|<KEY>|<machineId>|<ISO 8601 signing time>
//                  KEY is the 20 characters in upper case without dashes.
//   signature      base64 of the Ed25519 signature (RFC 8032) over the UTF-8 bytes of the text.
//
// A plug-in counts as activated only when check() returns Status::Valid.
//
// Nothing here depends on JUCE, touches the network or the disk, or lets an exception escape.
// Text is handled as bytes with an explicit length: a NUL character is a character like any other
// and never ends a string early.

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace lufsmaxx::licence {

// --- Licence keys ------------------------------------------------------------------------------

/** Turns a key as a user types or pastes it into the 20-character upper-case form the store signs.
    Dashes and spaces are skipped wherever they are and lower case is accepted. Returns nullopt if
    what is left is not exactly 20 characters or contains anything other than A-Z and 0-9 (tabs,
    line breaks and NUL included). */
std::optional<std::string> normaliseKey (std::string_view text) noexcept;

/** The display form "XXXXX-XXXXX-XXXXX-XXXXX" of a key. The key is normalised first, so text in any
    form normaliseKey() accepts comes out the same way. Text that is not a key is returned unchanged. */
std::string formatKey (std::string_view key20) noexcept;

// --- Licence text ------------------------------------------------------------------------------

struct Licence
{
    std::string version;        ///< always "AMLIC1"
    std::string productId;
    std::string key;            ///< as signed by the store: 20 characters, upper case, no dashes
    std::string machineId;
    std::string signedAt;       ///< ISO 8601 signing time, not interpreted here
};

/** Splits a licence text into its fields. The text must have exactly five fields separated by '|',
    the first must be "AMLIC1" and none may be empty. The other fields are copied byte for byte and
    not interpreted.
    This only reads the text. It says nothing about whether the store signed it: use check(). */
std::optional<Licence> parseLicence (std::string_view text) noexcept;

// --- Encodings ---------------------------------------------------------------------------------

/** Decodes standard base64 (RFC 4648 alphabet A-Z a-z 0-9 + /). The padding may be complete or
    left out entirely. Everything else is rejected: other characters (white space and the URL-safe
    '-' and '_' included), partial or misplaced padding, an impossible length, and a last character
    with stray bits set, so no two different texts decode to the same bytes apart from the padding.
    Empty text decodes to no bytes. */
std::optional<std::vector<std::uint8_t>> base64Decode (std::string_view text) noexcept;

/** Decodes hexadecimal, two digits per byte, upper or lower case. Rejects an odd number of digits
    and any other character (white space and a "0x" prefix included). Empty text decodes to no bytes. */
std::optional<std::vector<std::uint8_t>> hexDecode (std::string_view text) noexcept;

// --- Signature ---------------------------------------------------------------------------------

/** A raw Ed25519 public key. */
using PublicKey = std::array<std::uint8_t, 32>;

/** The store's public key, built into the library. */
const PublicKey& storePublicKey() noexcept;

/** True if signatureBase64 is the Ed25519 signature of exactly the bytes of licenceText under key.
    False for anything else, including a signature that is not base64 or not 64 bytes long.
    Also false for every signature under a public key of small order (an all-zero key is one):
    Ed25519 accepts one fixed signature for every message under such a key. */
bool verifySignature (std::string_view licenceText, std::string_view signatureBase64, const PublicKey& key) noexcept;

// --- Activation check --------------------------------------------------------------------------

enum class Status
{
    Valid,          ///< signed by the store for this product, this key and this computer
    BadFormat,      ///< correctly signed, but the text is not an AMLIC1 licence
    BadSignature,   ///< the signature is not the store's signature of this text
    WrongProduct,
    WrongKey,
    WrongMachine
};

/** Decides whether a stored licence activates this plug-in on this computer.

    The signature is verified first, over the whole text. Until it has verified nothing in the text
    is looked at, so a licence that is both malformed and unsigned is reported as BadSignature.
    After that the checks run in this order and the first failure is returned: format, product,
    key, machine.

    enteredKey is the key as the user entered it, in any form normaliseKey() accepts; one it does
    not accept gives WrongKey. Product and machine IDs are compared byte for byte, and an empty
    expectedProductId or thisMachineId never matches.

    Does not allocate. */
Status check (std::string_view licenceText,
              std::string_view signatureBase64,
              std::string_view expectedProductId,
              std::string_view enteredKey,
              std::string_view thisMachineId,
              const PublicKey& key = storePublicKey()) noexcept;

/** A short plain-English reason for a status. Never null; the text lives as long as the program. */
const char* describe (Status status) noexcept;

} // namespace lufsmaxx::licence
