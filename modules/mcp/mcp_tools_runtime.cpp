/**************************************************************************/
/*  mcp_tools_runtime.cpp                                                 */
/**************************************************************************/
/*                         This file is part of:                          */
/*                             GODOT ENGINE                               */
/*                        https://godotengine.org                         */
/**************************************************************************/
/* Copyright (c) 2014-present Godot Engine contributors (see AUTHORS.md). */
/* Copyright (c) 2007-2014 Juan Linietsky, Ariel Manzur.                  */
/*                                                                        */
/* Permission is hereby granted, free of charge, to any person obtaining  */
/* a copy of this software and associated documentation files (the        */
/* "Software"), to deal in the Software without restriction, including    */
/* without limitation the rights to use, copy, modify, merge, publish,    */
/* distribute, sublicense, and/or sell copies of the Software, and to     */
/* permit persons to whom the Software is furnished to do so, subject to  */
/* the following conditions:                                              */
/*                                                                        */
/* The above copyright notice and this permission notice shall be         */
/* included in all copies or substantial portions of the Software.        */
/*                                                                        */
/* THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND,        */
/* EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF     */
/* MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. */
/* IN NO EVENT SHALL THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY   */
/* CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER IN AN ACTION OF CONTRACT,   */
/* TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN CONNECTION WITH THE      */
/* SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.                 */
/**************************************************************************/

#include "mcp_tools_runtime.h"

#include "mcp_protocol.h"
#include "mcp_variant_codec.h"

#include "core/io/json.h"
#include "core/os/os.h"
#include "core/os/time.h"
#include "editor/debugger/editor_debugger_node.h"
#include "editor/debugger/script_editor_debugger.h"
#include "editor/settings/editor_settings.h"

MCPEditorDebuggerPlugin *MCPEditorDebuggerPlugin::singleton = nullptr;

MCPEditorDebuggerPlugin::MCPEditorDebuggerPlugin() {
	singleton = this;
}

MCPEditorDebuggerPlugin::~MCPEditorDebuggerPlugin() {
	if (singleton == this) {
		singleton = nullptr;
	}
}

bool MCPEditorDebuggerPlugin::capture(const String &p_message, const Array &p_data, int p_session) {
	if (p_message == "mcp:reply" && p_data.size() >= 2) {
		int req_id = (int)p_data[0];
		String json_str = String(p_data[1]);
		Ref<JSON> json;
		json.instantiate();
		Dictionary reply;
		if (json->parse(json_str) == OK && json->get_data().get_type() == Variant::DICTIONARY) {
			reply = json->get_data();
		} else {
			reply["ok"] = false;
			reply["error"] = "Malformed reply from live game runtime agent.";
		}
		pending_replies[req_id] = reply;
		return true;
	}
	return false;
}

bool MCPEditorDebuggerPlugin::take_reply(int p_req_id, Dictionary &r_reply) {
	if (!pending_replies.has(p_req_id)) {
		return false;
	}
	r_reply = pending_replies[p_req_id];
	pending_replies.erase(p_req_id);
	return true;
}

