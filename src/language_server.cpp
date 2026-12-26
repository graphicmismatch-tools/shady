#include "language_server.hpp"

#include "compiler.hpp"
#include "json.hpp"

#include <algorithm>
#include <cstdlib>
#ifndef _WIN32
#include <csignal>
#endif

namespace fs = std::filesystem;

namespace {

std::string utf8(const fs::path& path) {
    auto text = path.generic_u8string();
    return {text.begin(), text.end()};
}

bool isContinuation(char c) { return (c & 0xC0) == 0x80; }

} // namespace

std::string fileUri(const fs::path& path) {
    std::string out = "file://";
    std::string text = utf8(path);
    if (!text.starts_with('/')) text.insert(0, "/"); // C:/x -> file:///C:/x
    for (const char c : text) {
        if (SDL_isalnum(static_cast<unsigned char>(c)) || SDL_strchr("/-_.~", c)) {
            out += c;
        } else {
            char escaped[4];
            SDL_snprintf(escaped, sizeof escaped, "%%%02X", static_cast<unsigned char>(c));
            out += escaped;
        }
    }
    return out;
}

void LanguageServer::start() {
    if (process || startsLeft == 0) return;
    --startsLeft;
#ifdef _WIN32
    const char* name = "slangd.exe";
#else
    const char* name = "slangd";
    std::signal(SIGPIPE, SIG_IGN); // writing to a crashed slangd must not end the app
#endif
    const std::string slangc = slangcPath();
    const fs::path folder = fs::path(std::u8string(slangc.begin(), slangc.end())).parent_path();
    const std::string program = utf8(folder / name);
    const char* args[] = {program.c_str(), nullptr};

    SDL_PropertiesID props = SDL_CreateProperties();
    SDL_SetPointerProperty(props, SDL_PROP_PROCESS_CREATE_ARGS_POINTER, args);
    SDL_SetNumberProperty(props, SDL_PROP_PROCESS_CREATE_STDIN_NUMBER, SDL_PROCESS_STDIO_APP);
    SDL_SetNumberProperty(props, SDL_PROP_PROCESS_CREATE_STDOUT_NUMBER, SDL_PROCESS_STDIO_APP);
    SDL_SetNumberProperty(props, SDL_PROP_PROCESS_CREATE_STDERR_NUMBER, SDL_PROCESS_STDIO_NULL);
    process = SDL_CreateProcessWithProperties(props);
    SDL_DestroyProperties(props);
    if (!process) {
        startsLeft = 0;
        return;
    }
    ready = true; // slangd rejects anything sent before it has answered initialize
    request("initialize", "{\"processId\":null,\"rootUri\":null,\"capabilities\":{\"workspace\":{\"configuration\":true}}}");
    ready = false;
    send("{\"jsonrpc\":\"2.0\",\"method\":\"initialized\",\"params\":{}}");
}

void LanguageServer::stop() {
    if (process) {
        SDL_KillProcess(process, true);
        SDL_DestroyProcess(process);
    }
    process = nullptr;
    opened = ready = false;
    nextId = 1; // initialize is always request 1
    completionId = describeId = signatureId = 0;
    held.clear();
    incoming.clear();
    outgoing.clear();
}

void LanguageServer::send(const std::string& body) {
    (ready ? outgoing : held) += "Content-Length: " + std::to_string(body.size()) + "\r\n\r\n" + body;
}

int LanguageServer::request(const char* method, const std::string& params) {
    const int id = nextId++;
    send("{\"jsonrpc\":\"2.0\",\"id\":" + std::to_string(id) + ",\"method\":\"" + method + "\",\"params\":" + params + "}");
    return id;
}

// LSP counts columns in UTF-16 units.
std::string LanguageServer::position(size_t offset) const {
    offset = std::min(offset, document.size());
    int line = 0, column = 0;
    for (size_t i = 0; i < offset; ++i) {
        const char c = document[i];
        if (c == '\n') {
            ++line;
            column = 0;
        } else if (!isContinuation(c)) {
            column += (c & 0xF8) == 0xF0 ? 2 : 1;
        }
    }
    return "{\"line\":" + std::to_string(line) + ",\"character\":" + std::to_string(column) + "}";
}

