#include "syntax.hpp"

#include <SDL3/SDL_stdinc.h>

#include <algorithm>
#include <unordered_set>

const std::vector<std::string>& slangKeywords() {
    static const std::vector<std::string> words{
        "associatedtype", "break", "case", "cbuffer", "centroid", "const", "continue", "default", "discard", "do",
        "else", "enum", "export", "extension", "false", "for", "func", "get", "groupshared", "if", "import", "in",
        "inline", "inout", "interface", "internal", "is", "as", "let", "module", "namespace", "no_diff",
        "nointerpolation", "none", "nullptr", "out", "packoffset", "precise", "private", "property", "public",
        "register", "return", "row_major", "column_major", "set", "static", "struct", "switch", "this", "throw",
        "true", "try", "typealias", "typedef", "uniform", "using", "var", "where", "while", "class", "__init",
        "__subscript"};
    return words;
}

const std::vector<std::string>& slangBuiltins() {
    static const std::vector<std::string> words{
        "float", "float2", "float3", "float4", "float3x3", "float4x4", "int", "int2", "int3", "int4", "uint",
        "uint2", "uint3", "uint4", "bool", "bool2", "bool3", "bool4", "half", "double", "StructuredBuffer",
        "RWStructuredBuffer", "Texture2D", "SamplerState", "Sampler2D", "abs", "all", "any", "asfloat", "asint",
        "asuint", "atan2", "ceil", "clamp", "cos", "cross", "ddx", "ddy", "degrees", "determinant", "distance",
        "dot", "exp", "exp2", "floor", "fmod", "frac", "fwidth", "length", "lerp", "log", "log2", "max", "min",
        "mul", "normalize", "pow", "radians", "reflect", "refract", "round", "rsqrt", "saturate", "select", "sign",
        "sin", "smoothstep", "sqrt", "step", "tan", "transpose", "trunc", "SV_Position", "SV_Target",
        "SV_InstanceID", "SV_VertexID", "SV_DispatchThreadID", "SV_GroupThreadID", "SV_GroupID", "SV_GroupIndex",
        "SV_IsFrontFace"};
    return words;
}

namespace {

bool isWordStart(char c) { return SDL_isalpha(static_cast<unsigned char>(c)) || c == '_'; }
bool isWord(char c) { return SDL_isalnum(static_cast<unsigned char>(c)) || c == '_'; }

// float, float3, float4x4, uint8_t...
bool isScalarType(const std::string& word) {
    for (const char* base : {"float", "int", "uint", "bool", "half", "double"}) {
        if (!word.starts_with(base)) continue;
        std::string rest = word.substr(SDL_strlen(base));
        if (rest.ends_with("_t")) rest.resize(rest.size() - 2);
        if (std::all_of(rest.begin(), rest.end(), [](char c) { return SDL_isdigit(c) || c == 'x'; })) return true;
    }
    return word == "void" || word == "vector" || word == "matrix";
}

} // namespace

std::vector<Token> tokenize(const std::string& s) {
    static const std::unordered_set<std::string> keywords(slangKeywords().begin(), slangKeywords().end());
    std::vector<Token> tokens;
    const size_t size = s.size();
    bool lineStart = true; // only whitespace so far on this line
    auto add = [&](size_t begin, size_t end, TokenKind kind) {
        while (begin < end) { // split at newlines
            const size_t stop = std::min(s.find('\n', begin), end);
            if (stop > begin) tokens.push_back({uint32_t(begin), uint32_t(stop), kind});
            begin = stop + 1;
        }
    };
    for (size_t i = 0; i < size;) {
        const char c = s[i];
        size_t end = i + 1;
        if (c == '\n') {
            lineStart = true;
            ++i;
            continue;
        }
        if (SDL_isspace(static_cast<unsigned char>(c))) {
            ++i;
            continue;
        }
        TokenKind kind = TokenKind::Plain;
        if (s.compare(i, 2, "//") == 0) {
            end = std::min(s.find('\n', i), size);
            kind = TokenKind::Comment;
        } else if (s.compare(i, 2, "/*") == 0) {
            const size_t close = s.find("*/", i + 2);
            end = close == std::string::npos ? size : close + 2;
            kind = TokenKind::Comment;
        } else if (c == '#' && lineStart) {
            while (end < size && (s[end] == ' ' || s[end] == '\t')) ++end;
            while (end < size && isWord(s[end])) ++end;
            kind = TokenKind::Preprocessor;
        } else if (c == '"') {
            while (end < size && s[end] != '"' && s[end] != '\n') end += s[end] == '\\' && end + 1 < size && s[end + 1] != '\n' ? 2 : 1;
            if (end < size && s[end] == '"') ++end;
            kind = TokenKind::String;
        } else if (SDL_isdigit(c) || (c == '.' && end < size && SDL_isdigit(s[end]))) {
            while (end < size && (isWord(s[end]) || s[end] == '.' ||
                                  ((s[end] == '+' || s[end] == '-') && (s[end - 1] | 32) == 'e' && s.compare(i, 2, "0x") != 0)))
                ++end;
            kind = TokenKind::Number;
        } else if (isWordStart(c)) {
            while (end < size && isWord(s[end])) ++end;
            const std::string word = s.substr(i, end - i);
            size_t next = end;
            while (next < size && s[next] == ' ') ++next;
            if (keywords.contains(word))
                kind = TokenKind::Keyword;
            else if (isScalarType(word))
                kind = TokenKind::Type;
            else if (word.starts_with("SV_") || word.starts_with("TEXCOORD"))
                kind = TokenKind::Semantic;
            else if (word.starts_with("SHADY_"))
                kind = TokenKind::Preprocessor;
            else if (next < size && s[next] == '(')
                kind = TokenKind::Function;
            else if (c == '_' && word.size() > 1 && s[i + 1] != '_')
                kind = TokenKind::Uniform;
            else if (SDL_isupper(c))
                kind = TokenKind::Type;
        } else {
            while (end < size && (s[end] & 0xC0) == 0x80) ++end; // keep UTF-8 sequences whole
        }
        add(i, end, kind);
        lineStart = false;
        i = std::max(end, i + 1);
    }
    return tokens;
}
