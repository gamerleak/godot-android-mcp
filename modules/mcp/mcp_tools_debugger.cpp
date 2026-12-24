/**************************************************************************/
/*  mcp_tools_debugger.cpp                                                */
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

#include "mcp_tools_debugger.h"

#include "mcp_protocol.h"
#include "mcp_variant_codec.h"

#include "core/crypto/crypto_core.h"
#include "core/debugger/debugger_marshalls.h"
#include "core/io/dir_access.h"
#include "core/io/file_access.h"
#include "core/io/image.h"
#include "core/io/json.h"
#include "core/object/callable_mp.h"
#include "core/os/os.h"
#include "core/os/time.h"
#include "editor/debugger/editor_debugger_inspector.h"
#include "editor/debugger/editor_debugger_node.h"
#include "editor/debugger/script_editor_debugger.h"
#include "editor/editor_node.h"
#include "editor/script/script_editor_plugin.h"
#include "editor/settings/editor_settings.h"
#include "main/performance.h"
#include "scene/debugger/scene_debugger_object.h"

namespace {

static ScriptEditorDebugger *_get_active_debugger(String *r_err = nullptr) {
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
			*r_err = "No active running game debugger session. Start the game first with play_scene.";
		}
		return nullptr;
	}
	return dbg;
}

static void _pump_debugger(ScriptEditorDebugger *p_dbg, const bool &p_done, int p_timeout_ms) {
	if (!p_dbg) {
		return;
	}
	uint64_t start = Time::get_singleton()->get_ticks_msec();
	while (!p_done && (int)(Time::get_singleton()->get_ticks_msec() - start) < p_timeout_ms) {
		p_dbg->notification(Node::NOTIFICATION_PROCESS);
		if (p_done) {
			break;
		}
		OS::get_singleton()->delay_usec(10000); // 10ms
	}
}

static String _encode_image_b64(const Ref<Image> &p_img, int p_max_width, const String &p_format, int &r_out_w, int &r_out_h, String &r_mime) {
	if (p_img.is_null() || p_img->is_empty()) {
		return String();
	}
	Ref<Image> img = p_img->duplicate();
	img->clear_mipmaps();
	if (p_max_width > 0 && img->get_width() > p_max_width) {
		int new_w = p_max_width;
		int new_h = MAX(1, (int)Math::round((double)img->get_height() * (double)new_w / (double)img->get_width()));
		img->resize(new_w, new_h, Image::INTERPOLATE_BILINEAR);
	}
	r_out_w = img->get_width();
	r_out_h = img->get_height();

	Vector<uint8_t> bytes;
	if (p_format == "jpg" || p_format == "jpeg") {
		bytes = img->save_jpg_to_buffer(0.85f);
		r_mime = "image/jpeg";
	} else {
		bytes = img->save_png_to_buffer();
		r_mime = "image/png";
	}
	if (bytes.is_empty()) {
		return String();
	}
	size_t b64_cap = ((size_t)bytes.size() + 2) / 3 * 4 + 8;
	Vector<uint8_t> b64_buf;
	b64_buf.resize((int)b64_cap);
	size_t b64_len = 0;
	if (CryptoCore::b64_encode(b64_buf.ptrw(), b64_cap, &b64_len, bytes.ptr(), (size_t)bytes.size()) != OK) {
		return String();
	}
	return String::utf8((const char *)b64_buf.ptr(), (int)b64_len);
}

// Temporary signal listener for synchronous bounded debugger RPCs.
class MCPDebugWaiter : public Object {
public:
	bool done = false;

	// Screenshot capture state.
	int64_t expected_scr_id = -1;
	int64_t scr_w = 0;
	int64_t scr_h = 0;
	String scr_path;

	// Remote object capture state.
	EditorDebuggerRemoteObjects *remote_objects = nullptr;

	// Stack dump / variables / evaluation / performance capture state.
	Array stack_frames;
	int expected_vars = -1;
	Array captured_vars;
	bool got_eval = false;
	Array eval_data;
	bool got_perf = false;
	Vector<float> perf_values;
	Vector<String> perf_custom_names;

	void on_tree_updated() {
		done = true;
	}

	void on_remote_objects_updated(Object *p_obj) {
		remote_objects = Object::cast_to<EditorDebuggerRemoteObjects>(p_obj);
		done = true;
	}

	void on_stack_dump(const Array &p_dump) {
		stack_frames = p_dump;
		done = true;
	}

	void on_stack_frame_vars(int p_count) {
		expected_vars = p_count;
		if (expected_vars == 0) {
			done = true;
		}
	}

	void on_stack_frame_var(const Array &p_data) {
		captured_vars.push_back(p_data);
		if (expected_vars >= 0 && captured_vars.size() >= expected_vars) {
			done = true;
		}
	}

	void on_debug_data_screenshot(const String &p_msg, const Array &p_data) {
		if (p_msg == "game_view:get_screenshot" && p_data.size() >= 4) {
			int64_t id = p_data[0];
			if (expected_scr_id < 0 || id == expected_scr_id) {
				scr_w = p_data[1];
				scr_h = p_data[2];
				scr_path = p_data[3];
				done = true;
			}
		}
	}

	void on_debug_data_eval(const String &p_msg, const Array &p_data) {
		if (p_msg == "evaluation_return") {
			eval_data = p_data;
			got_eval = true;
			done = true;
		}
	}

	void on_debug_data_perf(const String &p_msg, const Array &p_data) {
		if (p_msg == "performance:profile_names") {
			perf_custom_names.clear();
			for (int i = 0; i < p_data.size(); i++) {
				perf_custom_names.push_back(String(p_data[i]));
			}
		} else if (p_msg == "performance:profile_frame") {
			perf_values.resize(p_data.size());
			for (int i = 0; i < p_data.size(); i++) {
				perf_values.write[i] = (float)p_data[i];
			}
			got_perf = true;
			done = true;
		}
	}
};

