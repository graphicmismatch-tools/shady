# AI tools (MCP)

Shady can be used by AI tools that support the [Model Context Protocol](https://modelcontextprotocol.io), such as
Claude. They can write shaders, see compile errors, look at the rendered image, and send the result to your engine.
Shady itself contains no AI and sends nothing over the network. What the AI tool does with it is up to that tool.

## Setup

The tool has to start `shady --mcp`. With Claude Code:

```sh
claude mcp add shady -- /path/to/shady --mcp
```

Other tools have a settings file with a list of servers:

```json
{
  "mcpServers": {
    "shady": {"command": "/path/to/shady", "args": ["--mcp"]}
  }
}
```

## Tools

| Tool | What it does |
|------|--------------|
| `docs` | Reads these pages and the Slang guide |
| `list_projects`, `create_project`, `read_project` | Finds, starts and reads projects |
| `write_shader`, `add_shader` | Changes a shader and compiles it, or adds one to the project |
| `update_project` | Changes the mesh, camera, parameters and other settings |
| `compile`, `render` | Checks a shader, or draws it and returns the image |
| `export`, `list_engines`, `send_to_engine`, `install_bridge` | Brings it into [an engine](3-exporting.md) |

Shady can have the same project open. It shows the changes right away, unless you have unsaved edits: then it keeps
yours and says so in the log.

The AI tool can write `.slang` and `.shady` files, exports, and the bridge plugin, wherever you can. Most tools ask you
before each step. Keep projects in version control if you let it work alone.
