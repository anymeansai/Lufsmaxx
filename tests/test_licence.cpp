// Tests for the licence library (licence/): licence keys, AMLIC1 licence text, base64 and hex,
// the Ed25519 signature check and the activation decision.
//
// The store's secret key is not available here, so every signed licence in this file is signed
// with a key pair made on the spot with Monocypher and checked against that pair's public key.
// What ties the library to the real store is tested separately: the built-in public key is the
// published one, a licence signed with any other key is rejected against it, and the verification
// call reproduces the published RFC 8032 test vectors.

#include "TestUtil.h"
#include "lufsmaxx/Licence.h"

#include "monocypher-ed25519.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <initializer_list>
#include <optional>
#include <random>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

using namespace lufsmaxx::licence;
using namespace std::string_view_literals;      // "..."sv keeps a NUL inside the text

namespace {

// --- The API is the one the plug-in is written against -------------------------------------------

static_assert (std::is_same_v<PublicKey, std::array<std::uint8_t, 32>>);
static_assert (std::is_same_v<decltype (normaliseKey ({})), std::optional<std::string>>);
static_assert (std::is_same_v<decltype (formatKey ({})), std::string>);
static_assert (std::is_same_v<decltype (parseLicence ({})), std::optional<Licence>>);
static_assert (std::is_same_v<decltype (base64Decode ({})), std::optional<std::vector<std::uint8_t>>>);
static_assert (std::is_same_v<decltype (hexDecode ({})), std::optional<std::vector<std::uint8_t>>>);
static_assert (std::is_same_v<decltype (storePublicKey()), const PublicKey&>);
static_assert (std::is_same_v<decltype (verifySignature ({}, {}, std::declval<const PublicKey&>())), bool>);
static_assert (std::is_same_v<decltype (check ({}, {}, {}, {}, {})), Status>);
static_assert (std::is_same_v<decltype (describe (Status::Valid)), const char*>);

// No exception escapes: every function is noexcept, so one that got out would end the program.
static_assert (noexcept (normaliseKey ({})) && noexcept (formatKey ({})) && noexcept (parseLicence ({}))
               && noexcept (base64Decode ({})) && noexcept (hexDecode ({})) && noexcept (storePublicKey())
               && noexcept (verifySignature ({}, {}, std::declval<const PublicKey&>()))
               && noexcept (check ({}, {}, {}, {}, {})) && noexcept (describe (Status::Valid)));

// --- Helpers -------------------------------------------------------------------------------------

using Bytes = std::vector<std::uint8_t>;
using Signature = std::array<std::uint8_t, 64>;

/** CHECK for a Status that says in words what came back. */
#define CHECK_STATUS(expr, expected) \
    do { const Status got_ = (expr); const Status want_ = (expected); \
         CHECK_MSG (got_ == want_, "got \"%s\", expected \"%s\"", describe (got_), describe (want_)); } while (false)

/** Text for a failure message: unprintable bytes as \xNN, long text cut short. */
std::string shown (std::string_view text)
{
    static constexpr char digits[] = "0123456789abcdef";
    std::string out;
    for (std::size_t i = 0; i < text.size() && i < 80; ++i)
    {
        const auto c = static_cast<unsigned char> (text[i]);
        if (c >= 0x20 && c < 0x7f && c != '\\')
        {
            out += static_cast<char> (c);
        }
        else
        {
            out += "\\x";
            out += digits[c >> 4];
            out += digits[c & 15];
        }
    }
    if (text.size() > 80)
        out += "...";
    return out;
}

/** The bytes of a text for Monocypher: never a null pointer, even for no text at all. */
const std::uint8_t* bytePtr (std::string_view text)
{
    static const std::uint8_t none = 0;
    return text.empty() ? &none : reinterpret_cast<const std::uint8_t*> (text.data());
}

Bytes bytesOfText (std::string_view text)
{
    Bytes out;
    for (const char c : text)
        out.push_back (static_cast<std::uint8_t> (c));
    return out;
}

std::string textOfBytes (const Bytes& bytes)
{
    std::string out;
    for (const std::uint8_t b : bytes)
        out += static_cast<char> (b);
    return out;
}

// Hex and base64 written a second time here, so that the expected values in this file do not come
// from the functions under test.
Bytes unhex (std::string_view hex)
{
    const auto digit = [] (char c) { return c <= '9' ? c - '0' : (c | 0x20) - 'a' + 10; };
    Bytes out;
    for (std::size_t i = 0; i + 1 < hex.size(); i += 2)
        out.push_back (static_cast<std::uint8_t> (digit (hex[i]) * 16 + digit (hex[i + 1])));
    return out;
}

template <std::size_t N>
std::array<std::uint8_t, N> arrayFromHex (std::string_view hex)
{
    std::array<std::uint8_t, N> out {};
    const Bytes bytes = unhex (hex);
    CHECK (hex.size() == 2 * N && bytes.size() == N);
    std::copy_n (bytes.begin(), std::min (bytes.size(), N), out.begin());
    return out;
}

std::string hexOf (const std::uint8_t* data, std::size_t size, bool upperCase = false)
{
    const char* const digits = upperCase ? "0123456789ABCDEF" : "0123456789abcdef";
    std::string out;
    for (std::size_t i = 0; i < size; ++i)
    {
        out += digits[data[i] >> 4];
        out += digits[data[i] & 15];
    }
    return out;
}

constexpr std::string_view kBase64Alphabet = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

std::string base64 (const std::uint8_t* data, std::size_t size, bool padded = true)
{
    std::string out;
    for (std::size_t i = 0; i < size; i += 3)
    {
        const std::size_t n = std::min<std::size_t> (3, size - i);
        std::uint32_t group = 0;
        for (std::size_t j = 0; j < 3; ++j)
            group = (group << 8) | (j < n ? data[i + j] : 0u);

        out += kBase64Alphabet[(group >> 18) & 63];
        out += kBase64Alphabet[(group >> 12) & 63];
        if (n > 1)       out += kBase64Alphabet[(group >> 6) & 63];
        else if (padded) out += '=';
        if (n > 2)       out += kBase64Alphabet[group & 63];
        else if (padded) out += '=';
    }
    return out;
}

template <typename Container>
std::string base64Of (const Container& bytes, bool padded = true) { return base64 (bytes.data(), bytes.size(), padded); }

bool decodesTo (const std::optional<Bytes>& decoded, const Bytes& expected)
{
    return decoded.has_value() && *decoded == expected;
}

/** Calls fn with every text of up to maxLength characters taken from symbols. */
template <typename Fn>
void forEachText (std::string_view symbols, std::size_t maxLength, Fn&& fn)
{
    for (std::size_t length = 0; length <= maxLength; ++length)
    {
        std::vector<std::size_t> digits (length, 0);
        std::string text (length, symbols[0]);

        for (;;)
        {
            fn (std::string_view (text));

            std::size_t i = 0;
            for (; i < length; ++i)
            {
                if (++digits[i] < symbols.size())
                {
                    text[i] = symbols[digits[i]];
                    break;
                }
                digits[i] = 0;
                text[i] = symbols[0];
            }
            if (i == length)
                break;
        }
    }
}

// --- Key pairs and signed licences ---------------------------------------------------------------

struct KeyPair
{
    std::array<std::uint8_t, 64> secret {};
    PublicKey pub {};
};

KeyPair keyPairFromSeed (std::array<std::uint8_t, 32> seed)      // by value: Monocypher wipes the seed
{
    KeyPair pair;
    crypto_ed25519_key_pair (pair.secret.data(), pair.pub.data(), seed.data());
    return pair;
}

/** A key pair that is the same on every run. Different numbers give different pairs. */
KeyPair testKeyPair (unsigned number)
{
    std::array<std::uint8_t, 32> seed {};
    for (std::size_t i = 0; i < seed.size(); ++i)
        seed[i] = static_cast<std::uint8_t> ((number * 31u + static_cast<unsigned> (i) * 7u + 1u) & 0xffu);
    return keyPairFromSeed (seed);
}

Signature signRaw (const KeyPair& pair, std::string_view text)
{
    Signature signature {};
    crypto_ed25519_sign (signature.data(), pair.secret.data(), bytePtr (text), text.size());
    return signature;
}

/** The signature as the store sends it: base64 with padding. */
std::string sign (const KeyPair& pair, std::string_view text) { return base64Of (signRaw (pair, text)); }

std::string join (std::initializer_list<std::string_view> fields)
{
    std::string text;
    bool first = true;
    for (const std::string_view field : fields)
    {
        if (! first)
            text += '|';
        text += field;
        first = false;
    }
    return text;
}

constexpr std::string_view kProduct      = "prod_VjZgSzuV1MR3rN";
constexpr std::string_view kOtherProduct = "prod_AnotherPlugin01";
constexpr std::string_view kKey          = "K7M2Q9XT4HB6RWPA3ZNC";
constexpr std::string_view kKeyShown     = "K7M2Q-9XT4H-B6RWP-A3ZNC";
constexpr std::string_view kOtherKey     = "K7M2Q9XT4HB6RWPA3ZND";
constexpr std::string_view kMachine      = "9f86d081884c7d659a2feaa0c55ad015a3bf4f1b2b0b822cd15d6c15b0f00a08";
constexpr std::string_view kOtherMachine = "9f86d081884c7d659a2feaa0c55ad015a3bf4f1b2b0b822cd15d6c15b0f00a09";
constexpr std::string_view kSignedAt     = "2026-12-02T13:39:00.000Z";
static_assert (kKey.size() == 20 && kMachine.size() == 64);

/** A licence as the store issues it, and the key pair standing in for the store's. */
struct Issued
{
    KeyPair store = testKeyPair (1);
    std::string text = join ({ "AMLIC1", kProduct, kKey, kMachine, kSignedAt });
    std::string signature = sign (store, text);

    /** The activation check this plug-in on this computer would make with the given licence. */
    Status status (std::string_view licenceText, std::string_view signatureBase64) const
    {
        return check (licenceText, signatureBase64, kProduct, kKeyShown, kMachine, store.pub);
    }

