# Godot Native C++ MCP Server (`modules/mcp`)

Native Model Context Protocol (MCP) server (v2.0.0) embedded directly inside the Godot 4.8 Editor as a C++ engine module — **zero Node.js, Python, or external bridge dependencies**. Built specifically so the **Godot Android Editor** can be controlled end-to-end by any MCP-compatible AI assistant (such as OpenCode v2 in Termux or desktop clients over Wi-Fi/ADB), including **live editor & game screen vision**, **direct live game input & timed/parallel input sequences**, **live runtime debugging & GDScript execution**, **batch operations & project auditing**, **2D/3D animation & VFX**, and **Android Background Keep-Alive**.

> **Scope note:** Gives the AI full access to everything inside the Godot Editor (including Project Settings, InputMap, Autoloads, Live Debugger, Live Game Input, Batch Operations, SpriteFrames/AnimationTree/Particles, TileMap/GridMap, Audio, Shaders/Materials, Plugins, Import Settings, Themes, Navigation, and Viewport tools), while intentionally **excluding compilation, APK export, and out-of-editor build actions**. Automatically excluded from `template_release` builds.

## Protocol & Transports (Dual-Era)

Default port: `6550` (configurable via **MCP** bottom dock or `Editor Settings -> Network -> Mcp Server`).

- **MCP `2026-07-28` Stateless HTTP (Primary)**: `POST /mcp`
  - Stateless single-endpoint transport (`GET /mcp` and `DELETE /mcp` return `405 Method Not Allowed` when `MCP-Protocol-Version: 2026-07-28` is sent).
  - Supports mandatory `server/discover`, per-request `_meta` (`io.modelcontextprotocol/protocolVersion`, `io.modelcontextprotocol/clientCapabilities`), HTTP routing headers (`MCP-Protocol-Version`, `Mcp-Method`, `Mcp-Name` including `=?base64?...?=` sentinel decoding), `resultType: "complete"`, `ttlMs`/`cacheScope`, deterministic sorted `tools/list`, `resources/templates/list`, and standard error codes (`-32020` `HeaderMismatch`, `-32022` `UnsupportedProtocolVersionError`).
- **Legacy Streamable HTTP (`2025-11-25`, `2025-06-18`, `2025-03-26`)**: `POST /mcp`, `GET /mcp`, `DELETE /mcp`
  - Full `initialize` / `notifications/initialized` handshake and `Mcp-Session-Id` session management.
- **Legacy HTTP + SSE (`2024-11-05`)**: `GET /sse` + `POST /messages?sessionId=...`
- **Health check**: `GET /health` or `GET /`

### Connecting on Android & Background Keep-Alive

1. **Same Android device (Termux / OpenCode v2 / local AI client)**:
   `http://127.0.0.1:6550/mcp`
   - **Android Background Keep-Alive** is enabled by default (`Keep Alive (BG)` toggle in the **MCP** bottom dock / `network/mcp_server/android_keep_alive`).
   - Uses a lightweight `specialUse` Android Foreground Service (`MCPKeepAliveService`) plus a throttled render-thread background poller (`MCPKeepAlivePlugin` -> `GodotLib.mcpBackgroundPoll()`) so the MCP server stays alive and responds immediately even while Godot Editor is in the background and you are using Termux/OpenCode.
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
| `allow_script_execution` | `true` | Allow `execute_editor_script` and `execute_game_script` tools |
| `screenshot_max_width` | `1280` | Default max width for screenshots (`0` = native) |
| `android_keep_alive` | `true` | Keep the MCP server alive and responsive in background on Android |

## Included Tools (102)

### Live Game Direct Input & Runtime Execution (5) — *New in v2*
Powered by `MCPRuntimeAgent` (initialized automatically via `EngineDebugger` when running a game from the Editor, adding zero extra nodes to your scene tree):
- `send_game_input` — Inject any single input live into the running game at any time: `InputMap` actions (`action_press`, `action_release`, `action_tap`, `action_hold`), keyboard keys (`key_press`, `key_release`, `key_tap`, `key_hold`, `type_text` with modifiers), mouse (`mouse_move`, `mouse_button_press`, `mouse_button_release`, `mouse_click`, `mouse_wheel`, `mouse_drag`), multi-touch (`touch_down`, `touch_move`, `touch_up`, `touch_tap`, `touch_swipe` / interpolated drag), joypad (`joy_button_press`/`release`/`tap`/`hold`, `joy_axis`), and `release_all`. Supports instant `override: true` to cancel active holds/sequences immediately.
- `send_game_input_sequence` — Run timed sequential and/or parallel overlapping input batches (e.g., hold `move_right` for `3000ms`, press `interact` / `E`, jump while moving, swipe and tap). Supports `parallel: true`, explicit `at_ms` timestamps, `wait` steps, `blocking: true/false`, and `override` mode (`"cancel_all"`, `"cancel_sequences"`, `"merge"`).
- `cancel_game_inputs` — Instantly cancel running sequences and/or release all held keys, actions, mouse buttons, touches, and joypad controls to correct movement live.
- `get_game_input_status` — Inspect currently active timed holds, active drags/swipes, and running input sequences inside the live game.
- `execute_game_script` — Execute arbitrary GDScript code or expressions live inside the running game process (with `tree`, `root`, `current_scene`, and `mcp_log()` available), returning both structured results and logs.

### Editor Batch Operations & Project Audit (3) — *New in v2*
- `batch_operations` — Execute multiple MCP tool calls in a single request, optionally wrapping scene edits in one atomic Undo/Redo transaction (`atomic_undo: true`) with configurable `stop_on_error`.
- `audit_project` — Project-wide health check detecting GDScript parse/compile errors, missing `res://` dependencies in `.tscn`/`.tres` files, broken autoloads, and missing main scene.
- `find_references` — Find all references across the project (`.tscn`, `.tres`, `.gd`, `.gdshader`, `project.godot`) to a resource path, UID, class, signal, or symbol.

### 2D/3D Animation & VFX (6) — *New in v2*
- `inspect_sprite_frames` / `edit_sprite_frames` — Inspect and edit `SpriteFrames` resources (standalone or attached to `AnimatedSprite2D`/`3D`), including `slice_spritesheet` to auto-slice grid sprite sheets into `AtlasTexture` frames with custom rows/columns/margins/separation/FPS.
- `inspect_animation_tree` / `edit_animation_tree` — Inspect and edit `AnimationTree` (`AnimationNodeStateMachine` states, transitions, blend trees, root node creation, and live parameters).
- `inspect_particles` / `configure_particles` — Inspect and configure `GPUParticles2D`/`3D` and `CPUParticles2D`/`3D`, including `ParticleProcessMaterial` properties, color ramps/gradients, emission shapes, and playback.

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

### Project, Files, Scripts, Resources & Settings (21)
- `list_directory`, `search_files`, `read_file`, `write_file`, `import_asset`, `edit_file`, `manage_file`, `scan_filesystem`
- `import_asset` — Write Base64-encoded binary assets such as generated PNG images and GLB/glTF/OBJ models directly into `res://`; automatically request a FileSystem scan/import (11 MiB decoded limit, overwrite disabled unless explicitly enabled).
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
