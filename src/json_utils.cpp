#include "json_utils.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cwchar>

namespace cbjx
{
// ---------------------------------------------------------------- helpers

std::string ToUtf8(const wxString& s)
{
    return std::string(s.utf8_str().data(), s.utf8_str().length());
}

wxString EscapeString(const wxString& s)
{
    wxString out;
    out.reserve(s.length() + 8);
    for (size_t i = 0; i < s.length(); ++i)
    {
        const wxChar c = s[i];
        switch (c)
        {
            case _T('"'):  out << _T("\\\""); break;
            case _T('\\'): out << _T("\\\\"); break;
            case _T('\b'): out << _T("\\b");  break;
            case _T('\f'): out << _T("\\f");  break;
            case _T('\n'): out << _T("\\n");  break;
            case _T('\r'): out << _T("\\r");  break;
            case _T('\t'): out << _T("\\t");  break;
            default:
                if (static_cast<unsigned>(c) < 0x20)
                    out << wxString::Format(_T("\\u%04x"), static_cast<unsigned>(c));
                else
                    out << c;
        }
    }
    return out;
}

// ---------------------------------------------------------------- Value

const Value* Value::Find(const wxString& key) const
{
    if (type != Object)
        return nullptr;
    auto it = obj.find(key);
    return it == obj.end() ? nullptr : &it->second;
}

wxString Value::GetString(const wxString& def) const
{
    return type == String ? strVal : def;
}

double Value::GetNumber(double def) const
{
    return type == Number ? numVal : def;
}

wxString Value::Serialize() const
{
    switch (type)
    {
        case Null:
            return _T("null");
        case Bool:
            return boolVal ? _T("true") : _T("false");
        case Number:
        {
            wxString s;
            if (numVal == static_cast<long long>(numVal))
                s.Printf(_T("%lld"), static_cast<long long>(numVal));
            else
                s.Printf(_T("%.10g"), numVal);
            return s;
        }
        case String:
            return _T("\"") + EscapeString(strVal) + _T("\"");
        case Array:
        {
            wxString s = _T("[");
            for (size_t i = 0; i < arr.size(); ++i)
            {
                if (i) s << _T(",");
                s << arr[i].Serialize();
            }
            s << _T("]");
            return s;
        }
        case Object:
        {
            wxString s = _T("{");
            bool first = true;
            for (const auto& kv : obj)
            {
                if (!first) s << _T(",");
                first = false;
                s << _T("\"") << EscapeString(kv.first) << _T("\":") << kv.second.Serialize();
            }
            s << _T("}");
            return s;
        }
    }
    return _T("null");
}

std::string SerializeUtf8(const Value& v)
{
    return ToUtf8(v.Serialize());
}

// ---------------------------------------------------------------- parser

namespace
{
struct Parser
{
    const std::string& src;
    size_t pos = 0;
    bool ok = true;

    explicit Parser(const std::string& s) : src(s) {}

    void SkipWs()
    {
        while (pos < src.size())
        {
            const char c = src[pos];
            if (c == ' ' || c == '\t' || c == '\r' || c == '\n')
                ++pos;
            else
                break;
        }
    }

    bool ParseValue(Value& out)
    {
        SkipWs();
        if (!ok || pos >= src.size())
            return Fail();
        const char c = src[pos];
        if (c == '{') return ParseObject(out);
        if (c == '[') return ParseArray(out);
        if (c == '"') return ParseString(out);
        if (c == 't' || c == 'f') return ParseBool(out);
        if (c == 'n') return ParseNull(out);
        return ParseNumber(out);
    }

    bool Fail()
    {
        ok = false;
        return false;
    }

    bool Match(const char* word)
    {
        const size_t len = std::strlen(word);
        if (src.compare(pos, len, word) == 0)
        {
            pos += len;
            return true;
        }
        return Fail();
    }

    bool ParseNull(Value& out)   { out = Value(); return Match("null"); }
    bool ParseBool(Value& out)
    {
        if (src.compare(pos, 4, "true") == 0) { pos += 4; out = Value::MakeBool(true); return true; }
        if (src.compare(pos, 5, "false") == 0) { pos += 5; out = Value::MakeBool(false); return true; }
        return Fail();
    }

    bool ParseNumber(Value& out)
    {
        size_t start = pos;
        if (pos < src.size() && (src[pos] == '-' || src[pos] == '+'))
            ++pos;
        bool digits = false;
        while (pos < src.size())
        {
            const char c = src[pos];
            if ((c >= '0' && c <= '9') || c == '.' || c == 'e' || c == 'E' ||
                c == '-' || c == '+')
            {
                if (c >= '0' && c <= '9') digits = true;
                ++pos;
            }
            else
                break;
        }
        if (!digits)
            return Fail();
        out = Value::MakeNumber(std::strtod(src.c_str() + start, nullptr));
        return true;
    }