static Array _collect_breakpoints() {
	Array out;
	if (!ScriptEditor::get_singleton()) {
		return out;
	}
	List<String> bps;
	ScriptEditor::get_singleton()->get_breakpoints(&bps);
	for (const String &bp : bps) {
		int last_colon = bp.rfind(":");
		Dictionary item;
		if (last_colon > 0) {
			item["script_path"] = bp.substr(0, last_colon);
			item["line"] = bp.substr(last_colon + 1).to_int();
		} else {
			item["raw"] = bp;
		}
		out.push_back(item);
	}
	return out;
}

static Dictionary _build_debugger_status_dict() {
	Dictionary out;
	EditorDebuggerNode *edn = EditorDebuggerNode::get_singleton();
	ScriptEditorDebugger *dbg = edn ? edn->get_current_debugger() : nullptr;
	if ((!dbg || !dbg->is_session_active()) && edn) {
		ScriptEditorDebugger *def_dbg = edn->get_default_debugger();
		if (def_dbg && def_dbg->is_session_active()) {
			dbg = def_dbg;
		}
	}

	bool active = dbg && dbg->is_session_active();
	out["session_active"] = active;
	out["server_uri"] = edn ? edn->get_server_uri() : String();
	out["breakpoints"] = _collect_breakpoints();

	if (active) {
		out["remote_pid"] = dbg->get_remote_pid();
		out["is_breaked"] = dbg->is_breaked();
		out["is_debuggable"] = dbg->is_debuggable();
		if (dbg->is_breaked()) {
			out["stack_file"] = dbg->get_stack_script_file();
			out["stack_line"] = dbg->get_stack_script_line();
			out["stack_frame"] = dbg->get_stack_script_frame();
		}
	}
	return out;
}

static Dictionary _serialize_remote_tree_node(const List<SceneDebuggerTree::RemoteNode>::Element *&p_elem, int p_depth, int p_max_depth, const String &p_filter, int &r_count, int p_max_nodes) {
	if (!p_elem) {
		return Dictionary();
	}
	const SceneDebuggerTree::RemoteNode &rn = p_elem->get();
	p_elem = p_elem->next();

	Array children_arr;
	bool any_child_matched = false;
	for (int i = 0; i < rn.child_count; i++) {
		if (!p_elem) {
			break;
		}
		Dictionary child_dict = _serialize_remote_tree_node(p_elem, p_depth + 1, p_max_depth, p_filter, r_count, p_max_nodes);
		if (!child_dict.is_empty()) {
			children_arr.push_back(child_dict);
			any_child_matched = true;
		}
	}

	if (p_max_depth >= 0 && p_depth > p_max_depth) {
		return Dictionary();
	}
	if (r_count >= p_max_nodes) {
		return Dictionary();
	}

	bool self_match = p_filter.is_empty() || rn.name.to_lower().contains(p_filter) || rn.type_name.to_lower().contains(p_filter);
	if (!self_match && !any_child_matched) {
		return Dictionary();
	}

	r_count++;
	Dictionary d;
	d["object_id"] = (int64_t)rn.id;
	d["name"] = rn.name;
	d["class"] = rn.type_name;
	if (!rn.scene_file_path.is_empty()) {
		d["scene_file_path"] = rn.scene_file_path;
	}
	if (rn.view_flags & SceneDebuggerTree::RemoteNode::VIEW_HAS_VISIBLE_METHOD) {
		d["visible"] = (rn.view_flags & SceneDebuggerTree::RemoteNode::VIEW_VISIBLE) != 0;
		d["visible_in_tree"] = (rn.view_flags & SceneDebuggerTree::RemoteNode::VIEW_VISIBLE_IN_TREE) != 0;
	}
	if (!children_arr.is_empty()) {
		d["children"] = children_arr;
	} else if (rn.child_count > 0 && p_max_depth >= 0 && p_depth >= p_max_depth) {
		d["child_count_truncated"] = rn.child_count;
	}
	return d;
}

// ============================================================================
// TOOL 1: get_debugger_status
// ============================================================================
static Dictionary _tool_get_debugger_status(const Dictionary &p_args, void *p_userdata) {
	return MCPCodec::make_tool_ok(_build_debugger_status_dict());
}

// ============================================================================
// TOOL 2: capture_game_screen
// ============================================================================
static uint64_t s_mcp_screenshot_seq = 900000;

