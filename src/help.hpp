#pragma once
#include <filesystem>
#include <string>
#include <vector>

struct MarkdownBlock {
    enum Kind { Paragraph, Heading, Bullet, Code, Table, Rule } kind;
    int level = 0;     // heading level, or bullet indentation in spaces
    std::string text;  // rows of a table and lines of code stay newline-separated
    std::string marker; // "-" or "1." for bullets
    int line = 0;      // first source line, for search results
};
std::vector<MarkdownBlock> parseMarkdown(const std::string& source);

// Offline help: Shady's own pages from docs/, plus the official Slang docs shipped with slangc.
class HelpWindow {
public:
    void toggle() { visible = !visible; }
    void search(const std::string& text); // opens the window
    void draw();

    void load();
    // Links in Shady's own pages that lead nowhere; for the smoke test.
    std::vector<std::string> brokenLinks();

    struct Page {
        std::filesystem::path path;
        std::string title;
        std::string source;
        bool official;
        std::vector<MarkdownBlock> blocks; // parsed on first view
    };
    std::vector<Page> pages;

private:
    void show(int page, int line = -1);
    void follow(const std::string& link);
    bool resolve(const Page& from, const std::string& link, int& page, int& line);
    void drawList();
    void drawPage(Page& page);
    void drawInline(const std::string& text);

    bool visible = false, loaded = false;
    int current = 0;
    int scrollToLine = -1;
    std::string query, pendingLink;
    std::vector<int> history;
};