    bool ParseHex4(unsigned& out)
    {
        if (pos + 4 > src.size())
            return Fail();
        unsigned v = 0;
        for (int i = 0; i < 4; ++i)
        {
            const char c = src[pos++];
            v <<= 4;
            if (c >= '0' && c <= '9') v |= (c - '0');
            else if (c >= 'a' && c <= 'f') v |= (c - 'a' + 10);
            else if (c >= 'A' && c <= 'F') v |= (c - 'A' + 10);
            else return Fail();
        }
        out = v;
        return true;
    }

    bool ParseString(Value& out)
    {
        if (pos >= src.size() || src[pos] != '"')
            return Fail();
        ++pos;
        std::string utf8;
        while (pos < src.size())
        {
            const unsigned char c = static_cast<unsigned char>(src[pos]);
            if (c == '"')
            {
                ++pos;
                out = Value(wxString::FromUTF8(utf8.data(), utf8.size()));
                return true;
            }
            if (c == '\\')
            {
                ++pos;
                if (pos >= src.size())
                    return Fail();
                const char e = src[pos++];
                switch (e)
                {
                    case '"':  utf8 += '"';  break;
                    case '\\': utf8 += '\\'; break;
                    case '/':  utf8 += '/';  break;
                    case 'b':  utf8 += '\b'; break;
                    case 'f':  utf8 += '\f'; break;
                    case 'n':  utf8 += '\n'; break;
                    case 'r':  utf8 += '\r'; break;
                    case 't':  utf8 += '\t'; break;
                    case 'u':
                    {
                        unsigned cp = 0;
                        if (!ParseHex4(cp))
                            return Fail();
                        // handle surrogate pairs
                        if (cp >= 0xD800 && cp <= 0xDBFF && pos + 1 < src.size() &&
                            src[pos] == '\\' && src[pos + 1] == 'u')
                        {
                            pos += 2;
                            unsigned lo = 0;
                            if (!ParseHex4(lo))
                                return Fail();
                            cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
                        }
                        if (cp < 0x80)
                            utf8 += static_cast<char>(cp);
                        else if (cp < 0x800)
                        {
                            utf8 += static_cast<char>(0xC0 | (cp >> 6));
                            utf8 += static_cast<char>(0x80 | (cp & 0x3F));
                        }
                        else if (cp < 0x10000)
                        {
                            utf8 += static_cast<char>(0xE0 | (cp >> 12));
                            utf8 += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
                            utf8 += static_cast<char>(0x80 | (cp & 0x3F));
                        }
                        else
                        {
                            utf8 += static_cast<char>(0xF0 | (cp >> 18));
                            utf8 += static_cast<char>(0x80 | ((cp >> 12) & 0x3F));
                            utf8 += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
                            utf8 += static_cast<char>(0x80 | (cp & 0x3F));
                        }
                        break;
                    }
                    default:
                        return Fail();
                }
            }
            else
            {
                utf8 += static_cast<char>(c);
                ++pos;
            }
        }
        return Fail();
    }

    bool ParseArray(Value& out)
    {
        ++pos; // '['
        out = Value::MakeArray();
        SkipWs();
        if (pos < src.size() && src[pos] == ']')
        {
            ++pos;
            return true;
        }
        while (ok)
        {
            Value item;
            if (!ParseValue(item))
                return false;
            out.arr.push_back(item);
            SkipWs();
            if (pos >= src.size())
                return Fail();
            if (src[pos] == ',')
            {
                ++pos;
                continue;
            }
            if (src[pos] == ']')
            {
                ++pos;
                return true;
            }
            return Fail();
        }
        return false;
    }

    bool ParseObject(Value& out)
    {
        ++pos; // '{'
        out = Value::MakeObject();
        SkipWs();
        if (pos < src.size() && src[pos] == '}')
        {
            ++pos;
            return true;
        }
        while (ok)
        {
            SkipWs();
            Value key;
            if (!ParseString(key))
                return false;
            SkipWs();
            if (pos >= src.size() || src[pos] != ':')
                return Fail();
            ++pos;
            Value item;
            if (!ParseValue(item))
                return false;
            out.obj[key.strVal] = item;
            SkipWs();
            if (pos >= src.size())
                return Fail();
            if (src[pos] == ',')
            {
                ++pos;
                continue;
            }
            if (src[pos] == '}')
            {
                ++pos;
                return true;
            }
            return Fail();
        }
        return false;
    }
};
} // namespace

bool Parse(const std::string& utf8, Value& out)
{
    Parser p(utf8);
    if (!p.ParseValue(out))
        return false;
    p.SkipWs();
    return p.ok && p.pos >= utf8.size();
}

bool Parse(const wxString& text, Value& out)
{
    return Parse(ToUtf8(text), out);
}
} // namespace cbjx