static Dictionary _tool_capture_game_screen(const Dictionary &p_args, void *p_userdata) {
	String err;
	ScriptEditorDebugger *dbg = _get_active_debugger(&err);
	if (!dbg) {
		return MCPCodec::make_tool_error(err);
	}

	int default_max_w = EditorSettings::get_singleton() && EditorSettings::get_singleton()->has_setting("network/mcp_server/screenshot_max_width")
			? (int)EditorSettings::get_singleton()->get_setting("network/mcp_server/screenshot_max_width")
			: 1280;
	int max_width = p_args.has("max_width") ? (int)p_args["max_width"] : default_max_w;
	String format = String(p_args.get("format", "png")).to_lower();
	int timeout_ms = CLAMP((int)p_args.get("timeout_ms", 2000), 200, 8000);

	MCPDebugWaiter *waiter = memnew(MCPDebugWaiter);
	uint64_t req_id = ++s_mcp_screenshot_seq;
	waiter->expected_scr_id = (int64_t)req_id;

	Callable cb = callable_mp(waiter, &MCPDebugWaiter::on_debug_data_screenshot);
	dbg->connect("debug_data", cb);

	Array msg_args;
	msg_args.push_back(req_id);
	dbg->send_message("scene:rq_screenshot", msg_args);

	_pump_debugger(dbg, waiter->done, timeout_ms);
	dbg->disconnect("debug_data", cb);

	if (!waiter->done || waiter->scr_path.is_empty()) {
		memdelete(waiter);
		return MCPCodec::make_tool_error("Timed out waiting for screenshot from running game. Ensure the game window is active and not frozen.");
	}

	String png_path = waiter->scr_path;
	int64_t orig_w = waiter->scr_w;
	int64_t orig_h = waiter->scr_h;
	memdelete(waiter);

	Ref<Image> img;
	img.instantiate();
	Error load_err = img->load(png_path);
	// Clean up temporary file produced by SceneDebugger::_msg_rq_screenshot.
	if (FileAccess::exists(png_path)) {
		DirAccess::remove_absolute(png_path);
	}
	if (load_err != OK || img->is_empty()) {
		return MCPCodec::make_tool_error(vformat("Failed to load captured game screenshot from '%s' (err=%d).", png_path, (int)load_err));
	}

	int out_w = 0;
	int out_h = 0;
	String mime;
	String b64 = _encode_image_b64(img, max_width, format, out_w, out_h, mime);
	if (b64.is_empty()) {
		return MCPCodec::make_tool_error("Failed to encode running game screenshot.");
	}

	Dictionary meta;
	meta["source"] = "running_game";
	meta["original_width"] = orig_w;
	meta["original_height"] = orig_h;
	meta["width"] = out_w;
	meta["height"] = out_h;
	meta["format"] = mime;
	return MCPCodec::make_tool_image(b64, mime, meta);
}

// ============================================================================
// TOOL 3: debugger_control
// ============================================================================
static Dictionary _tool_debugger_control(const Dictionary &p_args, void *p_userdata) {
	String action = String(p_args.get("action", "")).to_lower();
	String err;
	ScriptEditorDebugger *dbg = _get_active_debugger(&err);
	if (!dbg) {
		return MCPCodec::make_tool_error(err);
	}

	if (action == "break" || action == "pause") {
		dbg->debug_break();
	} else if (action == "continue") {
		dbg->debug_continue();
	} else if (action == "step_into" || action == "step") {
		dbg->debug_step();
	} else if (action == "step_over" || action == "next") {
		dbg->debug_next();
	} else if (action == "step_out" || action == "out") {
		dbg->debug_out();
	} else if (action == "suspend") {
		Array a;
		a.push_back(true);
		dbg->send_message("scene:suspend_changed", a);
	} else if (action == "resume") {
		Array a;
		a.push_back(false);
		dbg->send_message("scene:suspend_changed", a);
	} else if (action == "next_frame") {
		dbg->send_message("scene:next_frame", Array());
	} else {
		return MCPCodec::make_tool_error("Invalid action. Use: break, continue, step_into, step_over, step_out, suspend, resume, or next_frame.");
	}

	// Pump briefly so break/continue state updates cleanly.
	dbg->notification(Node::NOTIFICATION_PROCESS);
	Dictionary out = _build_debugger_status_dict();
	out["action"] = action;
	return MCPCodec::make_tool_ok(out);
}

// ============================================================================
// TOOL 4: set_breakpoint
// ============================================================================
static Dictionary _tool_set_breakpoint(const Dictionary &p_args, void *p_userdata) {
	EditorDebuggerNode *edn = EditorDebuggerNode::get_singleton();
	if (!edn) {
		return MCPCodec::make_tool_error("EditorDebuggerNode is not available.");
	}

	if ((bool)p_args.get("clear_all", false)) {
		if (ScriptEditor::get_singleton()) {
			List<String> bps;
			ScriptEditor::get_singleton()->get_breakpoints(&bps);
			for (const String &bp : bps) {
				int last_colon = bp.rfind(":");
				if (last_colon > 0) {
					edn->set_breakpoint(bp.substr(0, last_colon), bp.substr(last_colon + 1).to_int(), false);
				}
			}
		}
		Dictionary out;
		out["cleared_all"] = true;
		out["breakpoints"] = _collect_breakpoints();
		return MCPCodec::make_tool_ok(out);
	}

	String path = MCPCodec::normalize_res_path(p_args.get("script_path", ""));
	int line = (int)p_args.get("line", 0);
	bool enabled = (bool)p_args.get("enabled", true);
	if (path.is_empty() || line <= 0) {
		return MCPCodec::make_tool_error("Provide valid 'script_path' (res://...) and 1-based 'line' (> 0), or set clear_all=true.");
	}

	edn->set_breakpoint(path, line, enabled);

	Dictionary out;
	out["script_path"] = path;
	out["line"] = line;
	out["enabled"] = enabled;
	out["breakpoints"] = _collect_breakpoints();
	return MCPCodec::make_tool_ok(out);
}

// ============================================================================
// TOOL 5: get_breakpoints
// ============================================================================
static Dictionary _tool_get_breakpoints(const Dictionary &p_args, void *p_userdata) {
	Dictionary out;
	Array bps = _collect_breakpoints();
	out["count"] = bps.size();
	out["breakpoints"] = bps;
	return MCPCodec::make_tool_ok(out);
}

