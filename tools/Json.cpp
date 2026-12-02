#include "Json.h"

#include <clocale>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iterator>

#include "FloatUtil.h"

namespace lufsmaxx::tools {

namespace {

constexpr int kMaxDepth = 200;

const Json& nullValue()
{
    static const Json value;
    return value;
}

const std::string& emptyString()
{
    static const std::string value;
    return value;
}

/** The decimal point of the current C numeric locale if it is not ".", else nullptr.
    The tools never change the locale; this only matters when the code runs inside a process that did. */
const char* foreignDecimalPoint()
{
    const std::lconv* lc = std::localeconv();
    if (lc == nullptr || lc->decimal_point == nullptr || lc->decimal_point[0] == '\0')
        return nullptr;
    return std::strcmp (lc->decimal_point, ".") == 0 ? nullptr : lc->decimal_point;
}

/** Converts a complete JSON number token. False if the C library does not accept all of it. */
bool tokenToDouble (const std::string& token, double& value)
{
    char* end = nullptr;
    value = std::strtod (token.c_str(), &end);
    if (end == token.c_str() + token.size())
        return true;

    if (const char* point = foreignDecimalPoint())
    {
        std::string local = token;
        const auto dot = local.find ('.');
        if (dot != std::string::npos)
            local.replace (dot, 1, point);
        value = std::strtod (local.c_str(), &end);
        return end == local.c_str() + local.size();
    }
    return false;
}

/** printf output -> JSON number text (only differs under a locale with another decimal point). */
std::string printedNumber (const char* printed)
{
    std::string text = printed;
    if (const char* point = foreignDecimalPoint())
    {
        const auto at = text.find (point);
        if (at != std::string::npos)
            text.replace (at, std::strlen (point), ".");
    }
    return text;
}

void appendUtf8 (std::string& out, unsigned long cp)
{
    if (cp < 0x80)
    {
        out += static_cast<char> (cp);
    }
    else if (cp < 0x800)
    {
        out += static_cast<char> (0xC0 | (cp >> 6));
        out += static_cast<char> (0x80 | (cp & 0x3F));
    }
    else if (cp < 0x10000)
    {
        out += static_cast<char> (0xE0 | (cp >> 12));
        out += static_cast<char> (0x80 | ((cp >> 6) & 0x3F));
        out += static_cast<char> (0x80 | (cp & 0x3F));
    }
    else
    {
        out += static_cast<char> (0xF0 | (cp >> 18));
        out += static_cast<char> (0x80 | ((cp >> 12) & 0x3F));
        out += static_cast<char> (0x80 | ((cp >> 6) & 0x3F));
        out += static_cast<char> (0x80 | (cp & 0x3F));
    }
}

void writeString (std::string& out, std::string_view text)
{
    out += '"';
    for (const char c : text)
    {
        switch (c)
        {
            case '"':  out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\b': out += "\\b"; break;
            case '\f': out += "\\f"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if (static_cast<unsigned char> (c) < 0x20)
                {
                    char escaped[8];
                    std::snprintf (escaped, sizeof (escaped), "\\u%04x", static_cast<unsigned> (static_cast<unsigned char> (c)));
                    out += escaped;
                }
                else
                {
                    out += c;
                }
        }
    }
    out += '"';
}

bool isContainer (const Json& j) noexcept { return j.isArray() || j.isObject(); }

void newLine (std::string& out, int indent, int level)
{
    out += '\n';
    out.append (static_cast<std::size_t> (indent) * static_cast<std::size_t> (level), ' ');
}

void writeValue (std::string& out, const Json& j, int indent, int level)
{
    const bool pretty = indent >= 0;
    switch (j.type())
    {
        case Json::Type::Null:   out += "null"; break;
        case Json::Type::Bool:   out += j.asBool() ? "true" : "false"; break;
        case Json::Type::Number: out += Json::formatNumber (j.asNumber(), j.isSinglePrecision()); break;
        case Json::Type::String: writeString (out, j.asString()); break;

        case Json::Type::Array:
        {
            if (j.size() == 0) { out += "[]"; break; }
            bool multiLine = false;
            if (pretty)
                for (std::size_t i = 0; i < j.size() && ! multiLine; ++i)
                    multiLine = isContainer (j.at (i));

            out += '[';
            for (std::size_t i = 0; i < j.size(); ++i)
            {
                if (i > 0) out += (pretty && ! multiLine) ? ", " : ",";
                if (multiLine) newLine (out, indent, level + 1);
                writeValue (out, j.at (i), indent, level + 1);
            }
            if (multiLine) newLine (out, indent, level);
            out += ']';
            break;
        }

        case Json::Type::Object:
        {
            if (j.size() == 0) { out += "{}"; break; }
            out += '{';
            for (std::size_t i = 0; i < j.size(); ++i)
            {
                if (i > 0) out += ',';
                if (pretty) newLine (out, indent, level + 1);
                writeString (out, j.keyAt (i));
                out += pretty ? ": " : ":";
                writeValue (out, j.at (i), indent, level + 1);
            }
            if (pretty) newLine (out, indent, level);
            out += '}';
            break;
        }
    }
}

} // namespace

//==============================================================================
std::string JsonError::toString() const
{
    return "line " + std::to_string (line) + ", column " + std::to_string (column) + ": " + message;
}

//==============================================================================
const char* Json::typeName() const noexcept
{
    switch (type_)
    {
        case Type::Null:   return "null";
        case Type::Bool:   return "a boolean";
        case Type::Number: return "a number";
        case Type::String: return "a string";
        case Type::Array:  return "an array";
        case Type::Object: return "an object";
    }
    return "null";
}

const std::string& Json::asString() const noexcept
{
    return type_ == Type::String ? string_ : emptyString();
}

const Json& Json::at (std::size_t i) const noexcept
{
    return i < items_.size() ? items_[i] : nullValue();
}

const std::string& Json::keyAt (std::size_t i) const noexcept
{
    return i < keys_.size() ? keys_[i] : emptyString();
}

const Json* Json::find (std::string_view key) const noexcept
{
    for (std::size_t i = 0; i < keys_.size(); ++i)
        if (keys_[i] == key)
            return &items_[i];
    return nullptr;
}

Json* Json::find (std::string_view key) noexcept
{
    for (std::size_t i = 0; i < keys_.size(); ++i)
        if (keys_[i] == key)
            return &items_[i];
    return nullptr;
}

Json& Json::set (std::string_view key, Json value)
{
    if (type_ != Type::Object)
        *this = object();

    if (Json* existing = find (key))
    {
        *existing = std::move (value);
        return *existing;
    }
    keys_.emplace_back (key);
    items_.push_back (std::move (value));
    return items_.back();
}

Json& Json::push (Json value)
{
    if (type_ != Type::Array)
        *this = array();

    items_.push_back (std::move (value));
    return items_.back();
}

std::string Json::dump (int indent) const
{
    std::string out;
    writeValue (out, *this, indent, 0);
    return out;
}

std::string Json::formatNumber (double value, bool singlePrecision)
{
    if (! std::isfinite (value))
        return "null";
    if (value == 0.0)
        return std::signbit (value) ? "-0" : "0";

    // Reads `text` back the way the parser does and compares with the value being written.
    const auto readsBack = [value, singlePrecision] (const std::string& text)
    {
        double back = 0.0;
        if (! tokenToDouble (text, back))
            return false;
        return singlePrecision ? narrowToFloat (back) == narrowToFloat (value) : back == value;
    };

    // Fewest significant digits that survive the round trip (at most 9 for float, 17 for double).
    char printed[64];
    const int maxDigits = singlePrecision ? 9 : 17;
    int digits = 1;
    std::string scientific;
    for (;; ++digits)
    {
        std::snprintf (printed, sizeof (printed), "%.*e", digits - 1, value);
        scientific = printedNumber (printed);
        if (digits >= maxDigits || readsBack (scientific))
            break;
    }

    // Plain decimal notation with the same digits where that stays short.
    const auto e = scientific.find ('e');
    const int exponent = e == std::string::npos ? 0 : std::atoi (scientific.c_str() + e + 1);
    if (exponent >= -5 && exponent <= 15)
    {
        const int decimals = digits - 1 - exponent > 0 ? digits - 1 - exponent : 0;
        std::snprintf (printed, sizeof (printed), "%.*f", decimals, value);
        std::string fixed = printedNumber (printed);
        if (readsBack (fixed))
            return fixed;
    }
    return scientific;
}

bool operator== (const Json& a, const Json& b) noexcept
{
    if (a.type_ != b.type_)
        return false;

    switch (a.type_)
    {
        case Json::Type::Null:   return true;
        case Json::Type::Bool:   return a.bool_ == b.bool_;
        case Json::Type::Number: return a.number_ == b.number_;
        case Json::Type::String: return a.string_ == b.string_;

        case Json::Type::Array:
            if (a.items_.size() != b.items_.size()) return false;
            for (std::size_t i = 0; i < a.items_.size(); ++i)
                if (! (a.items_[i] == b.items_[i])) return false;
            return true;

        case Json::Type::Object:
            if (a.items_.size() != b.items_.size()) return false;
            for (std::size_t i = 0; i < a.keys_.size(); ++i)
            {
                const Json* other = b.find (a.keys_[i]);
                if (other == nullptr || ! (a.items_[i] == *other)) return false;
            }
            return true;
    }
    return false;
}

//==============================================================================
struct Json::Parser
{
    explicit Parser (std::string_view text) : text_ (text) {}