namespace {

static int g_next_runtime_req_id = 1;

static ScriptEditorDebugger *_get_active_game_debugger(String *r_err = nullptr) {
	EditorDebuggerNode *edn = EditorDebuggerNode::get_singleton();
	if (!edn) {
		if (r_err) {
			*r_err = "EditorDebuggerNode is not available.";
		}
		return nullptr;
	}
	ScriptEditorDebugger *dbg = edn->get_current_debugger();
	if (!dbg || !dbg->is_session_active()) {
		ScriptEditorDebugger *def_dbg = edn->get_default_debugger();
		if (def_dbg && def_dbg->is_session_active()) {
			dbg = def_dbg;
		}
	}
	if (!dbg || !dbg->is_session_active()) {
		if (r_err) {
			*r_err = "No active running game session. Launch the game first with play_scene.";
		}
		return nullptr;
	}
	return dbg;
}

static bool _rpc_game(const String &p_msg, const Dictionary &p_payload, int p_timeout_ms, Dictionary &r_reply, String &r_error) {
	ScriptEditorDebugger *dbg = _get_active_game_debugger(&r_error);
	if (!dbg) {
		return false;
	}
	MCPEditorDebuggerPlugin *plugin = MCPEditorDebuggerPlugin::get_singleton();
	if (!plugin) {
		r_error = "MCPEditorDebuggerPlugin is not registered.";
		return false;
	}

	int req_id = g_next_runtime_req_id++;
	Array args;
	args.push_back(req_id);
	args.push_back(JSON::stringify(p_payload));
	dbg->send_message("mcp:" + p_msg, args);

	uint64_t start = Time::get_singleton()->get_ticks_msec();
	while ((int)(Time::get_singleton()->get_ticks_msec() - start) < p_timeout_ms) {
		dbg->notification(Node::NOTIFICATION_PROCESS);
		if (plugin->take_reply(req_id, r_reply)) {
			return true;
		}
		if (!dbg->is_session_active()) {
			r_error = "Game debugger session disconnected while waiting for reply.";
			return false;
		}
		OS::get_singleton()->delay_usec(8000); // 8ms
	}

	r_error = vformat("Timed out after %d ms waiting for live game '%s' reply. Make sure the game is not paused on a breakpoint.", p_timeout_ms, p_msg);
	return false;
}

static int _estimate_sequence_ms(const Array &p_steps) {
	int cursor = 0;
	int max_end = 0;
	for (int i = 0; i < p_steps.size(); i++) {
		if (p_steps[i].get_type() != Variant::DICTIONARY) {
			continue;
		}
		Dictionary st = p_steps[i];
		String st_type = String(st.get("type", "")).to_lower();
		int fire = cursor;
		if (st.has("at_ms")) {
			fire = MAX(0, (int)st["at_ms"]);
		} else if (st.has("delay_ms")) {
			fire += MAX(0, (int)st["delay_ms"]);
		}
		int dur = 0;
		if (st.has("duration_ms")) {
			dur = MAX(0, (int)st["duration_ms"]);
		} else if (st_type == "wait") {
			dur = MAX(0, (int)st.get("ms", st.get("wait_ms", 0)));
		} else if (st_type.ends_with("_tap") || st_type == "mouse_click") {
			dur = 60;
		} else if (st_type == "touch_swipe" || st_type == "touch_drag" || st_type == "mouse_drag") {
			dur = 250;
		}
		int end = fire + dur;
		if (end > max_end) {
			max_end = end;
		}
		if (!(bool)st.get("parallel", false) && !st.has("at_ms")) {
			cursor = end;
		}
	}
	return max_end;
}

// 1. send_game_input
static Dictionary _tool_send_game_input(const Dictionary &p_args, void *p_userdata) {
	Dictionary reply;
	String err;
	if (!_rpc_game("input", p_args, 3000, reply, err)) {
		return MCPCodec::make_tool_error(err);
	}
	if (!(bool)reply.get("ok", false)) {
		return MCPCodec::make_tool_error(String(reply.get("error", "Failed to send game input.")));
	}
	return MCPCodec::make_tool_ok(reply);
}

// 2. send_game_input_sequence
static Dictionary _tool_send_game_input_sequence(const Dictionary &p_args, void *p_userdata) {
	if (!p_args.has("steps") || p_args["steps"].get_type() != Variant::ARRAY) {
		return MCPCodec::make_tool_error("Missing required 'steps' array.");
	}
	Array steps = p_args["steps"];
	if (steps.is_empty()) {
		return MCPCodec::make_tool_error("'steps' array must not be empty.");
	}

	bool wait_for_completion = (bool)p_args.get("wait_for_completion", true);
	int est_ms = _estimate_sequence_ms(steps);
	int timeout_ms = wait_for_completion ? CLAMP(est_ms + 5000, 4000, 60000) : 3000;
	if (p_args.has("timeout_ms")) {
		timeout_ms = CLAMP((int)p_args["timeout_ms"], 1000, 120000);
	}

	Dictionary reply;
	String err;
	if (!_rpc_game("input_sequence", p_args, timeout_ms, reply, err)) {
		return MCPCodec::make_tool_error(err);
	}
	if (!(bool)reply.get("ok", false)) {
		return MCPCodec::make_tool_error(String(reply.get("error", "Failed to run game input sequence.")));
	}
	return MCPCodec::make_tool_ok(reply);
}

// 3. cancel_game_inputs
static Dictionary _tool_cancel_game_inputs(const Dictionary &p_args, void *p_userdata) {
	Dictionary reply;
	String err;
	if (!_rpc_game("cancel_inputs", p_args, 3000, reply, err)) {
		return MCPCodec::make_tool_error(err);
	}
	return MCPCodec::make_tool_ok(reply);
}

// 4. get_game_input_status
static Dictionary _tool_get_game_input_status(const Dictionary &p_args, void *p_userdata) {
	Dictionary reply;
	String err;
	if (!_rpc_game("input_status", Dictionary(), 3000, reply, err)) {
		return MCPCodec::make_tool_error(err);
	}
	return MCPCodec::make_tool_ok(reply);
}

// 5. execute_game_script
static Dictionary _tool_execute_game_script(const Dictionary &p_args, void *p_userdata) {
	if (EditorSettings::get_singleton() && EditorSettings::get_singleton()->has_setting("network/mcp_server/allow_script_execution")) {
		if (!(bool)EditorSettings::get_singleton()->get_setting("network/mcp_server/allow_script_execution")) {
			return MCPCodec::make_tool_error("Script execution is disabled in Editor Settings (network/mcp_server/allow_script_execution).");
		}
	}
	String code = String(p_args.get("code", "")).strip_edges();
	if (code.is_empty()) {
		return MCPCodec::make_tool_error("Missing required 'code' parameter.");
	}
	int timeout_ms = CLAMP((int)p_args.get("timeout_ms", 5000), 1000, 30000);
	Dictionary reply;
	String err;
	if (!_rpc_game("exec_script", p_args, timeout_ms, reply, err)) {
		return MCPCodec::make_tool_error(err);
	}
	if (!(bool)reply.get("ok", false)) {
		return MCPCodec::make_tool_error(String(reply.get("error", "Live game script execution failed.")));
	}
	return MCPCodec::make_tool_ok(reply);
}

} // namespace