// ============================================================================
// TOOL 6: get_debug_stack_and_vars
// ============================================================================
static Dictionary _tool_get_debug_stack_and_vars(const Dictionary &p_args, void *p_userdata) {
	String err;
	ScriptEditorDebugger *dbg = _get_active_debugger(&err);
	if (!dbg) {
		return MCPCodec::make_tool_error(err);
	}
	if (!dbg->is_breaked()) {
		return MCPCodec::make_tool_error("Running game is not paused at a breakpoint. Pause it first with debugger_control(action='break') or hit a breakpoint.");
	}

	int frame = (int)p_args.get("frame", dbg->get_stack_script_frame());
	if (frame < 0) {
		frame = 0;
	}
	int timeout_ms = CLAMP((int)p_args.get("timeout_ms", 1000), 100, 5000);

	// Request stack frame variables from remote debugger.
	MCPDebugWaiter *waiter = memnew(MCPDebugWaiter);
	Callable cb_vars = callable_mp(waiter, &MCPDebugWaiter::on_stack_frame_vars);
	Callable cb_var = callable_mp(waiter, &MCPDebugWaiter::on_stack_frame_var);
	dbg->connect("stack_frame_vars", cb_vars);
	dbg->connect("stack_frame_var", cb_var);

	dbg->request_stack_dump(frame);
	_pump_debugger(dbg, waiter->done, timeout_ms);

	dbg->disconnect("stack_frame_vars", cb_vars);
	dbg->disconnect("stack_frame_var", cb_var);

	Array locals;
	Array members;
	Array globals;
	for (int i = 0; i < waiter->captured_vars.size(); i++) {
		DebuggerMarshalls::ScriptStackVariable ssv;
		if (ssv.deserialize(waiter->captured_vars[i])) {
			Dictionary vd;
			vd["name"] = ssv.name;
			vd["type"] = Variant::get_type_name((Variant::Type)ssv.var_type);
			if (!ssv.type_hint.is_empty()) {
				vd["type_hint"] = ssv.type_hint;
			}
			vd["value"] = MCPCodec::variant_to_json(ssv.value);
			if (ssv.type == 0) {
				locals.push_back(vd);
			} else if (ssv.type == 1) {
				members.push_back(vd);
			} else {
				globals.push_back(vd);
			}
		}
	}
	memdelete(waiter);

	Dictionary out;
	out["frame"] = frame;
	out["current_file"] = dbg->get_stack_script_file();
	out["current_line"] = dbg->get_stack_script_line();
	out["locals"] = locals;
	out["members"] = members;
	out["globals"] = globals;
	return MCPCodec::make_tool_ok(out);
}

// ============================================================================
// TOOL 7: evaluate_debug_expression
// ============================================================================
static Dictionary _tool_evaluate_debug_expression(const Dictionary &p_args, void *p_userdata) {
	String expr = String(p_args.get("expression", "")).strip_edges();
	if (expr.is_empty()) {
		return MCPCodec::make_tool_error("Missing required parameter 'expression'.");
	}
	String err;
	ScriptEditorDebugger *dbg = _get_active_debugger(&err);
	if (!dbg) {
		return MCPCodec::make_tool_error(err);
	}
	if (!dbg->is_breaked()) {
		return MCPCodec::make_tool_error("Expression evaluation requires the running game to be paused at a breakpoint (call debugger_control action='break' first).");
	}

	int frame = (int)p_args.get("frame", MAX(0, dbg->get_stack_script_frame()));
	int timeout_ms = CLAMP((int)p_args.get("timeout_ms", 1200), 100, 5000);

	MCPDebugWaiter *waiter = memnew(MCPDebugWaiter);
	Callable cb = callable_mp(waiter, &MCPDebugWaiter::on_debug_data_eval);
	dbg->connect("debug_data", cb);

	dbg->request_remote_evaluate(expr, frame);
	_pump_debugger(dbg, waiter->done, timeout_ms);
	dbg->disconnect("debug_data", cb);

	if (!waiter->got_eval) {
		memdelete(waiter);
		return MCPCodec::make_tool_error("Timed out waiting for expression evaluation result from running game.");
	}

	DebuggerMarshalls::ScriptStackVariable ssv;
	Dictionary out;
	out["expression"] = expr;
	out["frame"] = frame;
	if (ssv.deserialize(waiter->eval_data)) {
		out["name"] = ssv.name;
		out["type"] = Variant::get_type_name((Variant::Type)ssv.var_type);
		out["value"] = MCPCodec::variant_to_json(ssv.value);
	} else {
		out["raw"] = MCPCodec::variant_to_json(waiter->eval_data);
	}
	memdelete(waiter);
	return MCPCodec::make_tool_ok(out);
}

// ============================================================================
// TOOL 8: get_remote_scene_tree
// ============================================================================
static Dictionary _tool_get_remote_scene_tree(const Dictionary &p_args, void *p_userdata) {
	String err;
	ScriptEditorDebugger *dbg = _get_active_debugger(&err);
	if (!dbg) {
		return MCPCodec::make_tool_error(err);
	}

	int max_depth = (int)p_args.get("max_depth", 8);
	int max_nodes = CLAMP((int)p_args.get("max_nodes", 400), 10, 3000);
	String filter = String(p_args.get("filter", "")).strip_edges().to_lower();
	int timeout_ms = CLAMP((int)p_args.get("timeout_ms", 1200), 100, 5000);

	MCPDebugWaiter *waiter = memnew(MCPDebugWaiter);
	Callable cb = callable_mp(waiter, &MCPDebugWaiter::on_tree_updated);
	dbg->connect("remote_tree_updated", cb);

	dbg->request_remote_tree();
	_pump_debugger(dbg, waiter->done, timeout_ms);
	dbg->disconnect("remote_tree_updated", cb);
	memdelete(waiter);

	const SceneDebuggerTree *tree = dbg->get_remote_tree();
	if (!tree || tree->nodes.is_empty()) {
		return MCPCodec::make_tool_error("Remote scene tree is empty or timed out waiting for running game.");
	}

	const List<SceneDebuggerTree::RemoteNode>::Element *elem = tree->nodes.front();
	int count = 0;
	Dictionary root_dict = _serialize_remote_tree_node(elem, 0, max_depth, filter, count, max_nodes);

	Dictionary out;
	out["total_remote_nodes"] = tree->nodes.size();
	out["returned_nodes"] = count;
	out["tree"] = root_dict;
	return MCPCodec::make_tool_ok(out);
}

