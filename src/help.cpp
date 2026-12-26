#include "help.hpp"

#include "compiler.hpp"

#include <SDL3/SDL.h>
#include <imgui.h>
#include <imgui_stdlib.h>

#include <algorithm>
#include <cstring>
#include <fstream>
#include <iterator>
#include <sstream>
#include <utility>

namespace fs = std::filesystem;

namespace {

std::string trim(const std::string& text) {
    const size_t begin = text.find_first_not_of(" \t\r");
    return begin == std::string::npos ? "" : text.substr(begin, text.find_last_not_of(" \t\r") - begin + 1);
}

std::string lower(std::string text) {
    for (char& c : text) c = char(SDL_tolower(static_cast<unsigned char>(c)));
    return text;
}

bool consistsOf(const std::string& text, char c, size_t atLeast) {
    return text.size() >= atLeast && text.find_first_not_of(c) == std::string::npos;
}

// "Using `foo` in C++" -> "using-foo-in-c", the anchor GitHub-style links use.
std::string slug(const std::string& heading) {
    std::string out;
    for (char c : lower(heading)) {
        if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '-') out += c;
        if (c == ' ') out += '-';
    }
    return out;
}

// Splits "- text", "* text" or "12. text"; returns false for anything else.
bool splitBullet(const std::string& text, std::string& marker, std::string& rest) {
    size_t end = 0;
    if (!text.empty() && std::strchr("-*+", text[0])) {
        end = 1;
    } else {
        while (end < text.size() && end < 3 && SDL_isdigit(text[end])) ++end;
        if (end == 0 || end >= text.size() || text[end] != '.') return false;
        ++end;
    }
    if (end >= text.size() || text[end] != ' ') return false;
    marker = SDL_isdigit(text[0]) ? text.substr(0, end) : "-";
    rest = trim(text.substr(end));
    return true;
}

std::vector<std::string> splitRow(const std::string& row) {
    std::vector<std::string> cells(1);
    bool code = false;
    const std::string text = trim(row);
    for (size_t i = text.starts_with('|') ? 1 : 0; i < text.size(); ++i) {
        if (text[i] == '`') code = !code;
        if (text[i] == '\\' && i + 1 < text.size() && text[i + 1] == '|')
            cells.back() += text[++i];
        else if (text[i] == '|' && !code)
            cells.emplace_back();
        else
            cells.back() += text[i];
    }
    if (cells.size() > 1 && trim(cells.back()).empty()) cells.pop_back();
    for (auto& cell : cells) cell = trim(cell);
    return cells;
}

struct Span {
    std::string text, link;
    bool code = false, bold = false;
};

std::vector<Span> parseInline(const std::string& text) {
    std::vector<Span> spans;
    std::string plain;
    bool bold = false;
    auto flush = [&] {
        if (!plain.empty()) spans.push_back({plain, "", false, bold});
        plain.clear();
    };
    for (size_t i = 0; i < text.size();) {
        if (text[i] == '`') {
            const size_t ticks = text.find_first_not_of('`', i);
            const std::string fence = text.substr(i, ticks == std::string::npos ? ticks : ticks - i);
            const size_t end = text.find(fence, i + fence.size());
            if (end != std::string::npos) {
                flush();
                spans.push_back({text.substr(i + fence.size(), end - i - fence.size()), "", true, false});
                i = end + fence.size();
                continue;
            }
        } else if (text.compare(i, 2, "**") == 0) {
            flush();
            bold = !bold;
            i += 2;
            continue;
        } else if (text[i] == '*' && i + 1 < text.size() &&
                   (text[i + 1] != ' ' || (i > 0 && text[i - 1] != ' '))) {
            ++i; // *emphasis* is shown as plain text
            continue;
        } else if (text[i] == '\\' && i + 1 < text.size() && SDL_ispunct(text[i + 1])) {
            plain += text[i + 1];
            i += 2;
            continue;
        } else if (text[i] == '[') {
            const size_t middle = text.find("](", i);
            const size_t end = middle == std::string::npos ? middle : text.find(')', middle);
            if (end != std::string::npos && text.find('[', i + 1) > middle) {
                flush();
                std::string label = text.substr(i + 1, middle - i - 1);
                std::erase(label, '`');
                spans.push_back({label, text.substr(middle + 2, end - middle - 2), false, bold});
                i = end + 1;
                continue;
            }
        } else if (text[i] == '<') { // drop HTML tags such as <br> and <a id="x">, keep "a < b"
            const size_t end = text.find('>', i);
            if (end != std::string::npos && i + 1 < text.size() &&
                (SDL_isalpha(text[i + 1]) || text[i + 1] == '/')) {
                i = end + 1;
                continue;
            }
        }
        plain += text[i++];
    }
    flush();
    return spans;
}

} // namespace