void LanguageServer::setDocument(const fs::path& file, const std::string& text, bool computeStage) {
    start();
    if (!process) return;
    const std::string newUri = fileUri(file);
    if (opened && newUri != uri) {
        send("{\"jsonrpc\":\"2.0\",\"method\":\"textDocument/didClose\",\"params\":{\"textDocument\":{\"uri\":" + jsonQuote(uri) + "}}}");
        opened = false;
    }
    if (computeStage != compute) {
        compute = computeStage;
        // slangd answers by asking for the configuration again. Hold everything else until
        // then, or it would answer using the old macros; see handle().
        send("{\"jsonrpc\":\"2.0\",\"method\":\"workspace/didChangeConfiguration\",\"params\":{\"settings\":null}}");
        ready = false;
    }
    if (!opened) {
        uri = newUri;
        document = text;
        opened = true;
        send("{\"jsonrpc\":\"2.0\",\"method\":\"textDocument/didOpen\",\"params\":{\"textDocument\":{\"uri\":" + jsonQuote(uri) +
             ",\"languageId\":\"slang\",\"version\":" + std::to_string(++version) + ",\"text\":" + jsonQuote(text) + "}}}");
        return;
    }
    if (text == document) return;

    // Always send a range: slangd treats a change without one as an insertion.
    const size_t shorter = std::min(text.size(), document.size());
    size_t head = 0, tail = 0;
    while (head < shorter && text[head] == document[head]) ++head;
    while (head > 0 && head < document.size() && isContinuation(document[head])) --head;
    while (tail < shorter - head && text[text.size() - 1 - tail] == document[document.size() - 1 - tail]) ++tail;
    while (tail > 0 && isContinuation(document[document.size() - tail])) --tail;
    const std::string range = "{\"start\":" + position(head) + ",\"end\":" + position(document.size() - tail) + "}";
    send("{\"jsonrpc\":\"2.0\",\"method\":\"textDocument/didChange\",\"params\":{\"textDocument\":{\"uri\":" + jsonQuote(uri) +
         ",\"version\":" + std::to_string(++version) + "},\"contentChanges\":[{\"range\":" + range +
         ",\"text\":" + jsonQuote(text.substr(head, text.size() - head - tail)) + "}]}}");
    document = text;
}

void LanguageServer::complete(size_t offset) {
    completionsReady = false;
    completions.clear();
    if (opened)
        completionId = request("textDocument/completion", "{\"textDocument\":{\"uri\":" + jsonQuote(uri) + "},\"position\":" +
                                                              position(offset) + ",\"context\":{\"triggerKind\":1}}");
}

void LanguageServer::describe(const Completion& item) {
    description.clear();
    describeId = 0;
    if (opened && !item.data.empty())
        describeId = request("completionItem/resolve", "{\"label\":" + jsonQuote(item.label) + ",\"kind\":" +
                                                           std::to_string(item.kind) + ",\"data\":" + jsonQuote(item.data) + "}");
}

void LanguageServer::findSignatures(size_t offset) {
    if (opened)
        signatureId = request("textDocument/signatureHelp",
                              "{\"textDocument\":{\"uri\":" + jsonQuote(uri) + "},\"position\":" + position(offset) + "}");
}

