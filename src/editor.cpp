#include "editor.hpp"

#include <imgui.h>
#include <imgui_internal.h> // the text box's scroll offset, and reloading its buffer
#include <imgui_stdlib.h>

#include <algorithm>
#include <unordered_set>

namespace {

constexpr ImU32 kColors[] = {
    IM_COL32(220, 220, 220, 255), // Plain
    IM_COL32(106, 153, 85, 255),  // Comment
    IM_COL32(197, 134, 192, 255), // Preprocessor
    IM_COL32(86, 156, 214, 255),  // Keyword
    IM_COL32(78, 201, 176, 255),  // Type
    IM_COL32(220, 220, 170, 255), // Function
    IM_COL32(181, 206, 168, 255), // Number
    IM_COL32(206, 145, 120, 255), // String
    IM_COL32(215, 186, 125, 255), // Semantic
    IM_COL32(156, 220, 254, 255), // Uniform
};
static_assert(IM_ARRAYSIZE(kColors) == int(TokenKind::Count));

bool isWord(char c) { return SDL_isalnum(static_cast<unsigned char>(c)) || c == '_'; }

const char* kindName(int kind, bool member) { // LSP CompletionItemKind
    switch (kind) {
    case 2: case 3: return member ? "method" : "function"; // slangd reports both as 2
    case 4: return "init";
    case 5: case 10: return "field";
    case 6: return member ? "field" : "variable";
    case 7: case 8: case 22: case 25: return "type";
    case 9: return "module";
    case 13: case 20: return "enum";
    case 14: return "keyword";
    case 21: return "constant";
    default: return "";
    }
}

// Lower is better, -1 is no match: exact-case prefix, prefix, then anywhere.
int matchRank(const std::string& label, const std::string& typed) {
    if (typed.empty() || label.starts_with(typed)) return 0;
    if (label.size() >= typed.size() && SDL_strncasecmp(label.c_str(), typed.c_str(), typed.size()) == 0) return 1;
    return typed.size() > 1 && SDL_strcasestr(label.c_str(), typed.c_str()) ? 2 : -1;
}

// Hides keys from everything drawn before restore(), so the popup can use them instead.
struct KeyBlock {
    std::vector<std::pair<ImGuiKeyData*, float>> hidden;
    void hide(ImGuiKey key) {
        ImGuiKeyData* data = ImGui::GetKeyData(key);
        hidden.emplace_back(data, data->DownDuration);
        data->DownDuration = -1;
    }
    void restore() {
        for (auto& [data, duration] : hidden) data->DownDuration = duration;
        hidden.clear();
    }
};
KeyBlock keyBlock;

} // namespace

bool inComputeSection(const std::string& source, size_t offset) {
    int depth = 0; // nesting inside the compute block; 0 = outside
    for (size_t begin = 0; begin < std::min(offset, source.size());) {
        const size_t end = std::min(source.find('\n', begin), source.size());
        const size_t first = source.find_first_not_of(" \t", begin);
        if (first < end && source[first] == '#') {
            const std::string line = source.substr(first, end - first);
            if (depth == 0)
                depth = line.starts_with("#ifdef SHADY_STAGE_COMPUTE");
            else if (line.starts_with("#if"))
                ++depth;
            else if (line.starts_with("#endif") || (depth == 1 && line.starts_with("#el")))
                --depth;
        }
        begin = end + 1;
    }
    return depth > 0;
}

std::string CodeEditor::wordAtCursor() const {
    size_t begin = std::min(cursor, text.size()), end = begin;
    while (begin > 0 && isWord(text[begin - 1])) --begin;
    while (end < text.size() && isWord(text[end])) ++end;
    return text.substr(begin, end - begin);
}

TokenKind CodeEditor::kindBefore(size_t offset) const {
    for (const Token& token : tokens)
        if (token.begin < offset && offset <= token.end) return token.kind;
    return TokenKind::Plain;
}

int CodeEditor::onInput(ImGuiInputTextCallbackData* data) {
    if (hasEdit && editEnd <= size_t(data->BufTextLen)) {
        data->DeleteChars(int(editBegin), int(editEnd - editBegin));
        data->InsertChars(int(editBegin), editText.c_str());
        data->CursorPos = int(editCursor);
        data->ClearSelection();
    }
    hasEdit = false;
    cursor = size_t(data->CursorPos);
    return 0;
}

