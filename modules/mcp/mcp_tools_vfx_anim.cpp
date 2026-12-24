/**************************************************************************/
/*  mcp_tools_vfx_anim.cpp                                                */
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

#include "mcp_tools_vfx_anim.h"

#include "mcp_protocol.h"
#include "mcp_variant_codec.h"

#include "core/io/resource_loader.h"
#include "core/io/resource_saver.h"
#include "core/object/class_db.h"
#include "editor/editor_node.h"
#include "editor/editor_undo_redo_manager.h"
#include "scene/2d/animated_sprite_2d.h"
#include "scene/2d/cpu_particles_2d.h"
#include "scene/2d/gpu_particles_2d.h"
#include "scene/3d/cpu_particles_3d.h"
#include "scene/3d/gpu_particles_3d.h"
#include "scene/3d/sprite_3d.h"
#include "scene/animation/animation_blend_tree.h"
#include "scene/animation/animation_node_state_machine.h"
#include "scene/animation/animation_tree.h"
#include "scene/resources/atlas_texture.h"
#include "scene/resources/gradient.h"
#include "scene/resources/gradient_texture.h"
#include "scene/resources/particle_process_material.h"
#include "scene/resources/sprite_frames.h"

namespace {

static Node *_resolve_edited_node(const String &p_path, String *r_error = nullptr) {
	Node *root = EditorNode::get_singleton() ? EditorNode::get_singleton()->get_edited_scene() : nullptr;
	if (!root) {
		if (r_error) {
			*r_error = "No edited scene is currently open.";
		}
		return nullptr;
	}
	if (p_path.is_empty() || p_path == "." || p_path == root->get_name()) {
		return root;
	}
	Node *n = root->get_node_or_null(NodePath(p_path));
	if (!n && p_path.begins_with(String(root->get_name()) + "/")) {
		n = root->get_node_or_null(NodePath(p_path.substr(String(root->get_name()).length() + 1)));
	}
	if (!n && r_error) {
		*r_error = vformat("Node not found in edited scene: '%s'.", p_path);
	}
	return n;
}

static Ref<SpriteFrames> _resolve_sprite_frames(const Dictionary &p_args, bool p_create_if_missing, Node **r_node, String *r_res_path, String *r_error) {
	if (r_node) {
		*r_node = nullptr;
	}
	if (r_res_path) {
		*r_res_path = String();
	}

	String res_path = String(p_args.get("resource_path", "")).strip_edges();
	if (!res_path.is_empty()) {
		res_path = MCPCodec::normalize_res_path(res_path);
		if (r_res_path) {
			*r_res_path = res_path;
		}
		if (ResourceLoader::exists(res_path)) {
			Ref<Resource> res = ResourceLoader::load(res_path);
			Ref<SpriteFrames> sf = res;
			if (sf.is_null()) {
				if (r_error) {
					*r_error = vformat("Resource at '%s' is not a SpriteFrames.", res_path);
				}
				return Ref<SpriteFrames>();
			}
			return sf;
		}
		if (p_create_if_missing) {
			Ref<SpriteFrames> sf;
			sf.instantiate();
			return sf;
		}
		if (r_error) {
			*r_error = vformat("SpriteFrames resource not found: '%s'.", res_path);
		}
		return Ref<SpriteFrames>();
	}

	String node_path = String(p_args.get("node_path", "")).strip_edges();
	if (node_path.is_empty()) {
		if (r_error) {
			*r_error = "Specify either 'node_path' (AnimatedSprite2D/AnimatedSprite3D) or 'resource_path' (.tres).";
		}
		return Ref<SpriteFrames>();
	}

	Node *n = _resolve_edited_node(node_path, r_error);
	if (!n) {
		return Ref<SpriteFrames>();
	}
	if (r_node) {
		*r_node = n;
	}

	if (AnimatedSprite2D *as2 = Object::cast_to<AnimatedSprite2D>(n)) {
		Ref<SpriteFrames> sf = as2->get_sprite_frames();
		if (sf.is_null() && p_create_if_missing) {
			sf.instantiate();
			as2->set_sprite_frames(sf);
		}
		if (sf.is_null() && r_error) {
			*r_error = "AnimatedSprite2D has no SpriteFrames assigned.";
		}
		return sf;
	}
	if (AnimatedSprite3D *as3 = Object::cast_to<AnimatedSprite3D>(n)) {
		Ref<SpriteFrames> sf = as3->get_sprite_frames();
		if (sf.is_null() && p_create_if_missing) {
			sf.instantiate();
			as3->set_sprite_frames(sf);
		}
		if (sf.is_null() && r_error) {
			*r_error = "AnimatedSprite3D has no SpriteFrames assigned.";
		}
		return sf;
	}

	if (r_error) {
		*r_error = vformat("Node '%s' is '%s', expected AnimatedSprite2D or AnimatedSprite3D.", node_path, n->get_class());
	}
	return Ref<SpriteFrames>();
}

static Dictionary _serialize_sprite_frames(const Ref<SpriteFrames> &p_sf) {
	Dictionary out;
	List<StringName> anims;
	p_sf->get_animation_list(&anims);

	Array anim_arr;
	for (const StringName &anim : anims) {
		Dictionary ad;
		ad["name"] = String(anim);
		ad["fps"] = p_sf->get_animation_speed(anim);
		ad["loop"] = p_sf->get_animation_loop(anim);
		int count = p_sf->get_frame_count(anim);
		ad["frame_count"] = count;

		Array frames;
		for (int i = 0; i < count; i++) {
			Dictionary fd;
			fd["index"] = i;
			fd["duration"] = p_sf->get_frame_duration(anim, i);
			Ref<Texture2D> tex = p_sf->get_frame_texture(anim, i);
			if (tex.is_valid()) {
				fd["texture_class"] = tex->get_class();
				if (!tex->get_path().is_empty()) {
					fd["texture_path"] = tex->get_path();
				}
				if (Ref<AtlasTexture> at = tex; at.is_valid()) {
					if (at->get_atlas().is_valid()) {
						fd["atlas_path"] = at->get_atlas()->get_path();
					}
					Rect2 r = at->get_region();
					Array reg;
					reg.push_back(r.position.x);
					reg.push_back(r.position.y);
					reg.push_back(r.size.x);
					reg.push_back(r.size.y);
					fd["region"] = reg;
				}
			}
			frames.push_back(fd);
		}
		ad["frames"] = frames;
		anim_arr.push_back(ad);
	}
	out["animations"] = anim_arr;
	out["animation_count"] = anim_arr.size();
	if (!p_sf->get_path().is_empty()) {
		out["resource_path"] = p_sf->get_path();
	}
	return out;
}

// 1. inspect_sprite_frames
static Dictionary _tool_inspect_sprite_frames(const Dictionary &p_args, void *p_userdata) {
	Node *node = nullptr;
	String res_path;
	String err;
	Ref<SpriteFrames> sf = _resolve_sprite_frames(p_args, false, &node, &res_path, &err);
	if (sf.is_null()) {
		return MCPCodec::make_tool_error(err);
	}
	Dictionary out = _serialize_sprite_frames(sf);
	if (AnimatedSprite2D *as2 = Object::cast_to<AnimatedSprite2D>(node)) {
		out["current_animation"] = String(as2->get_animation());
		out["autoplay"] = as2->get_autoplay();
		out["playing"] = as2->is_playing();
	} else if (AnimatedSprite3D *as3 = Object::cast_to<AnimatedSprite3D>(node)) {
		out["current_animation"] = String(as3->get_animation());
		out["autoplay"] = as3->get_autoplay();
		out["playing"] = as3->is_playing();
	}
	return MCPCodec::make_tool_ok(out);
}

// 2. edit_sprite_frames
static Dictionary _tool_edit_sprite_frames(const Dictionary &p_args, void *p_userdata) {
	String op = String(p_args.get("operation", "")).strip_edges().to_lower();
	if (op.is_empty()) {
		return MCPCodec::make_tool_error("Missing required 'operation' parameter.");
	}

	Node *node = nullptr;
	String res_path;
	String err;
	Ref<SpriteFrames> sf = _resolve_sprite_frames(p_args, true, &node, &res_path, &err);
	if (sf.is_null()) {
		return MCPCodec::make_tool_error(err);
	}

	String anim_str = String(p_args.get("animation", "default")).strip_edges();
	StringName anim(anim_str);

	if (op == "add_animation") {
		if (!sf->has_animation(anim)) {
			sf->add_animation(anim);
		}
		if (p_args.has("fps")) {
			sf->set_animation_speed(anim, (double)p_args["fps"]);
		}
		if (p_args.has("loop")) {
			sf->set_animation_loop(anim, (bool)p_args["loop"]);
		}
	} else if (op == "remove_animation") {
		if (!sf->has_animation(anim)) {
			return MCPCodec::make_tool_error(vformat("Animation '%s' does not exist.", anim_str));
		}
		sf->remove_animation(anim);
	} else if (op == "rename_animation") {
		String new_name = String(p_args.get("new_name", "")).strip_edges();
		if (new_name.is_empty() || !sf->has_animation(anim)) {
			return MCPCodec::make_tool_error("rename_animation requires existing 'animation' and non-empty 'new_name'.");
		}
		sf->rename_animation(anim, StringName(new_name));
	} else if (op == "set_animation_props") {
		if (!sf->has_animation(anim)) {
			return MCPCodec::make_tool_error(vformat("Animation '%s' does not exist.", anim_str));
		}
		if (p_args.has("fps")) {
			sf->set_animation_speed(anim, (double)p_args["fps"]);
		}
		if (p_args.has("loop")) {
			sf->set_animation_loop(anim, (bool)p_args["loop"]);
		}
	} else if (op == "add_frame") {
		if (!sf->has_animation(anim)) {
			sf->add_animation(anim);
		}
		String tex_path = MCPCodec::normalize_res_path(String(p_args.get("texture_path", "")));
		Ref<Texture2D> tex = ResourceLoader::load(tex_path);
		if (tex.is_null()) {
			return MCPCodec::make_tool_error(vformat("Could not load Texture2D: '%s'.", tex_path));
		}
		if (p_args.has("region") && p_args["region"].get_type() == Variant::ARRAY) {
			Array r = p_args["region"];
			if (r.size() >= 4) {
				Ref<AtlasTexture> at;
				at.instantiate();
				at->set_atlas(tex);
				at->set_region(Rect2((real_t)(double)r[0], (real_t)(double)r[1], (real_t)(double)r[2], (real_t)(double)r[3]));
				tex = at;
			}
		}
		float dur = (float)(double)p_args.get("duration", 1.0);
		int at_pos = (int)p_args.get("at_index", -1);
		sf->add_frame(anim, tex, dur, at_pos);
	} else if (op == "remove_frame") {
		if (!sf->has_animation(anim)) {
			return MCPCodec::make_tool_error(vformat("Animation '%s' does not exist.", anim_str));
		}
		int idx = (int)p_args.get("frame_index", -1);
		if (idx < 0 || idx >= sf->get_frame_count(anim)) {
			return MCPCodec::make_tool_error(vformat("Invalid frame_index %d.", idx));
		}
		sf->remove_frame(anim, idx);
	} else if (op == "clear_frames") {
		if (!sf->has_animation(anim)) {
			return MCPCodec::make_tool_error(vformat("Animation '%s' does not exist.", anim_str));
		}
		sf->clear(anim);
	} else if (op == "slice_spritesheet") {
		String tex_path = MCPCodec::normalize_res_path(String(p_args.get("texture_path", "")));
		Ref<Texture2D> sheet = ResourceLoader::load(tex_path);
		if (sheet.is_null()) {
			return MCPCodec::make_tool_error(vformat("Could not load spritesheet Texture2D: '%s'.", tex_path));
		}
		if (!sf->has_animation(anim)) {
			sf->add_animation(anim);
		}
		if ((bool)p_args.get("clear_existing", true)) {
			sf->clear(anim);
		}
		if (p_args.has("fps")) {
			sf->set_animation_speed(anim, (double)p_args["fps"]);
		}
		if (p_args.has("loop")) {
			sf->set_animation_loop(anim, (bool)p_args["loop"]);
		}

		int sheet_w = sheet->get_width();
		int sheet_h = sheet->get_height();
		int hframes = (int)p_args.get("hframes", 0);
		int vframes = (int)p_args.get("vframes", 0);
		int cell_w = (int)p_args.get("cell_width", 0);
		int cell_h = (int)p_args.get("cell_height", 0);

		if (hframes > 0 && vframes > 0) {
			cell_w = sheet_w / hframes;
			cell_h = sheet_h / vframes;
		} else if (cell_w > 0 && cell_h > 0) {
			hframes = MAX(1, sheet_w / cell_w);
			vframes = MAX(1, sheet_h / cell_h);
		} else {
			return MCPCodec::make_tool_error("slice_spritesheet requires either (hframes + vframes) or (cell_width + cell_height).");
		}

		int total_cells = hframes * vframes;
		Vector<int> indices;
		if (p_args.has("frame_indices") && p_args["frame_indices"].get_type() == Variant::ARRAY) {
			Array arr = p_args["frame_indices"];
			for (int i = 0; i < arr.size(); i++) {
				int idx = (int)arr[i];
				if (idx >= 0 && idx < total_cells) {
					indices.push_back(idx);
				}
			}
		} else {
			int start_f = MAX(0, (int)p_args.get("start_frame", 0));
			int end_f = p_args.has("end_frame") ? MIN(total_cells - 1, (int)p_args["end_frame"]) : (total_cells - 1);
			for (int idx = start_f; idx <= end_f; idx++) {
				indices.push_back(idx);
			}
		}

		float dur = (float)(double)p_args.get("duration", 1.0);
		for (int i = 0; i < indices.size(); i++) {
			int idx = indices[i];
			int col = idx % hframes;
			int row = idx / hframes;
			Ref<AtlasTexture> at;
			at.instantiate();
			at->set_atlas(sheet);
			at->set_region(Rect2((real_t)(col * cell_w), (real_t)(row * cell_h), (real_t)cell_w, (real_t)cell_h));
			sf->add_frame(anim, at, dur);
		}
	} else {
		return MCPCodec::make_tool_error(vformat("Unknown edit_sprite_frames operation: '%s'.", op));
	}

	if (p_args.has("set_current") && (bool)p_args["set_current"] && node) {
		if (AnimatedSprite2D *as2 = Object::cast_to<AnimatedSprite2D>(node)) {
			as2->set_animation(anim);
		} else if (AnimatedSprite3D *as3 = Object::cast_to<AnimatedSprite3D>(node)) {
			as3->set_animation(anim);
		}
	}

	String save_path = String(p_args.get("save_path", res_path)).strip_edges();
	if (!save_path.is_empty()) {
		save_path = MCPCodec::normalize_res_path(save_path);
		Error serr = ResourceSaver::save(sf, save_path);
		if (serr != OK) {
			return MCPCodec::make_tool_error(vformat("Failed to save SpriteFrames to '%s' (err=%d).", save_path, (int)serr));
		}
	}

	if (EditorNode::get_singleton() && node) {
		EditorNode::get_singleton()->get_editor_data().notify_edited_scene_changed();
	}

	Dictionary out = _serialize_sprite_frames(sf);
	out["operation"] = op;
	if (!save_path.is_empty()) {
		out["saved_to"] = save_path;
	}
	return MCPCodec::make_tool_ok(out);
}

static Dictionary _serialize_state_machine(const Ref<AnimationNodeStateMachine> &p_sm) {
	Dictionary d;
	Array states;
	LocalVector<StringName> names = p_sm->get_node_list();
	for (const StringName &nm : names) {
		Dictionary sd;
		sd["name"] = String(nm);
		Ref<AnimationNode> anode = p_sm->get_node(nm);
		if (anode.is_valid()) {
			sd["class"] = anode->get_class();
			if (Ref<AnimationNodeAnimation> ana = anode; ana.is_valid()) {
				sd["animation"] = String(ana->get_animation());
			}
		}
		Vector2 pos = p_sm->get_node_position(nm);
		Array pa;
		pa.push_back(pos.x);
		pa.push_back(pos.y);
		sd["position"] = pa;
		states.push_back(sd);
	}
	d["states"] = states;

	Array transitions;
	int tc = p_sm->get_transition_count();
	for (int i = 0; i < tc; i++) {
		Dictionary td;
		td["index"] = i;
		td["from"] = String(p_sm->get_transition_from(i));
		td["to"] = String(p_sm->get_transition_to(i));
		Ref<AnimationNodeStateMachineTransition> tr = p_sm->get_transition(i);
		if (tr.is_valid()) {
			td["xfade_time"] = tr->get_xfade_time();
			td["switch_mode"] = (int)tr->get_switch_mode();
			td["advance_mode"] = (int)tr->get_advance_mode();
			td["advance_condition"] = String(tr->get_advance_condition());
			td["advance_expression"] = tr->get_advance_expression();
		}
		transitions.push_back(td);
	}
	d["transitions"] = transitions;
	return d;
}

// 3. inspect_animation_tree
static Dictionary _tool_inspect_animation_tree(const Dictionary &p_args, void *p_userdata) {
	String node_path = String(p_args.get("node_path", "")).strip_edges();
	if (node_path.is_empty()) {
		return MCPCodec::make_tool_error("Missing required 'node_path'.");
	}
	String err;
	Node *n = _resolve_edited_node(node_path, &err);
	if (!n) {
		return MCPCodec::make_tool_error(err);
	}
	AnimationTree *at = Object::cast_to<AnimationTree>(n);
	if (!at) {
		return MCPCodec::make_tool_error(vformat("Node '%s' is '%s', expected AnimationTree.", node_path, n->get_class()));
	}

	Dictionary out;
	out["node_path"] = node_path;
	out["active"] = at->is_active();
	out["animation_player"] = String(at->get_animation_player());
	out["advance_expression_base_node"] = String(at->get_advance_expression_base_node());

	Ref<AnimationRootNode> root = at->get_root_animation_node();
	if (root.is_valid()) {
		out["tree_root_class"] = root->get_class();
		if (Ref<AnimationNodeStateMachine> sm = root; sm.is_valid()) {
			out["state_machine"] = _serialize_state_machine(sm);
		}
	} else {
		out["tree_root_class"] = "";
	}

	// Collect parameters/* properties.
	Dictionary params;
	List<PropertyInfo> plist;
	at->get_property_list(&plist);
	for (const PropertyInfo &pi : plist) {
		if (pi.name.begins_with("parameters/")) {
			params[pi.name] = MCPCodec::variant_to_json(at->get(pi.name));
		}
	}
	out["parameters"] = params;
	return MCPCodec::make_tool_ok(out);
}

// 4. edit_animation_tree
static Dictionary _tool_edit_animation_tree(const Dictionary &p_args, void *p_userdata) {
	String node_path = String(p_args.get("node_path", "")).strip_edges();
	String op = String(p_args.get("operation", "")).strip_edges().to_lower();
	if (node_path.is_empty() || op.is_empty()) {
		return MCPCodec::make_tool_error("Missing required 'node_path' or 'operation'.");
	}
	String err;
	Node *n = _resolve_edited_node(node_path, &err);
	if (!n) {
		return MCPCodec::make_tool_error(err);
	}
	AnimationTree *at = Object::cast_to<AnimationTree>(n);
	if (!at) {
		return MCPCodec::make_tool_error(vformat("Node '%s' is '%s', expected AnimationTree.", node_path, n->get_class()));
	}

	if (op == "configure") {
		if (p_args.has("animation_player")) {
			at->set_animation_player(NodePath(String(p_args["animation_player"])));
		}
		if (p_args.has("advance_expression_base_node")) {
			at->set_advance_expression_base_node(NodePath(String(p_args["advance_expression_base_node"])));
		}
		if (p_args.has("tree_root_type")) {
			String rt = String(p_args["tree_root_type"]).strip_edges();
			Variant inst = ClassDB::instantiate(StringName(rt));
			Ref<AnimationRootNode> root_node = inst;
			if (root_node.is_null()) {
				return MCPCodec::make_tool_error(vformat("'%s' is not a valid AnimationRootNode class (e.g. AnimationNodeStateMachine, AnimationNodeBlendTree).", rt));
			}
			at->set_root_animation_node(root_node);
		}
		if (p_args.has("active")) {
			at->set_active((bool)p_args["active"]);
		}
	} else if (op == "add_state" || op == "remove_state" || op == "add_transition" || op == "remove_transition") {
		Ref<AnimationNodeStateMachine> sm = at->get_root_animation_node();
		if (sm.is_null()) {
			if (op == "add_state") {
				sm.instantiate();
				at->set_root_animation_node(sm);
			} else {
				return MCPCodec::make_tool_error("AnimationTree tree_root is not an AnimationNodeStateMachine.");
			}
		}

		if (op == "add_state") {
			String state_name = String(p_args.get("state_name", "")).strip_edges();
			if (state_name.is_empty()) {
				return MCPCodec::make_tool_error("add_state requires 'state_name'.");
			}
			String node_type = String(p_args.get("state_node_type", "AnimationNodeAnimation")).strip_edges();
			Variant inst = ClassDB::instantiate(StringName(node_type));
			Ref<AnimationNode> anode = inst;
			if (anode.is_null()) {
				return MCPCodec::make_tool_error(vformat("Invalid AnimationNode class: '%s'.", node_type));
			}
			if (Ref<AnimationNodeAnimation> ana = anode; ana.is_valid()) {
				String anim_name = String(p_args.get("animation", state_name));
				ana->set_animation(StringName(anim_name));
			}
			Vector2 pos(200, 100);
			if (p_args.has("position") && p_args["position"].get_type() == Variant::ARRAY) {
				Array pa = p_args["position"];
				if (pa.size() >= 2) {
					pos = Vector2((real_t)(double)pa[0], (real_t)(double)pa[1]);
				}
			}
			if (sm->has_node(StringName(state_name))) {
				sm->remove_node(StringName(state_name));
			}
			sm->add_node(StringName(state_name), anode, pos);
		} else if (op == "remove_state") {
			String state_name = String(p_args.get("state_name", "")).strip_edges();
			if (!sm->has_node(StringName(state_name))) {
				return MCPCodec::make_tool_error(vformat("State '%s' not found.", state_name));
			}
			sm->remove_node(StringName(state_name));
		} else if (op == "add_transition") {
			String from_s = String(p_args.get("from", "")).strip_edges();
			String to_s = String(p_args.get("to", "")).strip_edges();
			if (from_s.is_empty() || to_s.is_empty()) {
				return MCPCodec::make_tool_error("add_transition requires 'from' and 'to' state names.");
			}
			Ref<AnimationNodeStateMachineTransition> tr;
			tr.instantiate();
			if (p_args.has("xfade_time")) {
				tr->set_xfade_time((float)(double)p_args["xfade_time"]);
			}
			if (p_args.has("switch_mode")) {
				String smode = String(p_args["switch_mode"]).to_lower();
				if (smode == "sync") {
					tr->set_switch_mode(AnimationNodeStateMachineTransition::SWITCH_MODE_SYNC);
				} else if (smode == "at_end") {
					tr->set_switch_mode(AnimationNodeStateMachineTransition::SWITCH_MODE_AT_END);
				} else {
					tr->set_switch_mode(AnimationNodeStateMachineTransition::SWITCH_MODE_IMMEDIATE);
				}
			}
			if (p_args.has("advance_mode")) {
				String amode = String(p_args["advance_mode"]).to_lower();
				if (amode == "disabled") {
					tr->set_advance_mode(AnimationNodeStateMachineTransition::ADVANCE_MODE_DISABLED);
				} else if (amode == "auto") {
					tr->set_advance_mode(AnimationNodeStateMachineTransition::ADVANCE_MODE_AUTO);
				} else {
					tr->set_advance_mode(AnimationNodeStateMachineTransition::ADVANCE_MODE_ENABLED);
				}
			}
			if (p_args.has("advance_condition")) {
				tr->set_advance_condition(StringName(String(p_args["advance_condition"])));
			}
			if (p_args.has("advance_expression")) {
				tr->set_advance_expression(String(p_args["advance_expression"]));
			}
			sm->add_transition(StringName(from_s), StringName(to_s), tr);
		} else if (op == "remove_transition") {
			String from_s = String(p_args.get("from", "")).strip_edges();
			String to_s = String(p_args.get("to", "")).strip_edges();
			sm->remove_transition(StringName(from_s), StringName(to_s));
		}
	} else if (op == "set_parameter") {
		String param = String(p_args.get("parameter", "")).strip_edges();
		if (param.is_empty() || !p_args.has("value")) {
			return MCPCodec::make_tool_error("set_parameter requires 'parameter' and 'value'.");
		}
		if (!param.begins_with("parameters/")) {
			param = "parameters/" + param;
		}
		String serr;
		if (!MCPCodec::set_object_property_from_json(at, param, p_args["value"], &serr)) {
			return MCPCodec::make_tool_error(serr.is_empty() ? vformat("Failed to set parameter '%s'.", param) : serr);
		}
	} else if (op == "travel" || op == "start") {
		String state_name = String(p_args.get("state_name", "")).strip_edges();
		if (state_name.is_empty()) {
			return MCPCodec::make_tool_error(vformat("'%s' requires 'state_name'.", op));
		}
		Variant pb_var = at->get("parameters/playback");
		Ref<AnimationNodeStateMachinePlayback> pb = pb_var;
		if (pb.is_null()) {
			return MCPCodec::make_tool_error("AnimationTree has no active parameters/playback (ensure active=true and tree_root is AnimationNodeStateMachine).");
		}
		if (op == "travel") {
			pb->travel(StringName(state_name));
		} else {
			pb->start(StringName(state_name));
		}
	} else {
		return MCPCodec::make_tool_error(vformat("Unknown edit_animation_tree operation: '%s'.", op));
	}

	return _tool_inspect_animation_tree(p_args, p_userdata);
}

static Dictionary _serialize_particle_material(const Ref<ParticleProcessMaterial> &p_mat) {
	Dictionary m;
	m["direction"] = MCPCodec::variant_to_json(p_mat->get_direction());
	m["spread"] = p_mat->get_spread();
	m["gravity"] = MCPCodec::variant_to_json(p_mat->get_gravity());
	m["initial_velocity_min"] = p_mat->get_param_min(ParticleProcessMaterial::PARAM_INITIAL_LINEAR_VELOCITY);
	m["initial_velocity_max"] = p_mat->get_param_max(ParticleProcessMaterial::PARAM_INITIAL_LINEAR_VELOCITY);
	m["angular_velocity_min"] = p_mat->get_param_min(ParticleProcessMaterial::PARAM_ANGULAR_VELOCITY);
	m["angular_velocity_max"] = p_mat->get_param_max(ParticleProcessMaterial::PARAM_ANGULAR_VELOCITY);
	m["scale_min"] = p_mat->get_param_min(ParticleProcessMaterial::PARAM_SCALE);
	m["scale_max"] = p_mat->get_param_max(ParticleProcessMaterial::PARAM_SCALE);
	m["damping_min"] = p_mat->get_param_min(ParticleProcessMaterial::PARAM_DAMPING);
	m["damping_max"] = p_mat->get_param_max(ParticleProcessMaterial::PARAM_DAMPING);
	m["color"] = MCPCodec::variant_to_json(p_mat->get_color());
	m["emission_shape"] = (int)p_mat->get_emission_shape();
	m["has_color_ramp"] = p_mat->get_color_ramp().is_valid();
	return m;
}

// 5. inspect_particles
static Dictionary _tool_inspect_particles(const Dictionary &p_args, void *p_userdata) {
	String node_path = String(p_args.get("node_path", "")).strip_edges();
	if (node_path.is_empty()) {
		return MCPCodec::make_tool_error("Missing required 'node_path'.");
	}
	String err;
	Node *n = _resolve_edited_node(node_path, &err);
	if (!n) {
		return MCPCodec::make_tool_error(err);
	}

	Dictionary out;
	out["node_path"] = node_path;
	out["class"] = n->get_class();

	if (GPUParticles2D *g2 = Object::cast_to<GPUParticles2D>(n)) {
		out["emitting"] = g2->is_emitting();
		out["amount"] = g2->get_amount();
		out["lifetime"] = g2->get_lifetime();
		out["one_shot"] = g2->get_one_shot();
		out["explosiveness"] = g2->get_explosiveness_ratio();
		if (g2->get_texture().is_valid()) {
			out["texture"] = g2->get_texture()->get_path();
		}
		if (Ref<ParticleProcessMaterial> pm = g2->get_process_material(); pm.is_valid()) {
			out["process_material"] = _serialize_particle_material(pm);
		}
		return MCPCodec::make_tool_ok(out);
	}
	if (GPUParticles3D *g3 = Object::cast_to<GPUParticles3D>(n)) {
		out["emitting"] = g3->is_emitting();
		out["amount"] = g3->get_amount();
		out["lifetime"] = g3->get_lifetime();
		out["one_shot"] = g3->get_one_shot();
		out["explosiveness"] = g3->get_explosiveness_ratio();
		if (Ref<ParticleProcessMaterial> pm = g3->get_process_material(); pm.is_valid()) {
			out["process_material"] = _serialize_particle_material(pm);
		}
		return MCPCodec::make_tool_ok(out);
	}
	if (CPUParticles2D *c2 = Object::cast_to<CPUParticles2D>(n)) {
		out["emitting"] = c2->is_emitting();
		out["amount"] = c2->get_amount();
		out["lifetime"] = c2->get_lifetime();
		out["one_shot"] = c2->get_one_shot();
		out["explosiveness"] = c2->get_explosiveness_ratio();
		out["direction"] = MCPCodec::variant_to_json(c2->get_direction());
		out["spread"] = c2->get_spread();
		out["gravity"] = MCPCodec::variant_to_json(c2->get_gravity());
		out["color"] = MCPCodec::variant_to_json(c2->get_color());
		return MCPCodec::make_tool_ok(out);
	}
	if (CPUParticles3D *c3 = Object::cast_to<CPUParticles3D>(n)) {
		out["emitting"] = c3->is_emitting();
		out["amount"] = c3->get_amount();
		out["lifetime"] = c3->get_lifetime();
		out["one_shot"] = c3->get_one_shot();
		out["explosiveness"] = c3->get_explosiveness_ratio();
		out["direction"] = MCPCodec::variant_to_json(c3->get_direction());
		out["spread"] = c3->get_spread();
		out["gravity"] = MCPCodec::variant_to_json(c3->get_gravity());
		out["color"] = MCPCodec::variant_to_json(c3->get_color());
		return MCPCodec::make_tool_ok(out);
	}

	return MCPCodec::make_tool_error(vformat("Node '%s' is '%s', expected GPUParticles2D/3D or CPUParticles2D/3D.", node_path, n->get_class()));
}

static void _apply_particle_material_props(const Ref<ParticleProcessMaterial> &p_mat, const Dictionary &p_cfg) {
	if (p_cfg.has("direction")) {
		Variant v = MCPCodec::json_to_variant(p_cfg["direction"], Variant::VECTOR3);
		if (v.get_type() == Variant::VECTOR3) {
			p_mat->set_direction(v);
		}
	}
	if (p_cfg.has("spread")) {
		p_mat->set_spread((float)(double)p_cfg["spread"]);
	}
	if (p_cfg.has("gravity")) {
		Variant v = MCPCodec::json_to_variant(p_cfg["gravity"], Variant::VECTOR3);
		if (v.get_type() == Variant::VECTOR3) {
			p_mat->set_gravity(v);
		}
	}
	if (p_cfg.has("initial_velocity_min")) {
		p_mat->set_param_min(ParticleProcessMaterial::PARAM_INITIAL_LINEAR_VELOCITY, (float)(double)p_cfg["initial_velocity_min"]);
	}
	if (p_cfg.has("initial_velocity_max")) {
		p_mat->set_param_max(ParticleProcessMaterial::PARAM_INITIAL_LINEAR_VELOCITY, (float)(double)p_cfg["initial_velocity_max"]);
	}
	if (p_cfg.has("angular_velocity_min")) {
		p_mat->set_param_min(ParticleProcessMaterial::PARAM_ANGULAR_VELOCITY, (float)(double)p_cfg["angular_velocity_min"]);
	}
	if (p_cfg.has("angular_velocity_max")) {
		p_mat->set_param_max(ParticleProcessMaterial::PARAM_ANGULAR_VELOCITY, (float)(double)p_cfg["angular_velocity_max"]);
	}
	if (p_cfg.has("scale_min")) {
		p_mat->set_param_min(ParticleProcessMaterial::PARAM_SCALE, (float)(double)p_cfg["scale_min"]);
	}
	if (p_cfg.has("scale_max")) {
		p_mat->set_param_max(ParticleProcessMaterial::PARAM_SCALE, (float)(double)p_cfg["scale_max"]);
	}
	if (p_cfg.has("damping_min")) {
		p_mat->set_param_min(ParticleProcessMaterial::PARAM_DAMPING, (float)(double)p_cfg["damping_min"]);
	}
	if (p_cfg.has("damping_max")) {
		p_mat->set_param_max(ParticleProcessMaterial::PARAM_DAMPING, (float)(double)p_cfg["damping_max"]);
	}
	if (p_cfg.has("color")) {
		Variant v = MCPCodec::json_to_variant(p_cfg["color"], Variant::COLOR);
		if (v.get_type() == Variant::COLOR) {
			p_mat->set_color(v);
		}
	}
	if (p_cfg.has("emission_shape")) {
		String s = String(p_cfg["emission_shape"]).to_lower();
		if (s == "sphere") {
			p_mat->set_emission_shape(ParticleProcessMaterial::EMISSION_SHAPE_SPHERE);
		} else if (s == "sphere_surface") {
			p_mat->set_emission_shape(ParticleProcessMaterial::EMISSION_SHAPE_SPHERE_SURFACE);
		} else if (s == "box") {
			p_mat->set_emission_shape(ParticleProcessMaterial::EMISSION_SHAPE_BOX);
		} else if (s == "ring") {
			p_mat->set_emission_shape(ParticleProcessMaterial::EMISSION_SHAPE_RING);
		} else {
			p_mat->set_emission_shape(ParticleProcessMaterial::EMISSION_SHAPE_POINT);
		}
	}
	if (p_cfg.has("color_ramp") && p_cfg["color_ramp"].get_type() == Variant::ARRAY) {
		Array stops = p_cfg["color_ramp"];
		if (!stops.is_empty()) {
			Ref<Gradient> grad;
			grad.instantiate();
			PackedFloat32Array offsets;
			PackedColorArray colors;
			for (int i = 0; i < stops.size(); i++) {
				if (stops[i].get_type() == Variant::DICTIONARY) {
					Dictionary sd = stops[i];
					float off = (float)(double)sd.get("offset", stops.size() > 1 ? (double)i / (double)(stops.size() - 1) : 0.0);
					Variant cv = MCPCodec::json_to_variant(sd.get("color", "#ffffff"), Variant::COLOR);
					offsets.push_back(off);
					colors.push_back(cv.get_type() == Variant::COLOR ? Color(cv) : Color(1, 1, 1, 1));
				} else {
					float off = stops.size() > 1 ? (float)i / (float)(stops.size() - 1) : 0.0f;
					Variant cv = MCPCodec::json_to_variant(stops[i], Variant::COLOR);
					offsets.push_back(off);
					colors.push_back(cv.get_type() == Variant::COLOR ? Color(cv) : Color(1, 1, 1, 1));
				}
			}
			grad->set_offsets(offsets);
			grad->set_colors(colors);
			Ref<GradientTexture1D> gtex;
			gtex.instantiate();
			gtex->set_gradient(grad);
			p_mat->set_color_ramp(gtex);
		}
	}
}

// 6. configure_particles
static Dictionary _tool_configure_particles(const Dictionary &p_args, void *p_userdata) {
	String node_path = String(p_args.get("node_path", "")).strip_edges();
	if (node_path.is_empty()) {
		return MCPCodec::make_tool_error("Missing required 'node_path'.");
	}
	String err;
	Node *n = _resolve_edited_node(node_path, &err);
	if (!n) {
		return MCPCodec::make_tool_error(err);
	}

	Dictionary mat_cfg = p_args.has("process_material") && p_args["process_material"].get_type() == Variant::DICTIONARY
			? Dictionary(p_args["process_material"])
			: p_args;

	if (GPUParticles2D *g2 = Object::cast_to<GPUParticles2D>(n)) {
		if (p_args.has("amount")) {
			g2->set_amount(MAX(1, (int)p_args["amount"]));
		}
		if (p_args.has("lifetime")) {
			g2->set_lifetime(MAX(0.01, (double)p_args["lifetime"]));
		}
		if (p_args.has("one_shot")) {
			g2->set_one_shot((bool)p_args["one_shot"]);
		}
		if (p_args.has("explosiveness")) {
			g2->set_explosiveness_ratio((real_t)(double)p_args["explosiveness"]);
		}
		if (p_args.has("texture_path")) {
			Ref<Texture2D> tex = ResourceLoader::load(MCPCodec::normalize_res_path(String(p_args["texture_path"])));
			if (tex.is_valid()) {
				g2->set_texture(tex);
			}
		}
		Ref<ParticleProcessMaterial> pm = g2->get_process_material();
		if (pm.is_null()) {
			pm.instantiate();
			g2->set_process_material(pm);
		}
		_apply_particle_material_props(pm, mat_cfg);
		if (p_args.has("emitting")) {
			g2->set_emitting((bool)p_args["emitting"]);
		}
		if ((bool)p_args.get("restart", false)) {
			g2->restart();
		}
		return _tool_inspect_particles(p_args, p_userdata);
	}

	if (GPUParticles3D *g3 = Object::cast_to<GPUParticles3D>(n)) {
		if (p_args.has("amount")) {
			g3->set_amount(MAX(1, (int)p_args["amount"]));
		}
		if (p_args.has("lifetime")) {
			g3->set_lifetime(MAX(0.01, (double)p_args["lifetime"]));
		}
		if (p_args.has("one_shot")) {
			g3->set_one_shot((bool)p_args["one_shot"]);
		}
		if (p_args.has("explosiveness")) {
			g3->set_explosiveness_ratio((real_t)(double)p_args["explosiveness"]);
		}
		Ref<ParticleProcessMaterial> pm = g3->get_process_material();
		if (pm.is_null()) {
			pm.instantiate();
			g3->set_process_material(pm);
		}
		_apply_particle_material_props(pm, mat_cfg);
		if (p_args.has("emitting")) {
			g3->set_emitting((bool)p_args["emitting"]);
		}
		if ((bool)p_args.get("restart", false)) {
			g3->restart();
		}
		return _tool_inspect_particles(p_args, p_userdata);
	}

	if (CPUParticles2D *c2 = Object::cast_to<CPUParticles2D>(n)) {
		if (p_args.has("amount")) {
			c2->set_amount(MAX(1, (int)p_args["amount"]));
		}
		if (p_args.has("lifetime")) {
			c2->set_lifetime(MAX(0.01, (double)p_args["lifetime"]));
		}
		if (p_args.has("one_shot")) {
			c2->set_one_shot((bool)p_args["one_shot"]);
		}
		if (p_args.has("explosiveness")) {
			c2->set_explosiveness_ratio((real_t)(double)p_args["explosiveness"]);
		}
		if (p_args.has("direction")) {
			Variant v = MCPCodec::json_to_variant(p_args["direction"], Variant::VECTOR2);
			if (v.get_type() == Variant::VECTOR2) {
				c2->set_direction(v);
			}
		}
		if (p_args.has("spread")) {
			c2->set_spread((real_t)(double)p_args["spread"]);
		}
		if (p_args.has("gravity")) {
			Variant v = MCPCodec::json_to_variant(p_args["gravity"], Variant::VECTOR2);
			if (v.get_type() == Variant::VECTOR2) {
				c2->set_gravity(v);
			}
		}
		if (p_args.has("color")) {
			Variant v = MCPCodec::json_to_variant(p_args["color"], Variant::COLOR);
			if (v.get_type() == Variant::COLOR) {
				c2->set_color(v);
			}
		}
		if (p_args.has("emitting")) {
			c2->set_emitting((bool)p_args["emitting"]);
		}
		if ((bool)p_args.get("restart", false)) {
			c2->restart();
		}
		return _tool_inspect_particles(p_args, p_userdata);
	}

	if (CPUParticles3D *c3 = Object::cast_to<CPUParticles3D>(n)) {
		if (p_args.has("amount")) {
			c3->set_amount(MAX(1, (int)p_args["amount"]));
		}
		if (p_args.has("lifetime")) {
			c3->set_lifetime(MAX(0.01, (double)p_args["lifetime"]));
		}
		if (p_args.has("one_shot")) {
			c3->set_one_shot((bool)p_args["one_shot"]);
		}
		if (p_args.has("explosiveness")) {
			c3->set_explosiveness_ratio((real_t)(double)p_args["explosiveness"]);
		}
		if (p_args.has("direction")) {
			Variant v = MCPCodec::json_to_variant(p_args["direction"], Variant::VECTOR3);
			if (v.get_type() == Variant::VECTOR3) {
				c3->set_direction(v);
			}
		}
		if (p_args.has("spread")) {
			c3->set_spread((real_t)(double)p_args["spread"]);
		}
		if (p_args.has("gravity")) {
			Variant v = MCPCodec::json_to_variant(p_args["gravity"], Variant::VECTOR3);
			if (v.get_type() == Variant::VECTOR3) {
				c3->set_gravity(v);
			}
		}
		if (p_args.has("color")) {
			Variant v = MCPCodec::json_to_variant(p_args["color"], Variant::COLOR);
			if (v.get_type() == Variant::COLOR) {
				c3->set_color(v);
			}
		}
		if (p_args.has("emitting")) {
			c3->set_emitting((bool)p_args["emitting"]);
		}
		if ((bool)p_args.get("restart", false)) {
			c3->restart();
		}
		return _tool_inspect_particles(p_args, p_userdata);
	}

	return MCPCodec::make_tool_error(vformat("Node '%s' is '%s', expected GPUParticles2D/3D or CPUParticles2D/3D.", node_path, n->get_class()));
}

} // namespace