std::vector<MarkdownBlock> parseMarkdown(const std::string& source) {
    std::vector<std::string> lines;
    std::istringstream stream(source);
    for (std::string line; std::getline(stream, line);) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        lines.push_back(line);
    }

    std::vector<MarkdownBlock> blocks;
    size_t i = 0;
    if (!lines.empty() && lines[0] == "---") { // front matter
        const auto end = std::find(lines.begin() + 1, lines.end(), "---");
        if (end != lines.end()) i = size_t(end - lines.begin()) + 1;
    }
    bool open = false; // whether the next plain line continues the last block
    for (; i < lines.size(); ++i) {
        const std::string text = trim(lines[i]);
        const int number = int(i);
        const int indent = int(std::min(lines[i].find_first_not_of(' '), lines[i].size()));
        std::string marker, rest;

        if (text.empty()) {
            open = false;
        } else if (text.starts_with("```") || text.starts_with("~~~")) {
            const std::string fence = text.substr(0, 3);
            MarkdownBlock block{MarkdownBlock::Code, 0, "", "", number};
            for (++i; i < lines.size() && !trim(lines[i]).starts_with(fence); ++i)
                block.text += lines[i] + "\n";
            blocks.push_back(block);
            open = false;
        } else if (text.starts_with("<!--")) {
            while (i < lines.size() && lines[i].find("-->") == std::string::npos) ++i;
        } else if (const size_t level = text.find_first_not_of('#');
                   text[0] == '#' && level != std::string::npos && level <= 6 && text[level] == ' ') {
            blocks.push_back({MarkdownBlock::Heading, int(level), trim(text.substr(level)), "", number});
            open = false;
        } else if (open && blocks.back().kind == MarkdownBlock::Paragraph &&
                   (consistsOf(text, '=', 3) || consistsOf(text, '-', 3))) {
            blocks.back().kind = MarkdownBlock::Heading;
            blocks.back().level = text[0] == '=' ? 1 : 2;
            open = false;
        } else if (consistsOf(text, '-', 3) || consistsOf(text, '*', 3)) {
            blocks.push_back({MarkdownBlock::Rule, 0, "", "", number});
            open = false;
        } else if (text[0] == '|') {
            if (!open || blocks.back().kind != MarkdownBlock::Table)
                blocks.push_back({MarkdownBlock::Table, 0, "", "", number});
            blocks.back().text += text + "\n";
            open = true;
        } else if (splitBullet(text, marker, rest)) {
            blocks.push_back({MarkdownBlock::Bullet, indent, rest, marker, number});
            open = true;
        } else if (open && blocks.back().kind != MarkdownBlock::Table) {
            blocks.back().text += " " + text;
        } else {
            blocks.push_back({MarkdownBlock::Paragraph, 0, text, "", number});
            open = true;
        }
    }
    return blocks;
}

