/**************************************************************************/
/*  mcp_tools_editor.cpp                                                  */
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

#include "mcp_tools_editor.h"

#include "mcp_log_capture.h"
#include "mcp_protocol.h"
#include "mcp_variant_codec.h"

#include "core/config/project_settings.h"
#include "core/crypto/crypto_core.h"
#include "core/input/input.h"
#include "core/input/input_event.h"
#include "core/io/file_access.h"
#include "core/io/image.h"
#include "core/io/json.h"
#include "core/object/class_db.h"
#include "core/object/script_language.h"
#include "core/os/keyboard.h"
#include "core/os/os.h"
#include "core/version.h"
#include "editor/doc/doc_tools.h"
#include "editor/doc/editor_help.h"
#include "editor/docks/editor_dock.h"
#include "editor/docks/editor_dock_manager.h"
#include "editor/editor_data.h"
#include "editor/editor_interface.h"
#include "editor/editor_main_screen.h"
#include "editor/editor_node.h"
#include "editor/editor_undo_redo_manager.h"
#include "editor/scene/3d/node_3d_editor_plugin.h"
#include "editor/scene/3d/node_3d_editor_viewport.h"
#include "editor/scene/canvas_item_editor_plugin.h"
#include "editor/script/script_editor_plugin.h"
#include "editor/settings/editor_settings.h"
#include "scene/3d/camera_3d.h"
#include "scene/main/viewport.h"
#include "scene/resources/texture.h"