void LanguageServer::handle(const std::string& body) {
    Json message;
    if (!parseJson(body, message)) return;
    const Json& id = message["id"];
    const std::string& method = message["method"].text;

    if (!method.empty()) {
        if (id.type != Json::Number) return; // notification, e.g. diagnostics; Shady uses slangc's
        std::string result = "null";
        if (method == "workspace/configuration") {
            const int space = compute ? 2 : 1; // slots do not affect completion, but must parse
            result = "[";
            for (const Json& item : message["params"]["items"].items) {
                if (result.size() > 1) result += ",";
                const std::string& section = item["section"].text;
                if (section == "slang.predefinedMacros")
                    result += std::string("[") + (compute ? "\"SHADY_STAGE_COMPUTE=1\"," : "") +
                              "\"SHADY_PARAMS_SET=" + std::to_string(space) + "\",\"SHADY_PARAMS_SPACE=space" +
                              std::to_string(space) + "\",\"SHADY_INSTANCES_IN=t6\",\"SHADY_INSTANCES_OUT=u0\",\"SHADY_ORDER_IN=t7\",\"SHADY_INSTANCES_BINDING=6\",\"SHADY_ORDER_BINDING=7\",\"SHADY_TEXTURE_SET=0\",\"SHADY_TEXTURE_SPACE=space0\"]";
                else if (section == "slang.additionalSearchPaths")
                    result += "[" + jsonQuote(utf8(resourcePath("shaders"))) + "]";
                else
                    result += "null";
            }
            result += "]";
        }
        ready = true;
        send("{\"jsonrpc\":\"2.0\",\"id\":" + std::to_string(int(id.number)) + ",\"result\":" + result + "}");
        outgoing += std::exchange(held, {});
        return;
    }

    const Json& result = message["result"];
    const int answered = int(id.number);
    if (answered == 1) {
        ready = true;
        outgoing += std::exchange(held, {});
        return;
    }
    if (answered == completionId) {
        completionsReady = true;
        for (const Json& item : (result.type == Json::Array ? result : result["items"]).items)
            completions.push_back({item["label"].text, int(item["kind"].number), item["data"].text});
    } else if (answered == describeId) {
        const Json& docs = result["documentation"];
        description = result["detail"].text;
        const std::string& text = docs.type == Json::Object ? docs["value"].text : docs.text;
        if (!description.empty() && !text.empty()) description += "\n";
        description += text;
    } else if (answered == signatureId) {
        signatures.clear();
        for (const Json& item : result["signatures"].items) {
            Signature signature{item["label"].text, {}};
            for (const Json& parameter : item["parameters"].items) {
                const auto& range = parameter["label"].items;
                const int size = int(signature.label.size());
                if (range.size() == 2)
                    signature.parameters.emplace_back(std::clamp(int(range[0].number), 0, size),
                                                      std::clamp(int(range[1].number), 0, size));
            }
            signatures.push_back(std::move(signature));
        }
    }
}

void LanguageServer::poll() {
    if (!process) return;
    // Small pieces: a non-blocking Windows pipe takes nothing at all from a write larger than its buffer.
    size_t sent = 0;
    while (sent < outgoing.size()) {
        const size_t count = SDL_WriteIO(SDL_GetProcessInput(process), outgoing.data() + sent,
                                         std::min<size_t>(outgoing.size() - sent, 1024));
        if (count == 0) break; // full; continue next frame
        sent += count;
    }
    outgoing.erase(0, sent);
    SDL_IOStream* output = SDL_GetProcessOutput(process);
    char buffer[16384];
    while (const size_t count = SDL_ReadIO(output, buffer, sizeof buffer)) incoming.append(buffer, count);
    if (SDL_GetIOStatus(output) != SDL_IO_STATUS_NOT_READY && SDL_WaitProcess(process, false, nullptr)) {
        stop(); // it exited; the next setDocument() starts it again
        return;
    }
    while (true) {
        const size_t header = incoming.find("\r\n\r\n");
        if (header == std::string::npos) return;
        const size_t field = incoming.find("Content-Length:");
        const size_t length = field < header ? size_t(std::strtoul(incoming.c_str() + field + 15, nullptr, 10)) : 0;
        if (incoming.size() < header + 4 + length) return;
        const std::string body = incoming.substr(header + 4, length);
        incoming.erase(0, header + 4 + length);
        handle(body);
    }
}