void MCPToolsRuntime::register_tools(MCPProtocol *p_protocol) {
	using namespace MCPCodec;

	// 1. send_game_input
	{
		Dictionary props;
		Array types;
		types.push_back("action_tap");
		types.push_back("action_press");
		types.push_back("action_release");
		types.push_back("action_hold");
		types.push_back("key_tap");
		types.push_back("key_press");
		types.push_back("key_release");
		types.push_back("key_hold");
		types.push_back("type_text");
		types.push_back("mouse_move");
		types.push_back("mouse_click");
		types.push_back("mouse_press");
		types.push_back("mouse_release");
		types.push_back("mouse_hold");
		types.push_back("mouse_drag");
		types.push_back("mouse_wheel");
		types.push_back("touch_tap");
		types.push_back("touch_press");
		types.push_back("touch_release");
		types.push_back("touch_hold");
		types.push_back("touch_move");
		types.push_back("touch_swipe");
		types.push_back("joy_button_tap");
		types.push_back("joy_button_press");
		types.push_back("joy_button_release");
		types.push_back("joy_button_hold");
		types.push_back("joy_axis");
		types.push_back("release_all");
		props["type"] = schema_enum(types, "Direct live input type to inject into the running game.");
		props["action"] = schema_prop("string", "InputMap action name (e.g. 'move_right', 'ui_accept', 'jump').");
		props["strength"] = schema_prop("number", "Action strength 0.0..1.0 (default 1.0).");
		props["key"] = schema_prop("string", "Key name (e.g. 'W', 'E', 'Space', 'Escape', 'Shift', 'Left', 'F1').");
		props["shift"] = schema_prop("boolean", "Shift modifier for key events.");
		props["ctrl"] = schema_prop("boolean", "Ctrl modifier for key events.");
		props["alt"] = schema_prop("boolean", "Alt modifier for key events.");
		props["meta"] = schema_prop("boolean", "Meta modifier for key events.");
		props["text"] = schema_prop("string", "Text to type for type_text.");
		props["duration_ms"] = schema_prop("integer", "Hold/drag duration in ms. Omit or 0 on *_press for indefinite hold until *_release or cancel_game_inputs.");
		props["position"] = schema_array("number", "[x, y] viewport coordinates for mouse/touch.");
		props["from"] = schema_array("number", "[x, y] start coordinates for mouse_drag / touch_swipe.");
		props["to"] = schema_array("number", "[x, y] end coordinates for mouse_drag / touch_swipe.");
		props["button"] = schema_prop("string", "Mouse button ('left','right','middle') or joypad button ('a','b','x','y','start','lb','rb','dpad_up',...).");
		props["double_click"] = schema_prop("boolean", "Double-click flag for mouse_click.");
		props["delta"] = schema_prop("number", "Scroll wheel delta (positive=up, negative=down) for mouse_wheel.");
		props["finger"] = schema_prop("integer", "Multi-touch finger index (default 0) for touch_* events.");
		props["device"] = schema_prop("integer", "Joypad device index (default 0).");
		props["axis"] = schema_prop("string", "Joypad axis ('left_x','left_y','right_x','right_y','trigger_left','trigger_right').");
		props["value"] = schema_prop("number", "Joypad axis value (-1.0..1.0).");
		props["override"] = schema_prop("boolean", "If true, immediately cancels any running input sequences before applying this input (ideal for live movement corrections).");
		props["release_previous_holds"] = schema_prop("boolean", "If true, releases all currently held inputs before applying this input.");
		Array req;
		req.push_back("type");
		p_protocol->register_tool("send_game_input", "Send any direct input immediately into the live running game (InputMap action, keyboard, touch/multi-touch, mouse, or joypad). Supports tap, timed hold, indefinite press/release, smooth swipe/drag, and live override to interrupt running sequences and correct movement at any moment.", schema_object(props, req), _tool_send_game_input);
	}

	// 2. send_game_input_sequence
	{
		Dictionary props;
		Dictionary step_schema;
		step_schema["type"] = "object";
		step_schema["description"] = "Input step object: same fields as send_game_input plus 'wait' (with duration_ms), optional 'delay_ms', optional 'at_ms' (absolute timeline offset in ms), and optional 'parallel: true' (don't advance cursor so next step overlaps this hold).";
		Dictionary steps_arr;
		steps_arr["type"] = "array";
		steps_arr["items"] = step_schema;
		steps_arr["description"] = "Ordered list of timed input steps, e.g. [{type:'key_hold', key:'W', duration_ms:3000}, {type:'key_tap', key:'E'}].";
		props["steps"] = steps_arr;
		props["override"] = schema_prop("boolean", "Cancel any currently running sequences before starting this one (default false).");
		props["release_all_holds"] = schema_prop("boolean", "Also release manual holds when override=true (default false).");
		props["wait_for_completion"] = schema_prop("boolean", "If true (default), waits until the sequence completes (or is cancelled). Set false to run in the background so you can capture_game_screen and inject corrections mid-sequence.");
		props["timeout_ms"] = schema_prop("integer", "Optional override for wait timeout in ms.");
		Array req;
		req.push_back("steps");
		p_protocol->register_tool("send_game_input_sequence", "Execute a timed batch sequence of live game inputs (e.g. hold 'W' or 'move_right' for 3000ms then press 'E', or parallel overlapping holds + taps + touch swipes). Can block until finished or run non-blocking so the AI can watch and override/correct mid-run.", schema_object(props, req), _tool_send_game_input_sequence);
	}

	// 3. cancel_game_inputs
	{
		Dictionary props;
		props["seq_id"] = schema_prop("integer", "Optional specific sequence ID to cancel. Omit to affect all sequences.");
		props["cancel_sequences"] = schema_prop("boolean", "Cancel active input sequences (default true).");
		props["release_holds"] = schema_prop("boolean", "Release held keys/actions/mouse/touch/joypad (default true).");
		props["action"] = schema_prop("string", "Optional: release only this specific InputMap action.");
		props["key"] = schema_prop("string", "Optional: release only this specific key.");
		p_protocol->register_tool("cancel_game_inputs", "Instantly cancel running live game input sequences and/or release held keys, actions, touches, mouse buttons, or joypad axes.", schema_object(props), _tool_cancel_game_inputs);
	}

	// 4. get_game_input_status
	{
		p_protocol->register_tool("get_game_input_status", "Inspect currently held inputs, active running input sequences (remaining time/steps), and all registered InputMap actions inside the live running game.", schema_object(Dictionary()), _tool_get_game_input_status);
	}

	// 5. execute_game_script
	{
		Dictionary props;
		props["code"] = schema_prop("string", "GDScript body to execute inside the live running game. Receives 'tree: SceneTree', 'root: Window', 'current_scene: Node', and helper 'mcp_log(v)'. Use 'return ...' to return JSON-serializable data.");
		props["timeout_ms"] = schema_prop("integer", "Max wait time in ms (default 5000).");
		Array req;
		req.push_back("code");
		p_protocol->register_tool("execute_game_script", "Execute arbitrary GDScript directly inside the live running game process (accessing tree, root, current_scene, autoloads, player nodes, Input, physics, etc.) and return its return value plus mcp_log() output.", schema_object(props, req), _tool_execute_game_script);
	}
}