namespace MCPToolsEditor {

static Dictionary _encode_viewport_image(Viewport *p_viewport, const Dictionary &p_args, const String &p_source_name) {
	if (!p_viewport) {
		return MCPCodec::make_tool_error(vformat("Viewport '%s' is not available.", p_source_name));
	}

	Ref<ViewportTexture> vtex = p_viewport->get_texture();
	if (vtex.is_null()) {
		return MCPCodec::make_tool_error(vformat("Viewport '%s' has no texture yet.", p_source_name));
	}

	Ref<Image> img = vtex->get_image();
	if (img.is_null() || img->is_empty()) {
		return MCPCodec::make_tool_error(vformat("Failed to capture image from viewport '%s'. Make sure the viewport is rendered and visible.", p_source_name));
	}

	int orig_w = img->get_width();
	int orig_h = img->get_height();

	int default_max_w = 1280;
	if (EditorSettings::get_singleton() && EditorSettings::get_singleton()->has_setting("network/mcp_server/screenshot_max_width")) {
		default_max_w = (int)EditorSettings::get_singleton()->get_setting("network/mcp_server/screenshot_max_width");
	}
	int max_width = p_args.has("max_width") ? (int)p_args["max_width"] : default_max_w;
	if (max_width > 0 && img->get_width() > max_width) {
		float scale = (float)max_width / (float)img->get_width();
		int new_h = MAX(1, (int)(img->get_height() * scale));
		img->resize(max_width, new_h, Image::INTERPOLATE_LANCZOS);
	}

	String format = String(p_args.get("format", "png")).to_lower();
	Vector<uint8_t> encoded;
	String mime;
	if (format == "jpg" || format == "jpeg") {
		float quality = p_args.has("quality") ? CLAMP((float)(double)p_args["quality"], 0.1f, 1.0f) : 0.82f;
		if (img->get_format() != Image::FORMAT_RGB8) {
			img->convert(Image::FORMAT_RGB8);
		}
		encoded = img->save_jpg_to_buffer(quality);
		mime = "image/jpeg";
	} else {
		encoded = img->save_png_to_buffer();
		mime = "image/png";
	}

	if (encoded.is_empty()) {
		return MCPCodec::make_tool_error("Failed to encode captured image.");
	}

	String save_path = p_args.get("save_path", "");
	if (!save_path.is_empty()) {
		save_path = MCPCodec::normalize_res_path(save_path);
		Ref<FileAccess> fa = FileAccess::open(save_path, FileAccess::WRITE);
		if (fa.is_valid()) {
			fa->store_buffer(encoded.ptr(), encoded.size());
		}
	}

	String b64 = CryptoCore::b64_encode_str(encoded.ptr(), encoded.size());
	Dictionary meta;
	meta["source"] = p_source_name;
	meta["width"] = img->get_width();
	meta["height"] = img->get_height();
	meta["original_width"] = orig_w;
	meta["original_height"] = orig_h;
	meta["format"] = mime;
	meta["bytes"] = encoded.size();
	if (!save_path.is_empty()) {
		meta["saved_to"] = save_path;
	}
	return MCPCodec::make_tool_image(b64, mime, meta);
}

static Dictionary _tool_capture_editor_screen(const Dictionary &p_args, void *p_userdata) {
	EditorNode *en = EditorNode::get_singleton();
	if (!en) {
		return MCPCodec::make_tool_error("EditorNode is not available.");
	}
	return _encode_viewport_image(en->get_viewport(), p_args, "editor_screen");
}

static Dictionary _tool_capture_viewport(const Dictionary &p_args, void *p_userdata) {
	EditorInterface *ei = EditorInterface::get_singleton();
	if (!ei) {
		return MCPCodec::make_tool_error("EditorInterface is not available.");
	}

	String target = String(p_args.get("target", "2d")).to_lower();
	Viewport *vp = nullptr;
	String label = target;

	if (target == "2d") {
		vp = ei->get_editor_viewport_2d();
		label = "viewport_2d";
	} else if (target == "3d") {
		int idx = p_args.has("viewport_index") ? (int)p_args["viewport_index"] : 0;
		vp = ei->get_editor_viewport_3d(idx);
		label = vformat("viewport_3d_%d", idx);
	} else if (target == "node") {
		String node_path = p_args.get("node_path", "");
		Node *root = ei->get_edited_scene_root();
		if (!root) {
			return MCPCodec::make_tool_error("No scene is currently open.");
		}
		Node *found = (node_path.is_empty() || node_path == ".") ? root : root->get_node_or_null(NodePath(node_path));
		vp = Object::cast_to<Viewport>(found);
		if (!vp) {
			return MCPCodec::make_tool_error(vformat("Node '%s' is not a Viewport/SubViewport.", node_path));
		}
		label = "node:" + node_path;
	} else {
		return MCPCodec::make_tool_error("Invalid target. Use '2d', '3d', or 'node'.");
	}

	return _encode_viewport_image(vp, p_args, label);
}

static Dictionary _build_editor_state_dict() {
	Dictionary state;
	state["godot_version"] = String(GODOT_VERSION_FULL_CONFIG);
	state["platform"] = OS::get_singleton()->get_name();
	state["project_name"] = String(ProjectSettings::get_singleton()->get_setting("application/config/name", ""));
	state["project_path"] = ProjectSettings::get_singleton()->globalize_path("res://");
	state["main_scene"] = String(ProjectSettings::get_singleton()->get_setting("application/run/main_scene", ""));

	EditorInterface *ei = EditorInterface::get_singleton();
	EditorNode *en = EditorNode::get_singleton();
	if (!ei || !en) {
		return state;
	}

	// Active main screen dock.
	EditorMainScreen *ms = EditorNode::get_editor_main_screen();
	if (ms) {
		Control *cur = ms->get_current_tab_control();
		EditorDock *dock = Object::cast_to<EditorDock>(cur);
		if (dock) {
			state["active_main_screen"] = dock->get_title();
		}
	}

	state["distraction_free_mode"] = ei->is_distraction_free_mode_enabled();
	state["editor_scale"] = ei->get_editor_scale();

	Viewport *root_vp = en->get_viewport();
	if (root_vp) {
		Size2 sz = root_vp->get_visible_rect().size;
		Dictionary screen;
		screen["width"] = (int)sz.x;
		screen["height"] = (int)sz.y;
		state["editor_window_size"] = screen;
	}

	// Open scenes & active scene.
	Array open_scenes;
	PackedStringArray paths = ei->get_open_scenes();
	for (int i = 0; i < paths.size(); i++) {
		open_scenes.push_back(paths[i]);
	}
	state["open_scenes"] = open_scenes;

	Array unsaved;
	PackedStringArray unsaved_paths = ei->get_unsaved_scenes();
	for (int i = 0; i < unsaved_paths.size(); i++) {
		unsaved.push_back(unsaved_paths[i]);
	}
	state["unsaved_scenes"] = unsaved;

	Node *root = ei->get_edited_scene_root();
	if (root) {
		Dictionary active;
		active["name"] = String(root->get_name());
		active["type"] = root->get_class();
		active["scene_file_path"] = root->get_scene_file_path();
		active["child_count"] = root->get_child_count();
		state["active_scene"] = active;
	} else {
		state["active_scene"] = Variant();
	}

	// Selected nodes.
	Array selected;
	EditorSelection *sel = ei->get_selection();
	if (sel && root) {
		List<Node *> nodes = sel->get_full_selected_node_list();
		for (Node *n : nodes) {
			if (n) {
				Dictionary nd;
				nd["name"] = String(n->get_name());
				nd["type"] = n->get_class();
				nd["path"] = (n == root) ? String(".") : String(root->get_path_to(n));
				selected.push_back(nd);
			}
		}
	}
	state["selected_nodes"] = selected;

	// Current script in ScriptEditor.
	ScriptEditor *se = ei->get_script_editor();
	if (se) {
		Vector<Ref<Script>> open_scripts = se->get_open_scripts();
		Array script_paths;
		for (int i = 0; i < open_scripts.size(); i++) {
			if (open_scripts[i].is_valid()) {
				script_paths.push_back(open_scripts[i]->get_path());
			}
		}
		state["open_scripts"] = script_paths;
	}

	// Playback state.
	state["is_playing"] = ei->is_playing_scene();
	state["playing_scene"] = ei->get_playing_scene();

	// Undo/Redo state.
	EditorUndoRedoManager *ur = ei->get_editor_undo_redo();
	if (ur) {
		state["has_undo"] = ur->has_undo();
		state["has_redo"] = ur->has_redo();
		state["current_action_name"] = ur->get_current_action_name();
	}

	return state;
}

static Dictionary _tool_get_editor_state(const Dictionary &p_args, void *p_userdata) {
	return MCPCodec::make_tool_ok(_build_editor_state_dict());
}

static Dictionary _tool_get_editor_log(const Dictionary &p_args, void *p_userdata) {
	MCPLogCapture *capture = static_cast<MCPLogCapture *>(p_userdata);
	if (!capture) {
		return MCPCodec::make_tool_error("Log capture not initialized.");
	}
	int limit = p_args.has("limit") ? (int)p_args["limit"] : 100;
	String level = p_args.get("level", "all");
	uint64_t since_seq = p_args.has("since_seq") ? (uint64_t)(int64_t)p_args["since_seq"] : 0;

	Array entries = capture->get_entries(limit, level, since_seq);
	uint64_t latest_seq = capture->get_current_seq();

	if (p_args.get("clear", false)) {
		capture->clear();
	}

	Dictionary out;
	out["latest_seq"] = (int64_t)latest_seq;
	out["count"] = entries.size();
	out["entries"] = entries;
	return MCPCodec::make_tool_ok(out);
}

static Dictionary _tool_set_main_screen(const Dictionary &p_args, void *p_userdata) {
	EditorInterface *ei = EditorInterface::get_singleton();
	EditorMainScreen *ms = EditorNode::get_editor_main_screen();
	if (!ei || !ms) {
		return MCPCodec::make_tool_error("Editor main screen not available.");
	}

	Dictionary out;
	if (p_args.has("screen")) {
		String screen = p_args["screen"];
		EditorDock *dock = ms->get_dock_by_name(screen);
		if (!dock) {
			return MCPCodec::make_tool_error(vformat("Main screen '%s' not found. Try '2D', '3D', 'Script', 'Game', or 'AssetLib'.", screen));
		}
		EditorDockManager::get_singleton()->force_focus_dock(dock);
		out["active_main_screen"] = dock->get_title();
	}

	if (p_args.has("distraction_free")) {
		bool df = p_args["distraction_free"];
		ei->set_distraction_free_mode(df);
		out["distraction_free"] = df;
	}

	return MCPCodec::make_tool_ok(out);
}

static Dictionary _tool_focus_viewport_camera(const Dictionary &p_args, void *p_userdata) {
	String mode = String(p_args.get("mode", "2d")).to_lower();
	Dictionary out;
	out["mode"] = mode;

	if (mode == "2d") {
		CanvasItemEditor *cie = CanvasItemEditor::get_singleton();
		if (!cie) {
			return MCPCodec::make_tool_error("CanvasItemEditor is not available.");
		}
		if (p_args.get("focus_selection", false)) {
			cie->focus_selection();
		}
		if (p_args.has("zoom")) {
			Dictionary st = cie->get_state();
			st["zoom"] = (double)p_args["zoom"];
			cie->set_state(st);
		}
		if (p_args.has("center")) {
			Variant v = MCPCodec::json_to_variant(p_args["center"], Variant::VECTOR2);
			if (v.get_type() == Variant::VECTOR2) {
				cie->center_at(v);
			}
		}
		cie->update_viewport();
		out["zoom"] = cie->get_zoom();
		out["view_offset"] = MCPCodec::variant_to_json(cie->get_view_offset());
		return MCPCodec::make_tool_ok(out);
	}

	if (mode == "3d") {
		Node3DEditor *n3d = Node3DEditor::get_singleton();
		if (!n3d) {
			return MCPCodec::make_tool_error("Node3DEditor is not available.");
		}
		int idx = p_args.has("viewport_index") ? (int)p_args["viewport_index"] : 0;
		if (idx < 0 || idx >= (int)Node3DEditor::VIEWPORTS_COUNT) {
			return MCPCodec::make_tool_error("Invalid 3D viewport_index (must be 0..3).");
		}
		Node3DEditorViewport *vp = n3d->get_editor_viewport(idx);
		if (!vp) {
			return MCPCodec::make_tool_error("3D editor viewport not found.");
		}
		if (p_args.get("focus_selection", false)) {
			vp->focus_selection();
		}
		Camera3D *cam = vp->get_camera_3d();
		if (cam && p_args.has("position")) {
			Variant pos_v = MCPCodec::json_to_variant(p_args["position"], Variant::VECTOR3);
			if (pos_v.get_type() == Variant::VECTOR3) {
				Vector3 pos = pos_v;
				Transform3D xform = cam->get_global_transform();
				xform.origin = pos;
				if (p_args.has("look_at")) {
					Variant target_v = MCPCodec::json_to_variant(p_args["look_at"], Variant::VECTOR3);
					if (target_v.get_type() == Variant::VECTOR3) {
						Vector3 target = target_v;
						if (!pos.is_equal_approx(target)) {
							Vector3 up = Vector3(0, 1, 0);
							Vector3 dir = (target - pos).normalized();
							if (Math::abs(dir.dot(up)) > 0.999f) {
								up = Vector3(0, 0, -1);
							}
							xform = xform.looking_at(target, up);
						}
					}
				}
				cam->set_global_transform(xform);
			}
		}
		if (cam) {
			out["camera_position"] = MCPCodec::variant_to_json(cam->get_global_transform().origin);
		}
		return MCPCodec::make_tool_ok(out);
	}

	return MCPCodec::make_tool_error("Invalid mode. Use '2d' or '3d'.");
}

static Dictionary _tool_run_project(const Dictionary &p_args, void *p_userdata) {
	EditorInterface *ei = EditorInterface::get_singleton();
	if (!ei) {
		return MCPCodec::make_tool_error("EditorInterface not available.");
	}
	String mode = String(p_args.get("mode", "main")).to_lower();
	if (mode == "main") {
		ei->play_main_scene();
	} else if (mode == "current") {
		ei->play_current_scene();
	} else if (mode == "custom") {
		String path = MCPCodec::normalize_res_path(String(p_args.get("scene_path", "")));
		if (path == "res://") {
			return MCPCodec::make_tool_error("scene_path is required when mode='custom'.");
		}
		ei->play_custom_scene(path);
	} else {
		return MCPCodec::make_tool_error("Invalid mode. Use 'main', 'current', or 'custom'.");
	}
	Dictionary out;
	out["started"] = true;
	out["mode"] = mode;
	out["playing_scene"] = ei->get_playing_scene();
	return MCPCodec::make_tool_ok(out);
}

static Dictionary _tool_stop_project(const Dictionary &p_args, void *p_userdata) {
	EditorInterface *ei = EditorInterface::get_singleton();
	if (!ei) {
		return MCPCodec::make_tool_error("EditorInterface not available.");
	}
	ei->stop_playing_scene();
	Dictionary out;
	out["stopped"] = true;
	return MCPCodec::make_tool_ok(out);
}

static Dictionary _tool_editor_undo_redo(const Dictionary &p_args, void *p_userdata) {
	EditorInterface *ei = EditorInterface::get_singleton();
	if (!ei || !ei->get_editor_undo_redo()) {
		return MCPCodec::make_tool_error("EditorUndoRedoManager not available.");
	}
	EditorUndoRedoManager *ur = ei->get_editor_undo_redo();
	String action = String(p_args.get("action", "undo")).to_lower();
	int steps = MAX(1, (int)p_args.get("steps", 1));
	int performed = 0;

	for (int i = 0; i < steps; i++) {
		bool ok = (action == "redo") ? ur->redo() : ur->undo();
		if (!ok) {
			break;
		}
		performed++;
	}

	Dictionary out;
	out["action"] = action;
	out["steps_performed"] = performed;
	out["has_undo"] = ur->has_undo();
	out["has_redo"] = ur->has_redo();
	out["current_action_name"] = ur->get_current_action_name();
	return MCPCodec::make_tool_ok(out);
}

static Dictionary _tool_query_class_db(const Dictionary &p_args, void *p_userdata) {
	String search = p_args.get("search", "");
	String class_name = p_args.get("class_name", "");

	if (!search.is_empty() && class_name.is_empty()) {
		LocalVector<StringName> all_classes;
		ClassDB::get_class_list(all_classes);
		String needle = search.to_lower();
		Array matches;
		int limit = p_args.has("limit") ? (int)p_args["limit"] : 50;
		for (const StringName &cn : all_classes) {
			String s = String(cn);
			if (s.to_lower().contains(needle)) {
				matches.push_back(s);
				if (matches.size() >= limit) {
					break;
				}
			}
		}
		Dictionary out;
		out["search"] = search;
		out["matches"] = matches;
		return MCPCodec::make_tool_ok(out);
	}

	if (class_name.is_empty()) {
		return MCPCodec::make_tool_error("Provide either 'class_name' or 'search'.");
	}
	if (!ClassDB::class_exists(class_name)) {
		return MCPCodec::make_tool_error(vformat("Class '%s' does not exist in ClassDB.", class_name));
	}

	String section = String(p_args.get("section", "all")).to_lower();
	bool include_inherited = p_args.get("include_inherited", false);

	Dictionary out;
	out["class_name"] = class_name;
	out["parent_class"] = String(ClassDB::get_parent_class(class_name));
	out["instantiable"] = ClassDB::can_instantiate(class_name);

	// Inheritance chain.
	Array chain;
	StringName cur = class_name;
	while (cur != StringName()) {
		chain.push_back(String(cur));
		cur = ClassDB::get_parent_class(cur);
	}
	out["inheritance"] = chain;

	// Attach built-in doc brief if available.
	DocTools *doc = EditorHelp::get_doc_data();
	if (doc && doc->class_list.has(class_name)) {
		const DocData::ClassDoc &cd = doc->class_list[class_name];
		out["brief_description"] = cd.brief_description;
	}

	if (section == "all" || section == "properties") {
		List<PropertyInfo> props;
		ClassDB::get_property_list(class_name, &props, !include_inherited);
		Array arr;
		for (const PropertyInfo &pi : props) {
			if (pi.usage & PROPERTY_USAGE_GROUP || pi.usage & PROPERTY_USAGE_CATEGORY || pi.usage & PROPERTY_USAGE_SUBGROUP) {
				continue;
			}
			Dictionary d;
			d["name"] = pi.name;
			d["type"] = Variant::get_type_name(pi.type);
			if (!pi.hint_string.is_empty()) {
				d["hint"] = pi.hint_string;
			}
			arr.push_back(d);
		}
		out["properties"] = arr;
	}

	if (section == "all" || section == "methods") {
		List<MethodInfo> methods;
		ClassDB::get_method_list(class_name, &methods, !include_inherited);
		Array arr;
		for (const MethodInfo &mi : methods) {
			if (mi.name.begins_with("_")) {
				continue;
			}
			Dictionary d;
			d["name"] = mi.name;
			d["return_type"] = Variant::get_type_name(mi.return_val.type);
			Array args;
			for (const PropertyInfo &arg : mi.arguments) {
				args.push_back(arg.name + ": " + Variant::get_type_name(arg.type));
			}
			d["arguments"] = args;
			arr.push_back(d);
		}
		out["methods"] = arr;
	}

	if (section == "all" || section == "signals") {
		List<MethodInfo> sigs;
		ClassDB::get_signal_list(class_name, &sigs, !include_inherited);
		Array arr;
		for (const MethodInfo &si : sigs) {
			Dictionary d;
			d["name"] = si.name;
			Array args;
			for (const PropertyInfo &arg : si.arguments) {
				args.push_back(arg.name + ": " + Variant::get_type_name(arg.type));
			}
			d["arguments"] = args;
			arr.push_back(d);
		}
		out["signals"] = arr;
	}

	if (section == "all" || section == "enums") {
		List<StringName> enums;
		ClassDB::get_enum_list(class_name, &enums, !include_inherited);
		Dictionary enum_dict;
		for (const StringName &en_name : enums) {
			List<StringName> consts;
			ClassDB::get_enum_constants(class_name, en_name, &consts, !include_inherited);
			Dictionary vals;
			for (const StringName &c : consts) {
				vals[String(c)] = ClassDB::get_integer_constant(class_name, c);
			}
			enum_dict[String(en_name)] = vals;
		}
		out["enums"] = enum_dict;
	}

	if (section == "subclasses") {
		LocalVector<StringName> subs;
		ClassDB::get_inheriters_from_class(class_name, subs);
		Array arr;
		for (const StringName &s : subs) {
			arr.push_back(String(s));
		}
		out["subclasses"] = arr;
	}

	return MCPCodec::make_tool_ok(out);
}

static Dictionary _tool_execute_editor_script(const Dictionary &p_args, void *p_userdata) {
	if (EditorSettings::get_singleton() && EditorSettings::get_singleton()->has_setting("network/mcp_server/allow_script_execution")) {
		bool allowed = (bool)EditorSettings::get_singleton()->get_setting("network/mcp_server/allow_script_execution");
		if (!allowed) {
			return MCPCodec::make_tool_error("Script execution is disabled in Editor Settings (network/mcp_server/allow_script_execution).");
		}
	}

	String code = p_args.get("code", "");
	if (code.strip_edges().is_empty()) {
		return MCPCodec::make_tool_error("Parameter 'code' is required.");
	}

	MCPLogCapture *capture = static_cast<MCPLogCapture *>(p_userdata);
	uint64_t seq_before = capture ? capture->get_current_seq() : 0;

	// Determine whether caller passed a full GDScript or a snippet body.
	String full_source;
	String entry_method = p_args.get("method", "_mcp_run");
	String trimmed = code.strip_edges();
	if (trimmed.contains("func " + entry_method) || trimmed.begins_with("@tool") || trimmed.begins_with("extends ")) {
		full_source = trimmed.begins_with("@tool") ? code : ("@tool\n" + code);
		if (!full_source.contains("func " + entry_method) && full_source.contains("func _run")) {
			entry_method = "_run";
		}
	} else {
		full_source = "@tool\nextends RefCounted\n\nfunc _mcp_run():\n";
		PackedStringArray lines = code.split("\n");
		for (int i = 0; i < lines.size(); i++) {
			full_source += "\t" + lines[i] + "\n";
		}
	}

	Variant script_var = ClassDB::instantiate("GDScript");
	Ref<Script> script = script_var;
	if (script.is_null()) {
		return MCPCodec::make_tool_error("GDScript runtime is not available.");
	}

	script->set_source_code(full_source);
	Error reload_err = script->reload();
	if (reload_err != OK) {
		Dictionary err_info;
		err_info["error"] = vformat("GDScript compilation failed (err=%d).", (int)reload_err);
		if (capture) {
			err_info["logs"] = capture->get_entries(50, "all", seq_before);
		}
		return MCPCodec::make_tool_error(JSON::stringify(err_info, "  ", false));
	}

	Ref<RefCounted> runner;
	runner.instantiate();
	runner->set_script(script);

	if (!runner->has_method(entry_method)) {
		return MCPCodec::make_tool_error(vformat("Script does not define entry method '%s()'.", entry_method));
	}

	Callable::CallError ce;
	Variant result = runner->callp(entry_method, nullptr, 0, ce);

	Dictionary out;
	out["executed"] = (ce.error == Callable::CallError::CALL_OK);
	out["return_value"] = MCPCodec::variant_to_json(result);
	if (capture) {
		out["logs"] = capture->get_entries(100, "all", seq_before);
	}
	if (ce.error != Callable::CallError::CALL_OK) {
		out["call_error"] = (int)ce.error;
		return MCPCodec::make_tool_error(JSON::stringify(out, "  ", false));
	}
	return MCPCodec::make_tool_ok(out);
}

static Dictionary _tool_simulate_editor_input(const Dictionary &p_args, void *p_userdata) {
	EditorNode *en = EditorNode::get_singleton();
	if (!en || !en->get_viewport()) {
		return MCPCodec::make_tool_error("Editor viewport not available.");
	}
	String type = String(p_args.get("type", "")).to_lower();
	Viewport *vp = en->get_viewport();

	if (type == "key") {
		String key_str = p_args.get("key", "");
		Key kc = find_keycode(key_str);
		if (kc == Key::NONE) {
			return MCPCodec::make_tool_error(vformat("Unknown key name: '%s'", key_str));
		}
		bool pressed = p_args.get("pressed", true);
		Ref<InputEventKey> ev;
		ev.instantiate();
		ev->set_keycode(kc);
		ev->set_physical_keycode(kc);
		ev->set_pressed(pressed);
		ev->set_ctrl_pressed(p_args.get("ctrl", false));
		ev->set_shift_pressed(p_args.get("shift", false));
		ev->set_alt_pressed(p_args.get("alt", false));
		vp->push_input(ev);
		if (p_args.get("tap", false) && pressed) {
			Ref<InputEventKey> rel = ev->duplicate();
			rel->set_pressed(false);
			vp->push_input(rel);
		}
		return MCPCodec::make_tool_ok(Dictionary());
	}

	if (type == "mouse_button" || type == "click") {
		Vector2 pos;
		Variant pos_v = MCPCodec::json_to_variant(p_args.get("position", Array()), Variant::VECTOR2);
		if (pos_v.get_type() == Variant::VECTOR2) {
			pos = pos_v;
		}
		int btn = p_args.has("button") ? (int)p_args["button"] : (int)MouseButton::LEFT;
		bool pressed = p_args.get("pressed", true);

		Ref<InputEventMouseButton> ev;
		ev.instantiate();
		ev->set_position(pos);
		ev->set_global_position(pos);
		ev->set_button_index((MouseButton)btn);
		ev->set_pressed(pressed);
		ev->set_double_click(p_args.get("double_click", false));
		vp->push_input(ev);

		if (type == "click" || (p_args.get("tap", false) && pressed)) {
			Ref<InputEventMouseButton> rel = ev->duplicate();
			rel->set_pressed(false);
			vp->push_input(rel);
		}
		return MCPCodec::make_tool_ok(Dictionary());
	}

	if (type == "mouse_motion") {
		Vector2 pos;
		Variant pos_v = MCPCodec::json_to_variant(p_args.get("position", Array()), Variant::VECTOR2);
		if (pos_v.get_type() == Variant::VECTOR2) {
			pos = pos_v;
		}
		Vector2 rel_v;
		Variant rv = MCPCodec::json_to_variant(p_args.get("relative", Array()), Variant::VECTOR2);
		if (rv.get_type() == Variant::VECTOR2) {
			rel_v = rv;
		}
		Ref<InputEventMouseMotion> ev;
		ev.instantiate();
		ev->set_position(pos);
		ev->set_global_position(pos);
		ev->set_relative(rel_v);
		vp->push_input(ev);
		return MCPCodec::make_tool_ok(Dictionary());
	}

	if (type == "touch" || type == "tap") {
		Vector2 pos;
		Variant pos_v = MCPCodec::json_to_variant(p_args.get("position", Array()), Variant::VECTOR2);
		if (pos_v.get_type() == Variant::VECTOR2) {
			pos = pos_v;
		}
		int index = p_args.has("index") ? (int)p_args["index"] : 0;
		bool pressed = p_args.get("pressed", true);
		Ref<InputEventScreenTouch> ev;
		ev.instantiate();
		ev->set_index(index);
		ev->set_position(pos);
		ev->set_pressed(pressed);
		vp->push_input(ev);
		if (type == "tap" || (p_args.get("tap", false) && pressed)) {
			Ref<InputEventScreenTouch> rel = ev->duplicate();
			rel->set_pressed(false);
			vp->push_input(rel);
		}
		return MCPCodec::make_tool_ok(Dictionary());
	}

	return MCPCodec::make_tool_error("Invalid input type. Use 'key', 'mouse_button', 'click', 'mouse_motion', 'touch', or 'tap'.");
}

// --- MCP Resource Handlers ---

static String _res_project_info(const String &p_uri, void *p_userdata, String *r_error) {
	Dictionary info;
	info["godot_version"] = String(GODOT_VERSION_FULL_CONFIG);
	info["platform"] = OS::get_singleton()->get_name();
	info["project_name"] = String(ProjectSettings::get_singleton()->get_setting("application/config/name", ""));
	info["project_description"] = String(ProjectSettings::get_singleton()->get_setting("application/config/description", ""));
	info["main_scene"] = String(ProjectSettings::get_singleton()->get_setting("application/run/main_scene", ""));
	info["project_path"] = ProjectSettings::get_singleton()->globalize_path("res://");
	return JSON::stringify(info, "  ", false);
}

static String _res_editor_state(const String &p_uri, void *p_userdata, String *r_error) {
	return JSON::stringify(_build_editor_state_dict(), "  ", false);
}

static String _res_editor_log(const String &p_uri, void *p_userdata, String *r_error) {
	MCPLogCapture *capture = static_cast<MCPLogCapture *>(p_userdata);
	if (!capture) {
		return "[]";
	}
	return JSON::stringify(capture->get_entries(100), "  ", false);
}

void register_tools(MCPProtocol *p_protocol, MCPLogCapture *p_log_capture) {
	using namespace MCPCodec;

	// 1. capture_editor_screen
	{
		Dictionary props;
		props["max_width"] = schema_prop("integer", "Maximum image width in pixels (default 1280; 0 for full native resolution).");
		Array fmts;
		fmts.push_back("png");
		fmts.push_back("jpg");
		props["format"] = schema_enum(fmts, "Image format: 'png' (crisp text, default) or 'jpg' (smaller payload).");
		props["quality"] = schema_prop("number", "JPEG quality 0.1..1.0 when format='jpg' (default 0.82).");
		props["save_path"] = schema_prop("string", "Optional res:// path to also save the screenshot file.");
		p_protocol->register_tool("capture_editor_screen", "Capture a live screenshot of the entire Godot Editor screen (including docks, scene tree, inspector, script editor, and viewports) and return it as an image for visual inspection.", schema_object(props), _tool_capture_editor_screen);
	}

	// 2. capture_viewport
	{
		Dictionary props;
		Array targets;
		targets.push_back("2d");
		targets.push_back("3d");
		targets.push_back("node");
		props["target"] = schema_enum(targets, "Viewport to capture: '2d' (2D editor viewport), '3d' (3D editor viewport), or 'node' (a SubViewport node in the current scene).");
		props["viewport_index"] = schema_prop("integer", "3D viewport index 0..3 when target='3d' (default 0).");
		props["node_path"] = schema_prop("string", "Node path to a SubViewport when target='node'.");
		props["max_width"] = schema_prop("integer", "Maximum width in pixels (default 1280; 0 for full resolution).");
		Array fmts;
		fmts.push_back("png");
		fmts.push_back("jpg");
		props["format"] = schema_enum(fmts, "Image format: 'png' or 'jpg'.");
		props["quality"] = schema_prop("number", "JPEG quality 0.1..1.0 when format='jpg'.");
		props["save_path"] = schema_prop("string", "Optional res:// path to also save the captured image.");
		p_protocol->register_tool("capture_viewport", "Capture a live screenshot of the 2D editor viewport, 3D editor viewport, or a SubViewport node in the edited scene.", schema_object(props), _tool_capture_viewport);
	}

	// 3. get_editor_state
	{
		p_protocol->register_tool("get_editor_state", "Get the complete current state of the Godot Editor: open scenes, active scene root, selected nodes, active main screen, open scripts, play status, window size, and undo/redo availability.", schema_object(Dictionary()), _tool_get_editor_state);
	}

	// 4. get_editor_log
	{
		Dictionary props;
		props["limit"] = schema_prop("integer", "Max number of recent log entries to return (default 100).");
		Array lvls;
		lvls.push_back("all");
		lvls.push_back("info");
		lvls.push_back("warning");
		lvls.push_back("error");
		lvls.push_back("script_error");
		lvls.push_back("shader_error");
		lvls.push_back("errors");
		props["level"] = schema_enum(lvls, "Filter by log level (default 'all'; 'errors' returns error + script_error + shader_error).");
		props["since_seq"] = schema_prop("integer", "Only return entries with seq > since_seq.");
		props["clear"] = schema_prop("boolean", "Clear the captured log buffer after reading.");
		p_protocol->register_tool("get_editor_log", "Read recent Godot Editor Output messages, print() calls, warnings, and script/shader errors.", schema_object(props), _tool_get_editor_log, p_log_capture);
	}

	// 5. set_main_screen
	{
		Dictionary props;
		props["screen"] = schema_prop("string", "Main screen name to focus: '2D', '3D', 'Script', 'Game', or 'AssetLib'.");
		props["distraction_free"] = schema_prop("boolean", "Optional: enable or disable distraction-free mode.");
		p_protocol->register_tool("set_main_screen", "Switch the active main screen tab in the Godot Editor (2D, 3D, Script, Game, AssetLib) and optionally toggle distraction-free mode.", schema_object(props), _tool_set_main_screen);
	}

	// 6. focus_viewport_camera
	{
		Dictionary props;
		Array modes;
		modes.push_back("2d");
		modes.push_back("3d");
		props["mode"] = schema_enum(modes, "Viewport mode: '2d' or '3d'.");
		props["focus_selection"] = schema_prop("boolean", "Frame the currently selected node(s) in the viewport.");
		props["center"] = schema_prop("array", "For 2D: target center position [x, y].");
		props["zoom"] = schema_prop("number", "For 2D: zoom factor (e.g. 1.0, 2.0, 0.5).");
		props["viewport_index"] = schema_prop("integer", "For 3D: viewport index 0..3 (default 0).");
		props["position"] = schema_prop("array", "For 3D: camera world position [x, y, z].");
		props["look_at"] = schema_prop("array", "For 3D: point [x, y, z] for the camera to look at.");
		p_protocol->register_tool("focus_viewport_camera", "Move, zoom, or frame the 2D or 3D editor viewport camera so you can inspect any area or angle before capturing a screenshot.", schema_object(props), _tool_focus_viewport_camera);
	}

	// 7. run_project
	{
		Dictionary props;
		Array modes;
		modes.push_back("main");
		modes.push_back("current");
		modes.push_back("custom");
		props["mode"] = schema_enum(modes, "Which scene to run: 'main' (project main scene), 'current' (edited scene), or 'custom' (specify scene_path).");
		props["scene_path"] = schema_prop("string", "Scene res:// path when mode='custom'.");
		p_protocol->register_tool("run_project", "Run the project main scene, current edited scene, or a specific scene inside the Godot Editor.", schema_object(props), _tool_run_project);
	}

	// 8. stop_project
	{
		p_protocol->register_tool("stop_project", "Stop the currently running game/scene in the Godot Editor.", schema_object(Dictionary()), _tool_stop_project);
	}

	// 9. editor_undo_redo
	{
		Dictionary props;
		Array acts;
		acts.push_back("undo");
		acts.push_back("redo");
		props["action"] = schema_enum(acts, "Either 'undo' or 'redo'.");
		props["steps"] = schema_prop("integer", "Number of steps to undo/redo (default 1).");
		Array req;
		req.push_back("action");
		p_protocol->register_tool("editor_undo_redo", "Undo or redo actions in the Godot Editor's Undo/Redo history.", schema_object(props, req), _tool_editor_undo_redo);
	}

	// 10. query_class_db
	{
		Dictionary props;
		props["class_name"] = schema_prop("string", "Exact Godot class name to inspect (e.g. 'CharacterBody2D', 'TileMapLayer', 'StandardMaterial3D').");
		props["search"] = schema_prop("string", "Substring to search across all registered Godot 4.8 classes.");
		Array secs;
		secs.push_back("all");
		secs.push_back("properties");
		secs.push_back("methods");
		secs.push_back("signals");
		secs.push_back("enums");
		secs.push_back("subclasses");
		props["section"] = schema_enum(secs, "Which part of the class API to return (default 'all').");
		props["include_inherited"] = schema_prop("boolean", "Include inherited properties/methods/signals (default false).");
		props["limit"] = schema_prop("integer", "Max search matches (default 50).");
		p_protocol->register_tool("query_class_db", "Inspect Godot 4.8's live ClassDB and built-in documentation for any class (properties, methods, signals, enums, subclasses) or search classes by name.", schema_object(props), _tool_query_class_db);
	}

	// 11. execute_editor_script
	{
		Dictionary props;
		props["code"] = schema_prop("string", "GDScript code to run in the editor context. Pass either a snippet body (auto-wrapped in @tool extends RefCounted func _mcp_run():) or a complete script defining _mcp_run() or _run(). You can access EditorInterface directly.");
		props["method"] = schema_prop("string", "Entry method name when passing a full script (default '_mcp_run').");
		Array req;
		req.push_back("code");
		p_protocol->register_tool("execute_editor_script", "Execute a GDScript snippet directly inside the live Godot Editor (like an EditorScript / @tool) and return its return value plus captured logs. Ideal for complex procedural generation, TileMap filling, batch node operations, or accessing any EditorInterface API.", schema_object(props, req), _tool_execute_editor_script, p_log_capture);
	}

	// 12. simulate_editor_input
	{
		Dictionary props;
		Array types;
		types.push_back("key");
		types.push_back("mouse_button");
		types.push_back("click");
		types.push_back("mouse_motion");
		types.push_back("touch");
		types.push_back("tap");
		props["type"] = schema_enum(types, "Input event type to inject into the editor viewport.");
		props["key"] = schema_prop("string", "Key name for type='key' (e.g. 'S', 'Enter', 'Escape', 'F5', 'Space').");
		props["position"] = schema_prop("array", "Screen coordinates [x, y] in editor viewport pixels.");
		props["relative"] = schema_prop("array", "Relative motion [dx, dy] for mouse_motion.");
		props["button"] = schema_prop("integer", "Mouse button index (1=left, 2=right, 3=middle).");
		props["pressed"] = schema_prop("boolean", "Pressed state (default true).");
		props["tap"] = schema_prop("boolean", "If true, immediately send a matching release event.");
		props["double_click"] = schema_prop("boolean", "Double-click flag for mouse_button/click.");
		props["ctrl"] = schema_prop("boolean", "Ctrl modifier for key events.");
		props["shift"] = schema_prop("boolean", "Shift modifier for key events.");
		props["alt"] = schema_prop("boolean", "Alt modifier for key events.");
		props["index"] = schema_prop("integer", "Finger index for touch/tap (default 0).");
		Array req;
		req.push_back("type");
		p_protocol->register_tool("simulate_editor_input", "Inject a synthetic keyboard, mouse, or touch input event into the Godot Editor UI viewport.", schema_object(props, req), _tool_simulate_editor_input);
	}

	// MCP Resources
	p_protocol->register_resource("godot://project/info", "Godot Project Info", "Project metadata, Godot version, platform, and main scene.", "application/json", _res_project_info);
	p_protocol->register_resource("godot://editor/state", "Godot Editor State", "Current active scene, selected nodes, main screen, open scripts, and play state.", "application/json", _res_editor_state);
	p_protocol->register_resource("godot://editor/log", "Godot Editor Output Log", "Recent print messages, warnings, and errors from the Godot Editor.", "application/json", _res_editor_log, p_log_capture);
}

} // namespace MCPToolsEditor
