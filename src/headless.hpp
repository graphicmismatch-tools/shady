#pragma once
#include "bridge.hpp"
#include "project.hpp"

#include <string>
#include <utility>
#include <vector>

// Working on shaders without a window, for the command line, the MCP server and the Send menu.

// One shader with its settings.
struct Document {
    Project settings;
    std::string source;
    bool dirty = false; // `source` has edits that the file does not
    std::filesystem::file_time_type fileTime{};
};

bool readText(const std::filesystem::path& path, std::string& text);

// Opens a .shady file with all its shaders, or a single shader.
bool loadDocuments(const std::filesystem::path& path, std::vector<Document>& documents, size_t& active, std::string& error);

// The shader called `name`, with or without .slang; -1 if there is none.
int findDocument(const std::vector<Document>& documents, const std::string& name);

// Takes over the parameters, textures and instance layout that the compiled shader declares.
void applyInterface(ShaderParams& params, const CompileResult& result);

// SPIR-V, only to check the shader and to learn its interface. Works without a GPU.
CompileResult check(Document& document);

// Starts SDL and a GPU device that draws to a texture. No display needed.
bool startHidden(GpuBackend& gpu, std::string& error);

// Draws `frames` frames of 1/60 second. The caller frees the image; nullptr: `log` says why.
SDL_Surface* renderDocument(GpuBackend& gpu, Document document, int width, int height, int frames, std::string& log);

// Compiles the shaders and hands them to the engine. Returns their names in the engine and how it went.
std::vector<std::pair<std::string, ExportResult>> sendDocuments(const BridgeProject& project, std::vector<Document> documents);

// Sends to every project called `only`, or to all, and waits for the engines. True if all went well.
bool sendAndWait(const std::vector<Document>& documents, const std::string& only, int seconds, std::string& log);