// ============================================================================
// TOOL 9: inspect_remote_object
// ============================================================================
static Dictionary _tool_inspect_remote_object(const Dictionary &p_args, void *p_userdata) {
	if (!p_args.has("object_id")) {
		return MCPCodec::make_tool_error("Missing required parameter 'object_id' (obtained from get_remote_scene_tree).");
	}
	uint64_t obj_id = (uint64_t)(int64_t)p_args["object_id"];
	if (obj_id == 0) {
		return MCPCodec::make_tool_error("Invalid 'object_id' (must be non-zero).");
	}

	String err;
	ScriptEditorDebugger *dbg = _get_active_debugger(&err);
	if (!dbg) {
		return MCPCodec::make_tool_error(err);
	}

	String filter = String(p_args.get("filter", "")).strip_edges().to_lower();
	int timeout_ms = CLAMP((int)p_args.get("timeout_ms", 1200), 100, 5000);

	MCPDebugWaiter *waiter = memnew(MCPDebugWaiter);
	Callable cb = callable_mp(waiter, &MCPDebugWaiter::on_remote_objects_updated);
	dbg->connect("remote_objects_updated", cb);

	TypedArray<uint64_t> ids;
	ids.push_back(obj_id);
	dbg->request_remote_objects(ids, false);
	_pump_debugger(dbg, waiter->done, timeout_ms);
	dbg->disconnect("remote_objects_updated", cb);

	EditorDebuggerRemoteObjects *robjs = waiter->remote_objects;
	memdelete(waiter);

	if (!robjs) {
		return MCPCodec::make_tool_error(vformat("Timed out waiting for remote object %d from running game.", (int64_t)obj_id));
	}

	Dictionary props;
	for (const PropertyInfo &pi : robjs->prop_list) {
		if (pi.name.is_empty() || (pi.usage & (PROPERTY_USAGE_CATEGORY | PROPERTY_USAGE_GROUP | PROPERTY_USAGE_SUBGROUP))) {
			continue;
		}
		if (!filter.is_empty() && !pi.name.to_lower().contains(filter)) {
			continue;
		}
		if (robjs->prop_values.has(pi.name)) {
			const TypedDictionary<uint64_t, Variant> &vals = robjs->prop_values[pi.name];
			if (vals.has(obj_id)) {
				props[pi.name] = MCPCodec::variant_to_json(vals[obj_id]);
			}
		}
	}

	Dictionary out;
	out["object_id"] = (int64_t)obj_id;
	out["node_name"] = robjs->node_name;
	out["class"] = robjs->type_name;
	out["property_count"] = props.size();
	out["properties"] = props;
	return MCPCodec::make_tool_ok(out);
}

// ============================================================================
// TOOL 10: set_remote_object_property
// ============================================================================
static Dictionary _tool_set_remote_object_property(const Dictionary &p_args, void *p_userdata) {
	if (!p_args.has("object_id") || !p_args.has("property") || !p_args.has("value")) {
		return MCPCodec::make_tool_error("Missing required parameters: 'object_id', 'property', and 'value'.");
	}
	uint64_t obj_id = (uint64_t)(int64_t)p_args["object_id"];
	String prop = p_args["property"];
	String field = p_args.get("field", "");
	if (obj_id == 0 || prop.is_empty()) {
		return MCPCodec::make_tool_error("Invalid 'object_id' or empty 'property'.");
	}

	String err;
	ScriptEditorDebugger *dbg = _get_active_debugger(&err);
	if (!dbg) {
		return MCPCodec::make_tool_error(err);
	}

	// Optional type hint (e.g. "Vector2", "Vector3", "Color", "NodePath").
	Variant::Type hint_type = Variant::NIL;
	String type_hint_str = p_args.get("type_hint", "");
	if (!type_hint_str.is_empty()) {
		for (int t = 0; t < Variant::VARIANT_MAX; t++) {
			if (Variant::get_type_name((Variant::Type)t).nocasecmp_to(type_hint_str) == 0) {
				hint_type = (Variant::Type)t;
				break;
			}
		}
	}

	String conv_err;
	Variant val = MCPCodec::json_to_variant(p_args["value"], hint_type, String(), &conv_err);
	if (!conv_err.is_empty()) {
		return MCPCodec::make_tool_error("Value conversion error: " + conv_err);
	}

	dbg->update_remote_object(ObjectID(obj_id), prop, val, field);
	dbg->notification(Node::NOTIFICATION_PROCESS);

	Dictionary out;
	out["object_id"] = (int64_t)obj_id;
	out["property"] = prop;
	out["value"] = MCPCodec::variant_to_json(val);
	out["sent"] = true;
	return MCPCodec::make_tool_ok(out);
}

// ============================================================================
// TOOL 11: call_remote_node_method
// ============================================================================
static Dictionary _tool_call_remote_node_method(const Dictionary &p_args, void *p_userdata) {
	String node_path = p_args.get("node_path", "");
	String method = p_args.get("method", "");
	if (node_path.is_empty() || method.is_empty()) {
		return MCPCodec::make_tool_error("Missing required parameters 'node_path' (e.g. '/root/Main/Player') and 'method'.");
	}
	String err;
	ScriptEditorDebugger *dbg = _get_active_debugger(&err);
	if (!dbg) {
		return MCPCodec::make_tool_error(err);
	}

	// Register node path id and invoke live_node_call over the scene debugger protocol.
	static int s_live_path_id = 50000;
	int path_id = ++s_live_path_id;
	Array reg_args;
	reg_args.push_back(NodePath(node_path));
	reg_args.push_back(path_id);
	dbg->send_message("scene:live_node_path", reg_args);

	Array call_msg;
	call_msg.push_back(path_id);
	call_msg.push_back(StringName(method));
	if (p_args.has("args") && p_args["args"].get_type() == Variant::ARRAY) {
		Array raw_args = p_args["args"];
		for (int i = 0; i < raw_args.size(); i++) {
			call_msg.push_back(MCPCodec::json_to_variant(raw_args[i]));
		}
	}
	dbg->send_message("scene:live_node_call", call_msg);
	dbg->notification(Node::NOTIFICATION_PROCESS);

	Dictionary out;
	out["node_path"] = node_path;
	out["method"] = method;
	out["dispatched"] = true;
	return MCPCodec::make_tool_ok(out);
}

