#pragma once
#include <cstdint>
#include <string>
#include <vector>

enum class TokenKind : uint8_t {
    Plain, Comment, Preprocessor, Keyword, Type, Function, Number, String, Semantic, Uniform, Count
};

struct Token {
    uint32_t begin, end;
    TokenKind kind;
};

// Tokens never span lines, so an editor can draw any line on its own. Whitespace is skipped.
std::vector<Token> tokenize(const std::string& source);

// Words offered when slangd has no answer (yet).
const std::vector<std::string>& slangKeywords();
const std::vector<std::string>& slangBuiltins();