    bool run (Json& out, JsonError& error)
    {
        // A UTF-8 byte order mark is not JSON, but editors add one; skip it.
        if (text_.size() >= 3 && text_.substr (0, 3) == "\xEF\xBB\xBF")
            pos_ = start_ = 3;

        Json value;
        skipSpace();
        bool ok = parseValue (value);
        if (ok)
        {
            skipSpace();
            if (pos_ != text_.size())
                ok = fail (pos_, "unexpected text after the end of the JSON value");
        }

        if (! ok)
        {
            out = Json();
            error.message = message_;
            error.offset = errorAt_;
            error.line = 1;
            error.column = 1;
            for (std::size_t i = start_; i < errorAt_ && i < text_.size(); ++i)
            {
                const auto c = static_cast<unsigned char> (text_[i]);
                if (c == '\n')              { ++error.line; error.column = 1; }
                else if ((c & 0xC0) != 0x80) ++error.column;    // UTF-8 continuation bytes do not advance
            }
            return false;
        }

        out = std::move (value);
        return true;
    }

private:
    bool fail (std::size_t at, std::string message)
    {
        if (message_.empty())
        {
            message_ = std::move (message);
            errorAt_ = at;
        }
        return false;
    }

    bool atEnd() const noexcept { return pos_ >= text_.size(); }
    char peek() const noexcept  { return text_[pos_]; }