// ============================================================================
// TOOL 12: live_edit_scene_node
// ============================================================================
static Dictionary _tool_live_edit_scene_node(const Dictionary &p_args, void *p_userdata) {
	String action = String(p_args.get("action", "")).to_lower();
	EditorDebuggerNode *edn = EditorDebuggerNode::get_singleton();
	if (!edn) {
		return MCPCodec::make_tool_error("EditorDebuggerNode is not available.");
	}
	String err;
	if (!_get_active_debugger(&err)) {
		return MCPCodec::make_tool_error(err);
	}

	edn->set_live_debugging(true);

	if (action == "create") {
		String parent = p_args.get("parent_path", ".");
		String type = p_args.get("class_name", "");
		String name = p_args.get("name", "");
		if (type.is_empty() || name.is_empty()) {
			return MCPCodec::make_tool_error("'create' requires 'class_name' and 'name' (plus optional 'parent_path').");
		}
		edn->live_debug_create_node(NodePath(parent), type, name);
	} else if (action == "instantiate") {
		String parent = p_args.get("parent_path", ".");
		String scene_path = MCPCodec::normalize_res_path(p_args.get("scene_path", ""));
		String name = p_args.get("name", "");
		if (scene_path.is_empty() || name.is_empty()) {
			return MCPCodec::make_tool_error("'instantiate' requires 'scene_path' and 'name' (plus optional 'parent_path').");
		}
		edn->live_debug_instantiate_node(NodePath(parent), scene_path, name);
	} else if (action == "remove") {
		String node_path = p_args.get("node_path", "");
		if (node_path.is_empty()) {
			return MCPCodec::make_tool_error("'remove' requires 'node_path'.");
		}
		edn->live_debug_remove_node(NodePath(node_path));
	} else if (action == "duplicate") {
		String node_path = p_args.get("node_path", "");
		String new_name = p_args.get("new_name", "");
		if (node_path.is_empty() || new_name.is_empty()) {
			return MCPCodec::make_tool_error("'duplicate' requires 'node_path' and 'new_name'.");
		}
		edn->live_debug_duplicate_node(NodePath(node_path), new_name);
	} else if (action == "reparent") {
		String node_path = p_args.get("node_path", "");
		String new_parent = p_args.get("new_parent_path", "");
		String new_name = p_args.get("new_name", "");
		int at_pos = (int)p_args.get("at_pos", -1);
		if (node_path.is_empty() || new_parent.is_empty()) {
			return MCPCodec::make_tool_error("'reparent' requires 'node_path' and 'new_parent_path'.");
		}
		edn->live_debug_reparent_node(NodePath(node_path), NodePath(new_parent), new_name, at_pos);
	} else {
		return MCPCodec::make_tool_error("Invalid action. Use: create, instantiate, remove, duplicate, or reparent.");
	}

	Dictionary out;
	out["action"] = action;
	out["sent"] = true;
	return MCPCodec::make_tool_ok(out);
}

// ============================================================================
// TOOL 13: get_performance_monitors
// ============================================================================
static Dictionary _tool_get_performance_monitors(const Dictionary &p_args, void *p_userdata) {
	String err;
	ScriptEditorDebugger *dbg = _get_active_debugger(&err);
	if (!dbg) {
		return MCPCodec::make_tool_error(err);
	}

	int timeout_ms = CLAMP((int)p_args.get("timeout_ms", 1500), 200, 5000);
	MCPDebugWaiter *waiter = memnew(MCPDebugWaiter);
	Callable cb = callable_mp(waiter, &MCPDebugWaiter::on_debug_data_perf);
	dbg->connect("debug_data", cb);

	_pump_debugger(dbg, waiter->done, timeout_ms);
	dbg->disconnect("debug_data", cb);

	if (!waiter->got_perf) {
		memdelete(waiter);
		return MCPCodec::make_tool_error("No performance monitor frame received within timeout (game may be paused at a breakpoint).");
	}

	Dictionary monitors;
	Performance *perf = Performance::get_singleton();
	for (int i = 0; i < waiter->perf_values.size(); i++) {
		String name;
		if (perf && i < Performance::MONITOR_MAX) {
			name = perf->get_monitor_name((Performance::Monitor)i);
		} else {
			int custom_idx = i - Performance::MONITOR_MAX;
			if (custom_idx >= 0 && custom_idx < waiter->perf_custom_names.size()) {
				name = waiter->perf_custom_names[custom_idx];
			} else {
				name = "custom_" + itos(i);
			}
		}
		monitors[name] = (double)waiter->perf_values[i];
	}
	memdelete(waiter);

	Dictionary out;
	out["monitor_count"] = monitors.size();
	out["monitors"] = monitors;
	return MCPCodec::make_tool_ok(out);
}