// Call before `text` is updated. Characters typed in one go become a single step.
void CodeEditor::remember(size_t oldCursor, bool typing) {
    const double now = ImGui::GetTime();
    const bool sameStep = typing && lastTyping >= 0 && now - lastTyping < 0.8 && !undo.empty();
    lastTyping = typing ? now : -1;
    redo.clear();
    if (sameStep) return;
    // ponytail: whole-file snapshots; store diffs if shaders ever reach megabytes.
    if (undo.size() == 500) undo.erase(undo.begin());
    undo.push_back({text, oldCursor});
}

void CodeEditor::restore(std::vector<Snapshot>& from, std::vector<Snapshot>& to) {
    if (from.empty()) return;
    to.push_back({text, cursor});
    editBegin = 0;
    editEnd = text.size();
    editText = std::move(from.back().text);
    editCursor = std::min(from.back().cursor, editText.size());
    from.pop_back();
    hasEdit = restoring = true;
    popup = false;
    lastTyping = -1;
}

void CodeEditor::textChanged(const std::string& source, const std::filesystem::path& file) {
    text = source;
    tokens = tokenize(text);
    lines.assign(1, 0);
    for (size_t i = 0; (i = text.find('\n', i)) != std::string::npos;) lines.push_back(++i);
    cursor = std::min(cursor, text.size());
    server.setDocument(file, text, inComputeSection(text, cursor));
}

ImVec2 CodeEditor::screenPosition(size_t offset) const {
    const size_t line = size_t(std::upper_bound(lines.begin(), lines.end(), offset) - lines.begin()) - 1;
    const char* begin = text.c_str() + lines[line];
    return ImVec2(textX + ImGui::CalcTextSize(begin, text.c_str() + offset).x, textY + float(line) * ImGui::GetFontSize());
}

void CodeEditor::drawText(const std::string& source, unsigned id) {
    // The multiline text box is a child window; draw into it, scrolled the same way.
    ImGuiWindow* box = ImGui::GetCurrentWindow()->DC.ChildWindows.back();
    const ImGuiInputTextState* state = ImGui::GetInputTextState(id);
    const bool active = ImGui::GetActiveID() == id;
    const ImVec2 padding = ImGui::GetStyle().FramePadding;
    textX = box->Pos.x + padding.x - (state && active ? state->Scroll.x : 0); // ImGui unscrolls when inactive
    textY = box->Pos.y + padding.y - box->Scroll.y;

    const float height = ImGui::GetFontSize();
    const ImRect clip = box->InnerClipRect;
    box->DrawList->PushClipRect(clip.Min, clip.Max, true);
    const size_t first = size_t(std::max(0.0f, (clip.Min.y - textY) / height));
    for (size_t line = first; line < lines.size() && textY + float(line) * height < clip.Max.y; ++line) {
        const size_t end = line + 1 < lines.size() ? lines[line + 1] - 1 : source.size();
        auto token = std::lower_bound(tokens.begin(), tokens.end(), lines[line],
                                      [](const Token& t, size_t offset) { return t.begin < offset; });
        ImVec2 at(textX, textY + float(line) * height);
        size_t drawn = lines[line];
        for (; token != tokens.end() && token->begin < end; ++token) {
            const char* begin = source.c_str() + token->begin;
            const char* stop = source.c_str() + token->end;
            at.x += ImGui::CalcTextSize(source.c_str() + drawn, begin).x;
            box->DrawList->AddText(at, kColors[int(token->kind)], begin, stop);
            at.x += ImGui::CalcTextSize(begin, stop).x;
            drawn = token->end;
        }
    }
    box->DrawList->PopClipRect();
}

void CodeEditor::openPopup(const std::string& source) {
    wordStart = cursor;
    while (wordStart > 0 && isWord(source[wordStart - 1])) --wordStart;
    popup = true;
    navigated = gotServerItems = false;
    selected = 0;
    described.clear();
    server.complete(cursor);
    refreshCandidates();
}

