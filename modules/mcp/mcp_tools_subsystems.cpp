/**************************************************************************/
/*  mcp_tools_subsystems.cpp                                              */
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

#include "mcp_tools_subsystems.h"

#include "mcp_protocol.h"
#include "mcp_variant_codec.h"

#include "core/config/project_settings.h"
#include "core/io/config_file.h"
#include "core/io/dir_access.h"
#include "core/io/file_access.h"
#include "core/io/resource_loader.h"
#include "core/io/resource_saver.h"
#include "core/object/class_db.h"
#include "editor/editor_node.h"
#include "editor/editor_undo_redo_manager.h"
#include "editor/file_system/editor_file_system.h"
#include "editor/scene/3d/node_3d_editor_plugin.h"
#include "editor/scene/canvas_item_editor_plugin.h"
#include "scene/2d/navigation/navigation_region_2d.h"
#include "scene/3d/mesh_instance_3d.h"
#include "scene/3d/navigation/navigation_region_3d.h"
#include "scene/3d/physics/collision_shape_3d.h"
#include "scene/3d/physics/physics_body_3d.h"
#include "scene/3d/physics/static_body_3d.h"
#include "scene/gui/control.h"
#include "scene/main/node.h"
#include "scene/resources/3d/concave_polygon_shape_3d.h"
#include "scene/resources/3d/convex_polygon_shape_3d.h"
#include "scene/resources/3d/mesh_library.h"
#include "scene/resources/material.h"
#include "scene/resources/mesh.h"
#include "scene/resources/shader.h"
#include "scene/resources/style_box_flat.h"
#include "scene/resources/texture.h"
#include "scene/resources/theme.h"
#include "servers/audio/audio_bus_layout.h"
#include "servers/audio/audio_effect.h"
#include "servers/audio/audio_server.h"

