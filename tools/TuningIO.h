#pragma once
// JSON and dotted-path access for any struct that follows the project's visit() convention:
//
//     template <class V> void visit (V&& v)
//     {
//         v ("name", floatOrIntOrBool);       // one value (float, double, int or bool)
//         v ("name", array, count);           // a fixed-size array of such values
//         v.group ("name", nestedStruct);     // a nested struct with its own visit()
//     }
//
// lufsmaxx::Settings has no visit() of its own; visitSettings() below supplies one, and
// everything in this header accepts Settings exactly like a tuning struct.
//
//     toJson (obj)                         struct -> Json
//     fromJson (json, obj, errors)         Json -> struct. Unknown keys and wrong types are errors
//                                          (with their dotted path); missing keys keep their value.
//     loadFromFile (path, obj, error)      the same, straight from a JSON file
//     listTunables (obj)                   every value as { dotted path, kind, value }
//     setByPath (obj, "a.b.2", 1.5, err)   set one value; array elements are "name.index"
//     getByPath (obj, "a.b.2", value)
//
// Paths look like "multiband.crossover.freqHz.1". "freqHz[1]" is accepted as well.

#include <climits>
#include <cmath>
#include <cstddef>
#include <cstdlib>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "FloatUtil.h"
#include "Json.h"
#include "lufsmaxx/Settings.h"

namespace lufsmaxx::tools {

//==============================================================================
/** visit() for lufsmaxx::Settings. Names are the field names in Settings.h. */
template <class V> void visitSettings (Settings& s, V&& v)
{
    v ("gainDb", s.gainDb); v ("outputDb", s.outputDb); v ("truePeak", s.truePeak);
    v ("character", s.character); v ("style", s.style);
    v ("liftOn", s.liftOn); v ("liftDb", s.liftDb);
    v ("softClipOn", s.softClipOn); v ("softClipMix", s.softClipMix); v ("softClipShape", s.softClipShape);
    v ("punchOn", s.punchOn); v ("punch", s.punch);
    v ("stereoIndTransient", s.stereoIndTransient); v ("stereoIndSustain", s.stereoIndSustain);
    v ("dcFilter", s.dcFilter); v ("delta", s.delta); v ("bypass", s.bypass);
}

/** Runs a visitor over the fields of `obj`: obj.visit (visitor), or visitSettings for Settings. */
template <class T, class V> void visitFields (T& obj, V& visitor) { obj.visit (visitor); }
template <class V> void visitFields (Settings& obj, V& visitor)   { visitSettings (obj, visitor); }

//==============================================================================
namespace detail {

inline std::string joinPath (std::string_view prefix, std::string_view name)
{
    std::string path (prefix);
    if (! path.empty())
        path += '.';
    path += name;
    return path;
}

/** "a.b[2]" -> "a.b.2" */
inline std::string normalisePath (std::string_view path)
{
    std::string out;
    out.reserve (path.size());
    for (const char c : path)
    {
        if (c == '[')       out += '.';
        else if (c != ']')  out += c;
    }
    return out;
}

inline bool jsonToValue (const Json& j, float& value, std::string& problem)
{
    if (! j.isNumber())
    {
        problem = std::string ("expected a number, found ") + j.typeName();
        return false;
    }
    const float narrowed = narrowToFloat (j.asNumber());
    if (! std::isfinite (narrowed))
    {
        problem = "the number is out of range for a 32-bit float";
        return false;
    }
    value = narrowed;
    return true;
}

inline bool jsonToValue (const Json& j, double& value, std::string& problem)
{
    if (! j.isNumber())
    {
        problem = std::string ("expected a number, found ") + j.typeName();
        return false;
    }
    value = j.asNumber();
    return true;
}

inline bool jsonToValue (const Json& j, int& value, std::string& problem)
{
    if (! j.isNumber())
    {
        problem = std::string ("expected a whole number, found ") + j.typeName();
        return false;
    }
    const double d = j.asNumber();
    if (std::floor (d) != d || d < static_cast<double> (INT_MIN) || d > static_cast<double> (INT_MAX))
    {
        problem = "expected a whole number, found " + Json::formatNumber (d, false);
        return false;
    }
    value = static_cast<int> (d);
    return true;
}

inline bool jsonToValue (const Json& j, bool& value, std::string& problem)
{
    if (! j.isBool())
    {
        problem = std::string ("expected true or false, found ") + j.typeName();
        return false;
    }
    value = j.asBool();
    return true;
}

} // namespace detail

//==============================================================================
/** Visitor: struct -> Json object. */
class JsonWriter
{
public:
    explicit JsonWriter (Json& target) : target_ (target) { target_ = Json::object(); }