void CodeEditor::refreshCandidates() {
    const std::string typed = text.substr(wordStart, cursor - wordStart);
    const bool member = wordStart > 0 && text[wordStart - 1] == '.';
    candidates.clear();
    std::unordered_set<std::string> seen;
    auto offer = [&](const Completion& item, int group) {
        if (item.label.starts_with("__") && !typed.starts_with("_")) return; // compiler internals
        const int rank = matchRank(item.label, typed);
        if (rank >= 0 && seen.insert(item.label).second) candidates.push_back({item, rank * 10 + group});
    };
    for (const Completion& item : server.completions) offer(item, item.kind == 6 || member ? 0 : 1);
    if (!member) {
        for (const std::string& word : slangKeywords()) offer({word, 14, ""}, 1);
        if (server.completions.empty()) { // no slangd, or no answer yet
            for (const std::string& word : slangBuiltins()) offer({word, 0, ""}, 1);
            for (const Token& token : tokens)
                if (token.kind != TokenKind::Comment && token.kind != TokenKind::String && isWord(text[token.begin]) &&
                    !SDL_isdigit(text[token.begin]) && !(token.begin <= cursor && cursor <= token.end))
                    offer({text.substr(token.begin, token.end - token.begin), 0, ""}, 0);
        }
    }
    std::stable_sort(candidates.begin(), candidates.end(), [&](const Candidate& a, const Candidate& b) {
        if (a.rank != b.rank) return a.rank < b.rank;
        if (member && typed.empty()) return false; // keep declaration order
        return a.item.label.size() < b.item.label.size();
    });
    if (!navigated) selected = 0;
    selected = std::min(selected, candidates.empty() ? 0 : candidates.size() - 1);
}

void CodeEditor::updatePopup(const std::string& source, bool edited, size_t oldCursor, size_t oldSize) {
    if (popup && server.completionsReady && !gotServerItems) {
        gotServerItems = true;
        refreshCandidates();
    }
    if (ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiKey_Space, ImGuiInputFlags_RouteGlobal) && ImGui::IsItemActive()) {
        openPopup(source);
        return;
    }
    if (!edited) {
        if (popup && cursor != oldCursor) popup = false;
        return;
    }
    const bool typed = cursor > oldCursor && cursor - oldCursor <= 3 && source.size() == oldSize + cursor - oldCursor;
    const TokenKind kind = kindBefore(cursor);
    const char last = cursor > 0 ? source[cursor - 1] : '\0';
    const bool quiet = kind == TokenKind::Comment || kind == TokenKind::String || kind == TokenKind::Number;
    if (popup) {
        size_t begin = cursor;
        while (begin > 0 && isWord(source[begin - 1])) --begin;
        const bool sameWord = begin == wordStart && cursor >= wordStart;
        const bool emptyWord = cursor == wordStart && (cursor == 0 || source[cursor - 1] != '.');
        if (sameWord && !emptyWord) {
            navigated = false;
            refreshCandidates();
            return;
        }
        popup = false;
    }
    if (typed && !quiet && (isWord(last) || last == '.')) openPopup(source);
}

void CodeEditor::updateSignature(bool edited) {
    // Walk back to the unclosed '(' of the call around the cursor.
    size_t open = std::string::npos;
    int depth = 0, commas = 0;
    for (size_t i = cursor; i-- > 0 && cursor - i < 2000;) {
        const char c = text[i];
        if (c == ';' || c == '{' || c == '}') break;
        if (c == ')' || c == ']') ++depth;
        if (c == '[' && depth > 0) --depth;
        if (c == ',' && depth == 0) ++commas;
        if (c == '(' && depth-- == 0) {
            if (i > 0 && isWord(text[i - 1]) && kindBefore(i) == TokenKind::Function) open = i;
            break;
        }
    }
    activeParameter = commas;
    if (open == dismissedCall) open = std::string::npos;
    else dismissedCall = std::string::npos;
    if (open == callStart && !(edited && server.signatures.empty())) return;
    // Hints appear while typing a call, not when merely clicking through code.
    if (open != std::string::npos && callStart == std::string::npos && !edited) return;
    if (open != callStart) server.signatures.clear();
    callStart = open;
    if (open != std::string::npos) server.findSignatures(cursor);
}