namespace {

static Node *_resolve_scene_node(const String &p_path, String *r_err = nullptr) {
	Node *root = EditorNode::get_singleton() ? EditorNode::get_singleton()->get_edited_scene() : nullptr;
	if (!root) {
		if (r_err) {
			*r_err = "No edited scene is currently open.";
		}
		return nullptr;
	}
	if (p_path.is_empty() || p_path == "." || p_path == root->get_name()) {
		return root;
	}
	String root_name = String(root->get_name());
	Node *n = root->get_node_or_null(NodePath(p_path));
	if (!n && p_path.begins_with(root_name + "/")) {
		n = root->get_node_or_null(NodePath(p_path.substr(root_name.length() + 1)));
	}
	if (!n && r_err) {
		*r_err = vformat("Node not found at path '%s' in edited scene '%s'.", p_path, root->get_name());
	}
	return n;
}

static Vector2i _json_to_vec2i(const Variant &p_v) {
	Variant conv = MCPCodec::json_to_variant(p_v, Variant::VECTOR2I);
	if (conv.get_type() == Variant::VECTOR2I) {
		return conv;
	}
	if (conv.get_type() == Variant::VECTOR2) {
		Vector2 f = conv;
		return Vector2i((int)f.x, (int)f.y);
	}
	return Vector2i();
}

static Vector3i _json_to_vec3i(const Variant &p_v) {
	Variant conv = MCPCodec::json_to_variant(p_v, Variant::VECTOR3I);
	if (conv.get_type() == Variant::VECTOR3I) {
		return conv;
	}
	if (conv.get_type() == Variant::VECTOR3) {
		Vector3 f = conv;
		return Vector3i((int)f.x, (int)f.y, (int)f.z);
	}
	return Vector3i();
}

// ============================================================================
// 1. TileMapLayer & TileSet (2D) — module-agnostic via ClassDB/Object::call
// ============================================================================
static Dictionary _tool_get_tilemap_info(const Dictionary &p_args, void *p_userdata) {
	String err;
	Node *node = _resolve_scene_node(p_args.get("node_path", ""), &err);
	if (!node) {
		return MCPCodec::make_tool_error(err);
	}
	if (!ClassDB::is_parent_class(node->get_class_name(), "TileMapLayer")) {
		return MCPCodec::make_tool_error(vformat("Node '%s' is '%s', expected TileMapLayer.", node->get_name(), node->get_class()));
	}

	Dictionary out;
	out["node_path"] = String(EditorNode::get_singleton()->get_edited_scene()->get_path_to(node));
	out["enabled"] = (bool)node->get("enabled");

	TypedArray<Vector2i> used = node->call("get_used_cells");
	out["used_cell_count"] = used.size();

	if ((bool)p_args.get("include_cells", false)) {
		int limit = CLAMP((int)p_args.get("max_cells", 500), 1, 5000);
		Array cells;
		for (int i = 0; i < MIN((int)used.size(), limit); i++) {
			Vector2i c = used[i];
			Dictionary cd;
			cd["coords"] = Array{ c.x, c.y };
			cd["source_id"] = (int)node->call("get_cell_source_id", c);
			Vector2i atlas = node->call("get_cell_atlas_coords", c);
			cd["atlas_coords"] = Array{ atlas.x, atlas.y };
			cd["alternative_tile"] = (int)node->call("get_cell_alternative_tile", c);
			cells.push_back(cd);
		}
		out["cells"] = cells;
	}

	Object *ts_obj = node->get("tile_set");
	if (ts_obj) {
		Dictionary ts_info;
		Ref<Resource> ts_res = Object::cast_to<Resource>(ts_obj);
		if (ts_res.is_valid()) {
			ts_info["resource_path"] = ts_res->get_path();
		}
		ts_info["tile_size"] = MCPCodec::variant_to_json(ts_obj->get("tile_size"));
		ts_info["physics_layers_count"] = (int)ts_obj->call("get_physics_layers_count");
		ts_info["terrain_sets_count"] = (int)ts_obj->call("get_terrain_sets_count");
		ts_info["navigation_layers_count"] = (int)ts_obj->call("get_navigation_layers_count");

		int src_count = (int)ts_obj->call("get_source_count");
		Array sources;
		for (int i = 0; i < src_count; i++) {
			int sid = (int)ts_obj->call("get_source_id", i);
			Object *src = ts_obj->call("get_source", sid);
			Dictionary sd;
			sd["source_id"] = sid;
			if (src) {
				sd["class"] = src->get_class();
				sd["resource_name"] = String(src->get("resource_name"));
				if (ClassDB::is_parent_class(src->get_class_name(), "TileSetAtlasSource")) {
					Object *tex = src->get("texture");
					Ref<Resource> tex_res = Object::cast_to<Resource>(tex);
					sd["texture_path"] = tex_res.is_valid() ? tex_res->get_path() : String();
					sd["texture_region_size"] = MCPCodec::variant_to_json(src->get("texture_region_size"));
					sd["atlas_grid_size"] = MCPCodec::variant_to_json(src->call("get_atlas_grid_size"));
					sd["tiles_count"] = (int)src->call("get_tiles_count");
				}
			}
			sources.push_back(sd);
		}
		ts_info["sources"] = sources;
		out["tile_set"] = ts_info;
	} else {
		out["tile_set"] = Variant();
	}

	return MCPCodec::make_tool_ok(out);
}

static Dictionary _tool_edit_tilemap_cells(const Dictionary &p_args, void *p_userdata) {
	String err;
	Node *node = _resolve_scene_node(p_args.get("node_path", ""), &err);
	if (!node) {
		return MCPCodec::make_tool_error(err);
	}
	if (!ClassDB::is_parent_class(node->get_class_name(), "TileMapLayer")) {
		return MCPCodec::make_tool_error(vformat("Node '%s' is '%s', expected TileMapLayer.", node->get_name(), node->get_class()));
	}

	String action = String(p_args.get("action", "set")).to_lower();
	EditorUndoRedoManager *ur = EditorUndoRedoManager::get_singleton();
	Variant prev_data = node->get("tile_map_data");

	int modified = 0;
	if (action == "clear") {
		node->call("clear");
		modified = -1;
	} else if (action == "set") {
		if (!p_args.has("cells") || p_args["cells"].get_type() != Variant::ARRAY) {
			return MCPCodec::make_tool_error("'set' requires a 'cells' array of {coords:[x,y], source_id, atlas_coords:[ax,ay], alternative_tile?}.");
		}
		Array cells = p_args["cells"];
		for (int i = 0; i < cells.size(); i++) {
			if (cells[i].get_type() != Variant::DICTIONARY) {
				continue;
			}
			Dictionary c = cells[i];
			Vector2i pos = _json_to_vec2i(c.get("coords", Array{ 0, 0 }));
			int source_id = (int)c.get("source_id", 0);
			Vector2i atlas = _json_to_vec2i(c.get("atlas_coords", Array{ 0, 0 }));
			int alt = (int)c.get("alternative_tile", 0);
			node->call("set_cell", pos, source_id, atlas, alt);
			modified++;
		}
	} else if (action == "erase") {
		if (!p_args.has("cells") || p_args["cells"].get_type() != Variant::ARRAY) {
			return MCPCodec::make_tool_error("'erase' requires a 'cells' array of [x, y] coordinates.");
		}
		Array cells = p_args["cells"];
		for (int i = 0; i < cells.size(); i++) {
			Vector2i pos = _json_to_vec2i(cells[i]);
			node->call("erase_cell", pos);
			modified++;
		}
	} else if (action == "fill_rect") {
		Vector2i from = _json_to_vec2i(p_args.get("from", Array{ 0, 0 }));
		Vector2i to = _json_to_vec2i(p_args.get("to", Array{ 0, 0 }));
		int source_id = (int)p_args.get("source_id", 0);
		Vector2i atlas = _json_to_vec2i(p_args.get("atlas_coords", Array{ 0, 0 }));
		int alt = (int)p_args.get("alternative_tile", 0);
		int x0 = MIN(from.x, to.x);
		int x1 = MAX(from.x, to.x);
		int y0 = MIN(from.y, to.y);
		int y1 = MAX(from.y, to.y);
		if ((int64_t)(x1 - x0 + 1) * (int64_t)(y1 - y0 + 1) > 100000) {
			return MCPCodec::make_tool_error("fill_rect exceeds safety limit of 100,000 cells.");
		}
		for (int y = y0; y <= y1; y++) {
			for (int x = x0; x <= x1; x++) {
				node->call("set_cell", Vector2i(x, y), source_id, atlas, alt);
				modified++;
			}
		}
	} else if (action == "terrain_connect") {
		if (!p_args.has("cells") || p_args["cells"].get_type() != Variant::ARRAY) {
			return MCPCodec::make_tool_error("'terrain_connect' requires 'cells', 'terrain_set', and 'terrain'.");
		}
		TypedArray<Vector2i> tcells;
		Array cells = p_args["cells"];
		for (int i = 0; i < cells.size(); i++) {
			tcells.push_back(_json_to_vec2i(cells[i]));
		}
		int terrain_set = (int)p_args.get("terrain_set", 0);
		int terrain = (int)p_args.get("terrain", 0);
		bool ignore_empty = (bool)p_args.get("ignore_empty_terrains", true);
		node->call("set_cells_terrain_connect", tcells, terrain_set, terrain, ignore_empty);
		modified = tcells.size();
	} else {
		return MCPCodec::make_tool_error("Invalid action. Use: set, erase, fill_rect, terrain_connect, or clear.");
	}

	Variant new_data = node->get("tile_map_data");
	if (ur) {
		ur->create_action("MCP: Edit TileMapLayer Cells");
		ur->add_do_property(node, "tile_map_data", new_data);
		ur->add_undo_property(node, "tile_map_data", prev_data);
		ur->commit_action(false);
	}

	TypedArray<Vector2i> used = node->call("get_used_cells");
	Dictionary out;
	out["action"] = action;
	out["modified"] = modified;
	out["used_cell_count"] = used.size();
	return MCPCodec::make_tool_ok(out);
}

static Dictionary _tool_configure_tileset(const Dictionary &p_args, void *p_userdata) {
	if (!ClassDB::class_exists("TileSet") || !ClassDB::class_exists("TileSetAtlasSource")) {
		return MCPCodec::make_tool_error("TileSet classes are not enabled in this Godot build.");
	}

	Ref<Resource> ts;
	String save_path = p_args.has("save_path") ? MCPCodec::normalize_res_path(p_args["save_path"]) : String();
	Node *target_node = nullptr;

	if (p_args.has("node_path") && !String(p_args["node_path"]).is_empty()) {
		String err;
		target_node = _resolve_scene_node(p_args["node_path"], &err);
		if (!target_node) {
			return MCPCodec::make_tool_error(err);
		}
		if (!ClassDB::is_parent_class(target_node->get_class_name(), "TileMapLayer")) {
			return MCPCodec::make_tool_error("Target node must be a TileMapLayer.");
		}
		Object *existing = target_node->get("tile_set");
		if (existing) {
			ts = Ref<Resource>(Object::cast_to<Resource>(existing));
		}
	}

	if (ts.is_null() && !save_path.is_empty() && ResourceLoader::exists(save_path)) {
		ts = ResourceLoader::load(save_path);
	}
	if (ts.is_null()) {
		Variant inst = ClassDB::instantiate("TileSet");
		ts = Ref<Resource>(Object::cast_to<Resource>((Object *)inst));
	}
	if (ts.is_null()) {
		return MCPCodec::make_tool_error("Failed to create or load TileSet resource.");
	}

	if (p_args.has("tile_size")) {
		ts->set("tile_size", _json_to_vec2i(p_args["tile_size"]));
	}
	if ((bool)p_args.get("add_physics_layer", false)) {
		ts->call("add_physics_layer", -1);
	}
	if ((bool)p_args.get("add_navigation_layer", false)) {
		ts->call("add_navigation_layer", -1);
	}

	int added_source_id = -1;
	int created_tiles = 0;
	if (p_args.has("atlas_texture_path") && !String(p_args["atlas_texture_path"]).is_empty()) {
		String tex_path = MCPCodec::normalize_res_path(p_args["atlas_texture_path"]);
		Ref<Texture2D> tex = ResourceLoader::load(tex_path);
		if (tex.is_null()) {
			return MCPCodec::make_tool_error(vformat("Failed to load atlas texture at '%s'.", tex_path));
		}
		Variant src_var = ClassDB::instantiate("TileSetAtlasSource");
		Ref<Resource> src(Object::cast_to<Resource>((Object *)src_var));
		src->set("texture", tex);
		Vector2i region_sz = p_args.has("texture_region_size") ? _json_to_vec2i(p_args["texture_region_size"]) : Vector2i(ts->get("tile_size"));
		if (region_sz.x > 0 && region_sz.y > 0) {
			src->set("texture_region_size", region_sz);
		}
		if ((bool)p_args.get("auto_create_tiles", true)) {
			Vector2i grid = src->call("get_atlas_grid_size");
			for (int y = 0; y < grid.y; y++) {
				for (int x = 0; x < grid.x; x++) {
					src->call("create_tile", Vector2i(x, y), Vector2i(1, 1));
					created_tiles++;
				}
			}
		}
		added_source_id = (int)ts->call("add_source", src, (int)p_args.get("source_id_override", -1));
	}

	if (!save_path.is_empty()) {
		Error serr = ResourceSaver::save(ts, save_path);
		if (serr != OK) {
			return MCPCodec::make_tool_error(vformat("Failed to save TileSet to '%s' (err=%d).", save_path, (int)serr));
		}
		if (EditorFileSystem::get_singleton()) {
			EditorFileSystem::get_singleton()->update_file(save_path);
		}
	}

	if (target_node) {
		EditorUndoRedoManager *ur = EditorUndoRedoManager::get_singleton();
		Variant old_ts = target_node->get("tile_set");
		if (ur) {
			ur->create_action("MCP: Configure TileSet");
			ur->add_do_property(target_node, "tile_set", ts);
			ur->add_undo_property(target_node, "tile_set", old_ts);
			ur->commit_action();
		} else {
			target_node->set("tile_set", ts);
		}
	}

	Dictionary out;
	out["tile_size"] = MCPCodec::variant_to_json(ts->get("tile_size"));
	out["source_count"] = (int)ts->call("get_source_count");
	if (added_source_id >= 0) {
		out["added_source_id"] = added_source_id;
		out["created_atlas_tiles"] = created_tiles;
	}
	if (!save_path.is_empty()) {
		out["saved_path"] = save_path;
	}
	return MCPCodec::make_tool_ok(out);
}

// ============================================================================
// 2. GridMap & MeshLibrary (3D)
// ============================================================================
static Dictionary _tool_get_gridmap_info(const Dictionary &p_args, void *p_userdata) {
	String err;
	Node *node = _resolve_scene_node(p_args.get("node_path", ""), &err);
	if (!node) {
		return MCPCodec::make_tool_error(err);
	}
	if (!ClassDB::is_parent_class(node->get_class_name(), "GridMap")) {
		return MCPCodec::make_tool_error(vformat("Node '%s' is '%s', expected GridMap.", node->get_name(), node->get_class()));
	}

	Dictionary out;
	out["node_path"] = String(EditorNode::get_singleton()->get_edited_scene()->get_path_to(node));
	out["cell_size"] = MCPCodec::variant_to_json(node->get("cell_size"));
	out["cell_octant_size"] = (int)node->get("cell_octant_size");

	TypedArray<Vector3i> used = node->call("get_used_cells");
	out["used_cell_count"] = used.size();
	if ((bool)p_args.get("include_cells", false)) {
		int limit = CLAMP((int)p_args.get("max_cells", 500), 1, 5000);
		Array cells;
		for (int i = 0; i < MIN((int)used.size(), limit); i++) {
			Vector3i c = used[i];
			Dictionary cd;
			cd["coords"] = Array{ c.x, c.y, c.z };
			cd["item"] = (int)node->call("get_cell_item", c);
			cd["orientation"] = (int)node->call("get_cell_item_orientation", c);
			cells.push_back(cd);
		}
		out["cells"] = cells;
	}

	Ref<MeshLibrary> ml = node->get("mesh_library");
	if (ml.is_valid()) {
		Dictionary mld;
		mld["resource_path"] = ml->get_path();
		Array items;
		Vector<int> ids = ml->get_item_list();
		for (int id : ids) {
			Dictionary idd;
			idd["id"] = id;
			idd["name"] = ml->get_item_name(id);
			Ref<Mesh> m = ml->get_item_mesh(id);
			idd["has_mesh"] = m.is_valid();
			if (m.is_valid() && !m->get_path().is_empty()) {
				idd["mesh_path"] = m->get_path();
			}
			items.push_back(idd);
		}
		mld["items"] = items;
		out["mesh_library"] = mld;
	} else {
		out["mesh_library"] = Variant();
	}

	return MCPCodec::make_tool_ok(out);
}

static Dictionary _tool_edit_gridmap_cells(const Dictionary &p_args, void *p_userdata) {
	String err;
	Node *node = _resolve_scene_node(p_args.get("node_path", ""), &err);
	if (!node) {
		return MCPCodec::make_tool_error(err);
	}
	if (!ClassDB::is_parent_class(node->get_class_name(), "GridMap")) {
		return MCPCodec::make_tool_error(vformat("Node '%s' is '%s', expected GridMap.", node->get_name(), node->get_class()));
	}

	String action = String(p_args.get("action", "set")).to_lower();
	int modified = 0;
	if (action == "clear") {
		node->call("clear");
		modified = -1;
	} else if (action == "set") {
		if (!p_args.has("cells") || p_args["cells"].get_type() != Variant::ARRAY) {
			return MCPCodec::make_tool_error("'set' requires a 'cells' array of {coords:[x,y,z], item, orientation?}.");
		}
		Array cells = p_args["cells"];
		for (int i = 0; i < cells.size(); i++) {
			if (cells[i].get_type() != Variant::DICTIONARY) {
				continue;
			}
			Dictionary c = cells[i];
			Vector3i pos = _json_to_vec3i(c.get("coords", Array{ 0, 0, 0 }));
			int item = (int)c.get("item", 0);
			int ori = (int)c.get("orientation", 0);
			node->call("set_cell_item", pos, item, ori);
			modified++;
		}
	} else if (action == "erase") {
		if (!p_args.has("cells") || p_args["cells"].get_type() != Variant::ARRAY) {
			return MCPCodec::make_tool_error("'erase' requires a 'cells' array of [x,y,z] coordinates.");
		}
		Array cells = p_args["cells"];
		for (int i = 0; i < cells.size(); i++) {
			Vector3i pos = _json_to_vec3i(cells[i]);
			node->call("set_cell_item", pos, -1, 0);
			modified++;
		}
	} else if (action == "fill_box") {
		Vector3i from = _json_to_vec3i(p_args.get("from", Array{ 0, 0, 0 }));
		Vector3i to = _json_to_vec3i(p_args.get("to", Array{ 0, 0, 0 }));
		int item = (int)p_args.get("item", 0);
		int ori = (int)p_args.get("orientation", 0);
		int x0 = MIN(from.x, to.x), x1 = MAX(from.x, to.x);
		int y0 = MIN(from.y, to.y), y1 = MAX(from.y, to.y);
		int z0 = MIN(from.z, to.z), z1 = MAX(from.z, to.z);
		if ((int64_t)(x1 - x0 + 1) * (int64_t)(y1 - y0 + 1) * (int64_t)(z1 - z0 + 1) > 100000) {
			return MCPCodec::make_tool_error("fill_box exceeds safety limit of 100,000 cells.");
		}
		for (int z = z0; z <= z1; z++) {
			for (int y = y0; y <= y1; y++) {
				for (int x = x0; x <= x1; x++) {
					node->call("set_cell_item", Vector3i(x, y, z), item, ori);
					modified++;
				}
			}
		}
	} else {
		return MCPCodec::make_tool_error("Invalid action. Use: set, erase, fill_box, or clear.");
	}

	if (EditorNode::get_singleton()) {
		EditorNode::get_singleton()->get_edited_scene()->set_scene_file_path(EditorNode::get_singleton()->get_edited_scene()->get_scene_file_path());
	}

	TypedArray<Vector3i> used = node->call("get_used_cells");
	Dictionary out;
	out["action"] = action;
	out["modified"] = modified;
	out["used_cell_count"] = used.size();
	return MCPCodec::make_tool_ok(out);
}

static Dictionary _tool_configure_mesh_library(const Dictionary &p_args, void *p_userdata) {
	String path = MCPCodec::normalize_res_path(p_args.get("path", ""));
	if (path.is_empty()) {
		return MCPCodec::make_tool_error("Missing required parameter 'path' (e.g. 'res://assets/tiles.meshlib').");
	}
	Ref<MeshLibrary> ml;
	if (ResourceLoader::exists(path)) {
		ml = ResourceLoader::load(path);
	}
	if (ml.is_null()) {
		ml.instantiate();
	}

	String action = String(p_args.get("action", "list")).to_lower();
	if (action == "add_item") {
		int id = p_args.has("item_id") ? (int)p_args["item_id"] : ml->get_last_unused_item_id();
		String name = p_args.get("name", "Item_" + itos(id));
		String mesh_path = p_args.has("mesh_path") ? MCPCodec::normalize_res_path(p_args["mesh_path"]) : String();
		Ref<Mesh> mesh;
		if (!mesh_path.is_empty()) {
			mesh = ResourceLoader::load(mesh_path);
			if (mesh.is_null()) {
				return MCPCodec::make_tool_error(vformat("Failed to load Mesh at '%s'.", mesh_path));
			}
		}
		ml->create_item(id);
		ml->set_item_name(id, name);
		if (mesh.is_valid()) {
			ml->set_item_mesh(id, mesh);
			if ((bool)p_args.get("generate_trimesh_collision", false)) {
				Ref<ConcavePolygonShape3D> shape = mesh->create_trimesh_shape();
				if (shape.is_valid()) {
					Vector<MeshLibrary::ShapeData> shapes;
					MeshLibrary::ShapeData sd;
					sd.shape = shape;
					shapes.push_back(sd);
					ml->set_item_shapes(id, shapes);
				}
			}
		}
		Error serr = ResourceSaver::save(ml, path);
		if (serr != OK) {
			return MCPCodec::make_tool_error(vformat("Failed to save MeshLibrary '%s' (err=%d).", path, (int)serr));
		}
	} else if (action == "remove_item") {
		int id = (int)p_args.get("item_id", -1);
		if (id < 0) {
			return MCPCodec::make_tool_error("Missing valid 'item_id'.");
		}
		ml->remove_item(id);
		ResourceSaver::save(ml, path);
	} else if (action != "list") {
		return MCPCodec::make_tool_error("Invalid action. Use: list, add_item, or remove_item.");
	}

	Array items;
	for (int id : ml->get_item_list()) {
		Dictionary d;
		d["id"] = id;
		d["name"] = ml->get_item_name(id);
		Ref<Mesh> m = ml->get_item_mesh(id);
		d["has_mesh"] = m.is_valid();
		if (m.is_valid() && !m->get_path().is_empty()) {
			d["mesh_path"] = m->get_path();
		}
		items.push_back(d);
	}
	Dictionary out;
	out["path"] = path;
	out["items"] = items;
	return MCPCodec::make_tool_ok(out);
}

// ============================================================================
// 3. AudioServer & Audio Bus Layout
// ============================================================================
static Dictionary _serialize_audio_buses() {
	AudioServer *as = AudioServer::get_singleton();
	Array buses;
	if (as) {
		for (int i = 0; i < as->get_bus_count(); i++) {
			Dictionary b;
			b["index"] = i;
			b["name"] = as->get_bus_name(i);
			b["volume_db"] = as->get_bus_volume_db(i);
			b["mute"] = as->is_bus_mute(i);
			b["solo"] = as->is_bus_solo(i);
			b["send"] = String(as->get_bus_send(i));
			Array effects;
			int ec = as->get_bus_effect_count(i);
			for (int j = 0; j < ec; j++) {
				Ref<AudioEffect> ef = as->get_bus_effect(i, j);
				Dictionary ed;
				ed["index"] = j;
				ed["enabled"] = as->is_bus_effect_enabled(i, j);
				if (ef.is_valid()) {
					ed["class"] = ef->get_class();
					Dictionary eprops;
					List<PropertyInfo> plist;
					ef->get_property_list(&plist);
					for (const PropertyInfo &pi : plist) {
						if (pi.usage & PROPERTY_USAGE_EDITOR) {
							eprops[pi.name] = MCPCodec::variant_to_json(ef->get(pi.name));
						}
					}
					ed["properties"] = eprops;
				}
				effects.push_back(ed);
			}
			b["effects"] = effects;
			buses.push_back(b);
		}
	}
	Dictionary out;
	out["bus_count"] = buses.size();
	out["buses"] = buses;
	out["default_bus_layout"] = String(ProjectSettings::get_singleton()->get_setting("audio/buses/default_bus_layout", "res://default_bus_layout.tres"));
	return out;
}

static Dictionary _tool_get_audio_buses(const Dictionary &p_args, void *p_userdata) {
	return MCPCodec::make_tool_ok(_serialize_audio_buses());
}

static Dictionary _tool_manage_audio_bus(const Dictionary &p_args, void *p_userdata) {
	AudioServer *as = AudioServer::get_singleton();
	if (!as) {
		return MCPCodec::make_tool_error("AudioServer singleton is not available.");
	}

	String action = String(p_args.get("action", "")).to_lower();
	auto resolve_bus = [&](const Dictionary &a) -> int {
		if (a.has("bus_index")) {
			int idx = (int)a["bus_index"];
			return (idx >= 0 && idx < as->get_bus_count()) ? idx : -1;
		}
		if (a.has("bus_name")) {
			return as->get_bus_index(String(a["bus_name"]));
		}
		return -1;
	};

	if (action == "add") {
		int at_pos = (int)p_args.get("at_pos", -1);
		as->add_bus(at_pos);
		int idx = (at_pos >= 0 && at_pos < as->get_bus_count()) ? at_pos : (as->get_bus_count() - 1);
		if (p_args.has("name")) {
			as->set_bus_name(idx, String(p_args["name"]));
		}
		if (p_args.has("volume_db")) {
			as->set_bus_volume_db(idx, (float)(double)p_args["volume_db"]);
		}
		if (p_args.has("send")) {
			as->set_bus_send(idx, StringName(String(p_args["send"])));
		}
	} else if (action == "remove") {
		int idx = resolve_bus(p_args);
		if (idx <= 0) {
			return MCPCodec::make_tool_error("Cannot remove bus: invalid index/name or Master bus (index 0).");
		}
		as->remove_bus(idx);
	} else if (action == "configure" || action == "rename") {
		int idx = resolve_bus(p_args);
		if (idx < 0) {
			return MCPCodec::make_tool_error("Audio bus not found. Provide valid 'bus_index' or 'bus_name'.");
		}
		if (p_args.has("new_name") && idx > 0) {
			as->set_bus_name(idx, String(p_args["new_name"]));
		}
		if (p_args.has("volume_db")) {
			as->set_bus_volume_db(idx, (float)(double)p_args["volume_db"]);
		}
		if (p_args.has("mute")) {
			as->set_bus_mute(idx, (bool)p_args["mute"]);
		}
		if (p_args.has("solo")) {
			as->set_bus_solo(idx, (bool)p_args["solo"]);
		}
		if (p_args.has("send") && idx > 0) {
			as->set_bus_send(idx, StringName(String(p_args["send"])));
		}
	} else if (action == "add_effect") {
		int idx = resolve_bus(p_args);
		String effect_class = p_args.get("effect_class", "");
		if (idx < 0 || effect_class.is_empty() || !ClassDB::is_parent_class(effect_class, "AudioEffect")) {
			return MCPCodec::make_tool_error("Provide valid bus and 'effect_class' inheriting AudioEffect (e.g. AudioEffectReverb, AudioEffectCompressor, AudioEffectLowPassFilter).");
		}
		Variant inst = ClassDB::instantiate(effect_class);
		Ref<AudioEffect> ef(Object::cast_to<AudioEffect>((Object *)inst));
		if (ef.is_null()) {
			return MCPCodec::make_tool_error("Failed to instantiate AudioEffect: " + effect_class);
		}
		if (p_args.has("properties") && p_args["properties"].get_type() == Variant::DICTIONARY) {
			Dictionary props = p_args["properties"];
			Array keys = props.keys();
			for (int i = 0; i < keys.size(); i++) {
				MCPCodec::set_object_property_from_json(ef.ptr(), String(keys[i]), props[keys[i]]);
			}
		}
		as->add_bus_effect(idx, ef, (int)p_args.get("at_pos", -1));
	} else if (action == "remove_effect") {
		int idx = resolve_bus(p_args);
		int eidx = (int)p_args.get("effect_index", -1);
		if (idx < 0 || eidx < 0 || eidx >= as->get_bus_effect_count(idx)) {
			return MCPCodec::make_tool_error("Invalid bus or 'effect_index'.");
		}
		as->remove_bus_effect(idx, eidx);
	} else if (action == "configure_effect") {
		int idx = resolve_bus(p_args);
		int eidx = (int)p_args.get("effect_index", -1);
		if (idx < 0 || eidx < 0 || eidx >= as->get_bus_effect_count(idx)) {
			return MCPCodec::make_tool_error("Invalid bus or 'effect_index'.");
		}
		if (p_args.has("enabled")) {
			as->set_bus_effect_enabled(idx, eidx, (bool)p_args["enabled"]);
		}
		Ref<AudioEffect> ef = as->get_bus_effect(idx, eidx);
		if (ef.is_valid() && p_args.has("properties") && p_args["properties"].get_type() == Variant::DICTIONARY) {
			Dictionary props = p_args["properties"];
			Array keys = props.keys();
			for (int i = 0; i < keys.size(); i++) {
				MCPCodec::set_object_property_from_json(ef.ptr(), String(keys[i]), props[keys[i]]);
			}
		}
	} else if (action != "save") {
		return MCPCodec::make_tool_error("Invalid action. Use: add, remove, configure, rename, add_effect, remove_effect, configure_effect, or save.");
	}

	bool save_layout = (bool)p_args.get("save_layout", true);
	String saved_path;
	if (save_layout) {
		saved_path = p_args.has("layout_path")
				? MCPCodec::normalize_res_path(p_args["layout_path"])
				: String(ProjectSettings::get_singleton()->get_setting("audio/buses/default_bus_layout", "res://default_bus_layout.tres"));
		Ref<AudioBusLayout> layout = as->generate_bus_layout();
		if (layout.is_valid()) {
			ResourceSaver::save(layout, saved_path);
			if (EditorFileSystem::get_singleton()) {
				EditorFileSystem::get_singleton()->update_file(saved_path);
			}
		}
	}

	Dictionary out = _serialize_audio_buses();
	if (!saved_path.is_empty()) {
		out["saved_layout_path"] = saved_path;
	}
	return MCPCodec::make_tool_ok(out);
}

// ============================================================================
// 4. Shaders & Materials
// ============================================================================
static String _shader_mode_name(Shader::Mode p_mode) {
	switch (p_mode) {
		case Shader::MODE_SPATIAL:
			return "spatial";
		case Shader::MODE_CANVAS_ITEM:
			return "canvas_item";
		case Shader::MODE_PARTICLES:
			return "particles";
		case Shader::MODE_SKY:
			return "sky";
		case Shader::MODE_FOG:
			return "fog";
		default:
			return "unknown";
	}
}

static Dictionary _tool_inspect_shader(const Dictionary &p_args, void *p_userdata) {
	Ref<Shader> shader;
	Ref<ShaderMaterial> smat;

	if (p_args.has("shader_path") && !String(p_args["shader_path"]).is_empty()) {
		String sp = MCPCodec::normalize_res_path(p_args["shader_path"]);
		shader = ResourceLoader::load(sp);
		if (shader.is_null()) {
			return MCPCodec::make_tool_error(vformat("Failed to load shader at '%s'.", sp));
		}
	} else if (p_args.has("node_path") && !String(p_args["node_path"]).is_empty()) {
		String err;
		Node *node = _resolve_scene_node(p_args["node_path"], &err);
		if (!node) {
			return MCPCodec::make_tool_error(err);
		}
		String prop = p_args.get("material_property", "material");
		Variant mv = node->get(prop);
		if (mv.get_type() != Variant::OBJECT && prop == "material") {
			mv = node->get("material_override");
		}
		smat = Ref<ShaderMaterial>(Object::cast_to<ShaderMaterial>((Object *)mv));
		if (smat.is_null()) {
			return MCPCodec::make_tool_error(vformat("Node '%s' does not have a ShaderMaterial on '%s'.", node->get_name(), prop));
		}
		shader = smat->get_shader();
		if (shader.is_null()) {
			return MCPCodec::make_tool_error("ShaderMaterial has no Shader assigned.");
		}
	} else {
		return MCPCodec::make_tool_error("Provide either 'shader_path' (res://...gdshader) or 'node_path'.");
	}

	List<PropertyInfo> params;
	shader->get_shader_uniform_list(&params, false);
	Array uniforms;
	for (const PropertyInfo &pi : params) {
		Dictionary u;
		u["name"] = pi.name;
		u["type"] = Variant::get_type_name(pi.type);
		if (!pi.hint_string.is_empty()) {
			u["hint_string"] = pi.hint_string;
		}
		if (smat.is_valid()) {
			u["current_value"] = MCPCodec::variant_to_json(smat->get_shader_parameter(pi.name));
		}
		uniforms.push_back(u);
	}

	Dictionary out;
	out["shader_path"] = shader->get_path();
	out["mode"] = _shader_mode_name(shader->get_mode());
	out["uniforms"] = uniforms;
	if ((bool)p_args.get("include_code", true)) {
		out["code"] = shader->get_code();
	}
	return MCPCodec::make_tool_ok(out);
}

static Dictionary _tool_create_or_edit_material(const Dictionary &p_args, void *p_userdata) {
	String mat_type = String(p_args.get("material_type", "ShaderMaterial"));
	String save_path = p_args.has("save_path") ? MCPCodec::normalize_res_path(p_args["save_path"]) : String();
	Node *target_node = nullptr;
	String target_prop = p_args.get("material_property", "");

	if (p_args.has("node_path") && !String(p_args["node_path"]).is_empty()) {
		String err;
		target_node = _resolve_scene_node(p_args["node_path"], &err);
		if (!target_node) {
			return MCPCodec::make_tool_error(err);
		}
		if (target_prop.is_empty()) {
			target_prop = ClassDB::is_parent_class(target_node->get_class_name(), "GeometryInstance3D") ? "material_override" : "material";
		}
	}

	// Write or update shader file if shader_code + shader_path provided.
	Ref<Shader> shader;
	String shader_path = p_args.has("shader_path") ? MCPCodec::normalize_res_path(p_args["shader_path"]) : String();
	if (p_args.has("shader_code")) {
		String code = p_args["shader_code"];
		if (!shader_path.is_empty()) {
			Ref<FileAccess> fa = FileAccess::open(shader_path, FileAccess::WRITE);
			if (fa.is_null()) {
				return MCPCodec::make_tool_error(vformat("Failed to write shader file '%s'.", shader_path));
			}
			fa->store_string(code);
			fa.unref();
			if (EditorFileSystem::get_singleton()) {
				EditorFileSystem::get_singleton()->update_file(shader_path);
			}
			shader = ResourceLoader::load(shader_path, "", ResourceFormatLoader::CACHE_MODE_REPLACE);
		} else {
			shader.instantiate();
			shader->set_code(code);
		}
	} else if (!shader_path.is_empty()) {
		shader = ResourceLoader::load(shader_path);
		if (shader.is_null()) {
			return MCPCodec::make_tool_error(vformat("Failed to load shader '%s'.", shader_path));
		}
	}

	Ref<Material> mat;
	if (target_node) {
		Variant cur = target_node->get(target_prop);
		Ref<Material> cur_mat(Object::cast_to<Material>((Object *)cur));
		if (cur_mat.is_valid() && cur_mat->get_class() == mat_type) {
			mat = cur_mat;
		}
	}
	if (mat.is_null() && !save_path.is_empty() && ResourceLoader::exists(save_path)) {
		mat = ResourceLoader::load(save_path);
	}
	if (mat.is_null()) {
		if (!ClassDB::is_parent_class(mat_type, "Material")) {
			return MCPCodec::make_tool_error(vformat("'%s' is not a valid Material class (use ShaderMaterial, StandardMaterial3D, ORMMaterial3D, CanvasItemMaterial).", mat_type));
		}
		Variant inst = ClassDB::instantiate(mat_type);
		mat = Ref<Material>(Object::cast_to<Material>((Object *)inst));
	}

	Ref<ShaderMaterial> smat = mat;
	if (smat.is_valid() && shader.is_valid()) {
		smat->set_shader(shader);
	}

	// Apply shader uniform parameters.
	if (smat.is_valid() && p_args.has("shader_params") && p_args["shader_params"].get_type() == Variant::DICTIONARY) {
		Dictionary sparams = p_args["shader_params"];
		Array keys = sparams.keys();
		for (int i = 0; i < keys.size(); i++) {
			String uname = keys[i];
			Variant uval = MCPCodec::json_to_variant(sparams[uname]);
			smat->set_shader_parameter(uname, uval);
		}
	}

	// Apply standard material properties.
	if (p_args.has("properties") && p_args["properties"].get_type() == Variant::DICTIONARY) {
		Dictionary props = p_args["properties"];
		Array keys = props.keys();
		for (int i = 0; i < keys.size(); i++) {
			String perr;
			if (!MCPCodec::set_object_property_from_json(mat.ptr(), String(keys[i]), props[keys[i]], &perr)) {
				return MCPCodec::make_tool_error(vformat("Failed setting material property '%s': %s", String(keys[i]), perr));
			}
		}
	}

	if (!save_path.is_empty()) {
		Error serr = ResourceSaver::save(mat, save_path);
		if (serr != OK) {
			return MCPCodec::make_tool_error(vformat("Failed to save Material to '%s' (err=%d).", save_path, (int)serr));
		}
		if (EditorFileSystem::get_singleton()) {
			EditorFileSystem::get_singleton()->update_file(save_path);
		}
	}

	if (target_node) {
		EditorUndoRedoManager *ur = EditorUndoRedoManager::get_singleton();
		Variant prev = target_node->get(target_prop);
		if (ur) {
			ur->create_action("MCP: Assign Material");
			ur->add_do_property(target_node, target_prop, mat);
			ur->add_undo_property(target_node, target_prop, prev);
			ur->commit_action();
		} else {
			target_node->set(target_prop, mat);
		}
	}

	Dictionary out;
	out["material_class"] = mat->get_class();
	if (!shader_path.is_empty()) {
		out["shader_path"] = shader_path;
	}
	if (!save_path.is_empty()) {
		out["saved_path"] = save_path;
	}
	if (target_node) {
		out["assigned_node"] = String(EditorNode::get_singleton()->get_edited_scene()->get_path_to(target_node));
		out["assigned_property"] = target_prop;
	}
	return MCPCodec::make_tool_ok(out);
}

// ============================================================================
// 5. Editor Addon Plugins (Inside Editor)
// ============================================================================
static Dictionary _tool_list_editor_plugins(const Dictionary &p_args, void *p_userdata) {
	Array plugins;
	Ref<DirAccess> da = DirAccess::open("res://addons");
	if (da.is_valid()) {
		da->list_dir_begin();
		while (true) {
			String dir = da->get_next();
			if (dir.is_empty()) {
				break;
			}
			if (dir.begins_with(".") || !da->current_is_dir()) {
				continue;
			}
			String cfg_path = "res://addons/" + dir + "/plugin.cfg";
			if (!FileAccess::exists(cfg_path)) {
				continue;
			}
			Ref<ConfigFile> cf;
			cf.instantiate();
			if (cf->load(cfg_path) != OK) {
				continue;
			}
			Dictionary p;
			p["addon"] = dir;
			p["config_path"] = cfg_path;
			p["name"] = cf->get_value("plugin", "name", dir);
			p["description"] = cf->get_value("plugin", "description", "");
			p["author"] = cf->get_value("plugin", "author", "");
			p["version"] = cf->get_value("plugin", "version", "");
			p["script"] = cf->get_value("plugin", "script", "");
			p["enabled"] = EditorNode::get_singleton() ? EditorNode::get_singleton()->is_addon_plugin_enabled(cfg_path) || EditorNode::get_singleton()->is_addon_plugin_enabled(dir) : false;
			plugins.push_back(p);
		}
		da->list_dir_end();
	}

	Dictionary out;
	out["count"] = plugins.size();
	out["plugins"] = plugins;
	return MCPCodec::make_tool_ok(out);
}

static Dictionary _tool_set_editor_plugin_enabled(const Dictionary &p_args, void *p_userdata) {
	String addon = String(p_args.get("addon", "")).strip_edges();
	if (addon.is_empty() || !p_args.has("enabled")) {
		return MCPCodec::make_tool_error("Missing required parameters 'addon' (folder name under res://addons/ or plugin.cfg path) and 'enabled' (boolean).");
	}
	bool enabled = (bool)p_args["enabled"];
	EditorNode *en = EditorNode::get_singleton();
	if (!en) {
		return MCPCodec::make_tool_error("EditorNode is not available.");
	}

	String cfg_path = addon;
	if (!cfg_path.ends_with("plugin.cfg")) {
		if (cfg_path.begins_with("res://")) {
			cfg_path = cfg_path.path_join("plugin.cfg");
		} else {
			cfg_path = "res://addons/" + cfg_path + "/plugin.cfg";
		}
	}
	if (!FileAccess::exists(cfg_path)) {
		return MCPCodec::make_tool_error(vformat("Plugin config not found at '%s'.", cfg_path));
	}

	en->set_addon_plugin_enabled(cfg_path, enabled, true);
	ProjectSettings::get_singleton()->save();

	Dictionary out;
	out["config_path"] = cfg_path;
	out["enabled"] = en->is_addon_plugin_enabled(cfg_path);
	return MCPCodec::make_tool_ok(out);
}

// ============================================================================
// 6. Asset Import Settings & Reimport
// ============================================================================
static Dictionary _tool_get_import_settings(const Dictionary &p_args, void *p_userdata) {
	String res_path = MCPCodec::normalize_res_path(p_args.get("path", ""));
	if (res_path.is_empty()) {
		return MCPCodec::make_tool_error("Missing required parameter 'path' (e.g. 'res://icon.svg').");
	}
	String import_path = res_path.ends_with(".import") ? res_path : (res_path + ".import");
	if (!FileAccess::exists(import_path)) {
		return MCPCodec::make_tool_error(vformat("Import file not found: '%s'.", import_path));
	}

	Ref<ConfigFile> cf;
	cf.instantiate();
	Error err = cf->load(import_path);
	if (err != OK) {
		return MCPCodec::make_tool_error(vformat("Failed to parse '%s' (err=%d).", import_path, (int)err));
	}

	Dictionary out;
	out["import_file"] = import_path;
	out["importer"] = cf->get_value("remap", "importer", "");
	out["type"] = cf->get_value("remap", "type", "");
	out["uid"] = cf->get_value("remap", "uid", "");

	Dictionary params;
	if (cf->has_section("params")) {
		Vector<String> keys = cf->get_section_keys("params");
		for (const String &k : keys) {
			params[k] = MCPCodec::variant_to_json(cf->get_value("params", k));
		}
	}
	out["params"] = params;
	return MCPCodec::make_tool_ok(out);
}

static Dictionary _tool_set_import_settings(const Dictionary &p_args, void *p_userdata) {
	String res_path = MCPCodec::normalize_res_path(p_args.get("path", ""));
	if (res_path.is_empty() || !p_args.has("params") || p_args["params"].get_type() != Variant::DICTIONARY) {
		return MCPCodec::make_tool_error("Missing required parameters 'path' and 'params' (dictionary of import parameters).");
	}
	if (res_path.ends_with(".import")) {
		res_path = res_path.substr(0, res_path.length() - 7);
	}
	String import_path = res_path + ".import";
	if (!FileAccess::exists(import_path)) {
		return MCPCodec::make_tool_error(vformat("Import file not found: '%s'.", import_path));
	}

	Ref<ConfigFile> cf;
	cf.instantiate();
	Error err = cf->load(import_path);
	if (err != OK) {
		return MCPCodec::make_tool_error(vformat("Failed to load '%s' (err=%d).", import_path, (int)err));
	}

	Dictionary params = p_args["params"];
	Array keys = params.keys();
	for (int i = 0; i < keys.size(); i++) {
		String k = keys[i];
		Variant cur = cf->has_section_key("params", k) ? cf->get_value("params", k) : Variant();
		Variant val = MCPCodec::json_to_variant(params[k], cur.get_type());
		cf->set_value("params", k, val);
	}

	err = cf->save(import_path);
	if (err != OK) {
		return MCPCodec::make_tool_error(vformat("Failed to save '%s' (err=%d).", import_path, (int)err));
	}

	bool do_reimport = (bool)p_args.get("reimport", true);
	if (do_reimport && EditorFileSystem::get_singleton()) {
		Vector<String> files;
		files.push_back(res_path);
		EditorFileSystem::get_singleton()->reimport_files(files);
	}

	Dictionary out;
	out["path"] = res_path;
	out["import_file"] = import_path;
	out["updated_keys"] = keys;
	out["reimported"] = do_reimport;
	return MCPCodec::make_tool_ok(out);
}

// ============================================================================
// 7. Physics, Render & Navigation Layer Names
// ============================================================================
static const char *LAYER_CATEGORIES[] = {
	"2d_render",
	"3d_render",
	"2d_physics",
	"3d_physics",
	"2d_navigation",
	"3d_navigation",
	"avoidance",
};

static Dictionary _tool_get_layer_names(const Dictionary &p_args, void *p_userdata) {
	ProjectSettings *ps = ProjectSettings::get_singleton();
	String filter_cat = String(p_args.get("category", "")).strip_edges().to_lower();
	Dictionary result;

	for (const char *cat : LAYER_CATEGORIES) {
		if (!filter_cat.is_empty() && filter_cat != cat) {
			continue;
		}
		Dictionary layers;
		for (int i = 1; i <= 32; i++) {
			String key = vformat("layer_names/%s/layer_%d", cat, i);
			if (ps->has_setting(key)) {
				String val = String(ps->get_setting(key)).strip_edges();
				if (!val.is_empty()) {
					layers[itos(i)] = val;
				}
			}
		}
		result[String(cat)] = layers;
	}
	return MCPCodec::make_tool_ok(result);
}

static Dictionary _tool_set_layer_name(const Dictionary &p_args, void *p_userdata) {
	String cat = String(p_args.get("category", "")).strip_edges().to_lower();
	int layer = (int)p_args.get("layer", 0);
	String name = String(p_args.get("name", "")).strip_edges();

	bool valid_cat = false;
	for (const char *c : LAYER_CATEGORIES) {
		if (cat == c) {
			valid_cat = true;
			break;
		}
	}
	if (!valid_cat) {
		return MCPCodec::make_tool_error("Invalid 'category'. Use: 2d_render, 3d_render, 2d_physics, 3d_physics, 2d_navigation, 3d_navigation, or avoidance.");
	}
	if (layer < 1 || layer > 32) {
		return MCPCodec::make_tool_error("'layer' must be an integer between 1 and 32.");
	}

	String key = vformat("layer_names/%s/layer_%d", cat, layer);
	ProjectSettings *ps = ProjectSettings::get_singleton();
	if (name.is_empty()) {
		ps->set_setting(key, Variant());
	} else {
		ps->set_setting(key, name);
	}
	ps->save();

	Dictionary out;
	out["setting_key"] = key;
	out["category"] = cat;
	out["layer"] = layer;
	out["name"] = name;
	return MCPCodec::make_tool_ok(out);
}

// ============================================================================
// 8. UI Theme & StyleBoxFlat Editor
// ============================================================================
static Dictionary _tool_inspect_theme(const Dictionary &p_args, void *p_userdata) {
	Ref<Theme> theme;
	if (p_args.has("path") && !String(p_args["path"]).is_empty()) {
		String tp = MCPCodec::normalize_res_path(p_args["path"]);
		theme = ResourceLoader::load(tp);
		if (theme.is_null()) {
			return MCPCodec::make_tool_error(vformat("Failed to load Theme at '%s'.", tp));
		}
	} else if (p_args.has("node_path") && !String(p_args["node_path"]).is_empty()) {
		String err;
		Node *n = _resolve_scene_node(p_args["node_path"], &err);
		if (!n) {
			return MCPCodec::make_tool_error(err);
		}
		Control *ctrl = Object::cast_to<Control>(n);
		if (!ctrl) {
			return MCPCodec::make_tool_error("Target node must inherit Control.");
		}
		theme = ctrl->get_theme();
		if (theme.is_null()) {
			return MCPCodec::make_tool_error("Control node has no custom Theme assigned.");
		}
	} else {
		return MCPCodec::make_tool_error("Provide either 'path' (res://...tres) or 'node_path' of a Control.");
	}

	Dictionary out;
	out["path"] = theme->get_path();
	out["default_font_size"] = theme->get_default_font_size();

	List<StringName> types;
	theme->get_type_list(&types);
	Dictionary types_dict;
	for (const StringName &t : types) {
		Dictionary td;
		List<StringName> cols;
		theme->get_color_list(t, &cols);
		if (!cols.is_empty()) {
			Dictionary cd;
			for (const StringName &c : cols) {
				cd[String(c)] = "#" + theme->get_color(c, t).to_html(true);
			}
			td["colors"] = cd;
		}
		List<StringName> consts;
		theme->get_constant_list(t, &consts);
		if (!consts.is_empty()) {
			Dictionary kd;
			for (const StringName &k : consts) {
				kd[String(k)] = theme->get_constant(k, t);
			}
			td["constants"] = kd;
		}
		List<StringName> fsizes;
		theme->get_font_size_list(t, &fsizes);
		if (!fsizes.is_empty()) {
			Dictionary fd;
			for (const StringName &f : fsizes) {
				fd[String(f)] = theme->get_font_size(f, t);
			}
			td["font_sizes"] = fd;
		}
		List<StringName> sboxes;
		theme->get_stylebox_list(t, &sboxes);
		if (!sboxes.is_empty()) {
			Dictionary sd;
			for (const StringName &s : sboxes) {
				Ref<StyleBox> sb = theme->get_stylebox(s, t);
				sd[String(s)] = sb.is_valid() ? sb->get_class() : String("null");
			}
			td["styleboxes"] = sd;
		}
		types_dict[String(t)] = td;
	}
	out["types"] = types_dict;
	return MCPCodec::make_tool_ok(out);
}

static Dictionary _tool_edit_theme(const Dictionary &p_args, void *p_userdata) {
	String save_path = p_args.has("save_path") ? MCPCodec::normalize_res_path(p_args["save_path"]) : String();
	Control *target_ctrl = nullptr;
	Ref<Theme> theme;

	if (p_args.has("node_path") && !String(p_args["node_path"]).is_empty()) {
		String err;
		Node *n = _resolve_scene_node(p_args["node_path"], &err);
		if (!n) {
			return MCPCodec::make_tool_error(err);
		}
		target_ctrl = Object::cast_to<Control>(n);
		if (!target_ctrl) {
			return MCPCodec::make_tool_error("Target node must inherit Control.");
		}
		theme = target_ctrl->get_theme();
	}
	if (theme.is_null() && !save_path.is_empty() && ResourceLoader::exists(save_path)) {
		theme = ResourceLoader::load(save_path);
	}
	if (theme.is_null()) {
		theme.instantiate();
	}

	if (p_args.has("default_font_size")) {
		theme->set_default_font_size((int)p_args["default_font_size"]);
	}

	String theme_type = p_args.get("theme_type", "Button");

	if (p_args.has("colors") && p_args["colors"].get_type() == Variant::DICTIONARY) {
		Dictionary cols = p_args["colors"];
		Array keys = cols.keys();
		for (int i = 0; i < keys.size(); i++) {
			Variant cv = MCPCodec::json_to_variant(cols[keys[i]], Variant::COLOR);
			if (cv.get_type() == Variant::COLOR) {
				theme->set_color(StringName(String(keys[i])), StringName(theme_type), Color(cv));
			}
		}
	}

	if (p_args.has("constants") && p_args["constants"].get_type() == Variant::DICTIONARY) {
		Dictionary consts = p_args["constants"];
		Array keys = consts.keys();
		for (int i = 0; i < keys.size(); i++) {
			theme->set_constant(StringName(String(keys[i])), StringName(theme_type), (int)consts[keys[i]]);
		}
	}

	if (p_args.has("font_sizes") && p_args["font_sizes"].get_type() == Variant::DICTIONARY) {
		Dictionary fsizes = p_args["font_sizes"];
		Array keys = fsizes.keys();
		for (int i = 0; i < keys.size(); i++) {
			theme->set_font_size(StringName(String(keys[i])), StringName(theme_type), (int)fsizes[keys[i]]);
		}
	}

	if (p_args.has("styleboxes") && p_args["styleboxes"].get_type() == Variant::DICTIONARY) {
		Dictionary sbs = p_args["styleboxes"];
		Array keys = sbs.keys();
		for (int i = 0; i < keys.size(); i++) {
			if (sbs[keys[i]].get_type() != Variant::DICTIONARY) {
				continue;
			}
			Dictionary cfg = sbs[keys[i]];
			Ref<StyleBoxFlat> sb;
			sb.instantiate();
			if (cfg.has("bg_color")) {
				sb->set_bg_color(Color(MCPCodec::json_to_variant(cfg["bg_color"], Variant::COLOR)));
			}
			if (cfg.has("border_color")) {
				sb->set_border_color(Color(MCPCodec::json_to_variant(cfg["border_color"], Variant::COLOR)));
			}
			if (cfg.has("border_width")) {
				sb->set_border_width_all((int)cfg["border_width"]);
			}
			if (cfg.has("corner_radius")) {
				sb->set_corner_radius_all((int)cfg["corner_radius"]);
			}
			if (cfg.has("content_margin")) {
				sb->set_content_margin_all((float)(double)cfg["content_margin"]);
			}
			if (cfg.has("shadow_size")) {
				sb->set_shadow_size((int)cfg["shadow_size"]);
			}
			if (cfg.has("shadow_color")) {
				sb->set_shadow_color(Color(MCPCodec::json_to_variant(cfg["shadow_color"], Variant::COLOR)));
			}
			theme->set_stylebox(StringName(String(keys[i])), StringName(theme_type), sb);
		}
	}

	if (!save_path.is_empty()) {
		Error serr = ResourceSaver::save(theme, save_path);
		if (serr != OK) {
			return MCPCodec::make_tool_error(vformat("Failed to save Theme '%s' (err=%d).", save_path, (int)serr));
		}
		if (EditorFileSystem::get_singleton()) {
			EditorFileSystem::get_singleton()->update_file(save_path);
		}
	}

	if (target_ctrl) {
		EditorUndoRedoManager *ur = EditorUndoRedoManager::get_singleton();
		Ref<Theme> prev = target_ctrl->get_theme();
		if (ur) {
			ur->create_action("MCP: Assign Theme");
			ur->add_do_property(target_ctrl, "theme", theme);
			ur->add_undo_property(target_ctrl, "theme", prev);
			ur->commit_action();
		} else {
			target_ctrl->set_theme(theme);
		}
	}

	Dictionary out;
	out["theme_type"] = theme_type;
	out["default_font_size"] = theme->get_default_font_size();
	if (!save_path.is_empty()) {
		out["saved_path"] = save_path;
	}
	if (target_ctrl) {
		out["assigned_node"] = String(EditorNode::get_singleton()->get_edited_scene()->get_path_to(target_ctrl));
	}
	return MCPCodec::make_tool_ok(out);
}

// ============================================================================
// 9. Editor 2D/3D Viewport Grid, Snap & Gizmo Settings
// ============================================================================
static Dictionary _tool_get_editor_viewport_settings(const Dictionary &p_args, void *p_userdata) {
	Dictionary out;
	if (CanvasItemEditor::get_singleton()) {
		out["editor_2d"] = MCPCodec::variant_to_json(CanvasItemEditor::get_singleton()->get_state());
	}
	if (Node3DEditor::get_singleton()) {
		Node3DEditor *n3d = Node3DEditor::get_singleton();
		Dictionary d3;
		d3["state"] = MCPCodec::variant_to_json(n3d->get_state());
		d3["snap_enabled"] = n3d->is_snap_enabled();
		d3["translate_snap"] = n3d->get_translate_snap();
		d3["rotate_snap"] = n3d->get_rotate_snap();
		d3["scale_snap"] = n3d->get_scale_snap();
		d3["gizmo_visible"] = n3d->is_gizmo_visible();
		out["editor_3d"] = d3;
	}
	return MCPCodec::make_tool_ok(out);
}

static Dictionary _tool_set_editor_viewport_settings(const Dictionary &p_args, void *p_userdata) {
	Dictionary updated;
	if (p_args.has("editor_2d") && p_args["editor_2d"].get_type() == Variant::DICTIONARY && CanvasItemEditor::get_singleton()) {
		Dictionary state = CanvasItemEditor::get_singleton()->get_state();
		Dictionary patch = p_args["editor_2d"];
		Array keys = patch.keys();
		for (int i = 0; i < keys.size(); i++) {
			String k = keys[i];
			Variant::Type hint = state.has(k) ? state[k].get_type() : Variant::NIL;
			state[k] = MCPCodec::json_to_variant(patch[k], hint);
		}
		CanvasItemEditor::get_singleton()->set_state(state);
		updated["editor_2d"] = MCPCodec::variant_to_json(CanvasItemEditor::get_singleton()->get_state());
	}
	if (p_args.has("editor_3d") && p_args["editor_3d"].get_type() == Variant::DICTIONARY && Node3DEditor::get_singleton()) {
		Dictionary state = Node3DEditor::get_singleton()->get_state();
		Dictionary patch = p_args["editor_3d"];
		Array keys = patch.keys();
		for (int i = 0; i < keys.size(); i++) {
			String k = keys[i];
			Variant::Type hint = state.has(k) ? state[k].get_type() : Variant::NIL;
			state[k] = MCPCodec::json_to_variant(patch[k], hint);
		}
		Node3DEditor::get_singleton()->set_state(state);
		updated["editor_3d"] = MCPCodec::variant_to_json(Node3DEditor::get_singleton()->get_state());
	}
	if (updated.is_empty()) {
		return MCPCodec::make_tool_error("Provide 'editor_2d' and/or 'editor_3d' dictionaries of state keys (call get_editor_viewport_settings first to inspect available keys).");
	}
	return MCPCodec::make_tool_ok(updated);
}

// ============================================================================
// 10. In-Editor Navigation Baking & Mesh Collision Generation
// ============================================================================
static Dictionary _tool_bake_navigation(const Dictionary &p_args, void *p_userdata) {
	String err;
	Node *node = _resolve_scene_node(p_args.get("node_path", ""), &err);
	if (!node) {
		return MCPCodec::make_tool_error(err);
	}

	if (NavigationRegion2D *nav2d = Object::cast_to<NavigationRegion2D>(node)) {
		if (nav2d->get_navigation_polygon().is_null()) {
			Ref<NavigationPolygon> poly;
			poly.instantiate();
			nav2d->set_navigation_polygon(poly);
		}
		nav2d->bake_navigation_polygon(false);
		Dictionary out;
		out["node_path"] = String(EditorNode::get_singleton()->get_edited_scene()->get_path_to(node));
		out["type"] = "NavigationRegion2D";
		out["polygon_count"] = nav2d->get_navigation_polygon()->get_polygon_count();
		out["baked"] = true;
		return MCPCodec::make_tool_ok(out);
	}

	if (NavigationRegion3D *nav3d = Object::cast_to<NavigationRegion3D>(node)) {
		if (nav3d->get_navigation_mesh().is_null()) {
			Ref<NavigationMesh> nmesh;
			nmesh.instantiate();
			nav3d->set_navigation_mesh(nmesh);
		}
		nav3d->bake_navigation_mesh(false);
		Dictionary out;
		out["node_path"] = String(EditorNode::get_singleton()->get_edited_scene()->get_path_to(node));
		out["type"] = "NavigationRegion3D";
		out["polygon_count"] = nav3d->get_navigation_mesh()->get_polygon_count();
		out["baked"] = true;
		return MCPCodec::make_tool_ok(out);
	}

	return MCPCodec::make_tool_error(vformat("Node '%s' is '%s'; expected NavigationRegion2D or NavigationRegion3D.", node->get_name(), node->get_class()));
}

static Dictionary _tool_generate_collision_from_mesh(const Dictionary &p_args, void *p_userdata) {
	String err;
	Node *node = _resolve_scene_node(p_args.get("node_path", ""), &err);
	if (!node) {
		return MCPCodec::make_tool_error(err);
	}
	MeshInstance3D *mi = Object::cast_to<MeshInstance3D>(node);
	if (!mi) {
		return MCPCodec::make_tool_error(vformat("Node '%s' is '%s', expected MeshInstance3D.", node->get_name(), node->get_class()));
	}
	Ref<Mesh> mesh = mi->get_mesh();
	if (mesh.is_null()) {
		return MCPCodec::make_tool_error("MeshInstance3D has no Mesh assigned.");
	}

	String mode = String(p_args.get("mode", "trimesh")).to_lower();
	Ref<Shape3D> shape;
	if (mode == "trimesh") {
		shape = mesh->create_trimesh_shape();
	} else if (mode == "convex") {
		shape = mesh->create_convex_shape(true, false);
	} else if (mode == "simplified_convex") {
		shape = mesh->create_convex_shape(true, true);
	} else {
		return MCPCodec::make_tool_error("Invalid 'mode'. Use: trimesh, convex, or simplified_convex.");
	}
	if (shape.is_null()) {
		return MCPCodec::make_tool_error("Failed to generate collision shape from mesh.");
	}

	Node *scene_root = EditorNode::get_singleton()->get_edited_scene();
	bool create_static_body = (bool)p_args.get("create_static_body", true);
	EditorUndoRedoManager *ur = EditorUndoRedoManager::get_singleton();

	CollisionShape3D *col = memnew(CollisionShape3D);
	col->set_name("CollisionShape3D");
	col->set_shape(shape);

	if (create_static_body) {
		StaticBody3D *sb = memnew(StaticBody3D);
		sb->set_name(String(mi->get_name()) + "_col");
		if (ur) {
			ur->create_action("MCP: Create Collision Body From Mesh");
			ur->add_do_method(mi, "add_child", sb, true);
			ur->add_do_method(sb, "set_owner", scene_root);
			ur->add_do_method(sb, "add_child", col, true);
			ur->add_do_method(col, "set_owner", scene_root);
			ur->add_do_reference(sb);
			ur->add_do_reference(col);
			ur->add_undo_method(mi, "remove_child", sb);
			ur->commit_action();
		} else {
			mi->add_child(sb, true);
			sb->set_owner(scene_root);
			sb->add_child(col, true);
			col->set_owner(scene_root);
		}
		Dictionary out;
		out["mode"] = mode;
		out["static_body_path"] = String(scene_root->get_path_to(sb));
		out["collision_shape_path"] = String(scene_root->get_path_to(col));
		out["shape_class"] = shape->get_class();
		return MCPCodec::make_tool_ok(out);
	} else {
		if (ur) {
			ur->create_action("MCP: Create CollisionShape3D From Mesh");
			ur->add_do_method(mi, "add_child", col, true);
			ur->add_do_method(col, "set_owner", scene_root);
			ur->add_do_reference(col);
			ur->add_undo_method(mi, "remove_child", col);
			ur->commit_action();
		} else {
			mi->add_child(col, true);
			col->set_owner(scene_root);
		}
		Dictionary out;
		out["mode"] = mode;
		out["collision_shape_path"] = String(scene_root->get_path_to(col));
		out["shape_class"] = shape->get_class();
		return MCPCodec::make_tool_ok(out);
	}
}

} // namespace

