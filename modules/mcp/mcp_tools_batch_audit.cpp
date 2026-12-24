/**************************************************************************/
/*  mcp_tools_batch_audit.cpp                                             */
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

#include "mcp_tools_batch_audit.h"

#include "mcp_protocol.h"
#include "mcp_variant_codec.h"

#include "core/config/project_settings.h"
#include "core/io/dir_access.h"
#include "core/io/file_access.h"
#include "core/io/json.h"
#include "core/io/resource_loader.h"
#include "core/object/class_db.h"
#include "core/object/script_language.h"

namespace {

static void _collect_project_files(const String &p_dir, bool p_include_addons, Vector<String> &r_files, int p_depth = 0) {
	if (p_depth > 20 || r_files.size() >= 5000) {
		return;
	}
	Ref<DirAccess> da = DirAccess::open(p_dir);
	if (da.is_null()) {
		return;
	}
	da->list_dir_begin();
	String item = da->get_next();
	while (!item.is_empty()) {
		if (item != "." && item != "..") {
			if (da->current_is_dir()) {
				if (!item.begins_with(".") && (p_include_addons || item != "addons")) {
					String sub = p_dir.ends_with("/") ? (p_dir + item) : (p_dir + "/" + item);
					_collect_project_files(sub, p_include_addons, r_files, p_depth + 1);
				}
			} else {
				String full = p_dir.ends_with("/") ? (p_dir + item) : (p_dir + "/" + item);
				r_files.push_back(full);
			}
		}
		item = da->get_next();
	}
	da->list_dir_end();
}

static Variant _unwrap_tool_content(const Dictionary &p_raw_result) {
	if (!p_raw_result.has("content") || p_raw_result["content"].get_type() != Variant::ARRAY) {
		return p_raw_result;
	}
	Array content = p_raw_result["content"];
	if (content.size() == 1 && content[0].get_type() == Variant::DICTIONARY) {
		Dictionary item = content[0];
		if (String(item.get("type", "")) == "text") {
			String text = String(item.get("text", ""));
			Ref<JSON> json;
			json.instantiate();
			if (json->parse(text) == OK) {
				return json->get_data();
			}
			return text;
		}
	}
	return content;
}

// 1. batch_operations
static Dictionary _tool_batch_operations(const Dictionary &p_args, void *p_userdata) {
	MCPProtocol *protocol = static_cast<MCPProtocol *>(p_userdata);
	if (!protocol) {
		return MCPCodec::make_tool_error("MCPProtocol instance unavailable.");
	}

	if (!p_args.has("operations") || p_args["operations"].get_type() != Variant::ARRAY) {
		return MCPCodec::make_tool_error("Missing required 'operations' array.");
	}
	Array ops = p_args["operations"];
	if (ops.is_empty()) {
		return MCPCodec::make_tool_error("'operations' array must not be empty.");
	}
	if (ops.size() > 100) {
		return MCPCodec::make_tool_error("Maximum 100 operations per batch_operations call.");
	}

	bool stop_on_error = (bool)p_args.get("stop_on_error", true);

	Array results;
	int succeeded = 0;
	int failed = 0;
	int skipped = 0;
	bool halted = false;

	for (int i = 0; i < ops.size(); i++) {
		if (halted) {
			skipped++;
			continue;
		}
		if (ops[i].get_type() != Variant::DICTIONARY) {
			Dictionary step_res;
			step_res["index"] = i;
			step_res["ok"] = false;
			step_res["error"] = "Operation entry must be an object with 'tool' and 'arguments'.";
			results.push_back(step_res);
			failed++;
			if (stop_on_error) {
				halted = true;
			}
			continue;
		}

		Dictionary op = ops[i];
		String tool_name = String(op.get("tool", op.get("name", ""))).strip_edges();
		Dictionary op_args;
		if (op.has("arguments") && op["arguments"].get_type() == Variant::DICTIONARY) {
			op_args = op["arguments"];
		} else if (op.has("args") && op["args"].get_type() == Variant::DICTIONARY) {
			op_args = op["args"];
		}

		Dictionary step_res;
		step_res["index"] = i;
		if (op.has("id")) {
			step_res["id"] = op["id"];
		}
		step_res["tool"] = tool_name;

		if (tool_name.is_empty()) {
			step_res["ok"] = false;
			step_res["error"] = "Missing 'tool' name.";
			results.push_back(step_res);
			failed++;
			if (stop_on_error) {
				halted = true;
			}
			continue;
		}
		if (tool_name == "batch_operations") {
			step_res["ok"] = false;
			step_res["error"] = "Nested batch_operations calls are not allowed.";
			results.push_back(step_res);
			failed++;
			if (stop_on_error) {
				halted = true;
			}
			continue;
		}

		Dictionary raw = protocol->call_tool_direct(tool_name, op_args);
		bool is_err = (bool)raw.get("isError", false);
		step_res["ok"] = !is_err;
		if (is_err) {
			step_res["error"] = _unwrap_tool_content(raw);
			failed++;
			if (stop_on_error) {
				halted = true;
			}
		} else {
			step_res["result"] = _unwrap_tool_content(raw);
			succeeded++;
		}
		results.push_back(step_res);
	}

	Dictionary out;
	out["total"] = ops.size();
	out["succeeded"] = succeeded;
	out["failed"] = failed;
	out["skipped"] = skipped;
	out["results"] = results;
	return MCPCodec::make_tool_ok(out);
}

// 2. audit_project
static Dictionary _tool_audit_project(const Dictionary &p_args, void *p_userdata) {
	bool check_scripts = (bool)p_args.get("check_scripts", true);
	bool check_references = (bool)p_args.get("check_references", true);
	bool include_addons = (bool)p_args.get("include_addons", false);
	int max_issues = CLAMP((int)p_args.get("max_issues", 100), 1, 500);

	Vector<String> files;
	_collect_project_files("res://", include_addons, files);

	Array script_errors;
	Array broken_refs;
	Array project_issues;

	int scripts_checked = 0;
	int scenes_resources_checked = 0;

	// 1. Check ProjectSettings (main_scene, autoloads, enabled plugins).
	ProjectSettings *ps = ProjectSettings::get_singleton();
	if (ps) {
		String main_scene = String(ps->get_setting_with_override("application/run/main_scene"));
		if (main_scene.is_empty()) {
			Dictionary iss;
			iss["severity"] = "warning";
			iss["category"] = "main_scene";
			iss["message"] = "No main scene is configured (application/run/main_scene).";
			project_issues.push_back(iss);
		} else if (!ResourceLoader::exists(main_scene) && !FileAccess::exists(main_scene)) {
			Dictionary iss;
			iss["severity"] = "error";
			iss["category"] = "main_scene";
			iss["path"] = main_scene;
			iss["message"] = vformat("Configured main_scene does not exist: %s", main_scene);
			project_issues.push_back(iss);
		}

		List<PropertyInfo> props;
		ps->get_property_list(&props);
		for (const PropertyInfo &pi : props) {
			if (pi.name.begins_with("autoload/")) {
				String val = String(ps->get_setting(pi.name));
				String path = val.begins_with("*") ? val.substr(1) : val;
				if (!path.is_empty() && !ResourceLoader::exists(path) && !FileAccess::exists(path)) {
					Dictionary iss;
					iss["severity"] = "error";
					iss["category"] = "autoload";
					iss["name"] = pi.name.substr(9);
					iss["path"] = path;
					iss["message"] = vformat("Autoload '%s' target does not exist: %s", pi.name.substr(9), path);
					project_issues.push_back(iss);
				}
			}
		}

		if (ps->has_setting("editor_plugins/enabled")) {
			PackedStringArray plugins = ps->get_setting("editor_plugins/enabled");
			for (int i = 0; i < plugins.size(); i++) {
				String p = plugins[i];
				if (!FileAccess::exists(p)) {
					Dictionary iss;
					iss["severity"] = "warning";
					iss["category"] = "plugin";
					iss["path"] = p;
					iss["message"] = vformat("Enabled editor plugin config missing: %s", p);
					project_issues.push_back(iss);
				}
			}
		}
	}

	// 2. Check .gd scripts and .tscn/.tres ext_resource references.
	for (int i = 0; i < files.size(); i++) {
		const String &path = files[i];
		String ext = path.get_extension().to_lower();

		if (check_scripts && ext == "gd" && script_errors.size() < max_issues) {
			scripts_checked++;
			Error err = OK;
			String source = FileAccess::get_file_as_string(path, &err);
			if (err != OK) {
				Dictionary se;
				se["path"] = path;
				se["error"] = vformat("Could not read script (err=%d).", (int)err);
				script_errors.push_back(se);
				continue;
			}
			Variant script_var = ClassDB::instantiate("GDScript");
			Ref<Script> scr = script_var;
			if (scr.is_valid()) {
				scr->set_source_code(source);
				Error rerr = scr->reload(false);
				if (rerr != OK) {
					Dictionary se;
					se["path"] = path;
					se["error"] = vformat("GDScript syntax/compile error (err=%d). Run validate_gdscript or check get_editor_log for line details.", (int)rerr);
					script_errors.push_back(se);
				}
			}
		} else if (check_references && (ext == "tscn" || ext == "tres") && broken_refs.size() < max_issues) {
			scenes_resources_checked++;
			Error err = OK;
			String content = FileAccess::get_file_as_string(path, &err);
			if (err != OK) {
				continue;
			}
			PackedStringArray lines = content.split("\n");
			for (int ln = 0; ln < lines.size(); ln++) {
				const String &line = lines[ln];
				if (!line.begins_with("[ext_resource ")) {
					continue;
				}
				int pos = line.find("path=\"");
				if (pos < 0) {
					continue;
				}
				int start = pos + 6;
				int end = line.find("\"", start);
				if (end <= start) {
					continue;
				}
				String ref_path = line.substr(start, end - start);
				if (ref_path.begins_with("res://") && !FileAccess::exists(ref_path) && !ResourceLoader::exists(ref_path)) {
					Dictionary br;
					br["file"] = path;
					br["line"] = ln + 1;
					br["missing_path"] = ref_path;
					broken_refs.push_back(br);
					if (broken_refs.size() >= max_issues) {
						break;
					}
				}
			}
		}
	}

	Dictionary stats;
	stats["total_files_scanned"] = files.size();
	stats["scripts_checked"] = scripts_checked;
	stats["scenes_and_resources_checked"] = scenes_resources_checked;
	stats["script_error_count"] = script_errors.size();
	stats["broken_reference_count"] = broken_refs.size();
	stats["project_issue_count"] = project_issues.size();

	Dictionary out;
	out["healthy"] = script_errors.is_empty() && broken_refs.is_empty() && project_issues.is_empty();
	out["stats"] = stats;
	out["script_errors"] = script_errors;
	out["broken_references"] = broken_refs;
	out["project_issues"] = project_issues;
	return MCPCodec::make_tool_ok(out);
}

// 3. find_references
static Dictionary _tool_find_references(const Dictionary &p_args, void *p_userdata) {
	String query = String(p_args.get("query", "")).strip_edges();
	if (query.is_empty()) {
		return MCPCodec::make_tool_error("Missing required 'query' parameter.");
	}

	bool case_sensitive = (bool)p_args.get("case_sensitive", false);
	bool include_addons = (bool)p_args.get("include_addons", false);
	int max_results = CLAMP((int)p_args.get("max_results", 100), 1, 500);

	HashMap<String, bool> allowed_exts;
	if (p_args.has("extensions") && p_args["extensions"].get_type() == Variant::ARRAY) {
		Array exts = p_args["extensions"];
		for (int i = 0; i < exts.size(); i++) {
			String e = String(exts[i]).strip_edges().to_lower().trim_prefix(".");
			if (!e.is_empty()) {
				allowed_exts[e] = true;
			}
		}
	} else {
		allowed_exts["gd"] = true;
		allowed_exts["tscn"] = true;
		allowed_exts["tres"] = true;
		allowed_exts["gdshader"] = true;
		allowed_exts["gdshaderinc"] = true;
		allowed_exts["cfg"] = true;
		allowed_exts["godot"] = true;
		allowed_exts["json"] = true;
	}

	Vector<String> files;
	_collect_project_files("res://", include_addons, files);

	String q_cmp = case_sensitive ? query : query.to_lower();
	Array matches;
	int files_with_matches = 0;
	bool truncated = false;

	for (int i = 0; i < files.size(); i++) {
		const String &path = files[i];
		String ext = path.get_extension().to_lower();
		if (!allowed_exts.has(ext)) {
			continue;
		}
		Error err = OK;
		String content = FileAccess::get_file_as_string(path, &err);
		if (err != OK) {
			continue;
		}
		String hay = case_sensitive ? content : content.to_lower();
		if (!hay.contains(q_cmp)) {
			continue;
		}

		files_with_matches++;
		PackedStringArray lines = content.split("\n");
		for (int ln = 0; ln < lines.size(); ln++) {
			String line_cmp = case_sensitive ? lines[ln] : lines[ln].to_lower();
			if (line_cmp.contains(q_cmp)) {
				Dictionary m;
				m["path"] = path;
				m["line"] = ln + 1;
				String trimmed = lines[ln].strip_edges();
				if (trimmed.length() > 240) {
					trimmed = trimmed.substr(0, 240) + "...";
				}
				m["text"] = trimmed;
				matches.push_back(m);
				if (matches.size() >= max_results) {
					truncated = true;
					break;
				}
			}
		}
		if (truncated) {
			break;
		}
	}

	Dictionary out;
	out["query"] = query;
	out["match_count"] = matches.size();
	out["files_with_matches"] = files_with_matches;
	out["truncated"] = truncated;
	out["matches"] = matches;
	return MCPCodec::make_tool_ok(out);
}

} // namespace