    void skipSpace() noexcept
    {
        while (! atEnd() && (peek() == ' ' || peek() == '\t' || peek() == '\n' || peek() == '\r'))
            ++pos_;
    }

    static std::string show (char c)
    {
        const auto u = static_cast<unsigned char> (c);
        if (u >= 0x20 && u < 0x7F)
            return std::string ("'") + c + "'";
        char code[16];
        std::snprintf (code, sizeof (code), "byte 0x%02X", static_cast<unsigned> (u));
        return code;
    }

    bool parseValue (Json& out)
    {
        if (atEnd())
            return fail (pos_, "unexpected end of input: a value is missing");

        const char c = peek();
        if (c == '{') return parseObject (out);
        if (c == '[') return parseArray (out);
        if (c == '"')
        {
            out.type_ = Type::String;
            return parseString (out.string_);
        }
        if (c == '-' || (c >= '0' && c <= '9'))
            return parseNumber (out);
        if (c == 't') return parseLiteral ("true", Json (true), out);
        if (c == 'f') return parseLiteral ("false", Json (false), out);
        if (c == 'n') return parseLiteral ("null", Json(), out);
        return fail (pos_, "unexpected " + show (c) + ": expected a value");
    }

    bool parseLiteral (std::string_view word, Json value, Json& out)
    {
        if (text_.substr (pos_, word.size()) != word)
            return fail (pos_, "invalid literal: expected '" + std::string (word) + "'");
        pos_ += word.size();
        out = std::move (value);
        return true;
    }