// ============================================================================
// TOOL 14: set_runtime_debug_options
// ============================================================================
static Dictionary _tool_set_runtime_debug_options(const Dictionary &p_args, void *p_userdata) {
	String err;
	ScriptEditorDebugger *dbg = _get_active_debugger(&err);
	if (!dbg) {
		return MCPCodec::make_tool_error(err);
	}

	Dictionary applied;
	if (p_args.has("time_scale")) {
		double scale = CLAMP((double)p_args["time_scale"], 0.01, 100.0);
		Array a;
		a.push_back(scale);
		dbg->send_message("scene:speed_changed", a);
		applied["time_scale"] = scale;
	}
	if (p_args.has("mute_audio")) {
		bool mute = (bool)p_args["mute_audio"];
		Array a;
		a.push_back(mute);
		dbg->send_message("scene:debug_mute_audio", a);
		applied["mute_audio"] = mute;
	}
	if (p_args.has("debug_collisions")) {
		bool en = (bool)p_args["debug_collisions"];
		Array a;
		a.push_back(en);
		dbg->send_message("scene:set_debug_collisions", a);
		applied["debug_collisions"] = en;
	}
	if (p_args.has("override_camera")) {
		bool en = (bool)p_args["override_camera"];
		Array a;
		a.push_back(en);
		dbg->send_message("scene:override_cameras", a);
		applied["override_camera"] = en;
	}
	if (p_args.has("live_debugging") && EditorDebuggerNode::get_singleton()) {
		bool en = (bool)p_args["live_debugging"];
		EditorDebuggerNode::get_singleton()->set_live_debugging(en);
		applied["live_debugging"] = en;
	}

	if (applied.is_empty()) {
		return MCPCodec::make_tool_error("Specify at least one option: time_scale, mute_audio, debug_collisions, override_camera, or live_debugging.");
	}

	dbg->notification(Node::NOTIFICATION_PROCESS);
	Dictionary out;
	out["applied"] = applied;
	return MCPCodec::make_tool_ok(out);
}

// ============================================================================
// RESOURCE: godot://debugger/status
// ============================================================================
static String _res_debugger_status(const String &p_uri, void *p_userdata, String *r_error) {
	return JSON::stringify(_build_debugger_status_dict(), "  ", false);
}

} // namespace

