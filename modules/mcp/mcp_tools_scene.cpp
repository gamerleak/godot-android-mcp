/**************************************************************************/
/*  mcp_tools_scene.cpp                                                   */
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

#include "mcp_tools_scene.h"

#include "mcp_protocol.h"
#include "mcp_variant_codec.h"

#include "core/io/json.h"
#include "core/io/resource_loader.h"
#include "core/object/class_db.h"
#include "core/object/script_language.h"
#include "editor/editor_data.h"
#include "editor/editor_interface.h"
#include "editor/editor_node.h"
#include "editor/editor_undo_redo_manager.h"
#include "editor/file_system/editor_file_system.h"
#include "editor/scene/editor_scene_tabs.h"
#include "scene/animation/animation_player.h"
#include "scene/main/node.h"
#include "scene/resources/animation.h"
#include "scene/resources/animation_library.h"
#include "scene/resources/packed_scene.h"

namespace MCPToolsScene {

static Node *_resolve_node(const String &p_path, Node **r_root, String *r_error) {
	EditorInterface *ei = EditorInterface::get_singleton();
	if (!ei) {
		if (r_error) {
			*r_error = "EditorInterface is not available.";
		}
		return nullptr;
	}
	Node *root = ei->get_edited_scene_root();
	if (r_root) {
		*r_root = root;
	}
	if (!root) {
		if (r_error) {
			*r_error = "No scene is currently open in the editor.";
		}
		return nullptr;
	}
	String clean = p_path.strip_edges();
	if (clean.is_empty() || clean == "." || clean == "/" || clean == String(root->get_name())) {
		return root;
	}
	if (clean.begins_with("/")) {
		clean = clean.substr(1);
	}
	if (clean.begins_with(String(root->get_name()) + "/")) {
		clean = clean.substr(String(root->get_name()).length() + 1);
	}
	Node *found = root->get_node_or_null(NodePath(clean));
	if (!found && r_error) {
		*r_error = vformat("Node '%s' not found in scene '%s'.", p_path, String(root->get_name()));
	}
	return found;
}

static String _node_rel_path(Node *p_root, Node *p_node) {
	if (!p_root || !p_node || p_root == p_node) {
		return ".";
	}
	return String(p_root->get_path_to(p_node));
}

static void _set_owner_recursive(Node *p_node, Node *p_owner) {
	if (!p_node) {
		return;
	}
	p_node->set_owner(p_owner);
	// Don't recurse inside instantiated sub-scenes that already own their internals.
	if (!p_node->get_scene_file_path().is_empty()) {
		return;
	}
	for (int i = 0; i < p_node->get_child_count(); i++) {
		_set_owner_recursive(p_node->get_child(i), p_owner);
	}
}

static Dictionary _serialize_node_tree(Node *p_node, Node *p_root, int p_depth, int p_max_depth, bool p_include_props, bool p_include_groups, bool p_include_internal) {
	Dictionary d;
	d["name"] = String(p_node->get_name());
	d["type"] = p_node->get_class();
	d["path"] = _node_rel_path(p_root, p_node);

	if (!p_node->get_scene_file_path().is_empty() && p_node != p_root) {
		d["scene_file_path"] = p_node->get_scene_file_path();
	}

	Ref<Script> scr = p_node->get_script();
	if (scr.is_valid() && !scr->get_path().is_empty()) {
		d["script"] = scr->get_path();
	}

	if (p_include_groups) {
		List<Node::GroupInfo> groups;
		p_node->get_groups(&groups);
		Array g_arr;
		for (const Node::GroupInfo &gi : groups) {
			if (gi.persistent) {
				g_arr.push_back(String(gi.name));
			}
		}
		if (!g_arr.is_empty()) {
			d["groups"] = g_arr;
		}
	}

	if (p_include_props) {
		static const char *SUMMARY_PROPS[] = {
			"position", "rotation", "rotation_degrees", "scale", "visible",
			"size", "text", "modulate", "z_index", "collision_layer", "collision_mask",
			nullptr
		};
		Dictionary props;
		for (int i = 0; SUMMARY_PROPS[i] != nullptr; i++) {
			bool valid = false;
			Variant v = p_node->get(SUMMARY_PROPS[i], &valid);
			if (valid) {
				props[SUMMARY_PROPS[i]] = MCPCodec::variant_to_json(v);
			}
		}
		if (!props.is_empty()) {
			d["properties"] = props;
		}
	}

	int child_count = p_node->get_child_count(p_include_internal);
	if (child_count > 0) {
		if (p_max_depth < 0 || p_depth < p_max_depth) {
			Array children;
			for (int i = 0; i < child_count; i++) {
				Node *ch = p_node->get_child(i, p_include_internal);
				if (ch) {
					children.push_back(_serialize_node_tree(ch, p_root, p_depth + 1, p_max_depth, p_include_props, p_include_groups, p_include_internal));
				}
			}
			d["children"] = children;
		} else {
			d["child_count"] = child_count;
		}
	}

	return d;
}

static Dictionary _tool_get_scene_tree(const Dictionary &p_args, void *p_userdata) {
	Node *root = nullptr;
	String err;
	Node *start = _resolve_node(p_args.get("root_path", "."), &root, &err);
	if (!start) {
		return MCPCodec::make_tool_error(err);
	}

	int max_depth = p_args.has("max_depth") ? (int)p_args["max_depth"] : -1;
	bool include_props = p_args.get("include_properties", false);
	bool include_groups = p_args.get("include_groups", true);
	bool include_internal = p_args.get("include_internal", false);

	Dictionary out;
	out["scene_file_path"] = root->get_scene_file_path();
	out["tree"] = _serialize_node_tree(start, root, 0, max_depth, include_props, include_groups, include_internal);
	return MCPCodec::make_tool_ok(out);
}

static Dictionary _tool_get_node_properties(const Dictionary &p_args, void *p_userdata) {
	Node *root = nullptr;
	String err;
	Node *node = _resolve_node(p_args.get("node_path", "."), &root, &err);
	if (!node) {
		return MCPCodec::make_tool_error(err);
	}

	String filter = String(p_args.get("filter", "")).to_lower();
	bool only_modified = p_args.get("only_modified", false);

	Dictionary props_out;
	if (p_args.has("properties") && p_args["properties"].get_type() == Variant::ARRAY) {
		Array wanted = p_args["properties"];
		for (int i = 0; i < wanted.size(); i++) {
			String pname = wanted[i];
			bool valid = false;
			Variant v = node->get(pname, &valid);
			if (!valid && pname.contains(":")) {
				v = node->get_indexed(NodePath(":" + pname).get_subnames(), &valid);
			}
			if (valid) {
				props_out[pname] = MCPCodec::variant_to_json(v);
			}
		}
	} else {
		List<PropertyInfo> plist;
		node->get_property_list(&plist);
		for (const PropertyInfo &pi : plist) {
			if (pi.usage & (PROPERTY_USAGE_GROUP | PROPERTY_USAGE_CATEGORY | PROPERTY_USAGE_SUBGROUP)) {
				continue;
			}
			if (!(pi.usage & PROPERTY_USAGE_EDITOR) && !(pi.usage & PROPERTY_USAGE_STORAGE)) {
				continue;
			}
			if (!filter.is_empty() && !pi.name.to_lower().contains(filter)) {
				continue;
			}
			Variant v = node->get(pi.name);
			if (only_modified) {
				bool has_def = false;
				Variant def_v = ClassDB::class_get_default_property_value(node->get_class_name(), pi.name, &has_def);
				if (has_def && v == def_v) {
					continue;
				}
			}
			props_out[pi.name] = MCPCodec::variant_to_json(v);
		}
	}

	// Groups.
	Array groups;
	List<Node::GroupInfo> glist;
	node->get_groups(&glist);
	for (const Node::GroupInfo &gi : glist) {
		if (gi.persistent) {
			groups.push_back(String(gi.name));
		}
	}

	// Signals connected from this node.
	Array connections;
	List<MethodInfo> sigs;
	node->get_signal_list(&sigs);
	for (const MethodInfo &si : sigs) {
		List<Object::Connection> conns;
		node->get_signal_connection_list(si.name, &conns);
		for (const Object::Connection &c : conns) {
			if (!(c.flags & Object::CONNECT_PERSIST)) {
				continue;
			}
			Dictionary cd;
			cd["signal"] = String(si.name);
			Node *target = Object::cast_to<Node>(c.callable.get_object());
			cd["target_path"] = target ? _node_rel_path(root, target) : String();
			cd["method"] = String(c.callable.get_method());
			cd["flags"] = (int)c.flags;
			connections.push_back(cd);
		}
	}

	Dictionary out;
	out["name"] = String(node->get_name());
	out["type"] = node->get_class();
	out["path"] = _node_rel_path(root, node);
	Ref<Script> scr = node->get_script();
	out["script"] = scr.is_valid() ? scr->get_path() : String();
	out["groups"] = groups;
	out["connections"] = connections;
	out["properties"] = props_out;
	return MCPCodec::make_tool_ok(out);
}

static Dictionary _tool_add_node(const Dictionary &p_args, void *p_userdata) {
	EditorInterface *ei = EditorInterface::get_singleton();
	if (!ei) {
		return MCPCodec::make_tool_error("EditorInterface not available.");
	}

	String type = p_args.get("type", "");
	if (type.is_empty()) {
		return MCPCodec::make_tool_error("Parameter 'type' is required.");
	}
	if (!ClassDB::class_exists(type) || !ClassDB::is_parent_class(type, "Node") || !ClassDB::can_instantiate(type)) {
		return MCPCodec::make_tool_error(vformat("'%s' is not an instantiable Node class.", type));
	}

	Node *new_node = Object::cast_to<Node>(ClassDB::instantiate(type));
	if (!new_node) {
		return MCPCodec::make_tool_error(vformat("Failed to instantiate node of type '%s'.", type));
	}

	String name = p_args.get("name", "");
	if (!name.is_empty()) {
		new_node->set_name(name);
	}

	// Apply optional script before properties so @export vars can be set immediately!
	String script_path = p_args.get("script_path", "");
	if (!script_path.is_empty()) {
		script_path = MCPCodec::normalize_res_path(script_path);
		Ref<Resource> res = ResourceLoader::load(script_path);
		if (res.is_valid()) {
			new_node->set_script(res);
		}
	}

	Node *root = ei->get_edited_scene_root();
	if (!root) {
		// No root node yet: set as root of current scene.
		ei->add_root_node(new_node);
		root = new_node;
	} else {
		String err;
		Node *parent = _resolve_node(p_args.get("parent_path", "."), &root, &err);
		if (!parent) {
			memdelete(new_node);
			return MCPCodec::make_tool_error(err);
		}

		EditorUndoRedoManager *ur = ei->get_editor_undo_redo();
		if (ur) {
			ur->create_action(vformat("MCP: Add %s", type));
			ur->add_do_method(parent, "add_child", new_node, true);
			ur->add_do_method(new_node, "set_owner", root);
			ur->add_do_reference(new_node);
			ur->add_undo_method(parent, "remove_child", new_node);
			ur->commit_action();
		} else {
			parent->add_child(new_node, true);
			new_node->set_owner(root);
		}
	}

	// Apply properties after adding to tree.
	Array prop_errors;
	if (p_args.has("properties") && p_args["properties"].get_type() == Variant::DICTIONARY) {
		Dictionary props = p_args["properties"];
		Array keys = props.keys();
		for (int i = 0; i < keys.size(); i++) {
			String k = keys[i];
			String perr;
			if (!MCPCodec::set_object_property_from_json(new_node, k, props[k], &perr)) {
				prop_errors.push_back(perr);
			}
		}
	}

	if (p_args.get("select", true) && ei->get_selection()) {
		ei->get_selection()->clear();
		ei->get_selection()->add_node(new_node);
		ei->inspect_object(new_node);
	}

	Dictionary out;
	out["name"] = String(new_node->get_name());
	out["type"] = new_node->get_class();
	out["path"] = _node_rel_path(root, new_node);
	if (!prop_errors.is_empty()) {
		out["property_warnings"] = prop_errors;
	}
	return MCPCodec::make_tool_ok(out);
}

static Dictionary _tool_instantiate_scene(const Dictionary &p_args, void *p_userdata) {
	EditorInterface *ei = EditorInterface::get_singleton();
	Node *root = nullptr;
	String err;
	Node *parent = _resolve_node(p_args.get("parent_path", "."), &root, &err);
	if (!parent) {
		return MCPCodec::make_tool_error(err);
	}

	String scene_path = MCPCodec::normalize_res_path(String(p_args.get("scene_path", "")));
	if (scene_path == "res://") {
		return MCPCodec::make_tool_error("Parameter 'scene_path' is required.");
	}

	Ref<PackedScene> packed = ResourceLoader::load(scene_path, "PackedScene");
	if (packed.is_null()) {
		return MCPCodec::make_tool_error(vformat("Failed to load PackedScene at '%s'.", scene_path));
	}

	Node *instance = packed->instantiate(PackedScene::GEN_EDIT_STATE_INSTANCE);
	if (!instance) {
		return MCPCodec::make_tool_error(vformat("Failed to instantiate scene '%s'.", scene_path));
	}

	String name = p_args.get("name", "");
	if (!name.is_empty()) {
		instance->set_name(name);
	}

	EditorUndoRedoManager *ur = ei->get_editor_undo_redo();
	if (ur) {
		ur->create_action(vformat("MCP: Instantiate %s", scene_path.get_file()));
		ur->add_do_method(parent, "add_child", instance, true);
		ur->add_do_method(instance, "set_owner", root);
		ur->add_do_reference(instance);
		ur->add_undo_method(parent, "remove_child", instance);
		ur->commit_action();
	} else {
		parent->add_child(instance, true);
		instance->set_owner(root);
	}

	Array prop_errors;
	if (p_args.has("properties") && p_args["properties"].get_type() == Variant::DICTIONARY) {
		Dictionary props = p_args["properties"];
		Array keys = props.keys();
		for (int i = 0; i < keys.size(); i++) {
			String k = keys[i];
			String perr;
			if (!MCPCodec::set_object_property_from_json(instance, k, props[k], &perr)) {
				prop_errors.push_back(perr);
			}
		}
	}

	Dictionary out;
	out["name"] = String(instance->get_name());
	out["type"] = instance->get_class();
	out["path"] = _node_rel_path(root, instance);
	out["scene_file_path"] = scene_path;
	if (!prop_errors.is_empty()) {
		out["property_warnings"] = prop_errors;
	}
	return MCPCodec::make_tool_ok(out);
}

static Dictionary _tool_delete_node(const Dictionary &p_args, void *p_userdata) {
	Node *root = nullptr;
	String err;
	Node *node = _resolve_node(p_args.get("node_path", ""), &root, &err);
	if (!node) {
		return MCPCodec::make_tool_error(err);
	}
	if (node == root) {
		return MCPCodec::make_tool_error("Cannot delete the scene root node. Use close_scene or create_scene instead.");
	}
	Node *parent = node->get_parent();
	if (!parent) {
		return MCPCodec::make_tool_error("Target node has no parent.");
	}

	String deleted_path = _node_rel_path(root, node);
	EditorInterface *ei = EditorInterface::get_singleton();
	EditorUndoRedoManager *ur = ei ? ei->get_editor_undo_redo() : nullptr;

	if (ei && ei->get_selection()) {
		ei->get_selection()->remove_node(node);
	}

	if (ur) {
		ur->create_action(vformat("MCP: Delete %s", String(node->get_name())));
		ur->add_do_method(parent, "remove_child", node);
		ur->add_undo_method(parent, "add_child", node);
		ur->add_undo_method(node, "set_owner", root);
		ur->add_undo_reference(node);
		ur->commit_action();
	} else {
		parent->remove_child(node);
		memdelete(node);
	}

	Dictionary out;
	out["deleted"] = deleted_path;
	return MCPCodec::make_tool_ok(out);
}

static Dictionary _tool_duplicate_node(const Dictionary &p_args, void *p_userdata) {
	Node *root = nullptr;
	String err;
	Node *node = _resolve_node(p_args.get("node_path", ""), &root, &err);
	if (!node) {
		return MCPCodec::make_tool_error(err);
	}
	if (node == root) {
		return MCPCodec::make_tool_error("Cannot duplicate the scene root node into itself.");
	}

	Node *target_parent = node->get_parent();
	if (p_args.has("parent_path") && !String(p_args["parent_path"]).is_empty()) {
		target_parent = _resolve_node(p_args["parent_path"], &root, &err);
		if (!target_parent) {
			return MCPCodec::make_tool_error(err);
		}
	}

	Node *dup = node->duplicate(Node::DUPLICATE_SIGNALS | Node::DUPLICATE_GROUPS | Node::DUPLICATE_SCRIPTS | Node::DUPLICATE_USE_INSTANTIATION);
	if (!dup) {
		return MCPCodec::make_tool_error("Failed to duplicate node.");
	}

	String new_name = p_args.get("new_name", "");
	if (!new_name.is_empty()) {
		dup->set_name(new_name);
	}

	EditorInterface *ei = EditorInterface::get_singleton();
	EditorUndoRedoManager *ur = ei ? ei->get_editor_undo_redo() : nullptr;
	if (ur) {
		ur->create_action(vformat("MCP: Duplicate %s", String(node->get_name())));
		ur->add_do_method(target_parent, "add_child", dup, true);
		ur->add_do_reference(dup);
		ur->add_undo_method(target_parent, "remove_child", dup);
		ur->commit_action();
	} else {
		target_parent->add_child(dup, true);
	}
	_set_owner_recursive(dup, root);

	Dictionary out;
	out["name"] = String(dup->get_name());
	out["type"] = dup->get_class();
	out["path"] = _node_rel_path(root, dup);
	return MCPCodec::make_tool_ok(out);
}

static Dictionary _tool_reparent_node(const Dictionary &p_args, void *p_userdata) {
	Node *root = nullptr;
	String err;
	Node *node = _resolve_node(p_args.get("node_path", ""), &root, &err);
	if (!node) {
		return MCPCodec::make_tool_error(err);
	}
	if (node == root) {
		return MCPCodec::make_tool_error("Cannot reparent the scene root node.");
	}
	Node *new_parent = _resolve_node(p_args.get("new_parent_path", "."), &root, &err);
	if (!new_parent) {
		return MCPCodec::make_tool_error(err);
	}
	if (new_parent == node || node->is_ancestor_of(new_parent)) {
		return MCPCodec::make_tool_error("Cannot reparent a node onto itself or its own descendant.");
	}

	bool keep_global = p_args.get("keep_global_transform", true);
	node->reparent(new_parent, keep_global);
	_set_owner_recursive(node, root);

	if (p_args.has("index")) {
		int idx = (int)p_args["index"];
		new_parent->move_child(node, CLAMP(idx, 0, new_parent->get_child_count() - 1));
	}

	Dictionary out;
	out["name"] = String(node->get_name());
	out["new_path"] = _node_rel_path(root, node);
	return MCPCodec::make_tool_ok(out);
}

static Dictionary _tool_rename_node(const Dictionary &p_args, void *p_userdata) {
	Node *root = nullptr;
	String err;
	Node *node = _resolve_node(p_args.get("node_path", ""), &root, &err);
	if (!node) {
		return MCPCodec::make_tool_error(err);
	}
	String new_name = p_args.get("new_name", "");
	if (new_name.strip_edges().is_empty()) {
		return MCPCodec::make_tool_error("Parameter 'new_name' is required.");
	}

	String old_name = String(node->get_name());
	EditorInterface *ei = EditorInterface::get_singleton();
	EditorUndoRedoManager *ur = ei ? ei->get_editor_undo_redo() : nullptr;
	if (ur) {
		ur->create_action(vformat("MCP: Rename %s to %s", old_name, new_name));
		ur->add_do_property(node, "name", new_name);
		ur->add_undo_property(node, "name", old_name);
		ur->commit_action();
	} else {
		node->set_name(new_name);
	}

	Dictionary out;
	out["old_name"] = old_name;
	out["new_name"] = String(node->get_name());
	out["path"] = _node_rel_path(root, node);
	return MCPCodec::make_tool_ok(out);
}

static Dictionary _tool_set_node_properties(const Dictionary &p_args, void *p_userdata) {
	Node *root = nullptr;
	String err;
	Node *node = _resolve_node(p_args.get("node_path", "."), &root, &err);
	if (!node) {
		return MCPCodec::make_tool_error(err);
	}
	if (!p_args.has("properties") || p_args["properties"].get_type() != Variant::DICTIONARY) {
		return MCPCodec::make_tool_error("Parameter 'properties' (JSON object) is required.");
	}

	Dictionary props = p_args["properties"];
	Array keys = props.keys();
	Dictionary applied;
	Array errors;

	EditorInterface *ei = EditorInterface::get_singleton();
	EditorUndoRedoManager *ur = ei ? ei->get_editor_undo_redo() : nullptr;
	bool began_ur = false;

	for (int i = 0; i < keys.size(); i++) {
		String pname = keys[i];
		Variant jval = props[pname];

		if (pname.contains(":") || !ur) {
			String perr;
			if (MCPCodec::set_object_property_from_json(node, pname, jval, &perr)) {
				bool valid = false;
				Variant updated = pname.contains(":") ? node->get_indexed(NodePath(":" + pname).get_subnames(), &valid) : node->get(pname, &valid);
				applied[pname] = MCPCodec::variant_to_json(updated);
			} else {
				errors.push_back(perr);
			}
		} else {
			Variant old_val = node->get(pname);
			String perr;
			if (MCPCodec::set_object_property_from_json(node, pname, jval, &perr)) {
				Variant new_val = node->get(pname);
				if (!began_ur) {
					ur->create_action(vformat("MCP: Edit %s", String(node->get_name())));
					began_ur = true;
				}
				ur->add_do_property(node, pname, new_val);
				ur->add_undo_property(node, pname, old_val);
				applied[pname] = MCPCodec::variant_to_json(new_val);
			} else {
				errors.push_back(perr);
			}
		}
	}

	if (began_ur && ur) {
		ur->commit_action(false); // Already applied; records undo/redo and marks scene modified.
	}
	if (ei) {
		ei->mark_scene_as_unsaved();
		ei->inspect_object(node);
	}

	Dictionary out;
	out["path"] = _node_rel_path(root, node);
	out["applied"] = applied;
	if (!errors.is_empty()) {
		out["errors"] = errors;
	}
	return MCPCodec::make_tool_ok(out);
}

static Dictionary _tool_select_nodes(const Dictionary &p_args, void *p_userdata) {
	EditorInterface *ei = EditorInterface::get_singleton();
	if (!ei || !ei->get_selection()) {
		return MCPCodec::make_tool_error("EditorSelection not available.");
	}
	EditorSelection *sel = ei->get_selection();
	if (!p_args.get("add", false)) {
		sel->clear();
	}

	Array selected_paths;
	Array errors;
	Node *first_node = nullptr;
	Node *root = nullptr;

	Array paths = p_args.get("node_paths", Array());
	if (paths.is_empty() && p_args.has("node_path")) {
		paths.push_back(p_args["node_path"]);
	}

	for (int i = 0; i < paths.size(); i++) {
		String err;
		Node *n = _resolve_node(paths[i], &root, &err);
		if (n) {
			sel->add_node(n);
			selected_paths.push_back(_node_rel_path(root, n));
			if (!first_node) {
				first_node = n;
			}
		} else {
			errors.push_back(err);
		}
	}

	if (first_node && p_args.get("inspect", true)) {
		ei->inspect_object(first_node);
	}

	Dictionary out;
	out["selected"] = selected_paths;
	if (!errors.is_empty()) {
		out["errors"] = errors;
	}
	return MCPCodec::make_tool_ok(out);
}

static Dictionary _tool_manage_node_groups(const Dictionary &p_args, void *p_userdata) {
	Node *root = nullptr;
	String err;
	Node *node = _resolve_node(p_args.get("node_path", "."), &root, &err);
	if (!node) {
		return MCPCodec::make_tool_error(err);
	}

	String action = String(p_args.get("action", "list")).to_lower();
	String group = p_args.get("group", "");

	if (action == "add") {
		if (group.is_empty()) {
			return MCPCodec::make_tool_error("Parameter 'group' is required for action='add'.");
		}
		node->add_to_group(group, true);
		if (EditorInterface::get_singleton()) {
			EditorInterface::get_singleton()->mark_scene_as_unsaved();
		}
	} else if (action == "remove") {
		if (group.is_empty()) {
			return MCPCodec::make_tool_error("Parameter 'group' is required for action='remove'.");
		}
		node->remove_from_group(group);
		if (EditorInterface::get_singleton()) {
			EditorInterface::get_singleton()->mark_scene_as_unsaved();
		}
	} else if (action != "list") {
		return MCPCodec::make_tool_error("Invalid action. Use 'list', 'add', or 'remove'.");
	}

	Array groups;
	List<Node::GroupInfo> glist;
	node->get_groups(&glist);
	for (const Node::GroupInfo &gi : glist) {
		if (gi.persistent) {
			groups.push_back(String(gi.name));
		}
	}

	Dictionary out;
	out["path"] = _node_rel_path(root, node);
	out["groups"] = groups;
	return MCPCodec::make_tool_ok(out);
}

static Dictionary _tool_manage_signals(const Dictionary &p_args, void *p_userdata) {
	Node *root = nullptr;
	String err;
	Node *src = _resolve_node(p_args.get("source_path", "."), &root, &err);
	if (!src) {
		return MCPCodec::make_tool_error(err);
	}

	String action = String(p_args.get("action", "list")).to_lower();

	if (action == "list") {
		Array sigs_out;
		List<MethodInfo> sigs;
		src->get_signal_list(&sigs);
		for (const MethodInfo &si : sigs) {
			Dictionary sd;
			sd["name"] = String(si.name);
			Array conns_out;
			List<Object::Connection> conns;
			src->get_signal_connection_list(si.name, &conns);
			for (const Object::Connection &c : conns) {
				if (!(c.flags & Object::CONNECT_PERSIST)) {
					continue;
				}
				Dictionary cd;
				Node *tgt = Object::cast_to<Node>(c.callable.get_object());
				cd["target_path"] = tgt ? _node_rel_path(root, tgt) : String();
				cd["method"] = String(c.callable.get_method());
				conns_out.push_back(cd);
			}
			if (!conns_out.is_empty() || p_args.get("include_unconnected", false)) {
				sd["connections"] = conns_out;
				sigs_out.push_back(sd);
			}
		}
		Dictionary out;
		out["source_path"] = _node_rel_path(root, src);
		out["signals"] = sigs_out;
		return MCPCodec::make_tool_ok(out);
	}

	String sig_name = p_args.get("signal_name", "");
	String method_name = p_args.get("method_name", "");
	Node *tgt = _resolve_node(p_args.get("target_path", "."), &root, &err);
	if (!tgt) {
		return MCPCodec::make_tool_error(err);
	}
	if (sig_name.is_empty() || method_name.is_empty()) {
		return MCPCodec::make_tool_error("'signal_name' and 'method_name' are required.");
	}
	if (!src->has_signal(sig_name)) {
		return MCPCodec::make_tool_error(vformat("Node '%s' has no signal '%s'.", _node_rel_path(root, src), sig_name));
	}

	Callable cb(tgt, method_name);
	if (action == "connect") {
		uint32_t flags = Object::CONNECT_PERSIST;
		if (p_args.get("deferred", false)) {
			flags |= Object::CONNECT_DEFERRED;
		}
		if (p_args.get("one_shot", false)) {
			flags |= Object::CONNECT_ONE_SHOT;
		}
		Error cerr = src->connect(sig_name, cb, flags);
		if (cerr != OK) {
			return MCPCodec::make_tool_error(vformat("Failed to connect signal '%s' (err=%d).", sig_name, (int)cerr));
		}
	} else if (action == "disconnect") {
		if (!src->is_connected(sig_name, cb)) {
			return MCPCodec::make_tool_error("Signal connection does not exist.");
		}
		src->disconnect(sig_name, cb);
	} else {
		return MCPCodec::make_tool_error("Invalid action. Use 'list', 'connect', or 'disconnect'.");
	}

	if (EditorInterface::get_singleton()) {
		EditorInterface::get_singleton()->mark_scene_as_unsaved();
	}

	Dictionary out;
	out["action"] = action;
	out["source_path"] = _node_rel_path(root, src);
	out["signal_name"] = sig_name;
	out["target_path"] = _node_rel_path(root, tgt);
	out["method_name"] = method_name;
	return MCPCodec::make_tool_ok(out);
}

static Dictionary _tool_call_node_method(const Dictionary &p_args, void *p_userdata) {
	Node *root = nullptr;
	String err;
	Node *node = _resolve_node(p_args.get("node_path", "."), &root, &err);
	if (!node) {
		return MCPCodec::make_tool_error(err);
	}
	String method = p_args.get("method", "");
	if (method.is_empty()) {
		return MCPCodec::make_tool_error("Parameter 'method' is required.");
	}
	if (!node->has_method(method)) {
		return MCPCodec::make_tool_error(vformat("Node '%s' (%s) does not have method '%s'.", _node_rel_path(root, node), node->get_class(), method));
	}

	Array raw_args = p_args.get("args", Array());
	Vector<Variant> converted;
	Vector<const Variant *> ptrs;
	converted.resize(raw_args.size());
	ptrs.resize(raw_args.size());
	for (int i = 0; i < raw_args.size(); i++) {
		converted.write[i] = MCPCodec::json_to_variant(raw_args[i]);
		ptrs.write[i] = &converted[i];
	}

	Callable::CallError ce;
	Variant ret = node->callp(method, ptrs.is_empty() ? nullptr : ptrs.ptrw(), ptrs.size(), ce);
	if (ce.error != Callable::CallError::CALL_OK) {
		return MCPCodec::make_tool_error(vformat("Method call '%s' failed with CallError=%d.", method, (int)ce.error));
	}

	Dictionary out;
	out["node_path"] = _node_rel_path(root, node);
	out["method"] = method;
	out["return_value"] = MCPCodec::variant_to_json(ret);
	return MCPCodec::make_tool_ok(out);
}

static Dictionary _tool_create_scene(const Dictionary &p_args, void *p_userdata) {
	EditorInterface *ei = EditorInterface::get_singleton();
	EditorNode *en = EditorNode::get_singleton();
	if (!ei || !en) {
		return MCPCodec::make_tool_error("Editor not available.");
	}

	String root_type = p_args.get("root_type", "Node2D");
	if (!ClassDB::class_exists(root_type) || !ClassDB::is_parent_class(root_type, "Node") || !ClassDB::can_instantiate(root_type)) {
		return MCPCodec::make_tool_error(vformat("'%s' is not an instantiable Node class.", root_type));
	}

	Node *root = Object::cast_to<Node>(ClassDB::instantiate(root_type));
	if (!root) {
		return MCPCodec::make_tool_error("Failed to instantiate root node.");
	}
	String root_name = p_args.get("root_name", "");
	if (!root_name.is_empty()) {
		root->set_name(root_name);
	}

	en->new_scene();
	ei->add_root_node(root);

	String save_path = p_args.get("save_path", "");
	if (!save_path.is_empty()) {
		save_path = MCPCodec::normalize_res_path(save_path);
		ei->save_scene_as(save_path);
		if (EditorFileSystem::get_singleton()) {
			EditorFileSystem::get_singleton()->scan();
		}
	}

	Dictionary out;
	out["root_name"] = String(root->get_name());
	out["root_type"] = root->get_class();
	out["scene_file_path"] = root->get_scene_file_path();
	return MCPCodec::make_tool_ok(out);
}

static Dictionary _tool_open_scene(const Dictionary &p_args, void *p_userdata) {
	EditorInterface *ei = EditorInterface::get_singleton();
	if (!ei) {
		return MCPCodec::make_tool_error("EditorInterface not available.");
	}
	String path = MCPCodec::normalize_res_path(String(p_args.get("path", "")));
	if (path == "res://") {
		return MCPCodec::make_tool_error("Parameter 'path' is required.");
	}
	if (!ResourceLoader::exists(path)) {
		return MCPCodec::make_tool_error(vformat("Scene file '%s' does not exist.", path));
	}
	if (p_args.get("reload", false)) {
		ei->reload_scene_from_path(path);
	} else {
		ei->open_scene_from_path(path);
	}
	Dictionary out;
	out["opened"] = path;
	Node *root = ei->get_edited_scene_root();
	if (root) {
		out["root_name"] = String(root->get_name());
		out["root_type"] = root->get_class();
	}
	return MCPCodec::make_tool_ok(out);
}

static Dictionary _tool_save_scene(const Dictionary &p_args, void *p_userdata) {
	EditorInterface *ei = EditorInterface::get_singleton();
	if (!ei) {
		return MCPCodec::make_tool_error("EditorInterface not available.");
	}

	if (p_args.get("save_all", false)) {
		ei->save_all_scenes();
		Dictionary out;
		out["saved_all"] = true;
		return MCPCodec::make_tool_ok(out);
	}

	String path = p_args.get("path", "");
	if (!path.is_empty()) {
		path = MCPCodec::normalize_res_path(path);
		ei->save_scene_as(path);
		Dictionary out;
		out["saved_as"] = path;
		return MCPCodec::make_tool_ok(out);
	}

	Error err = ei->save_scene();
	if (err != OK) {
		return MCPCodec::make_tool_error(vformat("Failed to save scene (err=%d). If the scene has never been saved, pass 'path'.", (int)err));
	}
	Node *root = ei->get_edited_scene_root();
	Dictionary out;
	out["saved"] = root ? root->get_scene_file_path() : String();
	return MCPCodec::make_tool_ok(out);
}

static Dictionary _tool_close_scene(const Dictionary &p_args, void *p_userdata) {
	EditorInterface *ei = EditorInterface::get_singleton();
	if (!ei) {
		return MCPCodec::make_tool_error("EditorInterface not available.");
	}
	Error err = ei->close_scene();
	if (err != OK) {
		return MCPCodec::make_tool_error(vformat("Failed to close scene (err=%d).", (int)err));
	}
	Dictionary out;
	out["closed"] = true;
	return MCPCodec::make_tool_ok(out);
}

static Dictionary _tool_switch_scene_tab(const Dictionary &p_args, void *p_userdata) {
	EditorInterface *ei = EditorInterface::get_singleton();
	EditorSceneTabs *tabs = EditorSceneTabs::get_singleton();
	if (!ei || !tabs) {
		return MCPCodec::make_tool_error("EditorSceneTabs not available.");
	}

	PackedStringArray open = ei->get_open_scenes();
	int target_idx = -1;

	if (p_args.has("index")) {
		target_idx = (int)p_args["index"];
	} else if (p_args.has("scene_path")) {
		String wanted = MCPCodec::normalize_res_path(String(p_args["scene_path"]));
		for (int i = 0; i < open.size(); i++) {
			if (open[i] == wanted) {
				target_idx = i;
				break;
			}
		}
	}

	if (target_idx < 0 || target_idx >= open.size()) {
		return MCPCodec::make_tool_error(vformat("Invalid scene tab index or path (open scenes count: %d).", open.size()));
	}

	tabs->set_current_tab(target_idx);
	Dictionary out;
	out["current_tab"] = target_idx;
	out["scene_path"] = open[target_idx];
	return MCPCodec::make_tool_ok(out);
}

static Animation::TrackType _parse_track_type(const String &p_str) {
	String s = p_str.to_lower();
	if (s == "position_3d" || s == "position") {
		return Animation::TYPE_POSITION_3D;
	}
	if (s == "rotation_3d" || s == "rotation") {
		return Animation::TYPE_ROTATION_3D;
	}
	if (s == "scale_3d" || s == "scale") {
		return Animation::TYPE_SCALE_3D;
	}
	if (s == "blend_shape") {
		return Animation::TYPE_BLEND_SHAPE;
	}
	if (s == "method") {
		return Animation::TYPE_METHOD;
	}
	if (s == "bezier") {
		return Animation::TYPE_BEZIER;
	}
	if (s == "audio") {
		return Animation::TYPE_AUDIO;
	}
	if (s == "animation") {
		return Animation::TYPE_ANIMATION;
	}
	return Animation::TYPE_VALUE;
}

static Animation::LoopMode _parse_loop_mode(const String &p_str) {
	String s = p_str.to_lower();
	if (s == "linear" || s == "loop" || s == "true") {
		return Animation::LOOP_LINEAR;
	}
	if (s == "pingpong") {
		return Animation::LOOP_PINGPONG;
	}
	return Animation::LOOP_NONE;
}

static Dictionary _tool_manage_animation(const Dictionary &p_args, void *p_userdata) {
	Node *root = nullptr;
	String err;
	Node *node = _resolve_node(p_args.get("node_path", ""), &root, &err);
	if (!node) {
		return MCPCodec::make_tool_error(err);
	}
	AnimationPlayer *ap = Object::cast_to<AnimationPlayer>(node);
	if (!ap) {
		return MCPCodec::make_tool_error(vformat("Node '%s' is not an AnimationPlayer.", _node_rel_path(root, node)));
	}

	String action = String(p_args.get("action", "list")).to_lower();
	String lib_name = p_args.get("library_name", "");
	String anim_name = p_args.get("animation_name", "");

	if (action == "list") {
		LocalVector<StringName> libs;
		ap->get_animation_library_list(&libs);
		Dictionary libs_out;
		for (const StringName &ln : libs) {
			Ref<AnimationLibrary> lib = ap->get_animation_library(ln);
			if (lib.is_null()) {
				continue;
			}
			LocalVector<StringName> anims;
			lib->get_animation_list(&anims);
			Array anims_arr;
			for (const StringName &an : anims) {
				Ref<Animation> a = lib->get_animation(an);
				if (a.is_valid()) {
					Dictionary ad;
					ad["name"] = String(an);
					ad["length"] = a->get_length();
					ad["loop_mode"] = (int)a->get_loop_mode();
					ad["track_count"] = a->get_track_count();
					anims_arr.push_back(ad);
				}
			}
			libs_out[String(ln)] = anims_arr;
		}
		Dictionary out;
		out["node_path"] = _node_rel_path(root, ap);
		out["libraries"] = libs_out;
		return MCPCodec::make_tool_ok(out);
	}

	if (action == "play") {
		if (anim_name.is_empty()) {
			return MCPCodec::make_tool_error("animation_name is required for action='play'.");
		}
		ap->play(anim_name);
		Dictionary out;
		out["playing"] = anim_name;
		return MCPCodec::make_tool_ok(out);
	}

	if (action == "stop") {
		ap->stop();
		Dictionary out;
		out["stopped"] = true;
		return MCPCodec::make_tool_ok(out);
	}

	if (anim_name.is_empty()) {
		return MCPCodec::make_tool_error("Parameter 'animation_name' is required.");
	}

	if (action == "create") {
		Ref<AnimationLibrary> lib;
		if (ap->has_animation_library(lib_name)) {
			lib = ap->get_animation_library(lib_name);
		} else {
			lib.instantiate();
			ap->add_animation_library(lib_name, lib);
		}
		Ref<Animation> anim;
		anim.instantiate();
		if (p_args.has("length")) {
			anim->set_length((double)p_args["length"]);
		}
		if (p_args.has("loop_mode")) {
			anim->set_loop_mode(_parse_loop_mode(String(p_args["loop_mode"])));
		}
		Error aerr = lib->add_animation(anim_name, anim);
		if (aerr != OK) {
			return MCPCodec::make_tool_error(vformat("Failed to add animation '%s' (err=%d).", anim_name, (int)aerr));
		}
		if (EditorInterface::get_singleton()) {
			EditorInterface::get_singleton()->mark_scene_as_unsaved();
		}
		Dictionary out;
		out["created"] = anim_name;
		out["library"] = lib_name;
		out["length"] = anim->get_length();
		return MCPCodec::make_tool_ok(out);
	}

	if (!ap->has_animation_library(lib_name)) {
		return MCPCodec::make_tool_error(vformat("AnimationLibrary '%s' not found.", lib_name));
	}
	Ref<AnimationLibrary> lib = ap->get_animation_library(lib_name);
	if (lib.is_null() || !lib->has_animation(anim_name)) {
		return MCPCodec::make_tool_error(vformat("Animation '%s' not found in library '%s'.", anim_name, lib_name));
	}

	if (action == "delete") {
		lib->remove_animation(anim_name);
		if (EditorInterface::get_singleton()) {
			EditorInterface::get_singleton()->mark_scene_as_unsaved();
		}
		Dictionary out;
		out["deleted"] = anim_name;
		return MCPCodec::make_tool_ok(out);
	}

	Ref<Animation> anim = lib->get_animation(anim_name);

	if (action == "add_track") {
		String track_path = p_args.get("track_path", "");
		if (track_path.is_empty()) {
			return MCPCodec::make_tool_error("Parameter 'track_path' (e.g. 'Sprite2D:position') is required.");
		}
		Animation::TrackType tt = _parse_track_type(String(p_args.get("track_type", "value")));
		int tidx = anim->add_track(tt);
		anim->track_set_path(tidx, NodePath(track_path));

		if (p_args.has("keys") && p_args["keys"].get_type() == Variant::ARRAY) {
			Array keys = p_args["keys"];
			for (int i = 0; i < keys.size(); i++) {
				if (keys[i].get_type() != Variant::DICTIONARY) {
					continue;
				}
				Dictionary kd = keys[i];
				double t = (double)kd.get("time", 0.0);
				Variant v = MCPCodec::json_to_variant(kd.get("value", Variant()));
				real_t tr = (real_t)(double)kd.get("transition", 1.0);
				anim->track_insert_key(tidx, t, v, tr);
			}
		}

		if (EditorInterface::get_singleton()) {
			EditorInterface::get_singleton()->mark_scene_as_unsaved();
		}
		Dictionary out;
		out["track_index"] = tidx;
		out["track_path"] = track_path;
		out["key_count"] = anim->track_get_key_count(tidx);
		return MCPCodec::make_tool_ok(out);
	}

	if (action == "insert_key") {
		int tidx = (int)p_args.get("track_index", 0);
		if (tidx < 0 || tidx >= anim->get_track_count()) {
			return MCPCodec::make_tool_error("Invalid track_index.");
		}
		double t = (double)p_args.get("time", 0.0);
		Variant v = MCPCodec::json_to_variant(p_args.get("value", Variant()));
		real_t tr = (real_t)(double)p_args.get("transition", 1.0);
		int kidx = anim->track_insert_key(tidx, t, v, tr);
		if (EditorInterface::get_singleton()) {
			EditorInterface::get_singleton()->mark_scene_as_unsaved();
		}
		Dictionary out;
		out["track_index"] = tidx;
		out["key_index"] = kidx;
		out["time"] = t;
		return MCPCodec::make_tool_ok(out);
	}

	return MCPCodec::make_tool_error("Invalid action. Use 'list', 'create', 'delete', 'add_track', 'insert_key', 'play', or 'stop'.");
}

static String _res_scene_tree(const String &p_uri, void *p_userdata, String *r_error) {
	EditorInterface *ei = EditorInterface::get_singleton();
	Node *root = ei ? ei->get_edited_scene_root() : nullptr;
	if (!root) {
		return "{\"active_scene\": null}";
	}
	Dictionary out;
	out["scene_file_path"] = root->get_scene_file_path();
	out["tree"] = _serialize_node_tree(root, root, 0, -1, false, true, false);
	return JSON::stringify(out, "  ", false);
}

void register_tools(MCPProtocol *p_protocol) {
	using namespace MCPCodec;

	// 1. get_scene_tree
	{
		Dictionary props;
		props["root_path"] = schema_prop("string", "Relative node path to start from (default '.' for scene root).");
		props["max_depth"] = schema_prop("integer", "Maximum recursion depth (-1 for full tree).");
		props["include_properties"] = schema_prop("boolean", "Include summary transform/text/visibility properties on each node.");
		props["include_groups"] = schema_prop("boolean", "Include persistent groups on each node (default true).");
		props["include_internal"] = schema_prop("boolean", "Include internal engine child nodes (default false).");
		p_protocol->register_tool("get_scene_tree", "Inspect the node hierarchy of the currently edited scene in the Godot Editor.", schema_object(props), _tool_get_scene_tree);
	}

	// 2. get_node_properties
	{
		Dictionary props;
		props["node_path"] = schema_prop("string", "Node path relative to the edited scene root ('.' for root).");
		props["properties"] = schema_prop("array", "Optional list of specific property names to read (supports nested paths like 'shape:size').");
		props["filter"] = schema_prop("string", "Optional case-insensitive substring filter for property names.");
		props["only_modified"] = schema_prop("boolean", "Only return properties whose value differs from the class default.");
		p_protocol->register_tool("get_node_properties", "Inspect a node's Inspector properties, script, groups, and persistent signal connections.", schema_object(props), _tool_get_node_properties);
	}

	// 3. add_node
	{
		Dictionary props;
		props["type"] = schema_prop("string", "Godot Node class name (e.g. 'CharacterBody2D', 'Sprite2D', 'CollisionShape2D', 'MeshInstance3D', 'Control').");
		props["name"] = schema_prop("string", "Optional node name.");
		props["parent_path"] = schema_prop("string", "Parent node path relative to scene root (default '.').");
		props["script_path"] = schema_prop("string", "Optional res:// script path to attach to the new node.");
		props["properties"] = schema_prop("object", "Optional dictionary of properties to set immediately. Supports typed objects like {\"_type\": \"RectangleShape2D\", \"size\": [64, 64]}, {\"_type\": \"Vector2\", \"x\": 100, \"y\": 200}, or \"res://...\" paths.");
		props["select"] = schema_prop("boolean", "Select and inspect the newly created node (default true).");
		Array req;
		req.push_back("type");
		p_protocol->register_tool("add_node", "Create and add a new Node to the active scene (integrated with Undo/Redo), optionally attaching a script and setting initial properties.", schema_object(props, req), _tool_add_node);
	}

	// 4. instantiate_scene
	{
		Dictionary props;
		props["scene_path"] = schema_prop("string", "Path to the .tscn/.scn scene to instantiate (e.g. 'res://scenes/player.tscn').");
		props["parent_path"] = schema_prop("string", "Parent node path relative to scene root (default '.').");
		props["name"] = schema_prop("string", "Optional instance name.");
		props["properties"] = schema_prop("object", "Optional property overrides on the instantiated root.");
		Array req;
		req.push_back("scene_path");
		p_protocol->register_tool("instantiate_scene", "Instantiate a PackedScene (.tscn/.scn) as a child of a node in the currently edited scene.", schema_object(props, req), _tool_instantiate_scene);
	}

	// 5. delete_node
	{
		Dictionary props;
		props["node_path"] = schema_prop("string", "Relative path of the node to delete.");
		Array req;
		req.push_back("node_path");
		p_protocol->register_tool("delete_node", "Remove a node from the active scene (undoable via Editor Undo/Redo).", schema_object(props, req), _tool_delete_node);
	}

	// 6. duplicate_node
	{
		Dictionary props;
		props["node_path"] = schema_prop("string", "Relative path of the node to duplicate.");
		props["new_name"] = schema_prop("string", "Optional name for the duplicated node.");
		props["parent_path"] = schema_prop("string", "Optional destination parent path (defaults to original parent).");
		Array req;
		req.push_back("node_path");
		p_protocol->register_tool("duplicate_node", "Duplicate a node (including its subtree, scripts, groups, and signals) in the active scene.", schema_object(props, req), _tool_duplicate_node);
	}

	// 7. reparent_node
	{
		Dictionary props;
		props["node_path"] = schema_prop("string", "Node to move.");
		props["new_parent_path"] = schema_prop("string", "Destination parent node path.");
		props["keep_global_transform"] = schema_prop("boolean", "Preserve world/global transform (default true).");
		props["index"] = schema_prop("integer", "Optional child index inside the new parent.");
		Array req;
		req.push_back("node_path");
		req.push_back("new_parent_path");
		p_protocol->register_tool("reparent_node", "Move a node under a different parent node in the active scene.", schema_object(props, req), _tool_reparent_node);
	}

	// 8. rename_node
	{
		Dictionary props;
		props["node_path"] = schema_prop("string", "Relative path of the node to rename.");
		props["new_name"] = schema_prop("string", "New node name.");
		Array req;
		req.push_back("node_path");
		req.push_back("new_name");
		p_protocol->register_tool("rename_node", "Rename a node in the active scene (undoable).", schema_object(props, req), _tool_rename_node);
	}

	// 9. set_node_properties
	{
		Dictionary props;
		props["node_path"] = schema_prop("string", "Relative node path ('.' for scene root).");
		props["properties"] = schema_prop("object", "Map of property names (or nested paths like 'shape:radius') to values. Supports arrays for Vector2/3/4/Color/Rect2, hex strings for Color, 'res://...' for Resources, and {\"_type\": \"ClassName\", ...} for inline Resources.");
		Array req;
		req.push_back("node_path");
		req.push_back("properties");
		p_protocol->register_tool("set_node_properties", "Modify one or more Inspector properties on a node in the active scene (undoable).", schema_object(props, req), _tool_set_node_properties);
	}

	// 10. select_nodes
	{
		Dictionary props;
		props["node_paths"] = schema_prop("array", "List of node paths to select.");
		props["node_path"] = schema_prop("string", "Single node path convenience parameter.");
		props["add"] = schema_prop("boolean", "Add to existing selection instead of replacing (default false).");
		props["inspect"] = schema_prop("boolean", "Show first selected node in the Inspector (default true).");
		p_protocol->register_tool("select_nodes", "Select one or more nodes in the Godot Editor Scene Tree and display the selection in the Inspector.", schema_object(props), _tool_select_nodes);
	}

	// 11. manage_node_groups
	{
		Dictionary props;
		props["node_path"] = schema_prop("string", "Relative node path.");
		Array acts;
		acts.push_back("list");
		acts.push_back("add");
		acts.push_back("remove");
		props["action"] = schema_enum(acts, "Action: 'list', 'add', or 'remove'.");
		props["group"] = schema_prop("string", "Group name for 'add'/'remove'.");
		Array req;
		req.push_back("node_path");
		req.push_back("action");
		p_protocol->register_tool("manage_node_groups", "List, add, or remove persistent Node groups.", schema_object(props, req), _tool_manage_node_groups);
	}

	// 12. manage_signals
	{
		Dictionary props;
		Array acts;
		acts.push_back("list");
		acts.push_back("connect");
		acts.push_back("disconnect");
		props["action"] = schema_enum(acts, "Action: 'list', 'connect', or 'disconnect'.");
		props["source_path"] = schema_prop("string", "Source node path emitting the signal.");
		props["signal_name"] = schema_prop("string", "Signal name (e.g. 'pressed', 'body_entered').");
		props["target_path"] = schema_prop("string", "Receiver node path.");
		props["method_name"] = schema_prop("string", "Receiver method name.");
		props["deferred"] = schema_prop("boolean", "Connect with CONNECT_DEFERRED.");
		props["one_shot"] = schema_prop("boolean", "Connect with CONNECT_ONE_SHOT.");
		props["include_unconnected"] = schema_prop("boolean", "For action='list': also include signals with zero connections.");
		Array req;
		req.push_back("action");
		req.push_back("source_path");
		p_protocol->register_tool("manage_signals", "List, connect, or disconnect persistent signals between nodes in the edited scene.", schema_object(props, req), _tool_manage_signals);
	}

	// 13. call_node_method
	{
		Dictionary props;
		props["node_path"] = schema_prop("string", "Target node path.");
		props["method"] = schema_prop("string", "Method name to invoke.");
		props["args"] = schema_prop("array", "Optional JSON array of arguments.");
		Array req;
		req.push_back("node_path");
		req.push_back("method");
		p_protocol->register_tool("call_node_method", "Call any method directly on a node in the edited scene and return its result.", schema_object(props, req), _tool_call_node_method);
	}

	// 14. create_scene
	{
		Dictionary props;
		props["root_type"] = schema_prop("string", "Root node class (default 'Node2D', e.g. 'Node3D', 'Control', 'Node').");
		props["root_name"] = schema_prop("string", "Optional root node name.");
		props["save_path"] = schema_prop("string", "Optional res:// path to save immediately (e.g. 'res://scenes/main.tscn').");
		p_protocol->register_tool("create_scene", "Create a brand-new scene tab with a chosen root node type and optionally save it to disk.", schema_object(props), _tool_create_scene);
	}

	// 15. open_scene
	{
		Dictionary props;
		props["path"] = schema_prop("string", "Scene path (e.g. 'res://main.tscn').");
		props["reload"] = schema_prop("boolean", "Reload scene from disk if already open.");
		Array req;
		req.push_back("path");
		p_protocol->register_tool("open_scene", "Open an existing .tscn/.scn scene in the Godot Editor.", schema_object(props, req), _tool_open_scene);
	}

	// 16. save_scene
	{
		Dictionary props;
		props["path"] = schema_prop("string", "Optional res:// path for Save Scene As.");
		props["save_all"] = schema_prop("boolean", "Save all currently open scenes.");
		p_protocol->register_tool("save_scene", "Save the currently edited scene, Save As a new path, or Save All open scenes.", schema_object(props), _tool_save_scene);
	}

	// 17. close_scene
	{
		p_protocol->register_tool("close_scene", "Close the currently active scene tab.", schema_object(Dictionary()), _tool_close_scene);
	}

	// 18. switch_scene_tab
	{
		Dictionary props;
		props["index"] = schema_prop("integer", "0-based tab index of the open scene.");
		props["scene_path"] = schema_prop("string", "res:// path of an already open scene tab.");
		p_protocol->register_tool("switch_scene_tab", "Switch the active open scene tab by index or scene path.", schema_object(props), _tool_switch_scene_tab);
	}

	// 19. manage_animation
	{
		Dictionary props;
		props["node_path"] = schema_prop("string", "Relative path to an AnimationPlayer node.");
		Array acts;
		acts.push_back("list");
		acts.push_back("create");
		acts.push_back("delete");
		acts.push_back("add_track");
		acts.push_back("insert_key");
		acts.push_back("play");
		acts.push_back("stop");
		props["action"] = schema_enum(acts, "Action to perform on the AnimationPlayer.");
		props["library_name"] = schema_prop("string", "Animation library name (default '' for default library).");
		props["animation_name"] = schema_prop("string", "Animation name.");
		props["length"] = schema_prop("number", "Animation duration in seconds (for create).");
		props["loop_mode"] = schema_prop("string", "Loop mode: 'none', 'linear', or 'pingpong'.");
		props["track_type"] = schema_prop("string", "Track type for add_track: 'value', 'position_3d', 'rotation_3d', 'scale_3d', 'method', 'bezier', 'audio', 'animation'.");
		props["track_path"] = schema_prop("string", "NodePath for add_track (e.g. 'Sprite2D:position').");
		props["track_index"] = schema_prop("integer", "Track index for insert_key.");
		props["time"] = schema_prop("number", "Keyframe timestamp in seconds.");
		props["value"] = schema_prop("string", "Keyframe value (any JSON value/Vector/Color).");
		props["transition"] = schema_prop("number", "Keyframe transition curve (default 1.0).");
		props["keys"] = schema_prop("array", "Initial keyframes array [{time, value, transition}] for add_track.");
		Array req;
		req.push_back("node_path");
		req.push_back("action");
		p_protocol->register_tool("manage_animation", "Create, edit, keyframe, play, stop, or list animations on an AnimationPlayer node.", schema_object(props, req), _tool_manage_animation);
	}

	// MCP Resource
	p_protocol->register_resource("godot://scene/tree", "Active Scene Tree", "Live node hierarchy of the currently edited scene in Godot.", "application/json", _res_scene_tree);
}

} // namespace MCPToolsScene