    bool parseNumber (Json& out)
    {
        const std::size_t begin = pos_;
        const auto digit = [this] { return ! atEnd() && peek() >= '0' && peek() <= '9'; };

        if (peek() == '-')
            ++pos_;
        if (! digit())
            return fail (begin, "invalid number: a digit must follow '-'");
        if (peek() == '0')
        {
            ++pos_;
            if (digit())
                return fail (begin, "invalid number: leading zeros are not allowed");
        }
        else
        {
            while (digit()) ++pos_;
        }
        if (! atEnd() && peek() == '.')
        {
            ++pos_;
            if (! digit())
                return fail (begin, "invalid number: a digit must follow the decimal point");
            while (digit()) ++pos_;
        }
        if (! atEnd() && (peek() == 'e' || peek() == 'E'))
        {
            ++pos_;
            if (! atEnd() && (peek() == '+' || peek() == '-'))
                ++pos_;
            if (! digit())
                return fail (begin, "invalid number: the exponent has no digits");
            while (digit()) ++pos_;
        }

        double value = 0.0;
        if (! tokenToDouble (std::string (text_.substr (begin, pos_ - begin)), value))
            return fail (begin, "invalid number");
        if (! std::isfinite (value))
            return fail (begin, "number out of range");

        out = Json (value);
        return true;
    }

    bool parseHex4 (unsigned long& value)
    {
        if (text_.size() - pos_ < 4)
            return false;
        value = 0;
        for (int i = 0; i < 4; ++i)
        {
            const char c = text_[pos_ + static_cast<std::size_t> (i)];
            unsigned long d = 0;
            if (c >= '0' && c <= '9')      d = static_cast<unsigned long> (c - '0');
            else if (c >= 'a' && c <= 'f') d = static_cast<unsigned long> (c - 'a' + 10);
            else if (c >= 'A' && c <= 'F') d = static_cast<unsigned long> (c - 'A' + 10);
            else return false;
            value = value * 16 + d;
        }
        pos_ += 4;
        return true;
    }

    /** pos_ is at the opening quote. */
    bool parseString (std::string& out)
    {
        const std::size_t open = pos_;
        ++pos_;
        out.clear();

        for (;;)
        {
            if (atEnd())
                return fail (open, "unterminated string");

            const char c = peek();
            if (c == '"')
            {
                ++pos_;
                return true;
            }
            if (static_cast<unsigned char> (c) < 0x20)
                return fail (pos_, c == '\n' || c == '\r' ? "line break inside a string (the closing quote is missing, or use \\n)"
                                                          : "control character inside a string (write it as \\uXXXX)");
            if (c != '\\')
            {
                out += c;
                ++pos_;
                continue;
            }

            const std::size_t escape = pos_;
            ++pos_;
            if (atEnd())
                return fail (open, "unterminated string");

            const char e = peek();
            ++pos_;
            switch (e)
            {
                case '"':  out += '"'; break;
                case '\\': out += '\\'; break;
                case '/':  out += '/'; break;
                case 'b':  out += '\b'; break;
                case 'f':  out += '\f'; break;
                case 'n':  out += '\n'; break;
                case 'r':  out += '\r'; break;
                case 't':  out += '\t'; break;
                case 'u':
                {
                    unsigned long cp = 0;
                    if (! parseHex4 (cp))
                        return fail (escape, "invalid \\u escape: four hexadecimal digits expected");

                    if (cp >= 0xDC00 && cp <= 0xDFFF)
                        return fail (escape, "invalid \\u escape: low surrogate without a high surrogate before it");

                    if (cp >= 0xD800 && cp <= 0xDBFF)
                    {
                        unsigned long low = 0;
                        if (text_.substr (pos_, 2) != "\\u")
                            return fail (escape, "invalid \\u escape: high surrogate without a low surrogate after it");
                        pos_ += 2;
                        if (! parseHex4 (low) || low < 0xDC00 || low > 0xDFFF)
                            return fail (escape, "invalid \\u escape: high surrogate without a low surrogate after it");
                        cp = 0x10000 + ((cp - 0xD800) << 10) + (low - 0xDC00);
                    }
                    appendUtf8 (out, cp);
                    break;
                }
                default:
                    return fail (escape, "invalid escape sequence in a string");
            }
        }
    }