    void operator() (const char* name, float& value)    { target_.set (name, Json (value)); }
    void operator() (const char* name, double& value)   { target_.set (name, Json (value)); }
    void operator() (const char* name, int& value)      { target_.set (name, Json (value)); }
    void operator() (const char* name, bool& value)     { target_.set (name, Json (value)); }

    template <class T, class N> void operator() (const char* name, T* values, N count)
    {
        Json list = Json::array();
        for (N i = 0; i < count; ++i)
            list.push (Json (values[i]));
        target_.set (name, std::move (list));
    }

    template <class T> void group (const char* name, T& nested)
    {
        Json child;
        JsonWriter writer (child);
        visitFields (nested, writer);
        target_.set (name, std::move (child));
    }

private:
    Json& target_;
};

template <class T> void readObject (const Json& source, T& obj, const std::string& path, std::vector<std::string>& errors);

/** Visitor: Json object -> struct. Reports wrong types and, in finish(), keys nothing asked for. */
class JsonReader
{
public:
    JsonReader (const Json& source, std::string path, std::vector<std::string>& errors)
        : source_ (source), path_ (std::move (path)), errors_ (errors), used_ (source.size(), false) {}

    void operator() (const char* name, float& value)    { scalar (name, value); }
    void operator() (const char* name, double& value)   { scalar (name, value); }
    void operator() (const char* name, int& value)      { scalar (name, value); }
    void operator() (const char* name, bool& value)     { scalar (name, value); }

    template <class T, class N> void operator() (const char* name, T* values, N count)
    {
        const Json* j = take (name);
        if (j == nullptr)
            return;

        const auto expected = static_cast<std::size_t> (count);
        if (! j->isArray() || j->size() != expected)
        {
            const std::string found = j->isArray() ? "an array of " + std::to_string (j->size()) : std::string (j->typeName());
            errors_.push_back (detail::joinPath (path_, name) + ": expected an array of " + std::to_string (expected) + " values, found " + found);
            return;
        }

        for (std::size_t i = 0; i < expected; ++i)
        {
            std::string problem;
            if (! detail::jsonToValue (j->at (i), values[i], problem))
                errors_.push_back (detail::joinPath (path_, name) + "." + std::to_string (i) + ": " + problem);
        }
    }

    template <class T> void group (const char* name, T& nested)
    {
        if (const Json* j = take (name))
            readObject (*j, nested, detail::joinPath (path_, name), errors_);
    }

    /** Call after the visit: every member of the Json object that no field asked for is an error. */
    void finish()
    {
        for (std::size_t i = 0; i < used_.size(); ++i)
            if (! used_[i])
                errors_.push_back (detail::joinPath (path_, source_.keyAt (i)) + ": unknown key");
    }

private:
    const Json* take (const char* name)
    {
        for (std::size_t i = 0; i < source_.size(); ++i)
        {
            if (source_.keyAt (i) == name)
            {
                used_[i] = true;
                return &source_.at (i);
            }
        }
        return nullptr;     // not in the file: the field keeps its value
    }

    template <class T> void scalar (const char* name, T& value)
    {
        if (const Json* j = take (name))
        {
            std::string problem;
            if (! detail::jsonToValue (*j, value, problem))
                errors_.push_back (detail::joinPath (path_, name) + ": " + problem);
        }
    }

    const Json& source_;
    std::string path_;
    std::vector<std::string>& errors_;
    std::vector<bool> used_;
};

template <class T> void readObject (const Json& source, T& obj, const std::string& path, std::vector<std::string>& errors)
{
    if (! source.isObject())
    {
        errors.push_back ((path.empty() ? std::string ("top level") : path) + ": expected an object, found " + source.typeName());
        return;
    }
    JsonReader reader (source, path, errors);
    visitFields (obj, reader);
    reader.finish();
}

//==============================================================================
enum class LeafKind { Float, Double, Int, Bool };

inline const char* leafKindName (LeafKind kind) noexcept
{
    switch (kind)
    {
        case LeafKind::Float:  return "float";
        case LeafKind::Double: return "double";
        case LeafKind::Int:    return "int";
        case LeafKind::Bool:   return "bool";
    }
    return "";
}

/** One addressable value inside a visited struct. Valid as long as the struct is. */
struct LeafRef
{
    std::string path;
    LeafKind kind = LeafKind::Float;
    void* ptr = nullptr;    ///< float*, double*, int* or bool*, as `kind` says

    double get() const noexcept
    {
        switch (kind)
        {
            case LeafKind::Float:  return static_cast<double> (*static_cast<const float*> (ptr));
            case LeafKind::Double: return *static_cast<const double*> (ptr);
            case LeafKind::Int:    return static_cast<double> (*static_cast<const int*> (ptr));
            case LeafKind::Bool:   return *static_cast<const bool*> (ptr) ? 1.0 : 0.0;
        }
        return 0.0;
    }

