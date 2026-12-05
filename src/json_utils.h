/*
 * Minimal JSON parser/serializer for the "Context" Code::Blocks plugin.
 * Values are UTF-8 based; wxString conversions use wxWidgets UTF-8 helpers.
 */
#pragma once

#include <map>
#include <string>
#include <vector>
#include <wx/string.h>

namespace cbjx
{
class Value
{
    public:
        enum Type { Null, Bool, Number, String, Array, Object };

        Type type = Null;
        bool boolVal = false;
        double numVal = 0.0;
        wxString strVal;
        std::vector<Value> arr;
        std::map<wxString, Value> obj;

        Value() {}
        Value(const wxString& s) : type(String), strVal(s) {}
        Value(double d) : type(Number), numVal(d) {}

        bool IsNull() const   { return type == Null; }
        bool IsBool() const   { return type == Bool; }
        bool IsNumber() const { return type == Number; }
        bool IsString() const { return type == String; }
        bool IsArray() const  { return type == Array; }
        bool IsObject() const { return type == Object; }

        static Value MakeString(const wxString& s) { Value v; v.type = String; v.strVal = s; return v; }
        static Value MakeBool(bool b)              { Value v; v.type = Bool; v.boolVal = b; return v; }
        static Value MakeNumber(double d)          { Value v; v.type = Number; v.numVal = d; return v; }
        static Value MakeArray()                   { Value v; v.type = Array; return v; }
        static Value MakeObject()                  { Value v; v.type = Object; return v; }

        // Access helpers
        const Value* Find(const wxString& key) const;
        wxString GetString(const wxString& def = wxEmptyString) const;
        double GetNumber(double def = 0.0) const;

        void Add(const wxString& key, Value val) { type = Object; obj[key] = val; }
        void Push(Value val)                     { type = Array; arr.push_back(val); }

        wxString Serialize() const;
};

/** Parse a JSON document (UTF-8 or already-decoded wxString). */
bool Parse(const std::string& utf8, Value& out);
bool Parse(const wxString& text, Value& out);

/** Serialize value to a compact JSON string (UTF-8 safe). */
std::string SerializeUtf8(const Value& v);

/** Escape a wxString for inclusion inside a JSON string literal. */
wxString EscapeString(const wxString& s);

/** Convert wxString to UTF-8 bytes (for Content-Length computation). */
std::string ToUtf8(const wxString& s);
} // namespace cbjx