    /** The same for a text the "store" really signed. */
    Status statusOfSigned (std::string_view licenceText) const { return status (licenceText, sign (store, licenceText)); }
};

// =================================================================================================
// Licence keys
// =================================================================================================

bool keyIs (std::string_view typed, std::string_view expected)
{
    const auto key = normaliseKey (typed);
    return key.has_value() && *key == expected;
}

bool notAKey (std::string_view typed) { return ! normaliseKey (typed).has_value(); }

void testNormaliseKey()
{
    // The forms a user types or pastes.
    CHECK (keyIs ("K7M2Q9XT4HB6RWPA3ZNC", kKey));
    CHECK (keyIs ("K7M2Q-9XT4H-B6RWP-A3ZNC", kKey));
    CHECK (keyIs ("k7m2q-9xt4h-b6rwp-a3znc", kKey));
    CHECK (keyIs ("k7m2q9xt4hb6rwpa3znc", kKey));
    CHECK (keyIs ("K7m2Q-9xT4h-b6RWP-a3ZnC", kKey));
    CHECK (keyIs ("K7M2Q 9XT4H B6RWP A3ZNC", kKey));
    CHECK (keyIs ("  K7M2Q-9XT4H-B6RWP-A3ZNC  ", kKey));
    CHECK (keyIs ("K7M2Q - 9XT4H - B6RWP - A3ZNC", kKey));
    CHECK (keyIs ("K7M2-Q9XT-4HB6-RWPA-3ZNC", kKey));               // dashes are skipped wherever they are
    CHECK (keyIs ("K-7-M-2-Q-9-X-T-4-H-B-6-R-W-P-A-3-Z-N-C", kKey));
    CHECK (keyIs ("--K7M2Q9XT4HB6RWPA3ZNC--", kKey));
    CHECK (keyIs ("ABCDEFGHIJKLMNOPQRST", "ABCDEFGHIJKLMNOPQRST"));
    CHECK (keyIs ("uvwxyz0123456789abcd", "UVWXYZ0123456789ABCD"));
    CHECK (keyIs ("00000-00000-00000-00000", "00000000000000000000"));

    // Normalising a normalised key changes nothing.
    CHECK (keyIs (normaliseKey ("k7m2q-9xt4h-b6rwp-a3znc").value_or (""), kKey));

    // Wrong length.
    CHECK (notAKey (""));
    CHECK (notAKey (std::string_view()));
    CHECK (notAKey ("-"));
    CHECK (notAKey ("-----"));
    CHECK (notAKey ("     "));
    CHECK (notAKey ("K"));
    CHECK (notAKey ("K7M2Q9XT4HB6RWPA3ZN"));                        // 19
    CHECK (notAKey ("K7M2Q-9XT4H-B6RWP-A3ZN"));
    CHECK (notAKey ("K7M2Q9XT4HB6RWPA3ZNCX"));                      // 21
    CHECK (notAKey ("K7M2Q-9XT4H-B6RWP-A3ZNC-X"));
    CHECK (notAKey ("K7M2Q-9XT4H-B6RWP"));                          // three groups
    CHECK (notAKey ("K7M2Q-9XT4H-B6RWP-A3ZNC-K7M2Q"));              // five groups
    CHECK (notAKey ("K7M2Q9XT4HB6RWPA3ZNCK7M2Q9XT4HB6RWPA3ZNC"));   // the key twice

    // Other characters.
    CHECK (notAKey ("K7M2Q_9XT4H_B6RWP_A3ZNC"));
    CHECK (notAKey ("K7M2Q.9XT4H.B6RWP.A3ZNC"));
    CHECK (notAKey ("K7M2Q/9XT4H/B6RWP/A3ZNC"));
    CHECK (notAKey ("K7M2Q9XT4HB6RWPA3ZN!"));
    CHECK (notAKey ("K7M2Q9XT4HB6RWPA3ZN|"));
    CHECK (notAKey ("K7M2Q9XT4HB6RWPA3ZN="));
    CHECK (notAKey ("K7M2Q-9XT4H-B6RWP-A3ZNC\n"));
    CHECK (notAKey ("K7M2Q-9XT4H-B6RWP-A3ZNC\r\n"));
    CHECK (notAKey ("\tK7M2Q-9XT4H-B6RWP-A3ZNC"));
    CHECK (notAKey ("K7M2Q\t9XT4H\tB6RWP\tA3ZNC"));
    CHECK (notAKey ("K7M2Q\xe2\x80\x93" "9XT4H-B6RWP-A3ZNC"));      // an en dash, as a mail program may insert
    CHECK (notAKey ("K7M2Q\xc2\xa0" "9XT4H B6RWP A3ZNC"));          // a no-break space
    CHECK (notAKey ("\xc3\x89" "7M2Q9XT4HB6RWPA3ZNC"));             // E with an acute accent
    CHECK (notAKey ("AMLIC1|prod|K7M2Q9XT4HB6RWPA3ZNC|m|t"));

    // Every byte value in the last place: only A-Z, a-z and 0-9 make a key. A dash or space there
    // is skipped and leaves 19 characters.
    for (int b = 0; b < 256; ++b)
    {
        const char c = static_cast<char> (b);
        const bool upper = c >= 'A' && c <= 'Z', lower = c >= 'a' && c <= 'z', digit = c >= '0' && c <= '9';
        const std::string typed = std::string (19, 'A') + c;
        const auto key = normaliseKey (typed);

        if (upper || lower || digit)
        {
            const char expected = lower ? static_cast<char> (c - 'a' + 'A') : c;
            CHECK_MSG (key.has_value() && *key == std::string (19, 'A') + expected, "byte %d", b);
        }
        else
        {
            CHECK_MSG (! key.has_value(), "byte %d", b);
        }
    }

    // Every byte value put into a complete key, at every place: fine for a dash or a space only.
    for (std::size_t at = 0; at <= kKey.size(); ++at)
    {
        for (int b = 0; b < 256; ++b)
        {
            std::string typed (kKey);
            typed.insert (typed.begin() + static_cast<std::ptrdiff_t> (at), static_cast<char> (b));
            const bool skipped = b == '-' || b == ' ';
            CHECK_MSG (skipped ? keyIs (typed, kKey) : notAKey (typed), "byte %d at %d", b, static_cast<int> (at));
        }
    }
}

void testFormatKey()
{
    CHECK (formatKey (kKey) == kKeyShown);
    CHECK (formatKey ("ABCDEFGHIJKLMNOPQRST") == "ABCDE-FGHIJ-KLMNO-PQRST");
    CHECK (formatKey ("01234567890123456789") == "01234-56789-01234-56789");

    // The key is normalised first, so every accepted form is shown the same way.
    CHECK (formatKey (kKeyShown) == kKeyShown);
    CHECK (formatKey ("k7m2q9xt4hb6rwpa3znc") == kKeyShown);
    CHECK (formatKey (" k7m2q 9xt4h b6rwp a3znc ") == kKeyShown);

    // The display form is itself a key.
    CHECK (keyIs (formatKey (kKey), kKey));
    CHECK (formatKey (kKey).size() == 23);

    // Text that is not a key comes back as it went in.
    CHECK (formatKey ("") == "");
    CHECK (formatKey (std::string_view()) == "");
    CHECK (formatKey ("hello") == "hello");
    CHECK (formatKey ("K7M2Q9XT4HB6RWPA3ZN") == "K7M2Q9XT4HB6RWPA3ZN");
    CHECK (formatKey ("K7M2Q9XT4HB6RWPA3ZNCX") == "K7M2Q9XT4HB6RWPA3ZNCX");
    CHECK (formatKey ("K7M2Q9XT4HB6RWPA3ZN\0"sv) == "K7M2Q9XT4HB6RWPA3ZN\0"sv);
}

// =================================================================================================
// Licence text
// =================================================================================================

bool parses (std::string_view text) { return parseLicence (text).has_value(); }

void testParseLicence()
{
    // A licence as issued.
    {
        const std::string text = join ({ "AMLIC1", kProduct, kKey, kMachine, kSignedAt });
        CHECK (text == "AMLIC1|prod_VjZgSzuV1MR3rN|K7M2Q9XT4HB6RWPA3ZNC|"
                       "9f86d081884c7d659a2feaa0c55ad015a3bf4f1b2b0b822cd15d6c15b0f00a08|2026-12-02T13:39:00.000Z");
        const auto licence = parseLicence (text);
        CHECK (licence.has_value());
        if (licence)
        {
            CHECK (licence->version == "AMLIC1");
            CHECK (licence->productId == kProduct);
            CHECK (licence->key == kKey);
            CHECK (licence->machineId == kMachine);
            CHECK (licence->signedAt == kSignedAt);
        }
    }

    // Fields are copied byte for byte, not trimmed, not interpreted.
    {
        const auto licence = parseLicence ("AMLIC1| p |k-k| M\t|not a date\n");
        CHECK (licence.has_value());
        if (licence)
        {
            CHECK (licence->productId == " p ");
            CHECK (licence->key == "k-k");
            CHECK (licence->machineId == " M\t");
            CHECK (licence->signedAt == "not a date\n");
        }
    }
    CHECK (parses ("AMLIC1|a|b|c|d"));
    CHECK (parses ("AMLIC1|AMLIC1|AMLIC1|AMLIC1|AMLIC1"));
    CHECK (parses ("AMLIC1|\xc3\xa9|\xff|\x01|2026-12-02T13:39:00+01:00"));

    // Wrong number of fields.
    CHECK (! parses (""));
    CHECK (! parses (std::string_view()));
    CHECK (! parses ("AMLIC1"));
    CHECK (! parses ("AMLIC1|a"));
    CHECK (! parses ("AMLIC1|a|b"));
    CHECK (! parses ("AMLIC1|a|b|c"));
    CHECK (! parses ("AMLIC1|a|b|c|d|e"));
    CHECK (! parses ("AMLIC1|a|b|c|d|e|f"));
    CHECK (! parses ("AMLIC1|a|b|c|d|"));                           // a sixth field, empty
    CHECK (! parses ("|AMLIC1|a|b|c|d"));
    CHECK (! parses ("AMLIC1|a|b|c|d\n|e"));
    CHECK (! parses ("AMLIC1,a,b,c,d"));                            // only '|' separates
    CHECK (! parses ("AMLIC1;a;b;c;d"));
    CHECK (! parses ("AMLIC1\ta\tb\tc\td"));
    CHECK (! parses ("AMLIC1 a b c d"));
    CHECK (! parses ("AMLIC1\na\nb\nc\nd"));

    // Empty fields.
    CHECK (! parses ("|a|b|c|d"));
    CHECK (! parses ("AMLIC1||b|c|d"));
    CHECK (! parses ("AMLIC1|a||c|d"));
    CHECK (! parses ("AMLIC1|a|b||d"));
    CHECK (! parses ("AMLIC1|a|b|c|"));
    CHECK (! parses ("AMLIC1||||"));
    CHECK (! parses ("||||"));
    CHECK (! parses ("|"));
    CHECK (parses ("AMLIC1| | | | "));                              // a space is not nothing

    // The version.
    CHECK (! parses ("AMLIC2|a|b|c|d"));
    CHECK (! parses ("AMLIC0|a|b|c|d"));
    CHECK (! parses ("AMLIC|a|b|c|d"));
    CHECK (! parses ("AMLIC10|a|b|c|d"));
    CHECK (! parses ("AMLIC11|a|b|c|d"));
    CHECK (! parses ("amlic1|a|b|c|d"));
    CHECK (! parses ("Amlic1|a|b|c|d"));
    CHECK (! parses (" AMLIC1|a|b|c|d"));
    CHECK (! parses ("AMLIC1 |a|b|c|d"));
    CHECK (! parses ("\xef\xbb\xbf" "AMLIC1|a|b|c|d"));             // a byte-order mark in front
    CHECK (! parses ("a|AMLIC1|b|c|d"));
    CHECK (! parses ("a|b|c|d|AMLIC1"));

    // Every combination of up to six fields, each empty, the version, or other text. A text
    // parses exactly when it has five fields, the first is the version and none is empty.
    {
        const std::array<std::string_view, 6> choices { ""sv, "AMLIC1"sv, "AMLIC2"sv, "x"sv, " "sv, "a\0b"sv };
        int wrong = 0, parsed = 0, tried = 0;

        for (std::size_t numFields = 1; numFields <= 6; ++numFields)
        {
            std::vector<std::size_t> pick (numFields, 0);
            for (;;)
            {
                std::string text;
                bool expected = numFields == 5 && choices[pick[0]] == "AMLIC1";
                for (std::size_t i = 0; i < numFields; ++i)
                {
                    if (i != 0)
                        text += '|';
                    text += choices[pick[i]];
                    expected = expected && ! choices[pick[i]].empty();
                }

                const auto licence = parseLicence (text);
                ++tried;
                if (licence.has_value() != expected)
                {
                    ++wrong;
                }
                else if (licence)
                {
                    ++parsed;                                       // the fields put together again are the text
                    wrong += join ({ licence->version, licence->productId, licence->key, licence->machineId, licence->signedAt }) != text;
                }

                std::size_t i = 0;
                while (i < numFields && ++pick[i] == choices.size())
                    pick[i++] = 0;
                if (i == numFields)
                    break;
            }
        }
        CHECK_MSG (wrong == 0, "%d of %d texts", wrong, tried);
        CHECK (parsed == 5 * 5 * 5 * 5);
    }
}

// =================================================================================================
// base64 and hex
// =================================================================================================

void testBase64()
{
    // RFC 4648 section 10, with the padding and without it: every padding form there is.
    CHECK (decodesTo (base64Decode (""), {}));
    CHECK (decodesTo (base64Decode (std::string_view()), {}));
    CHECK (decodesTo (base64Decode ("Zg=="), bytesOfText ("f")));           // two '='
    CHECK (decodesTo (base64Decode ("Zg"), bytesOfText ("f")));
    CHECK (decodesTo (base64Decode ("Zm8="), bytesOfText ("fo")));          // one '='
    CHECK (decodesTo (base64Decode ("Zm8"), bytesOfText ("fo")));
    CHECK (decodesTo (base64Decode ("Zm9v"), bytesOfText ("foo")));         // none needed
    CHECK (decodesTo (base64Decode ("Zm9vYg=="), bytesOfText ("foob")));
    CHECK (decodesTo (base64Decode ("Zm9vYg"), bytesOfText ("foob")));
    CHECK (decodesTo (base64Decode ("Zm9vYmE="), bytesOfText ("fooba")));
    CHECK (decodesTo (base64Decode ("Zm9vYmE"), bytesOfText ("fooba")));
    CHECK (decodesTo (base64Decode ("Zm9vYmFy"), bytesOfText ("foobar")));

    // Bytes that are not text.
    CHECK (decodesTo (base64Decode ("AA=="), Bytes { 0x00 }));
    CHECK (decodesTo (base64Decode ("AAA="), Bytes { 0x00, 0x00 }));
    CHECK (decodesTo (base64Decode ("AAAA"), Bytes { 0x00, 0x00, 0x00 }));
    CHECK (decodesTo (base64Decode ("/w=="), Bytes { 0xff }));
    CHECK (decodesTo (base64Decode ("//8="), Bytes { 0xff, 0xff }));
    CHECK (decodesTo (base64Decode ("////"), Bytes { 0xff, 0xff, 0xff }));
    CHECK (decodesTo (base64Decode ("++++"), Bytes { 0xfb, 0xef, 0xbe }));
    CHECK (decodesTo (base64Decode ("+/+/"), Bytes { 0xfb, 0xff, 0xbf }));
    CHECK (decodesTo (base64Decode ("3q2+7w=="), Bytes { 0xde, 0xad, 0xbe, 0xef }));

    // The whole alphabet in order is the numbers 0 to 63, six bits each.
    {
        Bytes expected;
        for (unsigned i = 0; i < 64; i += 4)
        {
            const unsigned group = (i << 18) | ((i + 1) << 12) | ((i + 2) << 6) | (i + 3);
            expected.push_back (static_cast<std::uint8_t> ((group >> 16) & 0xff));
            expected.push_back (static_cast<std::uint8_t> ((group >> 8) & 0xff));
            expected.push_back (static_cast<std::uint8_t> (group & 0xff));
        }
        CHECK (expected.size() == 48);
        CHECK (decodesTo (base64Decode (kBase64Alphabet), expected));
    }

    // Padding that is incomplete, too much, or not at the end.
    for (const std::string_view text : { "="sv, "=="sv, "==="sv, "===="sv,
                                         "Z"sv, "Z="sv, "Z=="sv, "Z==="sv,
                                         "Zg="sv, "Zg==="sv, "Zg===="sv, "Zg======"sv,
                                         "Zm8=="sv, "Zm8==="sv, "Zm8====="sv,
                                         "Zm9v="sv, "Zm9v=="sv, "Zm9v==="sv, "Zm9v===="sv,
                                         "Zm9vY"sv, "Zm9vY="sv, "Zm9vY==="sv,
                                         "Zm9vYg="sv, "Zm9vYmE=="sv,
                                         "=Zg="sv, "==Zg"sv, "Z=g="sv, "Zg=v"sv, "Zm=v"sv, "=m9v"sv,
                                         "Zg==Zg=="sv, "Zm8=Zm8="sv, "Zg==Zm9v"sv, "Zm9vZg==Zm9v"sv })
        CHECK_MSG (! base64Decode (text).has_value(), "\"%s\"", shown (text).c_str());

    // A last character with bits set that belong to no byte: no encoder writes these.
    for (const std::string_view text : { "Zh=="sv, "Zh"sv, "Zm9="sv, "Zm9"sv, "Zm9vYh=="sv, "Zm9vYmF="sv, "//=="sv, "///="sv, "/x"sv })
        CHECK_MSG (! base64Decode (text).has_value(), "\"%s\"", shown (text).c_str());

    // Characters outside the standard alphabet: white space, the URL-safe pair, anything else.
    for (const std::string_view text : { " Zm9v"sv, "Zm9v "sv, "Zm 9v"sv, "Zm9v\n"sv, "Zm9v\r\n"sv, "\tZm9v"sv,
                                         "Zm9v\nYmFy"sv, "Zm9v YmFy"sv, "Zg==\n"sv, " "sv, "\n"sv,
                                         "-_-_"sv, "Zm9-"sv, "Zm9_"sv, "-w=="sv, "_w=="sv,
                                         "Zm9v!"sv, "Zm9!"sv, "Zm.v"sv, "Z,9v"sv, "*m9v"sv, "Zm9v:"sv, "Zm9v%3D"sv,
                                         "Zm\xc3\xa9"sv, "\xff\xff\xff\xff"sv, "Zm9v\x7f"sv, "Zm9v@"sv, "Zm9v["sv, "Zm9v`"sv, "Zm9v{"sv,
                                         "Zm9v\0"sv, "\0Zm9v"sv, "Zm\0v"sv, "Zg==\0"sv, "\0"sv, "\0\0\0\0"sv })
        CHECK_MSG (! base64Decode (text).has_value(), "\"%s\"", shown (text).c_str());

    // Every byte value at every place of a group of four: accepted if it is one of the 64, and
    // '=' only where it is the padding.
    for (std::size_t at = 0; at < 4; ++at)
    {
        for (int b = 0; b < 256; ++b)
        {
            std::string text = "AAAA";
            text[at] = static_cast<char> (b);
            const bool inAlphabet = kBase64Alphabet.find (static_cast<char> (b)) != std::string_view::npos;
            const bool expected = inAlphabet || (b == '=' && at == 3);
            CHECK_MSG (base64Decode (text).has_value() == expected, "byte %d at %d", b, static_cast<int> (at));
        }
    }

    // Completeness: every one- and two-byte value, and bytes of every length up to 100, decode
    // from both spellings to exactly what was encoded.
    {
        int wrong = 0;
        for (unsigned a = 0; a < 256; ++a)
        {
            const Bytes one { static_cast<std::uint8_t> (a) };
            wrong += ! decodesTo (base64Decode (base64Of (one, true)), one);
            wrong += ! decodesTo (base64Decode (base64Of (one, false)), one);

            for (unsigned b = 0; b < 256; ++b)
            {
                const Bytes two { static_cast<std::uint8_t> (a), static_cast<std::uint8_t> (b) };
                wrong += ! decodesTo (base64Decode (base64Of (two, true)), two);
                wrong += ! decodesTo (base64Decode (base64Of (two, false)), two);
            }
        }
        CHECK_MSG (wrong == 0, "%d one- and two-byte values", wrong);

        std::mt19937 rng (4648);
        for (std::size_t length = 0; length <= 100; ++length)
        {
            Bytes bytes (length);
            for (auto& b : bytes)
                b = static_cast<std::uint8_t> (rng() & 0xff);
            CHECK_MSG (decodesTo (base64Decode (base64Of (bytes, true)), bytes), "%d bytes, padded", static_cast<int> (length));
            CHECK_MSG (decodesTo (base64Decode (base64Of (bytes, false)), bytes), "%d bytes, not padded", static_cast<int> (length));
        }
    }

    // Soundness: of all short texts over a few telling characters, the only ones that decode are
    // the padded and the unpadded spelling of their bytes. Nothing else is let through.
    {
        std::string symbols = "AQgw/+B=-_ \n";
        symbols += '\0';
        symbols += '\xff';

        int accepted = 0, wrong = 0, tried = 0;
        std::string firstWrong;
        forEachText (symbols, 5, [&] (std::string_view text)
        {
            ++tried;
            const auto decoded = base64Decode (text);
            if (! decoded)
                return;
            ++accepted;
            if (text != base64Of (*decoded, true) && text != base64Of (*decoded, false))
                if (wrong++ == 0)
                    firstWrong = shown (text);
        });
        CHECK_MSG (wrong == 0, "%d of %d texts, first \"%s\"", wrong, tried, firstWrong.c_str());

        // Seven of the symbols are in the alphabet and four of those (A, Q, g, w) end in enough
        // zero bits to close a group. So: the empty text; 7*4 texts for one byte and as many
        // again with "=="; 7*7*4 for two bytes and as many again with "="; 7^4 for three bytes.
        CHECK_MSG (accepted == 1 + 2 * (7 * 4) + 2 * (7 * 7 * 4) + 7 * 7 * 7 * 7, "%d texts decoded", accepted);
    }
}

void testHex()
{
    CHECK (decodesTo (hexDecode (""), {}));
    CHECK (decodesTo (hexDecode (std::string_view()), {}));
    CHECK (decodesTo (hexDecode ("00"), Bytes { 0x00 }));
    CHECK (decodesTo (hexDecode ("ff"), Bytes { 0xff }));
    CHECK (decodesTo (hexDecode ("FF"), Bytes { 0xff }));
    CHECK (decodesTo (hexDecode ("fF"), Bytes { 0xff }));
    CHECK (decodesTo (hexDecode ("7f80"), Bytes { 0x7f, 0x80 }));
    CHECK (decodesTo (hexDecode ("0123456789abcdef"), Bytes { 0x01, 0x23, 0x45, 0x67, 0x89, 0xab, 0xcd, 0xef }));
    CHECK (decodesTo (hexDecode ("0123456789ABCDEF"), Bytes { 0x01, 0x23, 0x45, 0x67, 0x89, 0xab, 0xcd, 0xef }));
    CHECK (decodesTo (hexDecode ("deadBEEF"), Bytes { 0xde, 0xad, 0xbe, 0xef }));
    CHECK (decodesTo (hexDecode ("0000000000"), Bytes (5, 0x00)));

    // An odd number of digits.
    for (const std::string_view text : { "0"sv, "f"sv, "000"sv, "abcde"sv, "0123456789abcdef0"sv })
        CHECK_MSG (! hexDecode (text).has_value(), "\"%s\"", shown (text).c_str());

    // Anything that is not a digit.
    for (const std::string_view text : { "0g"sv, "g0"sv, "gg"sv, "0x00"sv, "0X00"sv, "x0"sv, "00 "sv, " 00"sv, "0 0 "sv, "00 00"sv,
                                         "00\n"sv, "\n00"sv, "00\r\n"sv, "0-"sv, "-1"sv, "+1"sv, "0."sv, "0,"sv, "00:11"sv, "#fff"sv,
                                         "\xef\xbc\x91"sv, "\xff\xff"sv, "0/"sv, "0:"sv, "0@"sv, "0G"sv, "0`"sv,
                                         "\0\0"sv, "00\0\0"sv, "\0" "000"sv, "0\0"sv })
        CHECK_MSG (! hexDecode (text).has_value(), "\"%s\"", shown (text).c_str());

    // Every byte value as the first and as the second digit.
    for (int b = 0; b < 256; ++b)
    {
        const char c = static_cast<char> (b);
        const bool isDigit = (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
        CHECK_MSG (hexDecode (std::string ("0") + c).has_value() == isDigit, "byte %d second", b);
        CHECK_MSG (hexDecode (std::string (1, c) + "0").has_value() == isDigit, "byte %d first", b);
    }

    // Every byte, in lower and in upper case.
    {
        Bytes all;
        for (unsigned b = 0; b < 256; ++b)
            all.push_back (static_cast<std::uint8_t> (b));
        CHECK (decodesTo (hexDecode (hexOf (all.data(), all.size(), false)), all));
        CHECK (decodesTo (hexDecode (hexOf (all.data(), all.size(), true)), all));
    }

    // Of all short texts over a few telling characters, the only ones that decode are hex.
    {
        std::string symbols = "09afAFgG x";
        symbols += '\0';
        int accepted = 0, wrong = 0;
        forEachText (symbols, 4, [&] (std::string_view text)
        {
            const auto decoded = hexDecode (text);
            if (! decoded)
                return;
            ++accepted;
            std::string lower (text);
            for (char& c : lower)
                if (c >= 'A' && c <= 'F')
                    c = static_cast<char> (c - 'A' + 'a');
            wrong += hexOf (decoded->data(), decoded->size()) != lower;
        });
        CHECK (wrong == 0);
        CHECK_MSG (accepted == 1 + 6 * 6 + 6 * 6 * 6 * 6, "%d texts decoded", accepted);
    }
}

// =================================================================================================
// The store's public key and the Ed25519 call
// =================================================================================================

constexpr std::string_view kPublishedStoreKey = "7acdbd078095b8d36a9c91dfaa2166c820fbb382bc71d8659bfd1153231e2307";

/** R = the neutral point, S = 0: what Ed25519 accepts for every message under a key of small order. */
constexpr Signature kNeutralSignature { 1 };

void testStorePublicKey()
{
    const PublicKey& key = storePublicKey();
    CHECK (key == arrayFromHex<32> (kPublishedStoreKey));
    CHECK (decodesTo (hexDecode (kPublishedStoreKey), Bytes (key.begin(), key.end())));
    CHECK (hexOf (key.data(), key.size()) == kPublishedStoreKey);
    CHECK (key[0] == 0x7a && key[1] == 0xcd && key[30] == 0x23 && key[31] == 0x07);
    CHECK (&storePublicKey() == &key);                              // one key, always the same one

    // It is a point on the curve (with h = 0 the equation holds for any key that decodes) and not
    // one of small order (with h = 1 it holds only if eight times the key is the neutral point).
    const std::array<std::uint8_t, 32> zero {}, one { 1 };
    CHECK (crypto_eddsa_check_equation (kNeutralSignature.data(), key.data(), zero.data()) == 0);
    CHECK (crypto_eddsa_check_equation (kNeutralSignature.data(), key.data(), one.data()) != 0);
}

/** The first three test vectors of RFC 8032, section 7.1. The base64 of each signature was made
    with another program (Python's base64 on the RFC's hex). */
struct Rfc8032Vector
{
    const char* name;
    std::string_view seed, publicKey, message, signature, signatureBase64;
};

constexpr Rfc8032Vector kRfc8032[] = {
    { "TEST 1",
      "9d61b19deffd5a60ba844af492ec2cc44449c5697b326919703bac031cae7f60",
      "d75a980182b10ab7d54bfed3c964073a0ee172f3daa62325af021a68f707511a",
      "",
      "e5564300c360ac729086e2cc806e828a84877f1eb8e5d974d873e06522490155"
      "5fb8821590a33bacc61e39701cf9b46bd25bf5f0595bbe24655141438e7a100b",
      "5VZDAMNgrHKQhuLMgG6CioSHfx645dl02HPgZSJJAVVfuIIVkKM7rMYeOXAc+bRr0lv18FlbviRlUUFDjnoQCw==" },
    { "TEST 2",
      "4ccd089b28ff96da9db6c346ec114e0f5b8a319f35aba624da8cf6ed4fb8a6fb",
      "3d4017c3e843895a92b70aa74d1b7ebc9c982ccf2ec4968cc0cd55f12af4660c",
      "72",
      "92a009a9f0d4cab8720e820b5f642540a2b27b5416503f8fb3762223ebdb69da"
      "085ac1e43e15996e458f3613d0f11d8c387b2eaeb4302aeeb00d291612bb0c00",
      "kqAJqfDUyrhyDoILX2QlQKKye1QWUD+Ps3YiI+vbadoIWsHkPhWZbkWPNhPQ8R2MOHsurrQwKu6wDSkWErsMAA==" },
    { "TEST 3",
      "c5aa8df43f9f837bedb7442f31dcb7b166d38535076f094b85ce3a2e0b4458f7",
      "fc51cd8e6218a1a38da47ed00230f0580816ed13ba3303ac5deb911548908025",
      "af82",
      "6291d657deec24024827e69c3abe01a30ce548a284743a445e3680d7db5ac3ac"
      "18ff9b538d16f290ae67f760984dc6594a7c15e9716ed28dc027beceea1ec40a",
      "YpHWV97sJAJIJ+acOr4BowzlSKKEdDpEXjaA19taw6wY/5tTjRbykK5n92CYTcZZSnwV6XFu0o3AJ77O6h7ECg==" },
};

void testRfc8032()
{
    for (const auto& v : kRfc8032)
    {
        const PublicKey publicKey = arrayFromHex<32> (v.publicKey);
        const Signature signature = arrayFromHex<64> (v.signature);
        const std::string message = textOfBytes (unhex (v.message));

        // The library accepts the published signature, in the store's encoding.
        CHECK_MSG (verifySignature (message, v.signatureBase64, publicKey), "%s", v.name);
        CHECK_MSG (verifySignature (message, base64Of (signature, true), publicKey), "%s", v.name);
        CHECK_MSG (verifySignature (message, base64Of (signature, false), publicKey), "%s", v.name);
        CHECK_MSG (base64Of (signature) == v.signatureBase64, "%s", v.name);

        // ...and nothing near it.
        CHECK_MSG (! verifySignature (message + "x", v.signatureBase64, publicKey), "%s", v.name);
        CHECK_MSG (! verifySignature (message + '\0', v.signatureBase64, publicKey), "%s", v.name);
        Signature changed = signature;
        changed[0] = static_cast<std::uint8_t> (changed[0] ^ 0x01);
        CHECK_MSG (! verifySignature (message, base64Of (changed), publicKey), "%s", v.name);
        changed = signature;
        changed[63] = static_cast<std::uint8_t> (changed[63] ^ 0x08);
        CHECK_MSG (! verifySignature (message, base64Of (changed), publicKey), "%s", v.name);
        for (const auto& other : kRfc8032)
            if (other.publicKey != v.publicKey)
                CHECK_MSG (! verifySignature (message, v.signatureBase64, arrayFromHex<32> (other.publicKey)), "%s", v.name);
        CHECK_MSG (! verifySignature (message, v.signatureBase64, storePublicKey()), "%s", v.name);

        // No shorter part of the signature will do. TEST 2 is the telling one: its signature ends
        // in a zero byte, so a check that filled a short signature up with zeros would take the
        // first 63 bytes for the whole.
        for (std::size_t n = 0; n < signature.size(); ++n)
            for (const bool padded : { true, false })
                CHECK_MSG (! verifySignature (message, base64 (signature.data(), n, padded), publicKey), "%s, %d bytes", v.name, static_cast<int> (n));

        // The calls this file signs with are the same standard Ed25519: the RFC's seed gives the
        // RFC's public key and, signing being deterministic, the RFC's signature.
        const KeyPair pair = keyPairFromSeed (arrayFromHex<32> (v.seed));
        CHECK_MSG (pair.pub == publicKey, "%s", v.name);
        CHECK_MSG (signRaw (pair, message) == signature, "%s", v.name);
        CHECK_MSG (sign (pair, message) == v.signatureBase64, "%s", v.name);
    }
}

void testVerifySignature()
{
    const Issued issued;
    const PublicKey& pub = issued.store.pub;
    const Signature raw = signRaw (issued.store, issued.text);

    CHECK (verifySignature (issued.text, issued.signature, pub));
    CHECK (issued.signature.size() == 88 && issued.signature.substr (86) == "==");
    CHECK (verifySignature (issued.text, issued.signature.substr (0, 86), pub));           // padding left out

    // Not the same text.
    CHECK (! verifySignature ("", issued.signature, pub));
    CHECK (! verifySignature (std::string_view(), issued.signature, pub));
    CHECK (! verifySignature (issued.text + " ", issued.signature, pub));
    CHECK (! verifySignature (issued.text + "\n", issued.signature, pub));
    CHECK (! verifySignature (" " + issued.text, issued.signature, pub));
    CHECK (! verifySignature (issued.text.substr (1), issued.signature, pub));
    CHECK (! verifySignature (issued.text.substr (0, issued.text.size() - 1), issued.signature, pub));
    CHECK (! verifySignature (issued.signature, issued.signature, pub));
    CHECK (! verifySignature (issued.signature, issued.text, pub));                        // the two swapped

    // Not the same key.
    CHECK (! verifySignature (issued.text, issued.signature, testKeyPair (2).pub));
    CHECK (! verifySignature (issued.text, issued.signature, storePublicKey()));
    CHECK (! verifySignature (issued.text, issued.signature, PublicKey {}));
    {
        PublicKey ones;
        ones.fill (0xff);
        CHECK (! verifySignature (issued.text, issued.signature, ones));
    }
    for (std::size_t bit = 0; bit < 256; ++bit)                    // every single bit of the key
    {
        PublicKey changed = pub;
        changed[bit / 8] = static_cast<std::uint8_t> (changed[bit / 8] ^ (1u << (bit % 8)));
        CHECK_MSG (! verifySignature (issued.text, issued.signature, changed), "key bit %d", static_cast<int> (bit));
    }

    // A signature of some other text by the right key, and of the right text by another key.
    CHECK (! verifySignature (issued.text, sign (issued.store, issued.text + "x"), pub));
    CHECK (! verifySignature (issued.text, sign (testKeyPair (2), issued.text), pub));

    // Every single bit of the signature.
    for (std::size_t bit = 0; bit < 512; ++bit)
    {
        Signature changed = raw;
        changed[bit / 8] = static_cast<std::uint8_t> (changed[bit / 8] ^ (1u << (bit % 8)));
        CHECK_MSG (! verifySignature (issued.text, base64Of (changed), pub), "signature bit %d", static_cast<int> (bit));
    }

    // The two halves swapped, and all zeros, and all ones.
    {
        Signature swapped {};
        std::copy_n (raw.begin(), 32, swapped.begin() + 32);
        std::copy_n (raw.begin() + 32, 32, swapped.begin());
        CHECK (! verifySignature (issued.text, base64Of (swapped), pub));
        CHECK (! verifySignature (issued.text, base64Of (Signature {}), pub));
        Signature ones;
        ones.fill (0xff);
        CHECK (! verifySignature (issued.text, base64Of (ones), pub));
        CHECK (! verifySignature (issued.text, base64Of (kNeutralSignature), pub));
    }

    // S + L satisfies the same equation as S. RFC 8032 requires S < L, so that a signature cannot
    // be rewritten into a second valid one.
    {
        const auto order = arrayFromHex<32> ("edd3f55c1a631258d69cf7a2def9de1400000000000000000000000000000010");
        Signature second = raw;
        unsigned carry = 0;
        for (std::size_t i = 0; i < 32; ++i)
        {
            const unsigned sum = static_cast<unsigned> (second[32 + i]) + order[i] + carry;
            second[32 + i] = static_cast<std::uint8_t> (sum & 0xff);
            carry = sum >> 8;
        }
        CHECK (carry == 0);
        CHECK (! verifySignature (issued.text, base64Of (second), pub));
    }

    // An empty text can be signed like any other. (check() then calls it BadFormat.)
    CHECK (verifySignature ("", sign (issued.store, ""), pub));
    CHECK (verifySignature (std::string_view(), sign (issued.store, std::string_view()), pub));
    CHECK (! verifySignature ("x", sign (issued.store, ""), pub));

    // No text and no signature at all.
    CHECK (! verifySignature ("", "", pub));
    CHECK (! verifySignature (std::string_view(), std::string_view(), pub));
    CHECK (! verifySignature (std::string_view(), std::string_view(), PublicKey {}));
}

/** A public key of small order makes Ed25519 accept one fixed signature for every message. Such a
    key (all zeros is one) must never activate anything. */
void testSmallOrderKeys()
{
    // The eight points of small order in each of their encodings: with either sign bit, and with
    // y written as y + p where that still fits.
    constexpr std::string_view kSmallOrderKeys[] = {
        "0000000000000000000000000000000000000000000000000000000000000000",
        "0000000000000000000000000000000000000000000000000000000000000080",
        "edffffffffffffffffffffffffffffffffffffffffffffffffffffffffffff7f",
        "edffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffff",
        "0100000000000000000000000000000000000000000000000000000000000000",
        "0100000000000000000000000000000000000000000000000000000000000080",
        "eeffffffffffffffffffffffffffffffffffffffffffffffffffffffffffff7f",
        "eeffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffff",
        "ecffffffffffffffffffffffffffffffffffffffffffffffffffffffffffff7f",
        "ecffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffff",
        "26e8958fc2b227b045c3f489f2ef98f0d5dfac05d3c63339b13802886d53fc05",
        "26e8958fc2b227b045c3f489f2ef98f0d5dfac05d3c63339b13802886d53fc85",
        "c7176a703d4dd84fba3c0b760d10670f2a2053fa2c39ccc64ec7fd7792ac037a",
        "c7176a703d4dd84fba3c0b760d10670f2a2053fa2c39ccc64ec7fd7792ac03fa",
    };

    const Issued issued;
    const std::string forged = base64Of (kNeutralSignature);

    for (const std::string_view hex : kSmallOrderKeys)
    {
        const PublicKey weak = arrayFromHex<32> (hex);

        // Plain Ed25519 says yes: this is what the library has to stand in front of.
        CHECK_MSG (crypto_ed25519_check (kNeutralSignature.data(), weak.data(), bytePtr (issued.text), issued.text.size()) == 0,
                   "key %s", std::string (hex).c_str());

        CHECK_MSG (! verifySignature (issued.text, forged, weak), "key %s", std::string (hex).c_str());
        CHECK_MSG (! verifySignature ("", forged, weak), "key %s", std::string (hex).c_str());
        CHECK_MSG (! verifySignature (issued.text, issued.signature, weak), "key %s", std::string (hex).c_str());
        CHECK_STATUS (check (issued.text, forged, kProduct, kKeyShown, kMachine, weak), Status::BadSignature);
    }

    // The same forged signature does nothing under a real key.
    CHECK_STATUS (issued.status (issued.text, forged), Status::BadSignature);
    CHECK_STATUS (check (issued.text, forged, kProduct, kKeyShown, kMachine), Status::BadSignature);
}

// =================================================================================================
// The activation check
// =================================================================================================

void testCheckStatuses()
{
    const Issued issued;
    const PublicKey& pub = issued.store.pub;

    // --- Valid: signed by the store for this product, this key and this computer.
    CHECK_STATUS (check (issued.text, issued.signature, kProduct, kKeyShown, kMachine, pub), Status::Valid);
    CHECK_STATUS (check (issued.text, issued.signature.substr (0, 86), kProduct, kKeyShown, kMachine, pub), Status::Valid);

    // The entered key is normalised before it is compared.
    for (const std::string_view entered : { "K7M2Q9XT4HB6RWPA3ZNC"sv, "K7M2Q-9XT4H-B6RWP-A3ZNC"sv, "k7m2q-9xt4h-b6rwp-a3znc"sv,
                                            "k7m2q9xt4hb6rwpa3znc"sv, " K7M2Q 9XT4H B6RWP A3ZNC "sv, "K7m2q-9Xt4h - b6rwp-A3ZNC"sv })
        CHECK_STATUS (check (issued.text, issued.signature, kProduct, entered, kMachine, pub), Status::Valid);

    // The signing time is not interpreted.
    CHECK_STATUS (issued.statusOfSigned (join ({ "AMLIC1", kProduct, kKey, kMachine, "1970-01-01T00:00:00Z" })), Status::Valid);
    CHECK_STATUS (issued.statusOfSigned (join ({ "AMLIC1", kProduct, kKey, kMachine, "2999-12-31T23:59:59+14:00" })), Status::Valid);
    CHECK_STATUS (issued.statusOfSigned (join ({ "AMLIC1", kProduct, kKey, kMachine, "whenever" })), Status::Valid);

    // --- BadSignature.
    CHECK_STATUS (check (issued.text, sign (testKeyPair (2), issued.text), kProduct, kKeyShown, kMachine, pub), Status::BadSignature);
    CHECK_STATUS (check (issued.text, sign (issued.store, issued.text + "x"), kProduct, kKeyShown, kMachine, pub), Status::BadSignature);
    CHECK_STATUS (check (issued.text, issued.signature, kProduct, kKeyShown, kMachine, testKeyPair (2).pub), Status::BadSignature);
    CHECK_STATUS (check (issued.text, "", kProduct, kKeyShown, kMachine, pub), Status::BadSignature);
    CHECK_STATUS (check (issued.text, "not a signature", kProduct, kKeyShown, kMachine, pub), Status::BadSignature);
    CHECK_STATUS (check (issued.signature, issued.text, kProduct, kKeyShown, kMachine, pub), Status::BadSignature);     // swapped

    // A licence signed with another key pair is rejected against the store's own public key,
    // which is the key check() uses when none is given.
    CHECK_STATUS (check (issued.text, issued.signature, kProduct, kKeyShown, kMachine), Status::BadSignature);
    CHECK_STATUS (check (issued.text, issued.signature, kProduct, kKeyShown, kMachine, storePublicKey()), Status::BadSignature);
    for (unsigned n = 2; n < 6; ++n)
    {
        const KeyPair other = testKeyPair (n);
        CHECK_STATUS (check (issued.text, sign (other, issued.text), kProduct, kKeyShown, kMachine), Status::BadSignature);
        CHECK_STATUS (check (issued.text, sign (other, issued.text), kProduct, kKeyShown, kMachine, other.pub), Status::Valid);
    }

    // --- BadFormat: the store's signature is on it, but it is not an AMLIC1 licence.
    for (const std::string& text : { std::string(),
                                     std::string ("AMLIC1"),
                                     std::string ("AMLIC1|"),
                                     join ({ "AMLIC1", kProduct, kKey, kMachine }),                         // four fields
                                     join ({ "AMLIC1", kProduct, kKey, kMachine, kSignedAt, "extra" }),     // six
                                     join ({ "AMLIC1", kProduct, kKey, kMachine, kSignedAt, "" }),          // trailing '|'
                                     join ({ "", "AMLIC1", kProduct, kKey, kMachine, kSignedAt }),          // leading '|'
                                     join ({ "", kProduct, kKey, kMachine, kSignedAt }),                    // each field empty in turn
                                     join ({ "AMLIC1", "", kKey, kMachine, kSignedAt }),
                                     join ({ "AMLIC1", kProduct, "", kMachine, kSignedAt }),
                                     join ({ "AMLIC1", kProduct, kKey, "", kSignedAt }),
                                     join ({ "AMLIC1", kProduct, kKey, kMachine, "" }),
                                     join ({ "AMLIC2", kProduct, kKey, kMachine, kSignedAt }),              // another version
                                     join ({ "AMLIC", kProduct, kKey, kMachine, kSignedAt }),
                                     join ({ "AMLIC10", kProduct, kKey, kMachine, kSignedAt }),
                                     join ({ "amlic1", kProduct, kKey, kMachine, kSignedAt }),
                                     join ({ " AMLIC1", kProduct, kKey, kMachine, kSignedAt }),
                                     join ({ "AMLIC1 ", kProduct, kKey, kMachine, kSignedAt }),
                                     join ({ kProduct, kKey, kMachine, kSignedAt, "AMLIC1" }),
                                     "AMLIC1," + std::string (kProduct) + "," + std::string (kKey) + "," + std::string (kMachine) + "," + std::string (kSignedAt),
                                     "{\"license\":\"" + issued.text + "\"}" })
    {
        CHECK_MSG (issued.statusOfSigned (text) == Status::BadFormat, "\"%s\"", shown (text).c_str());
        // Without the signature the same text is not looked at: the signature comes first.
        CHECK_MSG (issued.status (text, issued.signature) == Status::BadSignature, "\"%s\"", shown (text).c_str());
        CHECK_MSG (issued.status (text, "") == Status::BadSignature, "\"%s\"", shown (text).c_str());
    }

    // --- WrongProduct.
    CHECK_STATUS (issued.statusOfSigned (join ({ "AMLIC1", kOtherProduct, kKey, kMachine, kSignedAt })), Status::WrongProduct);
    for (const std::string_view expected : { kOtherProduct, ""sv, "prod_VjZgSzuV1MR3r"sv, "prod_VjZgSzuV1MR3rNx"sv, "prod_vjzgszuv1mr3rn"sv,
                                             "PROD_VJZGSZUV1MR3RN"sv, " prod_VjZgSzuV1MR3rN"sv, "prod_VjZgSzuV1MR3rN "sv, "VjZgSzuV1MR3rN"sv,
                                             "prod_VjZgSzuV1MR3rN\0"sv, "prod_VjZgSzuV1MR3rN|"sv, "AMLIC1"sv })
        CHECK_MSG (check (issued.text, issued.signature, expected, kKeyShown, kMachine, pub) == Status::WrongProduct, "\"%s\"", shown (expected).c_str());

    // --- WrongKey.
    CHECK_STATUS (issued.statusOfSigned (join ({ "AMLIC1", kProduct, kOtherKey, kMachine, kSignedAt })), Status::WrongKey);
    CHECK_STATUS (check (issued.text, issued.signature, kProduct, kOtherKey, kMachine, pub), Status::WrongKey);
    // Text that is not a key at all cannot be the licence's key.
    for (const std::string_view entered : { ""sv, " "sv, "-"sv, "K7M2Q9XT4HB6RWPA3ZN"sv, "K7M2Q9XT4HB6RWPA3ZNCC"sv, "K7M2Q-9XT4H-B6RWP"sv,
                                            "K7M2Q_9XT4H_B6RWP_A3ZNC"sv, "K7M2Q-9XT4H-B6RWP-A3ZNC\n"sv, "K7M2Q-9XT4H-B6RWP-A3ZNC\0"sv,
                                            "K7M2Q9XT4HB6RWPA3ZN|"sv, "prod_VjZgSzuV1MR3rN"sv })
        CHECK_MSG (check (issued.text, issued.signature, kProduct, entered, kMachine, pub) == Status::WrongKey, "\"%s\"", shown (entered).c_str());
    // The store signs the key in upper case without dashes. A licence with it in any other form
    // is not one the store issued for this key.
    CHECK_STATUS (issued.statusOfSigned (join ({ "AMLIC1", kProduct, "k7m2q9xt4hb6rwpa3znc", kMachine, kSignedAt })), Status::WrongKey);
    CHECK_STATUS (issued.statusOfSigned (join ({ "AMLIC1", kProduct, kKeyShown, kMachine, kSignedAt })), Status::WrongKey);
    CHECK_STATUS (issued.statusOfSigned (join ({ "AMLIC1", kProduct, " K7M2Q9XT4HB6RWPA3ZNC", kMachine, kSignedAt })), Status::WrongKey);

    // --- WrongMachine.
    CHECK_STATUS (issued.statusOfSigned (join ({ "AMLIC1", kProduct, kKey, kOtherMachine, kSignedAt })), Status::WrongMachine);
    {
        std::string upper (kMachine);
        for (char& c : upper)
            if (c >= 'a' && c <= 'f')
                c = static_cast<char> (c - 'a' + 'A');
        const std::string longer = std::string (kMachine) + "0", spaced = std::string (kMachine) + " ";
        for (const std::string_view machine : { kOtherMachine, ""sv, kMachine.substr (0, 63), kMachine.substr (1), kMachine.substr (0, 32),
                                                std::string_view (longer), std::string_view (spaced), std::string_view (upper) })
            CHECK_MSG (check (issued.text, issued.signature, kProduct, kKeyShown, machine, pub) == Status::WrongMachine, "\"%s\"", shown (machine).c_str());
    }

    // --- Several things wrong at once: signature, then format, then product, key, machine.
    CHECK_STATUS (issued.statusOfSigned (join ({ "AMLIC1", kOtherProduct, kOtherKey, kOtherMachine, kSignedAt })), Status::WrongProduct);
    CHECK_STATUS (issued.statusOfSigned (join ({ "AMLIC1", kProduct, kOtherKey, kOtherMachine, kSignedAt })), Status::WrongKey);
    CHECK_STATUS (issued.statusOfSigned (join ({ "AMLIC2", kOtherProduct, kOtherKey, kOtherMachine, kSignedAt })), Status::BadFormat);
    CHECK_STATUS (check (issued.text, issued.signature, kOtherProduct, kOtherKey, kOtherMachine, pub), Status::WrongProduct);
    CHECK_STATUS (check (issued.text, issued.signature, kProduct, kOtherKey, kOtherMachine, pub), Status::WrongKey);
    CHECK_STATUS (check (issued.text, issued.signature, kProduct, "", "", pub), Status::WrongKey);
    CHECK_STATUS (check (issued.text, issued.signature, "", "", "", pub), Status::WrongProduct);
    {
        const std::string wrong = join ({ "AMLIC1", kOtherProduct, kOtherKey, kOtherMachine, kSignedAt });
        CHECK_STATUS (issued.status (wrong, issued.signature), Status::BadSignature);                 // not WrongProduct
        CHECK_STATUS (check (wrong, sign (issued.store, wrong), kOtherProduct, kOtherKey, kOtherMachine), Status::BadSignature);
        CHECK_STATUS (check (wrong, sign (issued.store, wrong), kOtherProduct, kOtherKey, kOtherMachine, pub), Status::Valid);
    }

    // Nothing at all.
    CHECK_STATUS (check ("", "", "", "", "", pub), Status::BadSignature);
    CHECK_STATUS (check ({}, {}, {}, {}, {}, pub), Status::BadSignature);
    CHECK_STATUS (check ({}, {}, {}, {}, {}), Status::BadSignature);
}

/** One changed character anywhere in the licence text or in the signature gives BadSignature. */
void testTampering()
{
    const Issued issued;

    // The licence text: every character changed, removed, doubled.
    for (std::size_t i = 0; i < issued.text.size(); ++i)
    {
        std::string changed = issued.text;
        changed[i] = static_cast<char> (changed[i] ^ 0x01);
        CHECK_MSG (issued.status (changed, issued.signature) == Status::BadSignature, "character %d changed", static_cast<int> (i));

        changed = issued.text;
        changed[i] = static_cast<char> (changed[i] ^ 0x20);         // the other case of a letter
        CHECK_MSG (issued.status (changed, issued.signature) == Status::BadSignature, "character %d case", static_cast<int> (i));

        std::string removed = issued.text;
        removed.erase (i, 1);
        CHECK_MSG (issued.status (removed, issued.signature) == Status::BadSignature, "character %d removed", static_cast<int> (i));

        std::string doubled = issued.text;
        doubled.insert (i, 1, doubled[i]);
        CHECK_MSG (issued.status (doubled, issued.signature) == Status::BadSignature, "character %d doubled", static_cast<int> (i));
    }

    // The edits someone would actually try: another product, key, computer or time under the old
    // signature. Each of these texts is a well-formed licence that would be Valid if signed.
    for (const std::string& text : { join ({ "AMLIC1", kOtherProduct, kKey, kMachine, kSignedAt }),
                                     join ({ "AMLIC1", kProduct, kOtherKey, kMachine, kSignedAt }),
                                     join ({ "AMLIC1", kProduct, kKey, kOtherMachine, kSignedAt }),
                                     join ({ "AMLIC1", kProduct, kKey, kMachine, "2026-12-02T13:39:00.001Z" }),
                                     join ({ "AMLIC1", kProduct, kKey, kMachine, kSignedAt }) + " ",
                                     join ({ "AMLIC1", kProduct, kKey, kMachine, kSignedAt }) + "\n" })
    {
        const Licence licence = parseLicence (text).value_or (Licence {});
        CHECK_MSG (check (text, issued.signature, licence.productId, licence.key, licence.machineId, issued.store.pub) == Status::BadSignature,
                   "\"%s\"", shown (text).c_str());
        CHECK_MSG (check (text, sign (issued.store, text), licence.productId, licence.key, licence.machineId, issued.store.pub) == Status::Valid,
                   "\"%s\"", shown (text).c_str());
    }

    // The signature: every character replaced by its neighbour in the alphabet, by 'A' (or 'B'),
    // and by a character that is not base64.
    for (std::size_t i = 0; i < issued.signature.size(); ++i)
    {
        const char original = issued.signature[i];
        const std::size_t index = kBase64Alphabet.find (original);                 // npos for '='
        const char neighbour = kBase64Alphabet[index == std::string_view::npos ? 0 : (index + 1) % 64];

        for (const char replacement : { neighbour, original == 'A' ? 'B' : 'A', '*', ' ', '\0', '=' })
        {
            if (replacement == original)
                continue;
            std::string changed = issued.signature;
            changed[i] = replacement;
            CHECK_MSG (issued.status (issued.text, changed) == Status::BadSignature, "signature character %d -> %d", static_cast<int> (i), replacement);
        }

        std::string removed = issued.signature;
        removed.erase (i, 1);
        CHECK_MSG (issued.status (issued.text, removed) == Status::BadSignature, "signature character %d removed", static_cast<int> (i));

        std::string doubled = issued.signature;
        doubled.insert (i, 1, original);
        CHECK_MSG (issued.status (issued.text, doubled) == Status::BadSignature, "signature character %d doubled", static_cast<int> (i));
    }

    // The other case of every letter in the signature.
    for (std::size_t i = 0; i < issued.signature.size(); ++i)
    {
        std::string changed = issued.signature;
        const char c = changed[i];
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'))
        {
            changed[i] = static_cast<char> (c ^ 0x20);
            CHECK_MSG (issued.status (issued.text, changed) == Status::BadSignature, "signature character %d case", static_cast<int> (i));
        }
    }
}

/** Truncated, oversized and empty signatures, and signatures in the wrong encoding. */
void testSignatureSizes()
{
    const Issued issued;
    const Signature raw = signRaw (issued.store, issued.text);

    // Every length from nothing to twice the size, as bytes: only all 64 will do.
    {
        Bytes twice (raw.begin(), raw.end());
        twice.insert (twice.end(), raw.begin(), raw.end());
        twice.push_back (0);

        for (std::size_t n = 0; n <= twice.size(); ++n)
        {
            for (const bool padded : { true, false })
            {
                const std::string signature = base64 (twice.data(), n, padded);
                CHECK_MSG (issued.status (issued.text, signature) == (n == 64 ? Status::Valid : Status::BadSignature),
                           "%d signature bytes%s", static_cast<int> (n), padded ? "" : ", not padded");
                CHECK_MSG (verifySignature (issued.text, signature, issued.store.pub) == (n == 64),
                           "%d signature bytes%s", static_cast<int> (n), padded ? "" : ", not padded");
            }
        }
    }

    // Every length as text: all 88 characters, or the 86 without the padding.
    for (std::size_t n = 0; n <= issued.signature.size(); ++n)
        CHECK_MSG (issued.status (issued.text, issued.signature.substr (0, n)) == (n == 86 || n == 88 ? Status::Valid : Status::BadSignature),
                   "%d signature characters", static_cast<int> (n));

    // A signature that ends in a zero byte, with that byte left off, and one with a zero byte added.
    // If a short signature were filled up with zeros, or a long one cut to size, these would be
    // whole again. (About one signature in sixteen ends in a zero byte.)
    {
        bool found = false;
        for (int n = 0; n < 1000 && ! found; ++n)
        {
            const std::string text = join ({ "AMLIC1", kProduct, kKey, kMachine, "2026-12-02T13:39:00." + std::to_string (n) + "Z" });
            const Signature signature = signRaw (issued.store, text);
            if (signature[63] != 0)
                continue;

            found = true;
            Bytes longer (signature.begin(), signature.end());
            longer.push_back (0);

            CHECK_STATUS (issued.status (text, base64Of (signature)), Status::Valid);
            for (const bool padded : { true, false })
            {
                CHECK_STATUS (issued.status (text, base64 (signature.data(), 63, padded)), Status::BadSignature);
                CHECK_STATUS (issued.status (text, base64Of (longer, padded)), Status::BadSignature);
                CHECK (! verifySignature (text, base64 (signature.data(), 63, padded), issued.store.pub));
                CHECK (! verifySignature (text, base64Of (longer, padded), issued.store.pub));
            }
        }
        CHECK (found);
    }

    // Empty, or nothing but padding and white space.
    for (const std::string_view signature : { ""sv, std::string_view(), "="sv, "=="sv, "===="sv, " "sv, "\n"sv, "\0"sv, "A"sv, "AA=="sv })
        CHECK_MSG (issued.status (issued.text, signature) == Status::BadSignature, "\"%s\"", shown (signature).c_str());

    // Something before or after a complete signature.
    for (const std::string& signature : { issued.signature + "=", issued.signature + "==", issued.signature + "A", issued.signature + "AAAA",
                                          issued.signature + "AA==", issued.signature + " ", issued.signature + "\n", issued.signature + "\r\n",
                                          " " + issued.signature, "\n" + issued.signature, "=" + issued.signature, "AAAA" + issued.signature,
                                          issued.signature + issued.signature, issued.signature.substr (0, 86) + issued.signature,
                                          issued.signature.substr (0, 86) + "=", issued.signature.substr (0, 86) + "===",
                                          issued.signature.substr (0, 44) + "\n" + issued.signature.substr (44),     // wrapped as in a mail
                                          "\"" + issued.signature + "\"",
                                          issued.signature + std::string (1, '\0'), std::string (1, '\0') + issued.signature })
        CHECK_MSG (issued.status (issued.text, signature) == Status::BadSignature, "\"%s\"", shown (signature).c_str());

    // The right bytes in the wrong encoding: hex, raw, and the URL-safe alphabet.
    CHECK_STATUS (issued.status (issued.text, hexOf (raw.data(), raw.size())), Status::BadSignature);
    CHECK_STATUS (issued.status (issued.text, hexOf (raw.data(), raw.size(), true)), Status::BadSignature);
    CHECK_STATUS (issued.status (issued.text, std::string_view (reinterpret_cast<const char*> (raw.data()), raw.size())), Status::BadSignature);
    {
        // Take a licence whose signature has both '+' and '/' in it.
        bool found = false;
        for (int second = 0; second < 60 && ! found; ++second)
        {
            const std::string time = "2026-12-02T13:39:" + std::string (second < 10 ? "0" : "") + std::to_string (second) + "Z";
            const std::string text = join ({ "AMLIC1", kProduct, kKey, kMachine, time });
            const std::string signature = sign (issued.store, text);
            if (signature.find ('+') == std::string::npos || signature.find ('/') == std::string::npos)
                continue;

            found = true;
            std::string urlSafe = signature;
            std::replace (urlSafe.begin(), urlSafe.end(), '+', '-');
            std::replace (urlSafe.begin(), urlSafe.end(), '/', '_');
            CHECK_STATUS (issued.status (text, signature), Status::Valid);
            CHECK_STATUS (issued.status (text, urlSafe), Status::BadSignature);
            CHECK_STATUS (issued.status (text, urlSafe.substr (0, 86)), Status::BadSignature);
        }
        CHECK (found);
    }
}

/** A NUL is a character like any other: it never ends a text early. */
void testEmbeddedNul()
{
    const Issued issued;
    const std::string nul (1, '\0');

    // Keys.
    CHECK (notAKey (std::string (kKey) + nul));
    CHECK (notAKey (nul + std::string (kKey)));
    CHECK (notAKey (std::string (kKey.substr (0, 10)) + nul + std::string (kKey.substr (10))));
    CHECK (notAKey (std::string (kKey.substr (0, 19)) + nul));
    CHECK (notAKey (std::string (kKeyShown) + nul + "garbage"));
    CHECK (notAKey (std::string (20, '\0')));
    CHECK (notAKey (nul));

    // Licence text.
    {
        const auto licence = parseLicence ("AMLIC1|p\0q|\0|m\0|\0t"sv);
        CHECK (licence.has_value());
        if (licence)
        {
            CHECK (licence->productId == "p\0q"sv && licence->productId.size() == 3);
            CHECK (licence->key == "\0"sv && licence->key.size() == 1);     // one character, so not empty
            CHECK (licence->machineId == "m\0"sv && licence->machineId.size() == 2);
            CHECK (licence->signedAt == "\0t"sv && licence->signedAt.size() == 2);
        }
    }
    CHECK (! parses ("AMLIC1\0|a|b|c|d"sv));                        // not the version
    CHECK (! parses ("\0AMLIC1|a|b|c|d"sv));
    CHECK (! parses ("AMLIC1|a|b|c|d\0|e"sv));                      // six fields: the text does not end at the NUL
    CHECK (! parses ("AMLIC1|a|b|c\0|d|e"sv));
    CHECK (! parses ("AMLIC1|a|b|c\0d"sv));                         // and a NUL does not separate
    CHECK (! parses ("AMLIC1\0a\0b\0c\0d"sv));
    CHECK (! parses ("\0"sv));

    // A signature over the part before a NUL does not cover what follows it, and the reverse.
    {
        const std::string longer = issued.text + nul + "|more";
        CHECK_STATUS (issued.status (longer, issued.signature), Status::BadSignature);
        CHECK_STATUS (issued.status (issued.text + nul, issued.signature), Status::BadSignature);
        CHECK_STATUS (issued.status (issued.text, sign (issued.store, longer)), Status::BadSignature);
        CHECK_STATUS (issued.status (issued.text, sign (issued.store, issued.text + nul)), Status::BadSignature);
        CHECK (verifySignature (longer, sign (issued.store, longer), issued.store.pub));
        CHECK (verifySignature (nul, sign (issued.store, nul), issued.store.pub));
        CHECK (! verifySignature (nul, sign (issued.store, ""), issued.store.pub));
        CHECK (! verifySignature ("", sign (issued.store, nul), issued.store.pub));
        CHECK_STATUS (issued.statusOfSigned (longer), Status::BadFormat);                    // signed, but six fields
        CHECK_STATUS (issued.statusOfSigned (nul), Status::BadFormat);
    }

    // A correctly signed licence with a NUL inside a field: the comparison does not stop at it.
    {
        const std::string product = std::string (kProduct) + nul + "x";
        const std::string key = std::string (kKey) + nul;
        const std::string machine = std::string (kMachine) + nul + "x";

        const std::string nulInProduct = join ({ "AMLIC1", product, kKey, kMachine, kSignedAt });
        CHECK_STATUS (issued.statusOfSigned (nulInProduct), Status::WrongProduct);
        CHECK_STATUS (check (nulInProduct, sign (issued.store, nulInProduct), product, kKeyShown, kMachine, issued.store.pub), Status::Valid);

        const std::string nulInKey = join ({ "AMLIC1", kProduct, key, kMachine, kSignedAt });
        CHECK_STATUS (issued.statusOfSigned (nulInKey), Status::WrongKey);
        CHECK_STATUS (check (nulInKey, sign (issued.store, nulInKey), kProduct, key, kMachine, issued.store.pub), Status::WrongKey);

        const std::string nulInMachine = join ({ "AMLIC1", kProduct, kKey, machine, kSignedAt });
        CHECK_STATUS (issued.statusOfSigned (nulInMachine), Status::WrongMachine);
        CHECK_STATUS (check (nulInMachine, sign (issued.store, nulInMachine), kProduct, kKeyShown, machine, issued.store.pub), Status::Valid);

        const std::string nulInTime = join ({ "AMLIC1", kProduct, kKey, kMachine, std::string (kSignedAt) + nul });
        CHECK_STATUS (issued.statusOfSigned (nulInTime), Status::Valid);                      // the time is not interpreted
        CHECK_STATUS (issued.status (nulInTime, issued.signature), Status::BadSignature);

        const std::string nulInVersion = join ({ "AMLIC1" + nul, kProduct, kKey, kMachine, kSignedAt });
        CHECK_STATUS (issued.statusOfSigned (nulInVersion), Status::BadFormat);
    }

    // A NUL in what the plug-in passes in.
    CHECK_STATUS (check (issued.text, issued.signature, std::string (kProduct) + nul, kKeyShown, kMachine, issued.store.pub), Status::WrongProduct);
    CHECK_STATUS (check (issued.text, issued.signature, kProduct, std::string (kKeyShown) + nul, kMachine, issued.store.pub), Status::WrongKey);
    CHECK_STATUS (check (issued.text, issued.signature, kProduct, nul + std::string (kKeyShown), kMachine, issued.store.pub), Status::WrongKey);
    CHECK_STATUS (check (issued.text, issued.signature, kProduct, kKeyShown, std::string (kMachine) + nul, issued.store.pub), Status::WrongMachine);
    CHECK_STATUS (check (issued.text, issued.signature, kProduct, kKeyShown, nul + std::string (kMachine), issued.store.pub), Status::WrongMachine);

    // A NUL in the signature.
    for (std::size_t at : { std::size_t { 0 }, std::size_t { 1 }, std::size_t { 44 }, std::size_t { 86 }, std::size_t { 88 } })
    {
        std::string signature = issued.signature;
        signature.insert (at, nul);
        CHECK_MSG (issued.status (issued.text, signature) == Status::BadSignature, "NUL at %d", static_cast<int> (at));
        signature = issued.signature;
        if (at < signature.size())
        {
            signature[at] = '\0';
            CHECK_MSG (issued.status (issued.text, signature) == Status::BadSignature, "NUL for character %d", static_cast<int> (at));
        }
    }

    // Encodings.
    CHECK (! base64Decode (std::string ("Zm9v") + nul).has_value());
    CHECK (! base64Decode (nul + "Zm9v").has_value());
    CHECK (! base64Decode (std::string ("Zm") + nul + "v").has_value());
    CHECK (! hexDecode (std::string ("00") + nul + nul).has_value());
    CHECK (! hexDecode (nul + nul).has_value());
}

/** Text of a megabyte goes through every function without trouble. */
void testLongInput()
{
    constexpr std::size_t kLong = std::size_t { 1 } << 20;
    const Issued issued;
    const std::string As (kLong, 'A');

    // Keys.
    CHECK (notAKey (As));
    CHECK (notAKey (std::string (kLong, '-')));
    CHECK (notAKey (std::string (kLong, '\0')));
    CHECK (keyIs (std::string (kLong, '-') + std::string (kKey) + std::string (kLong, ' '), kKey));
    CHECK (formatKey (As) == As);

    // Licence text.
    CHECK (! parses (As));
    CHECK (! parses (std::string (kLong, '|')));
    CHECK (! parses ("AMLIC1|a|b|c|d" + std::string (kLong, '|')));
    CHECK (! parses (As + "|a|b|c|d"));
    {
        const auto licence = parseLicence ("AMLIC1|" + As + "|k|" + As + "|t");
        CHECK (licence.has_value() && licence->productId == As && licence->key == "k" && licence->machineId == As && licence->signedAt == "t");
    }

    // Encodings.
    {
        const auto zeros = base64Decode (As);
        CHECK (zeros.has_value() && zeros->size() == kLong / 4 * 3 && std::count (zeros->begin(), zeros->end(), 0) == static_cast<std::ptrdiff_t> (zeros->size()));
        CHECK (! base64Decode (As + "A").has_value());              // one character too many for whole bytes
        CHECK (! base64Decode (As + "*").has_value());
        CHECK (! base64Decode (std::string (kLong, '=')).has_value());
        CHECK (! base64Decode (std::string (kLong, ' ')).has_value());

        const auto bytes = hexDecode (As);
        CHECK (bytes.has_value() && bytes->size() == kLong / 2 && std::count (bytes->begin(), bytes->end(), 0xaa) == static_cast<std::ptrdiff_t> (bytes->size()));
        CHECK (! hexDecode (As + "A").has_value());
        CHECK (! hexDecode (As + "G0").has_value());
        CHECK (! hexDecode (std::string (kLong, 'g')).has_value());
    }

    // Signature and check: a long text, a long signature, both, and long values to compare with.
    CHECK (! verifySignature (As, issued.signature, issued.store.pub));
    CHECK (! verifySignature (issued.text, As, issued.store.pub));
    CHECK (! verifySignature (As, As, issued.store.pub));
    CHECK (verifySignature (As, sign (issued.store, As), issued.store.pub));
    CHECK_STATUS (issued.status (As, issued.signature), Status::BadSignature);
    CHECK_STATUS (issued.status (issued.text, As), Status::BadSignature);
    CHECK_STATUS (issued.status (issued.text, issued.signature + As), Status::BadSignature);
    CHECK_STATUS (issued.status (As, As), Status::BadSignature);
    CHECK_STATUS (check (As, As, As, As, As), Status::BadSignature);
    CHECK_STATUS (issued.statusOfSigned (As), Status::BadFormat);
    CHECK_STATUS (issued.statusOfSigned (std::string (kLong, '|')), Status::BadFormat);
    CHECK_STATUS (issued.statusOfSigned (issued.text + std::string (kLong, '|')), Status::BadFormat);
    CHECK_STATUS (check (issued.text, issued.signature, As, kKeyShown, kMachine, issued.store.pub), Status::WrongProduct);
    CHECK_STATUS (check (issued.text, issued.signature, kProduct, As, kMachine, issued.store.pub), Status::WrongKey);
    CHECK_STATUS (check (issued.text, issued.signature, kProduct, kKeyShown, As, issued.store.pub), Status::WrongMachine);
    CHECK_STATUS (check (issued.text, issued.signature, kProduct, std::string (kLong, ' ') + std::string (kKeyShown), kMachine, issued.store.pub), Status::Valid);

    // A licence that really is that long, correctly signed.
    {
        const std::string text = join ({ "AMLIC1", kProduct, kKey, As, kSignedAt });
        const std::string signature = sign (issued.store, text);
        CHECK_STATUS (check (text, signature, kProduct, kKeyShown, As, issued.store.pub), Status::Valid);
        CHECK_STATUS (check (text, signature, kProduct, kKeyShown, kMachine, issued.store.pub), Status::WrongMachine);
        CHECK_STATUS (check (text, signature, kProduct, kKeyShown, As + "A", issued.store.pub), Status::WrongMachine);

        std::string changed = text;
        changed[text.size() / 2] = 'B';
        CHECK_STATUS (check (changed, signature, kProduct, kKeyShown, As, issued.store.pub), Status::BadSignature);
        changed = text;
        changed.back() = 'z';
        CHECK_STATUS (check (changed, signature, kProduct, kKeyShown, As, issued.store.pub), Status::BadSignature);
    }
}

/** check() and verifySignature() work on the caller's text and fixed buffers: no allocation, so
    nothing that can fail for want of memory. */
void testNoAllocation()
{
    const Issued issued;
    const std::string otherProduct = join ({ "AMLIC1", kOtherProduct, kKey, kMachine, kSignedAt });
    const std::string otherProductSignature = sign (issued.store, otherProduct);
    const std::string notALicence = "AMLIC1|only|four|fields";
    const std::string notALicenceSignature = sign (issued.store, notALicence);
    const std::string longText (100000, '|'), longSignature (100000, 'A');

    std::array<Status, 8> status {};
    bool verified = false;
    long allocations = 0;
    {
        const testutil::AllocGuard guard;
        status[0] = check (issued.text, issued.signature, kProduct, kKeyShown, kMachine, issued.store.pub);
        status[1] = check (notALicence, notALicenceSignature, kProduct, kKeyShown, kMachine, issued.store.pub);
        status[2] = check (issued.text, issued.signature, kProduct, kKeyShown, kMachine);
        status[3] = check (otherProduct, otherProductSignature, kProduct, kKeyShown, kMachine, issued.store.pub);
        status[4] = check (issued.text, issued.signature, kProduct, kOtherKey, kMachine, issued.store.pub);
        status[5] = check (issued.text, issued.signature, kProduct, kKeyShown, kOtherMachine, issued.store.pub);
        status[6] = check (longText, longSignature, kProduct, kKeyShown, kMachine, issued.store.pub);
        status[7] = check (issued.text, issued.signature, kProduct, "not a key", kMachine, issued.store.pub);
        verified = verifySignature (issued.text, issued.signature, issued.store.pub);
        for (const Status s : status)
            (void) describe (s);
        (void) storePublicKey();
        allocations = guard.count();
    }
    CHECK_MSG (allocations == 0, "%ld allocations", allocations);
    CHECK (verified);
    CHECK_STATUS (status[0], Status::Valid);
    CHECK_STATUS (status[1], Status::BadFormat);
    CHECK_STATUS (status[2], Status::BadSignature);
    CHECK_STATUS (status[3], Status::WrongProduct);
    CHECK_STATUS (status[4], Status::WrongKey);
    CHECK_STATUS (status[5], Status::WrongMachine);
    CHECK_STATUS (status[6], Status::BadSignature);
    CHECK_STATUS (status[7], Status::WrongKey);
}

/** Arbitrary bytes into every function, and a valid licence damaged at random. Run under the
    address and undefined-behaviour sanitisers this is also the check that nothing reads or
    writes out of bounds. */
void testRandomInput()
{
    const Issued issued;
    std::mt19937 rng (20261202);
    const auto below = [&rng] (std::size_t n) { return static_cast<std::size_t> (rng() % n); };
    const auto randomText = [&] (std::string_view alphabet, std::size_t maxLength)
    {
        std::string text (below (maxLength + 1), '\0');
        for (char& c : text)
            c = alphabet.empty() ? static_cast<char> (rng() & 0xff) : alphabet[below (alphabet.size())];
        return text;
    };

    // --- Arbitrary bytes, and bytes from the alphabets the functions read.
    const std::string_view alphabets[] = { ""sv, kBase64Alphabet, "ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789abcdef- "sv, "0123456789abcdefABCDEF"sv,
                                           "AMLIC1|x"sv, "Ag=="sv, "|"sv };
    // What each function should make of a text, worked out here in the plainest way.
    const auto expectedKey = [] (std::string_view text) -> std::optional<std::string>
    {
        std::string key;
        for (const char c : text)
        {
            if (c == '-' || c == ' ')
                continue;
            if (c >= 'a' && c <= 'z')
                key += static_cast<char> (c - 'a' + 'A');
            else if ((c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9'))
                key += c;
            else
                return std::nullopt;
        }
        if (key.size() != 20)
            return std::nullopt;
        return key;
    };
    const auto expectedFields = [] (std::string_view text) -> std::optional<std::vector<std::string>>
    {
        std::vector<std::string> fields (1);
        for (const char c : text)
        {
            if (c == '|')
                fields.emplace_back();
            else
                fields.back() += c;
        }
        if (fields.size() != 5 || fields[0] != "AMLIC1")
            return std::nullopt;
        for (const auto& field : fields)
            if (field.empty())
                return std::nullopt;
        return fields;
    };

    int badKeys = 0, badLicences = 0, badBase64 = 0, badHex = 0, notRejected = 0;
    int keys = 0, licences = 0, base64Texts = 0, hexTexts = 0;

    for (int i = 0; i < 20000; ++i)
    {
        const std::string_view alphabet = alphabets[below (std::size (alphabets))];
        std::string a = randomText (alphabet, i % 4 == 0 ? 300 : 30);
        const std::string b = randomText (alphabet, 120);
        if (i % 16 == 5)
        {
            a = formatKey (randomText ("ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789abcxyz", 20));      // often a key
            a += randomText (" -x", 2);                 // a statement of its own: the same texts with every compiler
        }
        else if (i % 16 == 9)
        {
            a = below (8) == 0 ? "AMLIC2" : "AMLIC1";                                   // often a licence
            for (std::size_t more = 3 + below (3); more > 0; --more)                    // four to six fields in all
                a += "|" + randomText ("ab 1", 3);
        }

        // Keys.
        const auto key = normaliseKey (a);
        keys += key.has_value();
        badKeys += key != expectedKey (a);
        badKeys += key ? (formatKey (a).size() != 23 || normaliseKey (formatKey (a)) != key) : formatKey (a) != a;

        // Licence text.
        const auto licence = parseLicence (a);
        const auto fields = expectedFields (a);
        licences += licence.has_value();
        badLicences += licence.has_value() != fields.has_value();
        if (licence && fields)
            badLicences += licence->version != (*fields)[0] || licence->productId != (*fields)[1] || licence->key != (*fields)[2]
                           || licence->machineId != (*fields)[3] || licence->signedAt != (*fields)[4];

        // Encodings: whatever decodes is a spelling of its bytes.
        if (const auto bytes = base64Decode (a))
        {
            ++base64Texts;
            badBase64 += a != base64Of (*bytes, true) && a != base64Of (*bytes, false);
        }
        if (const auto bytes = hexDecode (a))
        {
            ++hexTexts;
            std::string lower = a;
            for (char& c : lower)
                if (c >= 'A' && c <= 'F')
                    c = static_cast<char> (c - 'A' + 'a');
            badHex += hexOf (bytes->data(), bytes->size()) != lower;
        }

        // Signature and check. A random signature is thrown out before any curve arithmetic, so
        // these are cheap; the ones that go all the way are run for every sixteenth text.
        notRejected += verifySignature (a, b, issued.store.pub) || verifySignature (a, b, storePublicKey());
        notRejected += check (a, b, kProduct, kKeyShown, kMachine, issued.store.pub) != Status::BadSignature;
        notRejected += check (issued.text, b, kProduct, kKeyShown, kMachine, issued.store.pub) != Status::BadSignature;
        notRejected += check (a, b, a, b, a) != Status::BadSignature;
        if (i % 16 == 0)
        {
            notRejected += check (a, issued.signature, a, b, a, issued.store.pub) != Status::BadSignature;
            notRejected += check (issued.text, issued.signature, a, kKeyShown, kMachine, issued.store.pub) != Status::WrongProduct;
            notRejected += check (issued.text, issued.signature, kProduct, kKeyShown, a, issued.store.pub) != Status::WrongMachine;
            notRejected += check (issued.text, issued.signature, kProduct, a, kMachine, issued.store.pub)
                           != (expectedKey (a) == std::string (kKey) ? Status::Valid : Status::WrongKey);
        }
    }
    CHECK_MSG (badKeys == 0, "%d", badKeys);
    CHECK_MSG (badLicences == 0, "%d", badLicences);
    CHECK_MSG (badBase64 == 0, "%d", badBase64);
    CHECK_MSG (badHex == 0, "%d", badHex);
    CHECK_MSG (notRejected == 0, "%d", notRejected);
    CHECK_MSG (keys > 0 && licences > 0 && base64Texts > 0 && hexTexts > 0,          // the accepting side was exercised too
               "%d keys, %d licences, %d base64, %d hex", keys, licences, base64Texts, hexTexts);

    // --- Signatures of the right size but made of random bytes: these reach the Ed25519 check.
    {
        int accepted = 0;
        for (int i = 0; i < 300; ++i)
        {
            Signature random;
            for (auto& byte : random)
                byte = static_cast<std::uint8_t> (rng() & 0xff);
            if (i % 2 == 0)
                random[63] = static_cast<std::uint8_t> (random[63] & 0x0f);     // S below the group order, so that part passes
            accepted += issued.status (issued.text, base64Of (random, i % 3 != 0)) != Status::BadSignature;
        }
        CHECK (accepted == 0);
    }

    // --- A valid licence and signature damaged at random. It stays Valid only if nothing was
    // changed (the signature may lose its padding); any change at all gives BadSignature.
    {
        const std::string unpadded = issued.signature.substr (0, 86);
        const auto damage = [&] (std::string text)
        {
            for (std::size_t edits = 1 + below (3); edits > 0; --edits)
            {
                switch (below (7))
                {
                    case 0: if (! text.empty()) text[below (text.size())] = static_cast<char> (rng() & 0xff); break;
                    case 1: text.insert (below (text.size() + 1), 1, static_cast<char> (rng() & 0xff)); break;
                    case 2: if (! text.empty()) text.erase (below (text.size()), 1); break;
                    case 3: text.resize (below (text.size() + 1)); break;
                    case 4: if (! text.empty()) { char& c = text[below (text.size())]; c = static_cast<char> (c ^ (1 << below (8))); } break;
                    case 5: text += text.substr (below (text.size() + 1)); break;
                    default: if (text.size() > 1) std::swap (text[below (text.size())], text[below (text.size())]); break;
                }
            }
            return text;
        };

        int wrong = 0, stillValid = 0;
        for (int i = 0; i < 3000; ++i)
        {
            const std::string text = i % 3 == 1 ? issued.text : damage (issued.text);
            const std::string signature = i % 3 == 0 ? issued.signature : damage (issued.signature);
            const bool untouched = text == issued.text && (signature == issued.signature || signature == unpadded);
            const Status status = issued.status (text, signature);

            stillValid += untouched;
            wrong += status != (untouched ? Status::Valid : Status::BadSignature);
        }
        CHECK_MSG (wrong == 0, "%d", wrong);
        CHECK (stillValid < 300);                                   // nearly all of them really were damaged
    }
}

void testDescribe()
{
    const Status all[] = { Status::Valid, Status::BadFormat, Status::BadSignature, Status::WrongProduct, Status::WrongKey, Status::WrongMachine };

    for (const Status status : all)
    {
        const char* const text = describe (status);
        CHECK (text != nullptr);
        if (text == nullptr)
            continue;

        const std::string_view reason = text;
        CHECK_MSG (reason.size() >= 10 && reason.size() <= 100, "\"%s\"", text);       // a short sentence, not a code
        CHECK_MSG (reason.find (' ') != std::string_view::npos, "\"%s\"", text);
        CHECK_MSG (std::all_of (reason.begin(), reason.end(), [] (char c) { return c >= 0x20 && c < 0x7f; }), "\"%s\"", text);
        CHECK_MSG (describe (status) == text, "\"%s\"", text);                          // the same text every time

        for (const Status other : all)
            if (other != status)
                CHECK_MSG (reason != describe (other), "\"%s\"", text);
    }

    // A value that is none of the six still gets a text.
    const char* const unknown = describe (static_cast<Status> (1234));
    CHECK (unknown != nullptr && std::strlen (unknown) > 0);
    const char* const negative = describe (static_cast<Status> (-1));
    CHECK (negative != nullptr && std::strlen (negative) > 0);
}

} // namespace

int main()
{
    testNormaliseKey();
    testFormatKey();
    testParseLicence();
    testBase64();
    testHex();
    testStorePublicKey();
    testRfc8032();
    testVerifySignature();
    testSmallOrderKeys();
    testCheckStatuses();
    testTampering();
    testSignatureSizes();
    testEmbeddedNul();
    testLongInput();
    testNoAllocation();
    testRandomInput();
    testDescribe();

    return testutil::finish ("test_licence");
}