    /** Checks the value against the kind (finite, in range, whole for int, 0 or 1 for bool) and stores it. */
    bool set (double value, std::string& error) const
    {
        if (! std::isfinite (value))
        {
            error = path + ": the value must be a finite number";
            return false;
        }

        switch (kind)
        {
            case LeafKind::Float:
            {
                const float narrowed = narrowToFloat (value);
                if (! std::isfinite (narrowed))
                {
                    error = path + ": the value is out of range for a 32-bit float";
                    return false;
                }
                *static_cast<float*> (ptr) = narrowed;
                return true;
            }
            case LeafKind::Double:
                *static_cast<double*> (ptr) = value;
                return true;
            case LeafKind::Int:
                if (std::floor (value) != value || value < static_cast<double> (INT_MIN) || value > static_cast<double> (INT_MAX))
                {
                    error = path + ": expected a whole number, got " + Json::formatNumber (value, false);
                    return false;
                }
                *static_cast<int*> (ptr) = static_cast<int> (value);
                return true;
            case LeafKind::Bool:
                if (value != 0.0 && value != 1.0)
                {
                    error = path + ": expected true or false (1 or 0), got " + Json::formatNumber (value, false);
                    return false;
                }
                *static_cast<bool*> (ptr) = value != 0.0;
                return true;
        }
        return false;
    }

    /** The value as Json, typed like the field (bool, whole number, float or double precision). */
    Json toJson() const
    {
        switch (kind)
        {
            case LeafKind::Float:  return Json (*static_cast<const float*> (ptr));
            case LeafKind::Double: return Json (*static_cast<const double*> (ptr));
            case LeafKind::Int:    return Json (*static_cast<const int*> (ptr));
            case LeafKind::Bool:   return Json (*static_cast<const bool*> (ptr));
        }
        return Json();
    }
};

/** Visitor: collects a LeafRef for every value, in declaration order. */
class LeafCollector
{
public:
    LeafCollector (std::vector<LeafRef>& out, std::string prefix) : out_ (out), prefix_ (std::move (prefix)) {}

    void operator() (const char* name, float& value)    { add (detail::joinPath (prefix_, name), value); }
    void operator() (const char* name, double& value)   { add (detail::joinPath (prefix_, name), value); }
    void operator() (const char* name, int& value)      { add (detail::joinPath (prefix_, name), value); }
    void operator() (const char* name, bool& value)     { add (detail::joinPath (prefix_, name), value); }

    template <class T, class N> void operator() (const char* name, T* values, N count)
    {
        const std::string base = detail::joinPath (prefix_, name);
        for (N i = 0; i < count; ++i)
            add (base + "." + std::to_string (i), values[i]);
    }

    template <class T> void group (const char* name, T& nested)
    {
        LeafCollector inner (out_, detail::joinPath (prefix_, name));
        visitFields (nested, inner);
    }

private:
    void add (std::string path, float& value)   { out_.push_back ({ std::move (path), LeafKind::Float, &value }); }
    void add (std::string path, double& value)  { out_.push_back ({ std::move (path), LeafKind::Double, &value }); }
    void add (std::string path, int& value)     { out_.push_back ({ std::move (path), LeafKind::Int, &value }); }
    void add (std::string path, bool& value)    { out_.push_back ({ std::move (path), LeafKind::Bool, &value }); }

