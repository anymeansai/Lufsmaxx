#pragma once
// A small JSON value type with a strict parser (RFC 8259) and a writer.
//
//  - Objects keep their members in insertion order, so files written by the tools read in the
//    order the structs declare their fields. Duplicate keys are a parse error.
//  - Numbers are doubles. A value made from a float remembers that and is written with the fewest
//    digits that read back to the same float; a double likewise for double. Number -> text ->
//    number is therefore exact for both.
//  - Parse errors carry line and column.
//  - Nothing here throws on bad input; accessors on the wrong type return a neutral value.

#include <cstddef>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

namespace lufsmaxx::tools {

struct JsonError
{
    std::string message;
    int line = 0;               ///< 1-based
    int column = 0;             ///< 1-based, in characters (a multi-byte UTF-8 character counts once)
    std::size_t offset = 0;     ///< byte offset into the parsed text

    /** "line 3, column 8: ..." */
    std::string toString() const;
};

class Json
{
public:
    enum class Type { Null, Bool, Number, String, Array, Object };

    Json() = default;
    Json (std::nullptr_t) noexcept {}
    Json (const char* text) : type_ (Type::String), string_ (text) {}
    Json (std::string text) noexcept : type_ (Type::String), string_ (std::move (text)) {}
    Json (std::string_view text) : type_ (Type::String), string_ (text) {}

    /** bool gives a Bool; every other arithmetic type gives a Number. */
    template <class T, std::enable_if_t<std::is_arithmetic_v<T>, int> = 0>
    Json (T value) noexcept
    {
        if constexpr (std::is_same_v<T, bool>)
        {
            type_ = Type::Bool;
            bool_ = value;
        }
        else
        {
            type_ = Type::Number;
            number_ = static_cast<double> (value);
            single_ = std::is_same_v<T, float>;
        }
    }

    static Json array()  { Json j; j.type_ = Type::Array;  return j; }
    static Json object() { Json j; j.type_ = Type::Object; return j; }

    Type type() const noexcept      { return type_; }
    bool isNull() const noexcept    { return type_ == Type::Null; }
    bool isBool() const noexcept    { return type_ == Type::Bool; }
    bool isNumber() const noexcept  { return type_ == Type::Number; }
    bool isString() const noexcept  { return type_ == Type::String; }
    bool isArray() const noexcept   { return type_ == Type::Array; }
    bool isObject() const noexcept  { return type_ == Type::Object; }

    /** "null", "a boolean", "a number", "a string", "an array", "an object": for messages. */
    const char* typeName() const noexcept;

    bool asBool() const noexcept            { return type_ == Type::Bool && bool_; }
    double asNumber() const noexcept        { return type_ == Type::Number ? number_ : 0.0; }
    const std::string& asString() const noexcept;

    /** True for a Number that was made from a float (it is written with float precision). */
    bool isSinglePrecision() const noexcept { return type_ == Type::Number && single_; }

    /** Number of array elements or object members; 0 for everything else. */
    std::size_t size() const noexcept       { return items_.size(); }

    /** Array element i, or the value of object member i. Out of range gives a null value. */
    const Json& at (std::size_t i) const noexcept;
    /** Name of object member i (empty if this is not an object or i is out of range). */
    const std::string& keyAt (std::size_t i) const noexcept;

    /** Object member by name, or nullptr. */
    const Json* find (std::string_view key) const noexcept;
    Json* find (std::string_view key) noexcept;
    bool contains (std::string_view key) const noexcept { return find (key) != nullptr; }

    /** Adds or replaces an object member (a null value becomes an empty object first). */
    Json& set (std::string_view key, Json value);
    /** Appends an array element (a null value becomes an empty array first). */
    Json& push (Json value);

    /** indent >= 0: pretty, that many spaces per level, arrays of plain values on one line.
        indent < 0: everything on one line without spaces. Non-finite numbers are written as null. */
    std::string dump (int indent = 2) const;

    /** Strict JSON. On failure `out` is left null and `error` says what and where. */
    static bool parse (std::string_view text, Json& out, JsonError& error);

    /** Reads and parses a file. On failure `error` is "path:line:column: message" (or "path: message"). */
    static bool parseFile (const std::string& path, Json& out, std::string& error);

    /** The text dump() uses for a number: shortest digits that read back to the same double
        (or, with singlePrecision, to the same float). */
    static std::string formatNumber (double value, bool singlePrecision);

    /** Deep comparison. Member order does not matter; numbers compare by value, so a value made
        from a float equals the same value read back from text only when the float's shortest text
        is exact (0.5f yes, 0.1f no: compare the dumps, or the structs, for that). */
    friend bool operator== (const Json& a, const Json& b) noexcept;
    friend bool operator!= (const Json& a, const Json& b) noexcept { return ! (a == b); }

private:
    struct Parser;      // in Json.cpp; builds values directly

    Type type_ = Type::Null;
    bool bool_ = false;
    bool single_ = false;
    double number_ = 0.0;
    std::string string_;
    std::vector<std::string> keys_;     // object member names, parallel to items_
    std::vector<Json> items_;           // array elements, or object member values
};

} // namespace lufsmaxx::tools