void HelpWindow::load() {
    if (loaded) return;
    loaded = true;
    auto add = [&](const fs::path& path, bool official) {
        std::ifstream file(path, std::ios::binary);
        if (!file) return;
        Page page{path.lexically_normal(), "", std::string(std::istreambuf_iterator<char>(file), {}), official, {}};
        for (const auto& block : parseMarkdown(page.source))
            if (block.kind == MarkdownBlock::Heading) {
                for (const Span& span : parseInline(block.text)) page.title += span.text;
                break;
            }
        if (page.title.empty()) page.title = path.stem().string();
        pages.push_back(std::move(page));
    };
    auto addFolder = [&](const fs::path& folder, bool official) {
        std::error_code ec;
        std::vector<fs::path> files;
        for (fs::directory_iterator it(folder, ec), end; !ec && it != end; it.increment(ec))
            if (it->path().extension() == ".md") files.push_back(it->path());
        std::sort(files.begin(), files.end());
        for (const auto& file : files) add(file, official);
    };

    addFolder(resourcePath("docs"), false);
    const std::string slangc = slangcPath();
    const fs::path bin = fs::path(std::u8string(slangc.begin(), slangc.end())).parent_path();
    if (bin.empty()) return; // found through PATH only, so its docs cannot be located
    std::error_code ec;
    fs::path official = fs::weakly_canonical(bin, ec).parent_path() / "share/doc/slang";
    addFolder(official / "user-guide", true);
    for (const char* name : {"command-line-slangc-reference.md", "wave-intrinsics.md", "target-compatibility.md", "faq.md"})
        add(official / name, true);
}

bool HelpWindow::resolve(const Page& from, const std::string& link, int& page, int& line) {
    const size_t hash = link.find('#');
    const std::string file = link.substr(0, hash), anchor = hash == std::string::npos ? "" : link.substr(hash + 1);
    page = -1;
    line = -1;
    for (int i = 0; i < int(pages.size()); ++i) // by name: the guide links to both .md and .html
        if (file.empty() ? &pages[i] == &from
                         : pages[i].official == from.official && pages[i].path.stem() == fs::path(file).stem())
            page = i;
    if (page < 0) return false;
    if (anchor.empty()) return true;
    for (const auto& block : parseMarkdown(pages[page].source))
        if (block.kind == MarkdownBlock::Heading && slug(block.text) == lower(anchor)) line = block.line;
    return line >= 0;
}

std::vector<std::string> HelpWindow::brokenLinks() {
    std::vector<std::string> broken;
    int page, line;
    for (const Page& from : pages) {
        if (from.official) continue;
        for (const auto& block : parseMarkdown(from.source)) {
            if (block.kind == MarkdownBlock::Code) continue;
            for (const Span& span : parseInline(block.text))
                if (!span.link.empty() && span.link.find("://") == std::string::npos && !resolve(from, span.link, page, line))
                    broken.push_back(from.path.filename().string() + ": " + span.link);
        }
    }
    return broken;
}

void HelpWindow::show(int page, int line) {
    if (page != current) history.push_back(current);
    current = page;
    scrollToLine = std::max(line, 0);
}

void HelpWindow::follow(const std::string& link) {
    int page, line;
    if (link.find("://") != std::string::npos)
        SDL_OpenURL(link.c_str());
    else if (resolve(pages[current], link, page, line) || page >= 0)
        show(page, line);
}

void HelpWindow::search(const std::string& text) {
    visible = true;
    query = text;
}