void CodeEditor::handleKeys() {
    if (ImGui::IsKeyPressed(ImGuiKey_Escape)) {
        if (popup) {
            popup = false;
        } else {
            dismissedCall = callStart;
            callStart = std::string::npos;
        }
    }
    // Always: ImGui's text box answers Escape by reverting everything typed since it got focus.
    keyBlock.hide(ImGuiKey_Escape);

    const ImGuiIO& io = ImGui::GetIO();
    if (io.KeyCtrl && !io.KeyAlt) {
        if (ImGui::IsKeyPressed(ImGuiKey_Z)) io.KeyShift ? restore(redo, undo) : restore(undo, redo);
        if (ImGui::IsKeyPressed(ImGuiKey_Y)) restore(redo, undo);
    }
    if (!popup || candidates.empty()) return;
    const std::string typed = text.substr(wordStart, cursor - wordStart);
    // Enter after a complete word means a new line, unless an entry was picked by hand.
    const bool complete = !navigated && std::any_of(candidates.begin(), candidates.end(),
                                                    [&](const Candidate& c) { return c.item.label == typed; });
    const size_t count = candidates.size();
    if (ImGui::IsKeyPressed(ImGuiKey_DownArrow)) selected = (selected + 1) % count, navigated = true;
    if (ImGui::IsKeyPressed(ImGuiKey_UpArrow)) selected = (selected + count - 1) % count, navigated = true;
    if (ImGui::IsKeyPressed(ImGuiKey_Tab) || (!complete && ImGui::IsKeyPressed(ImGuiKey_Enter))) accept(selected);
    for (ImGuiKey key : {ImGuiKey_DownArrow, ImGuiKey_UpArrow, ImGuiKey_Tab}) keyBlock.hide(key);
    if (!complete) keyBlock.hide(ImGuiKey_Enter);
}

void CodeEditor::accept(size_t index) {
    hasEdit = true;
    editBegin = wordStart;
    editEnd = cursor;
    editText = candidates[index].item.label;
    editCursor = editBegin + editText.size();
    popup = false;
}

void CodeEditor::drawPopup() {
    popupHovered = false;
    if (!popup || candidates.empty()) return;
    const ImGuiStyle& style = ImGui::GetStyle();
    const float row = ImGui::GetTextLineHeightWithSpacing(), em = ImGui::GetFontSize();
    const int visible = int(std::min<size_t>(candidates.size(), 10));
    const ImVec2 size(em * 26, float(visible) * row + style.WindowPadding.y * 2);
    ImVec2 at = screenPosition(wordStart);
    const bool above = at.y + em + size.y > ImGui::GetMainViewport()->WorkSize.y;
    at.y = above ? at.y - size.y : at.y + em;
    ImGui::SetNextWindowPos(at);
    ImGui::SetNextWindowSize(size);
    constexpr ImGuiWindowFlags flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings |
                                       ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoNav | ImGuiWindowFlags_Tooltip;
    ImGui::SetNextWindowBgAlpha(1);
    if (ImGui::Begin("##completion", nullptr, flags & ~ImGuiWindowFlags_NoScrollbar)) {
        popupHovered = ImGui::IsWindowHovered();
        ImGuiListClipper clipper;
        clipper.Begin(int(candidates.size()), row);
        clipper.IncludeItemByIndex(int(selected));
        while (clipper.Step())
            for (int i = clipper.DisplayStart; i < clipper.DisplayEnd; ++i) {
                const Completion& item = candidates[size_t(i)].item;
                ImGui::PushID(i);
                const float x = ImGui::GetCursorPosX();
                ImGui::Selectable("##row", size_t(i) == selected);
                if (size_t(i) == selected && navigated) ImGui::SetScrollHereY();
                if (ImGui::IsItemHovered() && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
                    accept(size_t(i));
                    refocus = true;
                }
                ImGui::SameLine(x);
                ImGui::TextUnformatted(item.label.c_str());
                const char* kind = kindName(item.kind, wordStart > 0 && text[wordStart - 1] == '.');
                ImGui::SameLine(size.x - ImGui::CalcTextSize(kind).x - style.ScrollbarSize - style.WindowPadding.x);
                ImGui::TextDisabled("%s", kind);
                ImGui::PopID();
            }
    }
    ImGui::End();
    if (!popup) return;

    const Completion& item = candidates[selected].item;
    if (gotServerItems && described != item.label) {
        described = item.label;
        server.describe(item);
    }
    if (!server.description.empty()) {
        ImGui::SetNextWindowPos(ImVec2(at.x + size.x, at.y));
        ImGui::SetNextWindowSizeConstraints(ImVec2(0, 0), ImVec2(em * 34, em * 16));
        ImGui::SetNextWindowBgAlpha(1);
        if (ImGui::Begin("##description", nullptr, flags | ImGuiWindowFlags_AlwaysAutoResize)) {
            ImGui::PushTextWrapPos(em * 33);
            ImGui::TextUnformatted(server.description.c_str());
            ImGui::PopTextWrapPos();
        }
        ImGui::End();
    }
}

