#pragma once
#include "language_server.hpp"
#include "syntax.hpp"

#include <filesystem>
#include <string>
#include <vector>

struct ImVec2;
struct ImGuiInputTextCallbackData;

// ImGui's own text box (selection, undo, clipboard) with colored text drawn over it,
// plus a completion list and parameter hints from slangd.
class CodeEditor {
public:
    // Fills the available space; returns true when the user changed `source`.
    bool draw(std::string& source, const std::filesystem::path& file);

    std::string wordAtCursor() const;

private:
    struct Snapshot {
        std::string text;
        size_t cursor;
    };
    struct Candidate {
        Completion item;
        int rank;
    };

    int onInput(ImGuiInputTextCallbackData* data);
    void drawText(const std::string& source, unsigned id);
    ImVec2 screenPosition(size_t offset) const;
    void remember(size_t oldCursor, bool typing);
    void restore(std::vector<Snapshot>& from, std::vector<Snapshot>& to);
    void textChanged(const std::string& source, const std::filesystem::path& file);
    void updatePopup(const std::string& source, bool edited, size_t oldCursor, size_t oldSize);
    void openPopup(const std::string& source);
    void refreshCandidates();
    void updateSignature(bool edited);
    void handleKeys();
    void accept(size_t index);
    void drawPopup();
    void drawSignature();
    TokenKind kindBefore(size_t offset) const;

    LanguageServer server;
    std::string text; // what is on screen; tokens and lines describe this
    std::vector<Token> tokens;
    std::vector<size_t> lines; // offset of each line start
    size_t cursor = 0;
    float textX = 0, textY = 0; // screen position of the first character

    bool popup = false, popupHovered = false, navigated = false, refocus = false;
    bool gotServerItems = false;
    size_t wordStart = 0;
    size_t selected = 0;
    std::vector<Candidate> candidates;
    std::string described;

    bool hasEdit = false; // applied by onInput(), the only place ImGui allows edits
    size_t editBegin = 0, editEnd = 0;
    std::string editText;
    size_t editCursor = 0; // where the cursor goes afterwards

    // Own undo history: ImGui's holds 999 characters, so it cannot bring back a big deletion.
    std::vector<Snapshot> undo, redo;
    std::filesystem::path historyFile;
    double lastTyping = -1;
    bool restoring = false;

    size_t callStart = std::string::npos; // the '(' whose parameters are being typed
    size_t dismissedCall = std::string::npos;
    int activeParameter = 0;
};

// Whether `offset` is inside an active `#ifdef SHADY_STAGE_COMPUTE` block.
bool inComputeSection(const std::string& source, size_t offset);
