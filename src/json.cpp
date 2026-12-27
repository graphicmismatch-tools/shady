#include "json.hpp"

#include <SDL3/SDL_stdinc.h>

#include <cstdlib>

namespace {

class JsonReader {
public:
    explicit JsonReader(const std::string& text) : p(text.c_str()), end(p + text.size()) {}

    bool read(Json& out, int depth = 0) {
        skipSpace();
        if (p == end || depth > 64) return false;
        if (*p == '"') {
            out.type = Json::String;
            return readString(out.text);
        }
        if (*p == '{' || *p == '[') {
            const bool object = *p == '{';
            const char close = object ? '}' : ']';
            out.type = object ? Json::Object : Json::Array;
            ++p;
            skipSpace();
            if (p < end && *p == close) return ++p, true;
            while (true) {
                if (object) {
                    skipSpace();
                    if (p == end || *p != '"' || !readString(out.names.emplace_back())) return false;
                    skipSpace();
                    if (p == end || *p++ != ':') return false;
                }
                if (!read(out.items.emplace_back(), depth + 1)) return false;
                skipSpace();
                if (p == end) return false;
                if (*p == close) return ++p, true;
                if (*p++ != ',') return false;
            }
        }
        if (literal("null")) return true;
        if (literal("true")) return out.type = Json::Bool, out.number = 1, true;
        if (literal("false")) return out.type = Json::Bool, true;
        char* after = nullptr; // the source is a null-terminated std::string
        out.type = Json::Number;
        out.number = std::strtod(p, &after);
        if (after == p) return false;
        p = after;
        return true;
    }

private:
    void skipSpace() {
        while (p < end && (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r')) ++p;
    }
    bool literal(const char* word) {
        const size_t length = SDL_strlen(word);
        if (size_t(end - p) < length || SDL_strncmp(p, word, length) != 0) return false;
        p += length;
        return true;
    }
    bool readHex(Uint32& out) {
        if (end - p < 4) return false;
        out = 0;
        for (int i = 0; i < 4; ++i, ++p) {
            if (!SDL_isxdigit(*p)) return false;
            out = out * 16 + Uint32(*p <= '9' ? *p - '0' : (*p | 32) - 'a' + 10);
        }
        return true;
    }
    bool readString(std::string& out) {
        for (++p; p < end && *p != '"';) {
            if (*p != '\\') {
                out += *p++;
                continue;
            }
            if (++p == end) return false;
            const char c = *p++;
            if (c == 'u') {
                Uint32 code, low;
                if (!readHex(code)) return false;
                if (code >= 0xD800 && code < 0xDC00 && end - p >= 6 && p[0] == '\\' && p[1] == 'u') {
                    p += 2;
                    if (!readHex(low)) return false;
                    code = 0x10000 + ((code - 0xD800) << 10) + (low - 0xDC00);
                }
                char utf8[5] = {};
                SDL_UCS4ToUTF8(code, utf8);
                out += utf8;
            } else {
                out += c == 'n' ? '\n' : c == 't' ? '\t' : c == 'r' ? '\r' : c == 'b' ? '\b' : c == 'f' ? '\f' : c;
            }
        }
        if (p == end) return false;
        ++p;
        return true;
    }

    const char* p;
    const char* end;
};

} // namespace

bool parseJson(const std::string& text, Json& out) { return JsonReader(text).read(out); }

std::string jsonQuote(const std::string& text) {
    std::string out = "\"";
    for (const char c : text) {
        if (c == '"' || c == '\\') {
            out += '\\';
            out += c;
        } else if (c == '\n' || c == '\t' || c == '\r') {
            out += c == '\n' ? "\\n" : c == '\t' ? "\\t" : "\\r";
        } else if (static_cast<unsigned char>(c) < 0x20) {
            char escaped[8];
            SDL_snprintf(escaped, sizeof escaped, "\\u%04x", c);
            out += escaped;
        } else {
            out += c;
        }
    }
    return out + "\"";
}

std::string writeJson(const Json& value) {
    switch (value.type) {
    case Json::Null: return "null";
    case Json::Bool: return value.number != 0 ? "true" : "false";
    case Json::String: return jsonQuote(value.text);
    case Json::Number: {
        char text[32];
        for (int digits = 6; digits <= 17; ++digits) { // shortest form that reads back the same
            SDL_snprintf(text, sizeof text, "%.*g", digits, value.number);
            if (std::strtod(text, nullptr) == value.number) break;
        }
        return text;
    }
    case Json::Array:
    case Json::Object: break;
    }
    const bool object = value.type == Json::Object;
    std::string out = object ? "{" : "[";
    for (size_t i = 0; i < value.items.size(); ++i) {
        if (i) out += ", ";
        if (object) out += jsonQuote(value.names[i]) + ": ";
        out += writeJson(value.items[i]);
    }
    return out + (object ? "}" : "]");
}