    bool parseArray (Json& out)
    {
        if (++depth_ > kMaxDepth)
            return fail (pos_, "nested more than " + std::to_string (kMaxDepth) + " levels deep");

        out.type_ = Type::Array;
        ++pos_;
        skipSpace();
        if (! atEnd() && peek() == ']')
        {
            ++pos_;
            --depth_;
            return true;
        }

        for (;;)
        {
            skipSpace();
            if (! atEnd() && peek() == ']')
                return fail (pos_, "unexpected ']': a value must follow ',' (trailing commas are not allowed)");

            Json element;
            if (! parseValue (element))
                return false;
            out.items_.push_back (std::move (element));

            skipSpace();
            if (atEnd())
                return fail (pos_, "unexpected end of input: ',' or ']' expected");
            const char c = peek();
            if (c == ',') { ++pos_; continue; }
            if (c == ']') { ++pos_; --depth_; return true; }
            return fail (pos_, "unexpected " + show (c) + ": ',' or ']' expected");
        }
    }

    bool parseObject (Json& out)
    {
        if (++depth_ > kMaxDepth)
            return fail (pos_, "nested more than " + std::to_string (kMaxDepth) + " levels deep");

        out.type_ = Type::Object;
        ++pos_;
        skipSpace();
        if (! atEnd() && peek() == '}')
        {
            ++pos_;
            --depth_;
            return true;
        }

        for (;;)
        {
            skipSpace();
            if (atEnd())
                return fail (pos_, "unexpected end of input: a member name in double quotes expected");
            if (peek() == '}')
                return fail (pos_, "unexpected '}': a member must follow ',' (trailing commas are not allowed)");
            if (peek() != '"')
                return fail (pos_, "unexpected " + show (peek()) + ": a member name in double quotes expected");

            const std::size_t keyAt = pos_;
            std::string key;
            if (! parseString (key))
                return false;
            if (out.find (key) != nullptr)
                return fail (keyAt, "duplicate member name \"" + key + "\"");

            skipSpace();
            if (atEnd())
                return fail (pos_, "unexpected end of input: ':' expected after the member name");
            if (peek() != ':')
                return fail (pos_, "unexpected " + show (peek()) + ": ':' expected after the member name");
            ++pos_;

            skipSpace();
            Json value;
            if (! parseValue (value))
                return false;
            out.keys_.push_back (std::move (key));
            out.items_.push_back (std::move (value));

            skipSpace();
            if (atEnd())
                return fail (pos_, "unexpected end of input: ',' or '}' expected");
            const char c = peek();
            if (c == ',') { ++pos_; continue; }
            if (c == '}') { ++pos_; --depth_; return true; }
            return fail (pos_, "unexpected " + show (c) + ": ',' or '}' expected");
        }
    }

    std::string_view text_;
    std::size_t pos_ = 0;
    std::size_t start_ = 0;
    int depth_ = 0;
    std::string message_;
    std::size_t errorAt_ = 0;
};

bool Json::parse (std::string_view text, Json& out, JsonError& error)
{
    error = JsonError();
    Parser parser (text);
    return parser.run (out, error);
}

bool Json::parseFile (const std::string& path, Json& out, std::string& error)
{
    out = Json();
    std::ifstream file (path, std::ios::binary);
    if (! file)
    {
        error = path + ": cannot open the file for reading";
        return false;
    }

    std::string text;
    try
    {
        text.assign (std::istreambuf_iterator<char> (file), std::istreambuf_iterator<char>());
    }
    catch (const std::exception&)
    {
        error = path + ": cannot read the file";
        return false;
    }
    if (file.bad())
    {
        error = path + ": cannot read the file";
        return false;
    }

    JsonError parseError;
    if (! parse (text, out, parseError))
    {
        error = path + ":" + std::to_string (parseError.line) + ":" + std::to_string (parseError.column) + ": " + parseError.message;
        return false;
    }
    return true;
}

} // namespace lufsmaxx::tools
