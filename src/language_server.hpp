#pragma once
#include <SDL3/SDL.h>

#include <filesystem>
#include <string>
#include <utility>
#include <vector>

struct Completion {
    std::string label;
    int kind = 0;     // LSP CompletionItemKind
    std::string data; // opaque, passed back to describe()
};

struct Signature {
    std::string label;
    std::vector<std::pair<int, int>> parameters; // byte ranges in label
};

std::string fileUri(const std::filesystem::path& path); // escaped file:// address

// Client for slangd, the language server shipped next to slangc. It speaks LSP over
// pipes; everything is non-blocking and driven by poll() once per frame.
class LanguageServer {
public:
    ~LanguageServer() { stop(); }

    void poll();
    bool running() const { return process != nullptr; }

    // Sends only what changed. `computeStage` selects which SHADY_STAGE_ code is active.
    void setDocument(const std::filesystem::path& file, const std::string& text, bool computeStage);

    // Results replace the matching member below when they arrive; older ones are dropped.
    void complete(size_t offset);
    void describe(const Completion& item);
    void findSignatures(size_t offset);

    std::vector<Completion> completions;
    bool completionsReady = false;
    std::string description;
    std::vector<Signature> signatures;

private:
    void start();
    void stop();
    void send(const std::string& body);
    int request(const char* method, const std::string& params);
    void handle(const std::string& body);
    std::string position(size_t offset) const;

    SDL_Process* process = nullptr;
    int startsLeft = 3; // give up if it keeps crashing
    std::string incoming, outgoing;
    std::string held; // messages waiting for the initialize reply
    bool ready = false;
    std::string uri, document;
    bool opened = false, compute = false;
    int version = 0, nextId = 1;
    int completionId = 0, describeId = 0, signatureId = 0;
};