void MCPToolsBatchAudit::register_tools(MCPProtocol *p_protocol) {
	using namespace MCPCodec;

	// 1. batch_operations
	{
		Dictionary props;
		Dictionary op_schema;
		op_schema["type"] = "object";
		op_schema["description"] = "Operation object: { tool: string, arguments: object, id?: string }.";
		Dictionary ops_arr;
		ops_arr["type"] = "array";
		ops_arr["items"] = op_schema;
		ops_arr["description"] = "Ordered list of MCP tool calls to execute in one request (max 100).";
		props["operations"] = ops_arr;
		props["stop_on_error"] = schema_prop("boolean", "Stop executing remaining operations if one fails (default true).");
		Array req;
		req.push_back("operations");
		p_protocol->register_tool("batch_operations", "Execute multiple MCP editor/scene/project/subsystem tool calls in a single batch round-trip (up to 100 operations). Ideal for building complex scenes, configuring many nodes/properties/signals/inputs, or running multi-step workflows quickly.", schema_object(props, req), _tool_batch_operations, p_protocol);
	}

	// 2. audit_project
	{
		Dictionary props;
		props["check_scripts"] = schema_prop("boolean", "Validate all .gd scripts for syntax/compile errors (default true).");
		props["check_references"] = schema_prop("boolean", "Scan .tscn and .tres files for broken ext_resource res:// paths (default true).");
		props["include_addons"] = schema_prop("boolean", "Include res://addons/ in the scan (default false).");
		props["max_issues"] = schema_prop("integer", "Max issues per category (default 100).");
		p_protocol->register_tool("audit_project", "Audit the entire Godot project for GDScript syntax/compile errors, broken res:// ext_resource references in scenes/resources, missing main_scene, broken autoloads, and invalid plugin configs.", schema_object(props), _tool_audit_project);
	}

	// 3. find_references
	{
		Dictionary props;
		props["query"] = schema_prop("string", "Text to search for: a res:// path, uid://, class/node name, signal, function, or symbol.");
		props["case_sensitive"] = schema_prop("boolean", "Case-sensitive match (default false).");
		props["include_addons"] = schema_prop("boolean", "Include res://addons/ (default false).");
		props["extensions"] = schema_array("string", "Optional list of file extensions to search (defaults to gd, tscn, tres, gdshader, cfg, godot, json).");
		props["max_results"] = schema_prop("integer", "Maximum matches to return (default 100, max 500).");
		Array req;
		req.push_back("query");
		p_protocol->register_tool("find_references", "Search across project scripts, scenes, resources, shaders, and project.godot for every reference to a file path, UID, class, signal, or symbol with file paths and line numbers.", schema_object(props, req), _tool_find_references);
	}
}
