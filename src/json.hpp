#pragma once
#include <string>
#include <vector>

// Just enough JSON for LSP messages, slangc's reflection and .shady files.
struct Json {
    enum Type { Null, Bool, Number, String, Array, Object } type = Null;
    double number = 0; // also 0/1 for Bool
    std::string text;
    std::vector<Json> items;        // array elements or object values
    std::vector<std::string> names; // object keys, parallel to items

    const Json& operator[](const char* name) const {
        static const Json null;
        for (size_t i = 0; i < names.size(); ++i)
            if (names[i] == name) return items[i];
        return null;
    }
};

// False if the text is malformed. Anything after the first value is ignored.
bool parseJson(const std::string& text, Json& out);

// On one line.
std::string writeJson(const Json& value);

std::string jsonQuote(const std::string& text);