void MCPToolsVfxAnim::register_tools(MCPProtocol *p_protocol) {
	using namespace MCPCodec;

	// 1. inspect_sprite_frames
	{
		Dictionary props;
		props["node_path"] = schema_prop("string", "Path to an AnimatedSprite2D or AnimatedSprite3D in the edited scene.");
		props["resource_path"] = schema_prop("string", "Or path to a SpriteFrames .tres resource.");
		p_protocol->register_tool("inspect_sprite_frames", "Inspect all animations, FPS, looping, and frame textures/atlas regions in a SpriteFrames resource or AnimatedSprite2D/3D node.", schema_object(props), _tool_inspect_sprite_frames);
	}

	// 2. edit_sprite_frames
	{
		Dictionary props;
		Array ops;
		ops.push_back("add_animation");
		ops.push_back("remove_animation");
		ops.push_back("rename_animation");
		ops.push_back("set_animation_props");
		ops.push_back("add_frame");
		ops.push_back("remove_frame");
		ops.push_back("clear_frames");
		ops.push_back("slice_spritesheet");
		props["operation"] = schema_enum(ops, "SpriteFrames editing operation.");
		props["node_path"] = schema_prop("string", "AnimatedSprite2D/3D node path in the edited scene.");
		props["resource_path"] = schema_prop("string", "Or SpriteFrames .tres resource path (created if missing).");
		props["animation"] = schema_prop("string", "Animation name (default 'default').");
		props["new_name"] = schema_prop("string", "New animation name for rename_animation.");
		props["fps"] = schema_prop("number", "Frames per second.");
		props["loop"] = schema_prop("boolean", "Whether animation loops.");
		props["texture_path"] = schema_prop("string", "Texture2D res:// path for add_frame or slice_spritesheet.");
		props["region"] = schema_array("number", "Optional [x, y, w, h] AtlasTexture region for add_frame.");
		props["duration"] = schema_prop("number", "Frame duration multiplier (default 1.0).");
		props["frame_index"] = schema_prop("integer", "Frame index for remove_frame.");
		props["hframes"] = schema_prop("integer", "Spritesheet grid columns for slice_spritesheet.");
		props["vframes"] = schema_prop("integer", "Spritesheet grid rows for slice_spritesheet.");
		props["cell_width"] = schema_prop("integer", "Alternative to hframes: cell width in px.");
		props["cell_height"] = schema_prop("integer", "Alternative to vframes: cell height in px.");
		props["start_frame"] = schema_prop("integer", "First grid cell index for slice_spritesheet (default 0).");
		props["end_frame"] = schema_prop("integer", "Last grid cell index (inclusive) for slice_spritesheet.");
		props["frame_indices"] = schema_array("integer", "Explicit list of grid cell indices for slice_spritesheet.");
		props["clear_existing"] = schema_prop("boolean", "Clear existing frames before slicing (default true).");
		props["set_current"] = schema_prop("boolean", "Also set this animation as current on the AnimatedSprite node.");
		props["save_path"] = schema_prop("string", "Optional .tres path to save the SpriteFrames resource.");
		Array req;
		req.push_back("operation");
		p_protocol->register_tool("edit_sprite_frames", "Create/edit SpriteFrames animations and frames on an AnimatedSprite2D/3D or .tres resource, including automatic spritesheet grid slicing into AtlasTexture frames.", schema_object(props, req), _tool_edit_sprite_frames);
	}

	// 3. inspect_animation_tree
	{
		Dictionary props;
		props["node_path"] = schema_prop("string", "Path to an AnimationTree node in the edited scene.");
		Array req;
		req.push_back("node_path");
		p_protocol->register_tool("inspect_animation_tree", "Inspect an AnimationTree node: active state, AnimationPlayer link, StateMachine states/transitions, and all parameters/* values.", schema_object(props, req), _tool_inspect_animation_tree);
	}

	// 4. edit_animation_tree
	{
		Dictionary props;
		props["node_path"] = schema_prop("string", "Path to an AnimationTree node in the edited scene.");
		Array ops;
		ops.push_back("configure");
		ops.push_back("add_state");
		ops.push_back("remove_state");
		ops.push_back("add_transition");
		ops.push_back("remove_transition");
		ops.push_back("set_parameter");
		ops.push_back("travel");
		ops.push_back("start");
		props["operation"] = schema_enum(ops, "AnimationTree editing operation.");
		props["animation_player"] = schema_prop("string", "NodePath to AnimationPlayer (for configure).");
		props["advance_expression_base_node"] = schema_prop("string", "NodePath for advance expressions (for configure).");
		props["tree_root_type"] = schema_prop("string", "AnimationRootNode class to instantiate (e.g. 'AnimationNodeStateMachine', 'AnimationNodeBlendTree').");
		props["active"] = schema_prop("boolean", "Enable/disable AnimationTree.");
		props["state_name"] = schema_prop("string", "State name for add_state/remove_state/travel/start.");
		props["state_node_type"] = schema_prop("string", "AnimationNode class (default 'AnimationNodeAnimation').");
		props["animation"] = schema_prop("string", "Animation clip name for AnimationNodeAnimation.");
		props["position"] = schema_array("number", "[x, y] graph position for add_state.");
		props["from"] = schema_prop("string", "Source state name (e.g. 'Start', 'Idle') for transitions.");
		props["to"] = schema_prop("string", "Destination state name (e.g. 'Run', 'End') for transitions.");
		props["xfade_time"] = schema_prop("number", "Crossfade duration in seconds.");
		props["switch_mode"] = schema_prop("string", "'immediate', 'sync', or 'at_end'.");
		props["advance_mode"] = schema_prop("string", "'enabled', 'auto', or 'disabled'.");
		props["advance_condition"] = schema_prop("string", "Condition parameter name for transition.");
		props["advance_expression"] = schema_prop("string", "GDScript expression for transition.");
		props["parameter"] = schema_prop("string", "Parameter path for set_parameter (with or without 'parameters/' prefix).");
		props["value"] = schema_prop("string", "New parameter value (any JSON type: bool, number, array, string).");
		Array req;
		req.push_back("node_path");
		req.push_back("operation");
		p_protocol->register_tool("edit_animation_tree", "Configure an AnimationTree, build AnimationNodeStateMachine states and transitions, set blend/condition parameters, or trigger StateMachine travel/start.", schema_object(props, req), _tool_edit_animation_tree);
	}

	// 5. inspect_particles
	{
		Dictionary props;
		props["node_path"] = schema_prop("string", "Path to GPUParticles2D, GPUParticles3D, CPUParticles2D, or CPUParticles3D.");
		Array req;
		req.push_back("node_path");
		p_protocol->register_tool("inspect_particles", "Inspect a 2D or 3D GPU/CPU particle emitter and its ParticleProcessMaterial settings.", schema_object(props, req), _tool_inspect_particles);
	}

	// 6. configure_particles
	{
		Dictionary props;
		props["node_path"] = schema_prop("string", "Path to GPUParticles2D, GPUParticles3D, CPUParticles2D, or CPUParticles3D.");
		props["amount"] = schema_prop("integer", "Number of particles.");
		props["lifetime"] = schema_prop("number", "Particle lifetime in seconds.");
		props["one_shot"] = schema_prop("boolean", "Emit once and stop.");
		props["explosiveness"] = schema_prop("number", "Explosiveness ratio 0.0..1.0.");
		props["emitting"] = schema_prop("boolean", "Enable/disable emission.");
		props["restart"] = schema_prop("boolean", "Trigger restart() after applying settings.");
		props["texture_path"] = schema_prop("string", "Texture2D res:// path (for GPUParticles2D).");
		props["direction"] = schema_array("number", "[x, y] or [x, y, z] emission direction.");
		props["spread"] = schema_prop("number", "Spread angle in degrees (0..180).");
		props["gravity"] = schema_array("number", "[x, y] or [x, y, z] gravity vector.");
		props["initial_velocity_min"] = schema_prop("number", "Minimum initial linear velocity.");
		props["initial_velocity_max"] = schema_prop("number", "Maximum initial linear velocity.");
		props["angular_velocity_min"] = schema_prop("number", "Minimum angular velocity.");
		props["angular_velocity_max"] = schema_prop("number", "Maximum angular velocity.");
		props["scale_min"] = schema_prop("number", "Minimum particle scale.");
		props["scale_max"] = schema_prop("number", "Maximum particle scale.");
		props["damping_min"] = schema_prop("number", "Minimum damping.");
		props["damping_max"] = schema_prop("number", "Maximum damping.");
		props["color"] = schema_prop("string", "Base particle color (hex '#rrggbbaa' or array).");
		props["emission_shape"] = schema_prop("string", "'point', 'sphere', 'sphere_surface', 'box', or 'ring'.");
		props["color_ramp"] = schema_array("string", "Color gradient stops (array of hex colors or {offset, color} objects) to build a GradientTexture1D color ramp.");
		Array req;
		req.push_back("node_path");
		p_protocol->register_tool("configure_particles", "Configure a GPUParticles2D/3D or CPUParticles2D/3D node and auto-create/update its ParticleProcessMaterial (velocity, spread, gravity, scale, color, color ramp, emission shape).", schema_object(props, req), _tool_configure_particles);
	}
}
