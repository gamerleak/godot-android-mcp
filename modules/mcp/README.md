# Godot Native C++ MCP Server (`modules/mcp`)

Native Model Context Protocol (MCP) server embedded directly inside the Godot 4.8 Editor as a C++ engine module — **zero Node.js, Python, or external bridge dependencies**. Built specifically so the **Godot Android Editor** can be controlled end-to-end by any MCP-compatible AI assistant, including **live editor & game screen vision**, **live runtime debugging**, and **dedicated in-editor subsystems**.

> **Scope note:** Gives the AI full access to everything inside the Godot Editor (including Project Settings, InputMap, Autoloads, Live Debugger, TileMap/GridMap, Audio, Shaders/Materials, Plugins, Import Settings, Themes, Navigation, and Viewport tools), while intentionally **excluding compilation, APK export, and out-of-editor build actions**.

## Protocol & Transports (Dual-Era)

Default port: `6550` (configurable via **MCP** bottom dock or `Editor Settings -> Network -> Mcp Server`).

- **MCP `2026-07-28` Stateless HTTP (Primary)**: `POST /mcp`
  - Stateless single-endpoint transport (`GET /mcp` and `DELETE /mcp` return `405 Method Not Allowed` when `MCP-Protocol-Version: 2026-07-28` is sent).
  - Supports mandatory `server/discover`, per-request `_meta` (`io.modelcontextprotocol/protocolVersion`, `io.modelcontextprotocol/clientCapabilities`), HTTP routing headers (`MCP-Protocol-Version`, `Mcp-Method`, `Mcp-Name` including `=?base64?...?=` sentinel decoding), `resultType: "complete"`, `ttlMs`/`cacheScope`, deterministic sorted `tools/list`, `resources/templates/list`, and standard error codes (`-32020` `HeaderMismatch`, `-32022` `UnsupportedProtocolVersionError`).
- **Legacy Streamable HTTP (`2025-11-25`, `2025-06-18`, `2025-03-26`)**: `POST /mcp`, `GET /mcp`, `DELETE /mcp`
  - Full `initialize` / `notifications/initialized` handshake and `Mcp-Session-Id` session management.
- **Legacy HTTP + SSE (`2024-11-05`)**: `GET /sse` + `POST /messages?sessionId=...`
- **Health check**: `GET /health` or `GET /`

### Connecting on Android

1. **Same Android device (Termux / local AI client)**:
   `http://127.0.0.1:6550/mcp`
2. **Another device on the same Wi-Fi (PC / laptop / phone)**:
   Toggle **Allow LAN (Wi-Fi)** in the **MCP** bottom dock — the dock displays your Android device's LAN URL (e.g. `http://192.168.x.x:6550/mcp`) with a one-tap **Copy URL** button.
3. **USB via ADB port forwarding**:
   ```bash
   adb forward tcp:6550 tcp:6550
   ```
   Then connect your desktop AI client to `http://127.0.0.1:6550/mcp`.

### Optional Security

Set `network/mcp_server/auth_token` in **Editor Settings** to require `Authorization: Bearer <token>` on all `/mcp`, `/sse`, and `/messages` requests.

## Editor Settings (`network/mcp_server/*`)

| Setting | Default | Description |
|---|---|---|
| `enabled` | `true` | Auto-start MCP server when opening a project |
| `host` | `127.0.0.1` | Bind host when `allow_lan` is false |
| `allow_lan` | `false` | Bind on `0.0.0.0` for Wi-Fi LAN access |
| `port` | `6550` | TCP listening port |
| `auth_token` | `""` | Optional Bearer token for authentication |
| `allow_script_execution` | `true` | Allow `execute_editor_script` tool |
| `screenshot_max_width` | `1280` | Default max width for screenshots (`0` = native) |

## Included Tools (87)