    std::vector<LeafRef>& out_;
    std::string prefix_;
};

/** Every value in `obj`, in declaration order, as references into `obj`. */
template <class T> std::vector<LeafRef> collectLeaves (T& obj, std::string_view prefix = {})
{
    std::vector<LeafRef> leaves;
    LeafCollector collector (leaves, std::string (prefix));
    visitFields (obj, collector);
    return leaves;
}

//==============================================================================
/** One row of listTunables(). */
struct Tunable
{
    std::string path;
    LeafKind kind = LeafKind::Float;
    double value = 0.0;     ///< bool as 0 or 1
};

/** Flattens `obj` into dotted paths with their current values, in declaration order. */
template <class T> std::vector<Tunable> listTunables (const T& obj, std::string_view prefix = {})
{
    T copy = obj;   // visit() is not const
    std::vector<Tunable> list;
    for (const LeafRef& leaf : collectLeaves (copy, prefix))
        list.push_back ({ leaf.path, leaf.kind, leaf.get() });
    return list;
}

/** The same as one flat Json object: { "dotted.path": value, ... }. */
template <class T> Json tunablesToJson (const T& obj, std::string_view prefix = {})
{
    T copy = obj;
    Json flat = Json::object();
    for (const LeafRef& leaf : collectLeaves (copy, prefix))
        flat.set (leaf.path, leaf.toJson());
    return flat;
}

namespace detail {

/** Finds the leaf for `path` among `leaves`, or explains why there is none. */
inline const LeafRef* findLeaf (const std::vector<LeafRef>& leaves, std::string_view path, std::string& error)
{
    const std::string wanted = normalisePath (path);
    for (const LeafRef& leaf : leaves)
        if (leaf.path == wanted)
            return &leaf;

    // A group or a whole array? Say so, with an example of what would work.
    const std::string asPrefix = wanted + ".";
    std::size_t inside = 0;
    const LeafRef* first = nullptr;
    for (const LeafRef& leaf : leaves)
    {
        if (! wanted.empty() && leaf.path.compare (0, asPrefix.size(), asPrefix) == 0)
        {
            if (first == nullptr) first = &leaf;
            ++inside;
        }
    }

    if (first != nullptr)
        error = "'" + wanted + "' is a group of " + std::to_string (inside) + " values, not a single value (for example " + first->path + ")";
    else
        error = "unknown path '" + std::string (path) + "'";
    return nullptr;
}

/** Text from a command line -> number. Bool fields also take true/false/on/off. */
inline bool textToValue (std::string_view text, LeafKind kind, double& value)
{
    if (kind == LeafKind::Bool)
    {
        if (text == "true" || text == "on")   { value = 1.0; return true; }
        if (text == "false" || text == "off") { value = 0.0; return true; }
    }

    // Decimal numbers only: no hex, no "inf", no "nan", no surrounding space.
    if (text.empty())
        return false;
    for (const char c : text)
        if (! ((c >= '0' && c <= '9') || c == '.' || c == '-' || c == '+' || c == 'e' || c == 'E'))
            return false;

    const std::string copy (text);
    char* end = nullptr;
    value = std::strtod (copy.c_str(), &end);
    return end == copy.c_str() + copy.size();
}

} // namespace detail

/** Sets one value by dotted path. False with a message if the path is not a single value or the
    value does not fit its kind (see LeafRef::set). */
template <class T> bool setByPath (T& obj, std::string_view path, double value, std::string& error)
{
    const std::vector<LeafRef> leaves = collectLeaves (obj);
    const LeafRef* leaf = detail::findLeaf (leaves, path, error);
    return leaf != nullptr && leaf->set (value, error);
}

/** The same with the value as text ("0.25", "1e-3"; for bool fields also "true", "false", "on", "off"). */
template <class T> bool setByPathFromText (T& obj, std::string_view path, std::string_view text, std::string& error)
{
    const std::vector<LeafRef> leaves = collectLeaves (obj);
    const LeafRef* leaf = detail::findLeaf (leaves, path, error);
    if (leaf == nullptr)
        return false;

    double value = 0.0;
    if (! detail::textToValue (text, leaf->kind, value))
    {
        error = leaf->path + ": '" + std::string (text) + "' is not "
              + (leaf->kind == LeafKind::Bool ? "true or false" : "a number");
        return false;
    }
    return leaf->set (value, error);
}

/** Reads one value by dotted path (bool as 0 or 1). False if the path is not a single value. */
template <class T> bool getByPath (const T& obj, std::string_view path, double& value)
{
    T copy = obj;
    std::string ignored;
    const std::vector<LeafRef> leaves = collectLeaves (copy);
    const LeafRef* leaf = detail::findLeaf (leaves, path, ignored);
    if (leaf == nullptr)
        return false;
    value = leaf->get();
    return true;
}

//==============================================================================
/** struct -> Json object, members in declaration order. */
template <class T> Json toJson (const T& obj)
{
    T copy = obj;   // visit() is not const
    Json j;
    JsonWriter writer (j);
    visitFields (copy, writer);
    return j;
}

/** Json object -> struct. Keys that are missing keep the value `obj` already has; unknown keys
    and wrong types are appended to `errors` as "dotted.path: what is wrong". On any error `obj`
    is left untouched. */
template <class T> bool fromJson (const Json& j, T& obj, std::vector<std::string>& errors)
{
    T candidate = obj;
    const std::size_t before = errors.size();
    readObject (j, candidate, std::string(), errors);
    if (errors.size() != before)
        return false;
    obj = candidate;
    return true;
}

/** Parses a JSON file into `obj` (see fromJson). Every line of `error` starts with the path of the file. */
template <class T> bool loadFromFile (const std::string& path, T& obj, std::string& error)
{
    Json j;
    if (! Json::parseFile (path, j, error))
        return false;

    std::vector<std::string> problems;
    if (fromJson (j, obj, problems))
        return true;

    error.clear();
    for (const std::string& problem : problems)
    {
        if (! error.empty())
            error += '\n';
        error += path + ": " + problem;
    }
    return false;
}

} // namespace lufsmaxx::tools