void MCPToolsDebugger::register_tools(MCPProtocol *p_protocol) {
	p_protocol->register_tool(
			"get_debugger_status",
			"Get the live runtime debugger status: whether a game is running, remote PID, break/pause state, current breakpoint file/line/frame, and active breakpoints.",
			MCPCodec::schema_object(Dictionary()),
			&_tool_get_debugger_status);

	{
		Dictionary props;
		props["max_width"] = MCPCodec::schema_prop("integer", "Maximum image width in pixels (default: editor setting, usually 1280).");
		props["format"] = MCPCodec::schema_enum(Array{ "png", "jpg" }, "Image format (default: png).");
		props["timeout_ms"] = MCPCodec::schema_prop("integer", "Max wait time in ms for the running game to return its framebuffer (default: 2000).");
		p_protocol->register_tool(
				"capture_game_screen",
				"Capture a live screenshot directly from the currently running game viewport via Godot's native debugger protocol (works on Android and desktop). Returns an inline MCP image.",
				MCPCodec::schema_object(props),
				&_tool_capture_game_screen);
	}

	{
		Dictionary props;
		props["action"] = MCPCodec::schema_enum(Array{ "break", "continue", "step_into", "step_over", "step_out", "suspend", "resume", "next_frame" }, "Debugger execution control action.");
		p_protocol->register_tool(
				"debugger_control",
				"Control live game execution: break/pause script execution, continue, step into/over/out, suspend/resume the game loop, or advance a single frame.",
				MCPCodec::schema_object(props, Array{ "action" }),
				&_tool_debugger_control);
	}

	{
		Dictionary props;
		props["script_path"] = MCPCodec::schema_prop("string", "Script path (e.g. 'res://scripts/player.gd').");
		props["line"] = MCPCodec::schema_prop("integer", "1-based line number.");
		props["enabled"] = MCPCodec::schema_prop("boolean", "True to add breakpoint, false to remove (default: true).");
		props["clear_all"] = MCPCodec::schema_prop("boolean", "If true, clears all active breakpoints.");
		p_protocol->register_tool(
				"set_breakpoint",
				"Set, remove, or clear script breakpoints in the Godot debugger.",
				MCPCodec::schema_object(props),
				&_tool_set_breakpoint);
	}

	p_protocol->register_tool(
			"get_breakpoints",
			"List all currently configured script breakpoints.",
			MCPCodec::schema_object(Dictionary()),
			&_tool_get_breakpoints);

	{
		Dictionary props;
		props["frame"] = MCPCodec::schema_prop("integer", "Stack frame index (0 = top of stack). Defaults to current selected frame.");
		props["timeout_ms"] = MCPCodec::schema_prop("integer", "Wait timeout in ms (default: 1000).");
		p_protocol->register_tool(
				"get_debug_stack_and_vars",
				"Inspect current breakpoint file/line and all local, member, and global variables of the paused running game.",
				MCPCodec::schema_object(props),
				&_tool_get_debug_stack_and_vars);
	}

	{
		Dictionary props;
		props["expression"] = MCPCodec::schema_prop("string", "GDScript expression to evaluate inside the paused running game (e.g. 'velocity.length()', 'get_tree().get_node_count()').");
		props["frame"] = MCPCodec::schema_prop("integer", "Stack frame index (default: current frame).");
		props["timeout_ms"] = MCPCodec::schema_prop("integer", "Wait timeout in ms (default: 1200).");
		p_protocol->register_tool(
				"evaluate_debug_expression",
				"Evaluate a live GDScript expression in the context of the paused running game.",
				MCPCodec::schema_object(props, Array{ "expression" }),
				&_tool_evaluate_debug_expression);
	}

	{
		Dictionary props;
		props["max_depth"] = MCPCodec::schema_prop("integer", "Max hierarchy depth to return (default: 8, -1 for unlimited).");
		props["max_nodes"] = MCPCodec::schema_prop("integer", "Max nodes to return (default: 400).");
		props["filter"] = MCPCodec::schema_prop("string", "Optional case-insensitive substring filter matching node name or class.");
		props["timeout_ms"] = MCPCodec::schema_prop("integer", "Wait timeout in ms (default: 1200).");
		p_protocol->register_tool(
				"get_remote_scene_tree",
				"Fetch the live runtime SceneTree of the currently running game (including runtime-spawned nodes, Autoloads, ObjectIDs, classes, and visibility).",
				MCPCodec::schema_object(props),
				&_tool_get_remote_scene_tree);
	}

	{
		Dictionary props;
		props["object_id"] = MCPCodec::schema_prop("integer", "Remote ObjectID from get_remote_scene_tree.");
		props["filter"] = MCPCodec::schema_prop("string", "Optional case-insensitive substring filter for property names.");
		props["timeout_ms"] = MCPCodec::schema_prop("integer", "Wait timeout in ms (default: 1200).");
		p_protocol->register_tool(
				"inspect_remote_object",
				"Inspect all live properties of a node or object inside the running game by its ObjectID.",
				MCPCodec::schema_object(props, Array{ "object_id" }),
				&_tool_inspect_remote_object);
	}

	{
		Dictionary props;
		props["object_id"] = MCPCodec::schema_prop("integer", "Remote ObjectID from get_remote_scene_tree.");
		props["property"] = MCPCodec::schema_prop("string", "Property name to update on the running game object.");
		props["value"] = MCPCodec::schema_prop("object", "New value (primitives, [x,y], [x,y,z], '#rrggbb', or {'_type':'Vector2','x':...}).");
		props["type_hint"] = MCPCodec::schema_prop("string", "Optional Variant type hint (e.g. 'Vector2', 'Vector3', 'Color', 'NodePath').");
		props["field"] = MCPCodec::schema_prop("string", "Optional sub-field name.");
		p_protocol->register_tool(
				"set_remote_object_property",
				"Live-edit a property on a node or object inside the currently running game without restarting.",
				MCPCodec::schema_object(props, Array{ "object_id", "property", "value" }),
				&_tool_set_remote_object_property);
	}

	{
		Dictionary props;
		props["node_path"] = MCPCodec::schema_prop("string", "Absolute runtime node path (e.g. '/root/Main/Player').");
		props["method"] = MCPCodec::schema_prop("string", "Method name to call on the running node.");
		props["args"] = MCPCodec::schema_array("object", "Optional array of method arguments.");
		p_protocol->register_tool(
				"call_remote_node_method",
				"Call a method directly on a live node in the running game.",
				MCPCodec::schema_object(props, Array{ "node_path", "method" }),
				&_tool_call_remote_node_method);
	}

	{
		Dictionary props;
		props["action"] = MCPCodec::schema_enum(Array{ "create", "instantiate", "remove", "duplicate", "reparent" }, "Live scene edit action.");
		props["parent_path"] = MCPCodec::schema_prop("string", "Parent NodePath relative to scene root (for create/instantiate).");
		props["class_name"] = MCPCodec::schema_prop("string", "Godot class name (for create).");
		props["scene_path"] = MCPCodec::schema_prop("string", "Scene path res://... (for instantiate).");
		props["name"] = MCPCodec::schema_prop("string", "New node name (for create/instantiate).");
		props["node_path"] = MCPCodec::schema_prop("string", "Target NodePath (for remove/duplicate/reparent).");
		props["new_name"] = MCPCodec::schema_prop("string", "New name (for duplicate/reparent).");
		props["new_parent_path"] = MCPCodec::schema_prop("string", "Destination parent NodePath (for reparent).");
		props["at_pos"] = MCPCodec::schema_prop("integer", "Child index for reparent (default: -1).");
		p_protocol->register_tool(
				"live_edit_scene_node",
				"Live-create, instantiate, remove, duplicate, or reparent nodes inside the running game without restarting.",
				MCPCodec::schema_object(props, Array{ "action" }),
				&_tool_live_edit_scene_node);
	}

	{
		Dictionary props;
		props["timeout_ms"] = MCPCodec::schema_prop("integer", "Max wait time in ms for the next monitor frame (default: 1500).");
		p_protocol->register_tool(
				"get_performance_monitors",
				"Capture live performance monitors from the running game (FPS, frame/physics/navigation time, memory, nodes, orphan nodes, draw calls, VRAM, physics active objects).",
				MCPCodec::schema_object(props),
				&_tool_get_performance_monitors);
	}

	{
		Dictionary props;
		props["time_scale"] = MCPCodec::schema_prop("number", "Runtime game speed multiplier (0.01 to 100.0, e.g. 0.5 for slow-mo, 1.0 for normal).");
		props["mute_audio"] = MCPCodec::schema_prop("boolean", "Mute/unmute running game audio.");
		props["debug_collisions"] = MCPCodec::schema_prop("boolean", "Show/hide live collision shapes in the running game.");
		props["override_camera"] = MCPCodec::schema_prop("boolean", "Enable/disable editor camera override in the running game.");
		props["live_debugging"] = MCPCodec::schema_prop("boolean", "Enable/disable live scene sync from editor to running game.");
		p_protocol->register_tool(
				"set_runtime_debug_options",
				"Toggle live runtime debug overrides in the running game (time scale, mute audio, visible collision shapes, camera override, live scene sync).",
				MCPCodec::schema_object(props),
				&_tool_set_runtime_debug_options);
	}

	p_protocol->register_resource(
			"godot://debugger/status",
			"Godot Live Debugger Status",
			"Live status of the running game debugger session, pause/breakpoint state, and configured breakpoints.",
			"application/json",
			&_res_debugger_status);
}