### Screen Vision & Editor Control (12)
- `capture_editor_screen` — Screenshot of the entire Godot Editor UI (`png`/`jpg`)
- `capture_viewport` — Screenshot of the `2d` viewport, `3d` viewport (`0..3`), or any `SubViewport` node
- `get_editor_state` — Full snapshot (scenes, selection, main screen, open scripts, play state, undo/redo)
- `get_editor_log` — Read Output prints, warnings, script/shader errors
- `set_main_screen` — Switch between `2D`, `3D`, `Script`, `Game`, `AssetLib` and distraction-free mode
- `focus_viewport_camera` — Pan/zoom 2D camera or position/look_at 3D camera, or frame selection
- `run_project` / `stop_project` — Play main, current, or custom scene and stop playback
- `editor_undo_redo` — Undo/redo N steps in the editor history
- `query_class_db` — Search and inspect Godot 4.8's live `ClassDB` & built-in docs
- `execute_editor_script` — Run GDScript snippets inside the live Editor and capture return values + logs
- `simulate_editor_input` — Inject keyboard, mouse, click, or touch/tap events into the Editor viewport

### Scene Tree, Nodes & Animations (19)
- `get_scene_tree`, `get_node_properties`, `add_node`, `instantiate_scene`, `delete_node`, `duplicate_node`, `reparent_node`, `rename_node`, `set_node_properties`, `select_nodes`, `manage_node_groups`, `manage_signals`, `call_node_method`
- `create_scene`, `open_scene`, `save_scene`, `close_scene`, `switch_scene_tab`
- `manage_animation` — Create/delete animations, add tracks, insert keyframes, play/stop on `AnimationPlayer`

### Project, Files, Scripts, Resources & Settings (20)
- `list_directory`, `search_files`, `read_file`, `write_file`, `edit_file`, `manage_file`, `scan_filesystem`
- `create_script`, `attach_script`, `open_in_script_editor`, `validate_gdscript`
- `create_resource`, `inspect_resource`, `modify_resource`
- `get_project_settings`, `set_project_settings`, `manage_input_map`, `manage_autoloads`
- `get_editor_settings`, `set_editor_settings`

### Live Runtime & Debugger (14)
- `get_debugger_status` — Active debug sessions, break state, remote capabilities, and play state
- `capture_game_screen` — Capture a live screenshot directly from the running game window/embedded viewport
- `debugger_control` — `pause`, `continue`, `step_over`, `step_into`, `step_out`, `next_frame`
- `set_breakpoint`, `get_breakpoints` — Set, toggle, clear, and list script breakpoints
- `get_debug_stack_and_vars` — Inspect active stack frames, locals, members, and globals when paused
- `evaluate_debug_expression` — Evaluate GDScript expressions in the active remote debug frame
- `get_remote_scene_tree` — Read the live running game's scene tree with remote object IDs
- `inspect_remote_object`, `set_remote_object_property`, `call_remote_node_method` — Live inspect, edit properties, and invoke methods on running game nodes
- `live_edit_scene_node` — Push live-edit updates to running game instances
- `get_performance_monitors` — Read live FPS, frame time, draw calls, physics, memory, and object monitors
- `set_runtime_debug_options` — Toggle visible collision shapes, avoidance, navigation, paths, and live-sync options

### Dedicated In-Editor Subsystems (22)
- **2D TileMap & TileSet**: `get_tilemap_info`, `edit_tilemap_cells`, `configure_tileset`
- **3D GridMap & MeshLibrary**: `get_gridmap_info`, `edit_gridmap_cells`, `configure_mesh_library`
- **Audio Buses & Effects**: `get_audio_buses`, `manage_audio_bus`
- **Shaders & Materials**: `inspect_shader`, `create_or_edit_material`
- **Editor Plugins**: `list_editor_plugins`, `set_editor_plugin_enabled`
- **Asset Import Settings (`.import`)**: `get_import_settings`, `set_import_settings`
- **Physics / Render / Navigation / Avoidance Layer Names**: `get_layer_names`, `set_layer_name`
- **UI Themes**: `inspect_theme`, `edit_theme`
- **2D/3D Editor Viewport Settings (Grid, Snap, Gizmos)**: `get_editor_viewport_settings`, `set_editor_viewport_settings`
- **Navigation & Mesh Collision Generation**: `bake_navigation`, `generate_collision_from_mesh`

## Live MCP Resources (6)
- `godot://project/info`
- `godot://project/files`
- `godot://editor/state`
- `godot://editor/log`
- `godot://scene/tree`
- `godot://debugger/status`