void HelpWindow::drawList() {
    ImGui::SetNextItemWidth(-1);
    ImGui::InputTextWithHint("##search", "Search", &query);
    ImGui::BeginChild("list");
    const std::string needle = lower(trim(query));
    if (needle.size() < 2) {
        for (int i = 0; i < int(pages.size()); ++i) {
            if (i == 0 || pages[i].official != pages[i - 1].official)
                ImGui::SeparatorText(pages[i].official ? "Official Slang docs" : "Shady");
            ImGui::PushID(i);
            if (ImGui::Selectable(pages[i].title.c_str(), i == current)) show(i);
            ImGui::PopID();
        }
        if (!pages.empty() && !pages.back().official) {
            ImGui::SeparatorText("Official Slang docs");
            ImGui::TextWrapped("Not found next to slangc. See Troubleshooting.");
        }
    } else {
        // ponytail: scans about 1 MB per frame while searching; index it if that ever shows.
        constexpr int maxPerPage = 20;
        bool any = false;
        for (int i = 0; i < int(pages.size()); ++i) {
            std::istringstream lines(pages[i].source);
            int number = 0, hits = 0;
            for (std::string line; std::getline(lines, line) && hits < maxPerPage; ++number) {
                if (lower(line).find(needle) == std::string::npos) continue;
                if (hits++ == 0) ImGui::SeparatorText(pages[i].title.c_str());
                any = true;
                ImGui::PushID(i);
                ImGui::PushID(number);
                if (ImGui::Selectable((trim(line) + "##hit").c_str())) show(i, number);
                ImGui::PopID();
                ImGui::PopID();
            }
        }
        if (!any) ImGui::TextDisabled("Nothing found.");
    }
    ImGui::EndChild();
}

// Word-wraps mixed plain, code, bold and link text within the available width.
void HelpWindow::drawInline(const std::string& text) {
    const float left = ImGui::GetCursorPosX();
    const float right = left + ImGui::GetContentRegionAvail().x;
    const float space = ImGui::CalcTextSize(" ").x;
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(0, ImGui::GetStyle().ItemSpacing.y * 0.5f));
    bool first = true, gap = false;
    float x = left;
    for (const Span& span : parseInline(text)) {
        ImVec4 color = ImGui::GetStyleColorVec4(ImGuiCol_Text);
        if (span.code) color = ImVec4(1.0f, 0.78f, 0.47f, 1);
        if (span.bold) color = ImVec4(1, 1, 1, 1);
        if (!span.link.empty()) color = ImGui::GetStyleColorVec4(ImGuiCol_TextLink);
        for (size_t i = 0; i < span.text.size();) {
            if (span.text[i] == ' ') {
                gap = true;
                ++i;
                continue;
            }
            const size_t end = std::min(span.text.find(' ', i), span.text.size());
            const std::string word = span.text.substr(i, end - i);
            const float width = ImGui::CalcTextSize(word.c_str()).x;
            const float start = x + (gap && !first ? space : 0);
            if (!first && start + width <= right) {
                ImGui::SameLine();
                ImGui::SetCursorPosX(start); // SameLine(x) is column-relative inside tables
                x = start + width;
            } else {
                ImGui::SetCursorPosX(left);
                x = left + width;
            }
            ImGui::PushStyleColor(ImGuiCol_Text, color);
            ImGui::TextUnformatted(word.c_str());
            ImGui::PopStyleColor();
            if (!span.link.empty()) {
                if (ImGui::IsItemHovered()) {
                    ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
                    ImGui::SetTooltip("%s", span.link.c_str());
                }
                if (ImGui::IsItemClicked()) pendingLink = span.link;
            }
            first = gap = false;
            i = end;
        }
    }
    ImGui::PopStyleVar();
    if (first) ImGui::NewLine();
}