void CodeEditor::drawSignature() {
    if (callStart == std::string::npos || server.signatures.empty()) return;
    // Overloads that accept this many arguments, simplest (shortest) first.
    std::vector<const Signature*> fitting;
    for (const Signature& signature : server.signatures)
        if (int(signature.parameters.size()) > activeParameter) fitting.push_back(&signature);
    if (fitting.empty()) return;
    std::stable_sort(fitting.begin(), fitting.end(),
                     [](const Signature* a, const Signature* b) { return a->label.size() < b->label.size(); });
    constexpr size_t maxShown = 4;

    ImGui::SetNextWindowPos(screenPosition(callStart), 0, ImVec2(0, 1)); // above the line
    constexpr ImGuiWindowFlags flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings |
                                       ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoInputs |
                                       ImGuiWindowFlags_Tooltip | ImGuiWindowFlags_AlwaysAutoResize;
    ImGui::SetNextWindowBgAlpha(1);
    if (ImGui::Begin("##signature", nullptr, flags)) {
        for (size_t i = 0; i < std::min(fitting.size(), maxShown); ++i) {
            const char* label = fitting[i]->label.c_str();
            const auto [begin, end] = fitting[i]->parameters[size_t(activeParameter)];
            ImGui::TextUnformatted(label, label + begin);
            ImGui::SameLine(0, 0);
            ImGui::PushStyleColor(ImGuiCol_Text, IM_COL32(255, 205, 90, 255));
            ImGui::TextUnformatted(label + begin, label + std::max(begin, end));
            ImGui::PopStyleColor();
            ImGui::SameLine(0, 0);
            ImGui::TextUnformatted(label + std::max(begin, end));
        }
        if (fitting.size() > maxShown) ImGui::TextDisabled("+%d more", int(fitting.size() - maxShown));
    }
    ImGui::End();
}

bool CodeEditor::draw(std::string& source, const std::filesystem::path& file) {
    server.poll();
    ImGui::PushID(file.string().c_str()); // a fresh undo history for each file
    const ImGuiID id = ImGui::GetID("##source");
    if (historyFile != file) {
        historyFile = file;
        undo.clear();
        redo.clear();
        text.clear();
        cursor = 0;
    }
    if (source != text) { // opened or reloaded: an active text box would otherwise keep its old copy
        if (!text.empty()) remember(cursor, false);
        // Stay on the same code when lines were added or removed above it.
        const size_t after = text.size() - std::min(cursor, text.size());
        if (after <= source.size() && source.compare(source.size() - after, after, text, text.size() - after, after) == 0)
            cursor = source.size() - after;
        cursor = std::min(cursor, source.size());
        if (ImGuiInputTextState* state = ImGui::GetInputTextState(id)) {
            const int at = int(cursor);
            state->SetSelection(at, at);
            state->ReloadUserBufAndKeepSelection();
        }
        popup = false;
        textChanged(source, file);
    }
    const size_t oldCursor = cursor, oldSize = source.size();
    if (ImGui::GetActiveID() == id) handleKeys();
    if (refocus) ImGui::SetKeyboardFocusHere();
    refocus = false;

    const ImVec2 size(-1, -ImGui::GetTextLineHeightWithSpacing());
    ImGui::PushStyleColor(ImGuiCol_Text, IM_COL32_BLACK_TRANS); // drawText() draws the colored version
    bool edited = ImGui::InputTextMultiline(
        "##source", &source, size, ImGuiInputTextFlags_AllowTabInput | ImGuiInputTextFlags_CallbackAlways | ImGuiInputTextFlags_NoUndoRedo,
        [](ImGuiInputTextCallbackData* data) { return static_cast<CodeEditor*>(data->UserData)->onInput(data); }, this);
    ImGui::PopStyleColor();
    keyBlock.restore();
    const bool active = ImGui::GetActiveID() == id;

    edited = edited && source != text; // ImGui also reports an edit after a reload
    if (edited) {
        if (!restoring) remember(oldCursor, source.size() == oldSize + 1 && cursor == oldCursor + 1);
        textChanged(source, file);
    } else if (cursor != oldCursor) {
        server.setDocument(file, text, inComputeSection(text, cursor));
    }
    if (!hasEdit) restoring = false;
    updatePopup(source, edited, oldCursor, oldSize);
    if (active) updateSignature(edited);
    else if (!hasEdit && !popupHovered) popup = false, callStart = std::string::npos; // a click on the list takes focus first
    drawText(source, id);
    drawPopup();
    drawSignature();
    ImGui::PopID();

    const size_t line = size_t(std::upper_bound(lines.begin(), lines.end(), cursor) - lines.begin());
    ImGui::TextDisabled("Ln %d, Col %d", int(line), int(cursor - lines[line - 1]) + 1);
    return edited;
}
