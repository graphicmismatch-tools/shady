#pragma once
#include <string>

// Lets AI tools work with Shady, over the Model Context Protocol (https://modelcontextprotocol.io).
// Reads one JSON-RPC message per line from stdin until it closes, and answers on stdout.
int runMcpServer();

// The answer to one message, on one line. Empty if there is none, as for notifications.
std::string answerMcp(const std::string& message);