void HelpWindow::drawPage(Page& page) {
    if (page.blocks.empty()) page.blocks = parseMarkdown(page.source);
    const float base = ImGui::GetStyle().FontSizeBase;
    int id = 0;
    for (size_t i = 0; i < page.blocks.size(); ++i) {
        const MarkdownBlock& block = page.blocks[i];
        if (scrollToLine >= 0 && (i + 1 == page.blocks.size() || page.blocks[i + 1].line > scrollToLine)) {
            ImGui::SetScrollHereY(0);
            scrollToLine = -1;
        }
        ImGui::PushID(id++);
        switch (block.kind) {
        case MarkdownBlock::Heading:
            if (i > 0) ImGui::Dummy(ImVec2(0, ImGui::GetTextLineHeight() * 0.4f));
            ImGui::PushFont(nullptr, base * (block.level == 1 ? 1.6f : block.level == 2 ? 1.3f : 1.1f));
            drawInline("**" + block.text + "**");
            ImGui::PopFont();
            if (block.level <= 2) ImGui::Separator();
            break;
        case MarkdownBlock::Paragraph:
            drawInline(block.text);
            break;
        case MarkdownBlock::Bullet: {
            const float indent = ImGui::GetFontSize() * (1 + float(block.level) * 0.5f);
            ImGui::Indent(indent);
            ImGui::TextUnformatted(block.marker.c_str());
            ImGui::SameLine();
            drawInline(block.text);
            ImGui::Unindent(indent);
            break;
        }
        case MarkdownBlock::Code: {
            ImGui::PushStyleColor(ImGuiCol_ChildBg, ImGui::GetStyleColorVec4(ImGuiCol_FrameBg));
            ImGui::BeginChild("code", ImVec2(0, 0), ImGuiChildFlags_AutoResizeY | ImGuiChildFlags_AlwaysUseWindowPadding,
                              ImGuiWindowFlags_HorizontalScrollbar);
            ImGui::TextUnformatted(block.text.c_str());
            ImGui::EndChild();
            ImGui::PopStyleColor();
            if (ImGui::BeginPopupContextItem("copy")) {
                if (ImGui::MenuItem("Copy code")) ImGui::SetClipboardText(block.text.c_str());
                ImGui::EndPopup();
            }
            break;
        }
        case MarkdownBlock::Table: {
            std::istringstream rows(block.text);
            std::string row;
            std::getline(rows, row);
            const auto header = splitRow(row);
            const int columns = std::min(int(header.size()), 32);
            if (ImGui::BeginTable("table", columns, ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg | ImGuiTableFlags_Resizable)) {
                auto drawRow = [&](const std::vector<std::string>& cells, bool strong) {
                    ImGui::TableNextRow();
                    for (int c = 0; c < columns && c < int(cells.size()); ++c) {
                        ImGui::TableNextColumn();
                        drawInline(strong ? "**" + cells[c] + "**" : cells[c]);
                    }
                };
                drawRow(header, true);
                while (std::getline(rows, row))
                    if (row.find_first_not_of("|-: \t") != std::string::npos) drawRow(splitRow(row), false);
                ImGui::EndTable();
            }
            break;
        }
        case MarkdownBlock::Rule:
            ImGui::Separator();
            break;
        }
        ImGui::PopID();
        ImGui::Spacing();
    }
}

void HelpWindow::draw() {
    if (!visible) return;
    load();
    const ImVec2 area = ImGui::GetMainViewport()->WorkSize;
    ImGui::SetNextWindowSize(ImVec2(area.x * 0.7f, area.y * 0.8f), ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowPos(ImVec2(area.x * 0.5f, area.y * 0.5f), ImGuiCond_FirstUseEver, ImVec2(0.5f, 0.5f));
    if (ImGui::Begin("Help", &visible, ImGuiWindowFlags_NoCollapse)) {
        if (pages.empty()) {
            ImGui::TextWrapped("No help pages found in %s", resourcePath("docs").string().c_str());
        } else {
            ImGui::BeginChild("contents", ImVec2(ImGui::GetFontSize() * 20, 0), ImGuiChildFlags_ResizeX);
            ImGui::BeginDisabled(history.empty());
            if (ImGui::Button("Back")) {
                current = history.back();
                history.pop_back();
                scrollToLine = 0;
            }
            ImGui::EndDisabled();
            ImGui::SameLine();
            drawList();
            ImGui::EndChild();
            ImGui::SameLine();
            ImGui::PushID(current); // each page keeps its own scroll position
            ImGui::BeginChild("page", ImVec2(0, 0), ImGuiChildFlags_AlwaysUseWindowPadding);
            drawPage(pages[current]);
            ImGui::EndChild();
            ImGui::PopID();
            if (!pendingLink.empty()) follow(std::exchange(pendingLink, {}));
        }
    }
    ImGui::End();
}