void MCPToolsSubsystems::register_tools(MCPProtocol *p_protocol) {
	// TileMapLayer & TileSet (2D)
	{
		Dictionary props;
		props["node_path"] = MCPCodec::schema_prop("string", "Path to the TileMapLayer node in the edited scene.");
		props["include_cells"] = MCPCodec::schema_prop("boolean", "Include individual used cell entries (default: false).");
		props["max_cells"] = MCPCodec::schema_prop("integer", "Max cells returned when include_cells=true (default: 500).");
		p_protocol->register_tool(
				"get_tilemap_info",
				"Inspect a 2D TileMapLayer node: its TileSet tile_size, atlas sources, physics/terrain/navigation layers, and used cells.",
				MCPCodec::schema_object(props, Array{ "node_path" }),
				&_tool_get_tilemap_info);
	}
	{
		Dictionary props;
		props["node_path"] = MCPCodec::schema_prop("string", "Path to the TileMapLayer node.");
		props["action"] = MCPCodec::schema_enum(Array{ "set", "erase", "fill_rect", "terrain_connect", "clear" }, "TileMapLayer edit action.");
		props["cells"] = MCPCodec::schema_array("object", "For 'set': [{coords:[x,y], source_id, atlas_coords:[ax,ay], alternative_tile?}]. For 'erase'/'terrain_connect': [[x,y], ...].");
		props["from"] = MCPCodec::schema_array("integer", "For 'fill_rect': start [x, y].");
		props["to"] = MCPCodec::schema_array("integer", "For 'fill_rect': end [x, y].");
		props["source_id"] = MCPCodec::schema_prop("integer", "For 'fill_rect': TileSet source id (default: 0).");
		props["atlas_coords"] = MCPCodec::schema_array("integer", "For 'fill_rect': atlas [ax, ay] (default: [0,0]).");
		props["alternative_tile"] = MCPCodec::schema_prop("integer", "For 'fill_rect': alternative tile id (default: 0).");
		props["terrain_set"] = MCPCodec::schema_prop("integer", "For 'terrain_connect': terrain set index.");
		props["terrain"] = MCPCodec::schema_prop("integer", "For 'terrain_connect': terrain index.");
		p_protocol->register_tool(
				"edit_tilemap_cells",
				"Paint, erase, rectangle-fill, terrain-connect, or clear cells on a 2D TileMapLayer node (with Undo/Redo).",
				MCPCodec::schema_object(props, Array{ "node_path", "action" }),
				&_tool_edit_tilemap_cells);
	}
	{
		Dictionary props;
		props["node_path"] = MCPCodec::schema_prop("string", "Optional TileMapLayer node to assign/modify its TileSet.");
		props["save_path"] = MCPCodec::schema_prop("string", "Optional res://...tres path to load/save the TileSet.");
		props["tile_size"] = MCPCodec::schema_array("integer", "Tile size in pixels [w, h] (e.g. [16, 16]).");
		props["atlas_texture_path"] = MCPCodec::schema_prop("string", "Optional Texture2D path (res://...) to add as a TileSetAtlasSource.");
		props["texture_region_size"] = MCPCodec::schema_array("integer", "Optional atlas cell size [w, h] (defaults to tile_size).");
		props["auto_create_tiles"] = MCPCodec::schema_prop("boolean", "Auto-create tiles for the entire atlas grid (default: true).");
		props["add_physics_layer"] = MCPCodec::schema_prop("boolean", "Add a physics layer to the TileSet.");
		props["add_navigation_layer"] = MCPCodec::schema_prop("boolean", "Add a navigation layer to the TileSet.");
		p_protocol->register_tool(
				"configure_tileset",
				"Create or configure a 2D TileSet resource, add a TileSetAtlasSource from a texture, auto-create atlas tiles, and assign it to a TileMapLayer.",
				MCPCodec::schema_object(props),
				&_tool_configure_tileset);
	}

	// GridMap & MeshLibrary (3D)
	{
		Dictionary props;
		props["node_path"] = MCPCodec::schema_prop("string", "Path to the 3D GridMap node.");
		props["include_cells"] = MCPCodec::schema_prop("boolean", "Include individual used cell entries (default: false).");
		props["max_cells"] = MCPCodec::schema_prop("integer", "Max cells to return (default: 500).");
		p_protocol->register_tool(
				"get_gridmap_info",
				"Inspect a 3D GridMap node: cell_size, MeshLibrary items, and used cells.",
				MCPCodec::schema_object(props, Array{ "node_path" }),
				&_tool_get_gridmap_info);
	}
	{
		Dictionary props;
		props["node_path"] = MCPCodec::schema_prop("string", "Path to the 3D GridMap node.");
		props["action"] = MCPCodec::schema_enum(Array{ "set", "erase", "fill_box", "clear" }, "GridMap edit action.");
		props["cells"] = MCPCodec::schema_array("object", "For 'set': [{coords:[x,y,z], item, orientation?}]. For 'erase': [[x,y,z], ...].");
		props["from"] = MCPCodec::schema_array("integer", "For 'fill_box': start [x, y, z].");
		props["to"] = MCPCodec::schema_array("integer", "For 'fill_box': end [x, y, z].");
		props["item"] = MCPCodec::schema_prop("integer", "For 'fill_box': MeshLibrary item id.");
		props["orientation"] = MCPCodec::schema_prop("integer", "For 'fill_box': orthogonal orientation index 0..23 (default: 0).");
		p_protocol->register_tool(
				"edit_gridmap_cells",
				"Place, erase, box-fill, or clear 3D cells on a GridMap node.",
				MCPCodec::schema_object(props, Array{ "node_path", "action" }),
				&_tool_edit_gridmap_cells);
	}
	{
		Dictionary props;
		props["path"] = MCPCodec::schema_prop("string", "MeshLibrary resource path (e.g. 'res://assets/world.meshlib').");
		props["action"] = MCPCodec::schema_enum(Array{ "list", "add_item", "remove_item" }, "Operation (default: list).");
		props["item_id"] = MCPCodec::schema_prop("integer", "Item ID (auto-assigned if omitted on add_item).");
		props["name"] = MCPCodec::schema_prop("string", "Item name (for add_item).");
		props["mesh_path"] = MCPCodec::schema_prop("string", "Mesh resource path res://... (for add_item).");
		props["generate_trimesh_collision"] = MCPCodec::schema_prop("boolean", "Auto-generate trimesh collision shape from mesh (default: false).");
		p_protocol->register_tool(
				"configure_mesh_library",
				"List, add, or remove items in a 3D MeshLibrary resource and save it.",
				MCPCodec::schema_object(props, Array{ "path" }),
				&_tool_configure_mesh_library);
	}

	// AudioServer & Audio Bus Layout
	p_protocol->register_tool(
			"get_audio_buses",
			"List all AudioServer buses (index, name, volume_db, mute, solo, send target, and attached AudioEffects with properties).",
			MCPCodec::schema_object(Dictionary()),
			&_tool_get_audio_buses);

	{
		Dictionary props;
		props["action"] = MCPCodec::schema_enum(Array{ "add", "remove", "configure", "rename", "add_effect", "remove_effect", "configure_effect", "save" }, "Audio bus management action.");
		props["bus_index"] = MCPCodec::schema_prop("integer", "Target audio bus index.");
		props["bus_name"] = MCPCodec::schema_prop("string", "Target audio bus name (alternative to bus_index).");
		props["name"] = MCPCodec::schema_prop("string", "Name for newly added bus.");
		props["new_name"] = MCPCodec::schema_prop("string", "New name when renaming/configuring a bus.");
		props["volume_db"] = MCPCodec::schema_prop("number", "Bus volume in dB.");
		props["mute"] = MCPCodec::schema_prop("boolean", "Mute bus.");
		props["solo"] = MCPCodec::schema_prop("boolean", "Solo bus.");
		props["send"] = MCPCodec::schema_prop("string", "Send target bus name (e.g. 'Master').");
		props["effect_class"] = MCPCodec::schema_prop("string", "AudioEffect subclass name (e.g. 'AudioEffectReverb', 'AudioEffectCompressor').");
		props["effect_index"] = MCPCodec::schema_prop("integer", "Effect index on bus.");
		props["enabled"] = MCPCodec::schema_prop("boolean", "Enable/disable effect.");
		props["properties"] = MCPCodec::schema_prop("object", "Dictionary of effect properties to set.");
		props["save_layout"] = MCPCodec::schema_prop("boolean", "Save updated AudioBusLayout to disk (default: true).");
		props["layout_path"] = MCPCodec::schema_prop("string", "Optional custom layout save path (defaults to project default_bus_layout).");
		p_protocol->register_tool(
				"manage_audio_bus",
				"Add, remove, rename, or configure AudioServer buses and AudioEffects, and persist the AudioBusLayout resource.",
				MCPCodec::schema_object(props, Array{ "action" }),
				&_tool_manage_audio_bus);
	}

	// Shaders & Materials
	{
		Dictionary props;
		props["shader_path"] = MCPCodec::schema_prop("string", "Shader resource path (e.g. 'res://shaders/water.gdshader').");
		props["node_path"] = MCPCodec::schema_prop("string", "Alternatively, node path with a ShaderMaterial assigned.");
		props["material_property"] = MCPCodec::schema_prop("string", "Material property name on node (default: 'material' or 'material_override').");
		props["include_code"] = MCPCodec::schema_prop("boolean", "Include full shader source code (default: true).");
		p_protocol->register_tool(
				"inspect_shader",
				"Inspect a Godot shader (.gdshader) or node's ShaderMaterial: shader mode, uniform list (with types/hints/current values), and source code.",
				MCPCodec::schema_object(props),
				&_tool_inspect_shader);
	}
	{
		Dictionary props;
		props["material_type"] = MCPCodec::schema_prop("string", "Material class: ShaderMaterial (default), StandardMaterial3D, ORMMaterial3D, CanvasItemMaterial.");
		props["shader_path"] = MCPCodec::schema_prop("string", "Optional .gdshader path to load or write.");
		props["shader_code"] = MCPCodec::schema_prop("string", "Optional GDShader source code to write/compile.");
		props["shader_params"] = MCPCodec::schema_prop("object", "Dictionary of shader uniform values to set on ShaderMaterial.");
		props["properties"] = MCPCodec::schema_prop("object", "Dictionary of Material properties (e.g. albedo_color, roughness, metallic, emission_enabled).");
		props["save_path"] = MCPCodec::schema_prop("string", "Optional res://...tres path to save the Material.");
		props["node_path"] = MCPCodec::schema_prop("string", "Optional node path to assign the Material to (with Undo/Redo).");
		props["material_property"] = MCPCodec::schema_prop("string", "Target property on node (defaults to 'material_override' for 3D or 'material' for 2D/UI).");
		p_protocol->register_tool(
				"create_or_edit_material",
				"Create or edit a ShaderMaterial / StandardMaterial3D / CanvasItemMaterial, write GDShader code, set shader uniforms or PBR properties, save, and optionally assign to a node.",
				MCPCodec::schema_object(props),
				&_tool_create_or_edit_material);
	}

	// Editor Addon Plugins
	p_protocol->register_tool(
			"list_editor_plugins",
			"List all editor addon plugins found in res://addons/*/plugin.cfg with metadata and enabled/disabled status.",
			MCPCodec::schema_object(Dictionary()),
			&_tool_list_editor_plugins);

	{
		Dictionary props;
		props["addon"] = MCPCodec::schema_prop("string", "Addon directory name under res://addons/ or full path to plugin.cfg.");
		props["enabled"] = MCPCodec::schema_prop("boolean", "True to enable, false to disable.");
		p_protocol->register_tool(
				"set_editor_plugin_enabled",
				"Enable or disable an editor addon plugin (same as Project Settings -> Plugins).",
				MCPCodec::schema_object(props, Array{ "addon", "enabled" }),
				&_tool_set_editor_plugin_enabled);
	}

	// Asset Import Settings & Reimport
	{
		Dictionary props;
		props["path"] = MCPCodec::schema_prop("string", "Asset path (e.g. 'res://sprites/hero.png').");
		p_protocol->register_tool(
				"get_import_settings",
				"Read an asset's .import configuration (importer type, UID, and all import parameters).",
				MCPCodec::schema_object(props, Array{ "path" }),
				&_tool_get_import_settings);
	}
	{
		Dictionary props;
		props["path"] = MCPCodec::schema_prop("string", "Asset path (e.g. 'res://sprites/hero.png').");
		props["params"] = MCPCodec::schema_prop("object", "Dictionary of [params] keys and values to update in the .import file.");
		props["reimport"] = MCPCodec::schema_prop("boolean", "Trigger EditorFileSystem reimport immediately (default: true).");
		p_protocol->register_tool(
				"set_import_settings",
				"Update an asset's .import settings (e.g. texture compression, mipmaps, audio looping) and trigger an in-editor reimport.",
				MCPCodec::schema_object(props, Array{ "path", "params" }),
				&_tool_set_import_settings);
	}

	// Layer Names
	{
		Dictionary props;
		props["category"] = MCPCodec::schema_enum(Array{ "2d_render", "3d_render", "2d_physics", "3d_physics", "2d_navigation", "3d_navigation", "avoidance" }, "Optional filter for a specific layer category.");
		p_protocol->register_tool(
				"get_layer_names",
				"List configured project layer names for 2D/3D Physics, Render, Navigation, and Avoidance layers.",
				MCPCodec::schema_object(props),
				&_tool_get_layer_names);
	}
	{
		Dictionary props;
		props["category"] = MCPCodec::schema_enum(Array{ "2d_render", "3d_render", "2d_physics", "3d_physics", "2d_navigation", "3d_navigation", "avoidance" }, "Layer category.");
		props["layer"] = MCPCodec::schema_prop("integer", "1-based layer number (1..32).");
		props["name"] = MCPCodec::schema_prop("string", "Layer name (empty string clears the name).");
		p_protocol->register_tool(
				"set_layer_name",
				"Set or clear a named layer in Project Settings (e.g. 2D/3D physics collision layer names) and save project.godot.",
				MCPCodec::schema_object(props, Array{ "category", "layer", "name" }),
				&_tool_set_layer_name);
	}

	// UI Theme & StyleBoxFlat
	{
		Dictionary props;
		props["path"] = MCPCodec::schema_prop("string", "Theme resource path (res://...tres).");
		props["node_path"] = MCPCodec::schema_prop("string", "Alternatively, a Control node path to inspect its assigned Theme.");
		p_protocol->register_tool(
				"inspect_theme",
				"Inspect a UI Theme resource: default font size and all configured types, colors, constants, font sizes, and styleboxes.",
				MCPCodec::schema_object(props),
				&_tool_inspect_theme);
	}
	{
		Dictionary props;
		props["save_path"] = MCPCodec::schema_prop("string", "Optional res://...tres path to load/save the Theme.");
		props["node_path"] = MCPCodec::schema_prop("string", "Optional Control node path to assign/edit its Theme (with Undo/Redo).");
		props["default_font_size"] = MCPCodec::schema_prop("integer", "Optional default font size for the Theme.");
		props["theme_type"] = MCPCodec::schema_prop("string", "Target Control theme type (e.g. 'Button', 'Panel', 'Label'; default: 'Button').");
		props["colors"] = MCPCodec::schema_prop("object", "Map of color_name -> '#rrggbb' or '#rrggbbaa'.");
		props["constants"] = MCPCodec::schema_prop("object", "Map of constant_name -> integer.");
		props["font_sizes"] = MCPCodec::schema_prop("object", "Map of font_size_name -> integer.");
		props["styleboxes"] = MCPCodec::schema_prop("object", "Map of stylebox_name -> {bg_color, border_color, border_width, corner_radius, content_margin, shadow_size, shadow_color} (creates StyleBoxFlat).");
		p_protocol->register_tool(
				"edit_theme",
				"Create or modify a UI Theme resource (colors, constants, font sizes, StyleBoxFlat panels/buttons), save it, and optionally assign it to a Control node.",
				MCPCodec::schema_object(props),
				&_tool_edit_theme);
	}

	// Editor 2D/3D Viewport Grid, Snap & Gizmos
	p_protocol->register_tool(
			"get_editor_viewport_settings",
			"Read 2D (CanvasItemEditor) and 3D (Node3DEditor) viewport state: grid, snap settings, zoom/offset, rulers, guides, and gizmo visibility.",
			MCPCodec::schema_object(Dictionary()),
			&_tool_get_editor_viewport_settings);

	{
		Dictionary props;
		props["editor_2d"] = MCPCodec::schema_prop("object", "Dictionary of CanvasItemEditor state keys to patch (e.g. zoom, ofs, grid_step, grid_offset, snap_grid, snap_pixel, show_grid).");
		props["editor_3d"] = MCPCodec::schema_prop("object", "Dictionary of Node3DEditor state keys to patch (e.g. snap_enabled, translate_snap, rotate_snap, scale_snap).");
		p_protocol->register_tool(
				"set_editor_viewport_settings",
				"Update 2D and/or 3D editor viewport settings (grid, snapping, zoom, offset, guides, gizmos).",
				MCPCodec::schema_object(props),
				&_tool_set_editor_viewport_settings);
	}

	// Navigation Baking & Mesh Collision Generation
	{
		Dictionary props;
		props["node_path"] = MCPCodec::schema_prop("string", "Path to a NavigationRegion2D or NavigationRegion3D node.");
		p_protocol->register_tool(
				"bake_navigation",
				"Bake the navigation polygon (2D) or navigation mesh (3D) of a NavigationRegion2D / NavigationRegion3D directly inside the editor.",
				MCPCodec::schema_object(props, Array{ "node_path" }),
				&_tool_bake_navigation);
	}
	{
		Dictionary props;
		props["node_path"] = MCPCodec::schema_prop("string", "Path to a MeshInstance3D node.");
		props["mode"] = MCPCodec::schema_enum(Array{ "trimesh", "convex", "simplified_convex" }, "Collision shape generation mode (default: trimesh).");
		props["create_static_body"] = MCPCodec::schema_prop("boolean", "Wrap CollisionShape3D inside a new StaticBody3D child (default: true).");
		p_protocol->register_tool(
				"generate_collision_from_mesh",
				"Generate a Trimesh, Convex, or Simplified Convex CollisionShape3D (and optional StaticBody3D) directly from a MeshInstance3D's mesh (with Undo/Redo).",
				MCPCodec::schema_object(props, Array{ "node_path" }),
				&_tool_generate_collision_from_mesh);
	}
}
