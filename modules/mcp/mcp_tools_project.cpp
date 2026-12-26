/**************************************************************************/
/*  mcp_tools_project.cpp                                                 */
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

#include "mcp_tools_project.h"

#include "mcp_protocol.h"
#include "mcp_variant_codec.h"

#include "core/config/project_settings.h"
#include "core/crypto/crypto_core.h"
#include "core/input/input_event.h"
#include "core/input/input_map.h"
#include "core/io/dir_access.h"
#include "core/io/file_access.h"
#include "core/io/json.h"
#include "core/io/resource_loader.h"
#include "core/io/resource_saver.h"
#include "core/object/class_db.h"
#include "core/object/editor_language.h"
#include "core/object/script_language.h"
#include "core/os/keyboard.h"
#include "core/string/string_builder.h"
#include "editor/editor_interface.h"
#include "editor/file_system/editor_file_system.h"
#include "editor/script/script_editor_plugin.h"
#include "editor/settings/editor_autoload_settings.h"
#include "editor/settings/editor_settings.h"
#include "editor/settings/project_settings_editor.h"
#include "scene/main/node.h"

namespace MCPToolsProject {

static constexpr uint64_t MCP_MAX_IMPORT_ASSET_BYTES = 11 * 1024 * 1024;

static bool _is_safe_project_path(const String &p_path) {
	if (p_path.contains("..")) {
		return false;
	}
	return p_path.begins_with("res://") || p_path.begins_with("user://");
}

static void _collect_dir_entries(const String &p_dir_path, bool p_recursive, int p_depth, int p_max_depth, const String &p_ext_filter, bool p_include_hidden, Array &r_dirs, Array &r_files, int p_limit) {
	if (r_files.size() + r_dirs.size() >= p_limit) {
		return;
	}
	Ref<DirAccess> da = DirAccess::open(p_dir_path);
	if (da.is_null()) {
		return;
	}
	da->list_dir_begin();
	String item = da->get_next();
	while (!item.is_empty()) {
		if (r_files.size() + r_dirs.size() >= p_limit) {
			break;
		}
		if (item == "." || item == "..") {
			item = da->get_next();
			continue;
		}
		if (!p_include_hidden && item.begins_with(".")) {
			item = da->get_next();
			continue;
		}
		String full = p_dir_path.ends_with("/") ? (p_dir_path + item) : (p_dir_path + "/" + item);
		if (da->current_is_dir()) {
			r_dirs.push_back(full);
			if (p_recursive && (p_max_depth < 0 || p_depth < p_max_depth)) {
				_collect_dir_entries(full, true, p_depth + 1, p_max_depth, p_ext_filter, p_include_hidden, r_dirs, r_files, p_limit);
			}
		} else {
			if (p_ext_filter.is_empty() || item.get_extension().to_lower() == p_ext_filter) {
				r_files.push_back(full);
			}
		}
		item = da->get_next();
	}
	da->list_dir_end();
}

static Dictionary _tool_list_directory(const Dictionary &p_args, void *p_userdata) {
	String path = MCPCodec::normalize_res_path(String(p_args.get("path", "res://")));
	if (!_is_safe_project_path(path)) {
		return MCPCodec::make_tool_error("Path must stay inside res:// or user:// without '..'.");
	}
	bool recursive = p_args.get("recursive", false);
	int max_depth = p_args.has("max_depth") ? (int)p_args["max_depth"] : 4;
	String ext = String(p_args.get("extension", "")).trim_prefix(".").to_lower();
	bool include_hidden = p_args.get("include_hidden", false);
	int limit = p_args.has("limit") ? (int)p_args["limit"] : 500;

	Array dirs;
	Array files;
	_collect_dir_entries(path, recursive, 0, max_depth, ext, include_hidden, dirs, files, limit);

	Dictionary out;
	out["path"] = path;
	out["directories"] = dirs;
	out["files"] = files;
	return MCPCodec::make_tool_ok(out);
}

static void _search_recursive(const String &p_dir, const String &p_name_pat, const String &p_content_q, bool p_case_sensitive, const HashSet<String> &p_exts, int p_max_results, Array &r_results) {
	if (r_results.size() >= p_max_results) {
		return;
	}
	Ref<DirAccess> da = DirAccess::open(p_dir);
	if (da.is_null()) {
		return;
	}
	da->list_dir_begin();
	String item = da->get_next();
	while (!item.is_empty() && r_results.size() < p_max_results) {
		if (item == "." || item == ".." || item.begins_with(".")) {
			item = da->get_next();
			continue;
		}
		String full = p_dir.ends_with("/") ? (p_dir + item) : (p_dir + "/" + item);
		if (da->current_is_dir()) {
			_search_recursive(full, p_name_pat, p_content_q, p_case_sensitive, p_exts, p_max_results, r_results);
		} else {
			String ext = item.get_extension().to_lower();
			if (!p_exts.is_empty() && !p_exts.has(ext)) {
				item = da->get_next();
				continue;
			}
			bool name_ok = p_name_pat.is_empty() || (p_case_sensitive ? item.contains(p_name_pat) : item.to_lower().contains(p_name_pat.to_lower()));
			if (!name_ok) {
				item = da->get_next();
				continue;
			}
			if (p_content_q.is_empty()) {
				Dictionary m;
				m["path"] = full;
				r_results.push_back(m);
			} else {
				Ref<FileAccess> fa = FileAccess::open(full, FileAccess::READ);
				if (fa.is_valid() && fa->get_length() <= 2 * 1024 * 1024) {
					String content = fa->get_as_utf8_string();
					String needle = p_case_sensitive ? p_content_q : p_content_q.to_lower();
					PackedStringArray lines = content.split("\n");
					for (int i = 0; i < lines.size() && r_results.size() < p_max_results; i++) {
						String cmp = p_case_sensitive ? lines[i] : lines[i].to_lower();
						if (cmp.contains(needle)) {
							Dictionary m;
							m["path"] = full;
							m["line"] = i + 1;
							m["text"] = lines[i].strip_edges().substr(0, 240);
							r_results.push_back(m);
						}
					}
				}
			}
		}
		item = da->get_next();
	}
	da->list_dir_end();
}

static Dictionary _tool_search_files(const Dictionary &p_args, void *p_userdata) {
	String root = MCPCodec::normalize_res_path(String(p_args.get("path", "res://")));
	if (!_is_safe_project_path(root)) {
		return MCPCodec::make_tool_error("Invalid search root path.");
	}
	String name_pat = p_args.get("name_pattern", "");
	String content_q = p_args.get("content_query", "");
	bool case_sensitive = p_args.get("case_sensitive", false);
	int max_results = p_args.has("max_results") ? (int)p_args["max_results"] : 100;

	HashSet<String> exts;
	if (p_args.has("extensions") && p_args["extensions"].get_type() == Variant::ARRAY) {
		Array arr = p_args["extensions"];
		for (int i = 0; i < arr.size(); i++) {
			exts.insert(String(arr[i]).trim_prefix(".").to_lower());
		}
	} else if (!content_q.is_empty()) {
		// Default text extensions when grepping content.
		static const char *DEF_EXTS[] = { "gd", "tscn", "tres", "gdshader", "cfg", "godot", "json", "txt", "md", "csv", "cs", "shader", nullptr };
		for (int i = 0; DEF_EXTS[i] != nullptr; i++) {
			exts.insert(DEF_EXTS[i]);
		}
	}

	Array results;
	_search_recursive(root, name_pat, content_q, case_sensitive, exts, max_results, results);

	Dictionary out;
	out["count"] = results.size();
	out["results"] = results;
	return MCPCodec::make_tool_ok(out);
}

static Dictionary _tool_read_file(const Dictionary &p_args, void *p_userdata) {
	String path = MCPCodec::normalize_res_path(String(p_args.get("path", "")));
	if (!_is_safe_project_path(path) || path == "res://") {
		return MCPCodec::make_tool_error("Valid res:// or user:// file path is required.");
	}
	Error err = OK;
	Ref<FileAccess> fa = FileAccess::open(path, FileAccess::READ, &err);
	if (fa.is_null() || err != OK) {
		return MCPCodec::make_tool_error(vformat("Cannot open file '%s' (err=%d).", path, (int)err));
	}

	uint64_t fsize = fa->get_length();
	if (p_args.get("binary", false)) {
		if (fsize > 8 * 1024 * 1024) {
			return MCPCodec::make_tool_error("Binary file exceeds 8MB read limit.");
		}
		Vector<uint8_t> buf = fa->get_buffer(fsize);
		Dictionary out;
		out["path"] = path;
		out["size"] = (int64_t)fsize;
		out["base64"] = CryptoCore::b64_encode_str(buf.ptr(), buf.size());
		return MCPCodec::make_tool_ok(out);
	}

	String content = fa->get_as_utf8_string();
	PackedStringArray lines = content.split("\n");
	int total_lines = lines.size();

	int start_line = p_args.has("start_line") ? MAX(1, (int)p_args["start_line"]) : 1;
	int end_line = p_args.has("end_line") ? MIN(total_lines, (int)p_args["end_line"]) : total_lines;

	String slice;
	if (start_line == 1 && end_line == total_lines) {
		slice = content;
	} else {
		StringBuilder sb;
		for (int i = start_line - 1; i < end_line && i < total_lines; i++) {
			sb.append(lines[i]);
			if (i + 1 < end_line) {
				sb.append("\n");
			}
		}
		slice = sb.as_string();
	}

	Dictionary out;
	out["path"] = path;
	out["size"] = (int64_t)fsize;
	out["total_lines"] = total_lines;
	out["start_line"] = start_line;
	out["end_line"] = end_line;
	out["content"] = slice;
	return MCPCodec::make_tool_ok(out);
}

static void _notify_file_updated(const String &p_path) {
	if (EditorFileSystem::get_singleton()) {
		EditorFileSystem::get_singleton()->update_file(p_path);
	}
	// If it's a loaded script, reload it so open scenes/editor pick up changes immediately.
	if (p_path.ends_with(".gd") && ResourceCache::has(p_path)) {
		Ref<Resource> res = ResourceCache::get_ref(p_path);
		Ref<Script> scr = res;
		if (scr.is_valid()) {
			Ref<FileAccess> fa = FileAccess::open(p_path, FileAccess::READ);
			if (fa.is_valid()) {
				scr->set_source_code(fa->get_as_utf8_string());
				scr->reload(true);
			}
		}
	}
}

static Dictionary _tool_write_file(const Dictionary &p_args, void *p_userdata) {
	String path = MCPCodec::normalize_res_path(String(p_args.get("path", "")));
	if (!_is_safe_project_path(path) || path == "res://") {
		return MCPCodec::make_tool_error("Valid res:// or user:// file path is required.");
	}
	String content = p_args.get("content", "");

	// Ensure parent directory exists.
	String dir = path.get_base_dir();
	if (!dir.is_empty() && dir != "res://" && dir != "user://") {
		DirAccess::make_dir_recursive_absolute(ProjectSettings::get_singleton()->globalize_path(dir));
	}

	Error err = OK;
	Ref<FileAccess> fa = FileAccess::open(path, FileAccess::WRITE, &err);
	if (fa.is_null() || err != OK) {
		return MCPCodec::make_tool_error(vformat("Failed to write file '%s' (err=%d).", path, (int)err));
	}
	fa->store_string(content);
	fa.unref();

	_notify_file_updated(path);

	Dictionary out;
	out["path"] = path;
	out["bytes_written"] = content.utf8().length();
	return MCPCodec::make_tool_ok(out);
}

static Dictionary _tool_import_asset(const Dictionary &p_args, void *p_userdata) {
	String path = MCPCodec::normalize_res_path(String(p_args.get("path", "")));
	if (!path.begins_with("res://") || path == "res://" || path.contains("..") || path.contains("\\") || path == "res://.godot" || path.begins_with("res://.godot/")) {
		return MCPCodec::make_tool_error("Asset path must be a file inside res:// (not .godot), without '..' or backslashes.");
	}
	if (FileAccess::exists(path) && !bool(p_args.get("overwrite", false))) {
		return MCPCodec::make_tool_error(vformat("File '%s' already exists. Set overwrite=true only if it should be replaced.", path));
	}
	String encoded_data = p_args.get("base64", "");
	if (encoded_data.is_empty()) {
		return MCPCodec::make_tool_error("Non-empty raw Base64 data is required (do not include a data URI prefix).");
	}
	CharString base64 = encoded_data.ascii();
	size_t encoded_length = base64.length();
	size_t max_encoded_length = ((MCP_MAX_IMPORT_ASSET_BYTES + 2) / 3) * 4;
	if (encoded_length == 0 || encoded_length % 4 != 0) {
		return MCPCodec::make_tool_error("Invalid Base64 data. Provide standard Base64 without whitespace or a data URI prefix.");
	}
	if (encoded_length > max_encoded_length) {
		return MCPCodec::make_tool_error("Asset exceeds the 11 MiB decoded import limit.");
	}
	size_t decoded_capacity = (encoded_length / 4) * 3;
	Vector<uint8_t> decoded;
	decoded.resize((int)decoded_capacity);
	size_t decoded_length = 0;
	Error err = CryptoCore::b64_decode(decoded.ptrw(), decoded.size(), &decoded_length, (const uint8_t *)base64.get_data(), encoded_length);
	if (err != OK || decoded_length == 0) {
		return MCPCodec::make_tool_error("Could not decode Base64 asset data.");
	}
	if (decoded_length > MCP_MAX_IMPORT_ASSET_BYTES) {
		return MCPCodec::make_tool_error("Asset exceeds the 11 MiB decoded import limit.");
	}
	EditorFileSystem *efs = EditorFileSystem::get_singleton();
	if (!efs) {
		return MCPCodec::make_tool_error("EditorFileSystem is not available; the asset cannot be imported right now.");
	}
	String dir = path.get_base_dir();
	if (!dir.is_empty() && dir != "res://") {
		err = DirAccess::make_dir_recursive_absolute(ProjectSettings::get_singleton()->globalize_path(dir));
		if (err != OK) {
			return MCPCodec::make_tool_error(vformat("Failed to create asset directory '%s' (err=%d).", dir, (int)err));
		}
	}
	Ref<FileAccess> fa = FileAccess::open(path, FileAccess::WRITE, &err);
	if (fa.is_null() || err != OK) {
		return MCPCodec::make_tool_error(vformat("Failed to write asset '%s' (err=%d).", path, (int)err));
	}
	fa->store_buffer(decoded.ptr(), decoded_length);
	fa->flush();
	err = fa->get_error();
	fa.unref();
	if (err != OK) {
		return MCPCodec::make_tool_error(vformat("Failed while saving asset '%s' (err=%d).", path, (int)err));
	}
	efs->scan_changes();
	Dictionary out;
	out["path"] = path;
	out["bytes_written"] = (int64_t)decoded_length;
	out["filesystem_scan_requested"] = true;
	return MCPCodec::make_tool_ok(out);
}

static Dictionary _tool_edit_file(const Dictionary &p_args, void *p_userdata) {
	String path = MCPCodec::normalize_res_path(String(p_args.get("path", "")));
	if (!_is_safe_project_path(path) || path == "res://") {
		return MCPCodec::make_tool_error("Valid res:// or user:// file path is required.");
	}
	String old_text = p_args.get("old_text", "");
	String new_text = p_args.get("new_text", "");
	bool replace_all = p_args.get("replace_all", false);

	if (old_text.is_empty()) {
		return MCPCodec::make_tool_error("Parameter 'old_text' is required.");
	}

	Ref<FileAccess> rf = FileAccess::open(path, FileAccess::READ);
	if (rf.is_null()) {
		return MCPCodec::make_tool_error(vformat("File '%s' not found.", path));
	}
	String content = rf->get_as_utf8_string();
	rf.unref();

	int occurrences = content.count(old_text);
	if (occurrences == 0) {
		return MCPCodec::make_tool_error(vformat("Could not find 'old_text' in '%s'.", path));
	}
	if (occurrences > 1 && !replace_all) {
		return MCPCodec::make_tool_error(vformat("'old_text' matched %d times in '%s'. Provide more surrounding context or set replace_all=true.", occurrences, path));
	}

	String updated = replace_all ? content.replace(old_text, new_text) : content.replace_first(old_text, new_text);

	Ref<FileAccess> wf = FileAccess::open(path, FileAccess::WRITE);
	if (wf.is_null()) {
		return MCPCodec::make_tool_error(vformat("Failed to save edited file '%s'.", path));
	}
	wf->store_string(updated);
	wf.unref();

	_notify_file_updated(path);

	Dictionary out;
	out["path"] = path;
	out["replacements"] = replace_all ? occurrences : 1;
	return MCPCodec::make_tool_ok(out);
}

static Dictionary _tool_manage_file(const Dictionary &p_args, void *p_userdata) {
	String action = String(p_args.get("action", "")).to_lower();
	String path = MCPCodec::normalize_res_path(String(p_args.get("path", "")));
	if (!_is_safe_project_path(path)) {
		return MCPCodec::make_tool_error("Invalid path (must be res:// or user:// without '..').");
	}
	String abs_path = ProjectSettings::get_singleton()->globalize_path(path);

	if (action == "exists") {
		Dictionary out;
		out["path"] = path;
		out["file_exists"] = FileAccess::exists(path);
		out["dir_exists"] = DirAccess::dir_exists_absolute(abs_path);
		return MCPCodec::make_tool_ok(out);
	}
	if (action == "mkdir") {
		Error err = DirAccess::make_dir_recursive_absolute(abs_path);
		if (err != OK) {
			return MCPCodec::make_tool_error(vformat("mkdir failed (err=%d).", (int)err));
		}
		if (EditorFileSystem::get_singleton()) {
			EditorFileSystem::get_singleton()->scan();
		}
		Dictionary out;
		out["created_dir"] = path;
		return MCPCodec::make_tool_ok(out);
	}
	if (action == "delete") {
		Error err = DirAccess::remove_absolute(abs_path);
		if (err != OK) {
			return MCPCodec::make_tool_error(vformat("Delete failed for '%s' (err=%d).", path, (int)err));
		}
		if (EditorFileSystem::get_singleton()) {
			EditorFileSystem::get_singleton()->scan();
		}
		Dictionary out;
		out["deleted"] = path;
		return MCPCodec::make_tool_ok(out);
	}
	if (action == "rename" || action == "move") {
		String dest = MCPCodec::normalize_res_path(String(p_args.get("dest_path", "")));
		if (!_is_safe_project_path(dest) || dest == "res://") {
			return MCPCodec::make_tool_error("Valid 'dest_path' is required.");
		}
		String abs_dest = ProjectSettings::get_singleton()->globalize_path(dest);
		DirAccess::make_dir_recursive_absolute(abs_dest.get_base_dir());
		Error err = DirAccess::rename_absolute(abs_path, abs_dest);
		if (err != OK) {
			return MCPCodec::make_tool_error(vformat("Move/rename failed (err=%d).", (int)err));
		}
		if (EditorFileSystem::get_singleton()) {
			EditorFileSystem::get_singleton()->scan();
		}
		Dictionary out;
		out["from"] = path;
		out["to"] = dest;
		return MCPCodec::make_tool_ok(out);
	}
	if (action == "copy") {
		String dest = MCPCodec::normalize_res_path(String(p_args.get("dest_path", "")));
		if (!_is_safe_project_path(dest) || dest == "res://") {
			return MCPCodec::make_tool_error("Valid 'dest_path' is required.");
		}
		String abs_dest = ProjectSettings::get_singleton()->globalize_path(dest);
		DirAccess::make_dir_recursive_absolute(abs_dest.get_base_dir());
		Error err = DirAccess::copy_absolute(abs_path, abs_dest);
		if (err != OK) {
			return MCPCodec::make_tool_error(vformat("Copy failed (err=%d).", (int)err));
		}
		if (EditorFileSystem::get_singleton()) {
			EditorFileSystem::get_singleton()->scan();
		}
		Dictionary out;
		out["from"] = path;
		out["to"] = dest;
		return MCPCodec::make_tool_ok(out);
	}
	if (action == "reimport") {
		if (!EditorFileSystem::get_singleton()) {
			return MCPCodec::make_tool_error("EditorFileSystem not available.");
		}
		Vector<String> files;
		files.push_back(path);
		EditorFileSystem::get_singleton()->reimport_files(files);
		Dictionary out;
		out["reimported"] = path;
		return MCPCodec::make_tool_ok(out);
	}

	return MCPCodec::make_tool_error("Invalid action. Use 'exists', 'mkdir', 'delete', 'rename', 'move', 'copy', or 'reimport'.");
}

static Dictionary _tool_scan_filesystem(const Dictionary &p_args, void *p_userdata) {
	if (!EditorFileSystem::get_singleton()) {
		return MCPCodec::make_tool_error("EditorFileSystem not available.");
	}
	if (p_args.get("full", false)) {
		EditorFileSystem::get_singleton()->scan();
	} else {
		EditorFileSystem::get_singleton()->scan_changes();
	}
	Dictionary out;
	out["scanning"] = true;
	return MCPCodec::make_tool_ok(out);
}

static Dictionary _validate_gdscript_source(const String &p_code, const String &p_path) {
	Dictionary out;
	ScriptLanguage *lang = ScriptServer::get_language_for_extension("gd");
	if (!lang || !lang->get_editor_language()) {
		out["valid"] = false;
		out["error"] = "GDScript EditorLanguage not available.";
		return out;
	}

	List<EditorLanguage::ScriptError> errors;
	List<EditorLanguage::Warning> warnings;
	List<String> functions;
	bool ok = lang->get_editor_language()->validate(p_code, p_path, &errors, &warnings, &functions, nullptr);

	Array errs_arr;
	for (const EditorLanguage::ScriptError &e : errors) {
		Dictionary ed;
		ed["line"] = e.start_line;
		ed["column"] = e.start_column;
		ed["end_line"] = e.end_line;
		ed["end_column"] = e.end_column;
		ed["message"] = e.message;
		errs_arr.push_back(ed);
	}

	Array warns_arr;
	for (const EditorLanguage::Warning &w : warnings) {
		Dictionary wd;
		wd["line"] = w.start_line;
		wd["column"] = w.start_column;
		wd["code"] = w.string_code;
		wd["message"] = w.message;
		warns_arr.push_back(wd);
	}

	Array funcs_arr;
	for (const String &f : functions) {
		funcs_arr.push_back(f);
	}

	out["valid"] = ok && errs_arr.is_empty();
	out["errors"] = errs_arr;
	out["warnings"] = warns_arr;
	out["functions"] = funcs_arr;
	return out;
}

static Dictionary _tool_validate_gdscript(const Dictionary &p_args, void *p_userdata) {
	String code = p_args.get("code", "");
	String path = p_args.get("path", "");
	if (code.is_empty() && !path.is_empty()) {
		path = MCPCodec::normalize_res_path(path);
		Ref<FileAccess> fa = FileAccess::open(path, FileAccess::READ);
		if (fa.is_null()) {
			return MCPCodec::make_tool_error(vformat("Cannot open script '%s'.", path));
		}
		code = fa->get_as_utf8_string();
	}
	if (code.is_empty()) {
		return MCPCodec::make_tool_error("Provide either 'code' or 'path'.");
	}
	return MCPCodec::make_tool_ok(_validate_gdscript_source(code, path));
}

static Dictionary _tool_create_script(const Dictionary &p_args, void *p_userdata) {
	String path = MCPCodec::normalize_res_path(String(p_args.get("path", "")));
	if (!_is_safe_project_path(path) || path == "res://") {
		return MCPCodec::make_tool_error("Valid res:// 'path' is required (e.g. 'res://scripts/player.gd').");
	}

	String code = p_args.get("content", "");
	if (code.is_empty()) {
		String base = p_args.get("extends", "Node");
		String cname = p_args.get("class_name", "");
		String body = p_args.get("body", "func _ready() -> void:\n\tpass\n");
		if (p_args.get("tool", false)) {
			code += "@tool\n";
		}
		if (!cname.is_empty()) {
			code += "class_name " + cname + "\n";
		}
		code += "extends " + base + "\n\n" + body;
	}

	String dir = path.get_base_dir();
	if (!dir.is_empty() && dir != "res://") {
		DirAccess::make_dir_recursive_absolute(ProjectSettings::get_singleton()->globalize_path(dir));
	}

	Ref<FileAccess> fa = FileAccess::open(path, FileAccess::WRITE);
	if (fa.is_null()) {
		return MCPCodec::make_tool_error(vformat("Failed to create script '%s'.", path));
	}
	fa->store_string(code);
	fa.unref();
	_notify_file_updated(path);

	Dictionary out;
	out["path"] = path;
	if (path.ends_with(".gd")) {
		out["validation"] = _validate_gdscript_source(code, path);
	}

	EditorInterface *ei = EditorInterface::get_singleton();
	Ref<Script> scr = ResourceLoader::load(path);

	// Optionally attach to a node in the currently edited scene.
	String attach_path = p_args.get("attach_to_node", "");
	if (!attach_path.is_empty() && ei && ei->get_edited_scene_root() && scr.is_valid()) {
		Node *root = ei->get_edited_scene_root();
		Node *target = (attach_path == "." || attach_path == "/") ? root : root->get_node_or_null(NodePath(attach_path));
		if (target) {
			target->set_script(scr);
			ei->mark_scene_as_unsaved();
			out["attached_to"] = attach_path;
		}
	}

	if (p_args.get("open", false) && ei && scr.is_valid()) {
		ei->edit_script(scr, 1, 0, true);
	}

	return MCPCodec::make_tool_ok(out);
}

static Dictionary _tool_attach_script(const Dictionary &p_args, void *p_userdata) {
	EditorInterface *ei = EditorInterface::get_singleton();
	if (!ei || !ei->get_edited_scene_root()) {
		return MCPCodec::make_tool_error("No scene is currently open.");
	}
	Node *root = ei->get_edited_scene_root();
	String node_path = p_args.get("node_path", ".");
	Node *node = (node_path.is_empty() || node_path == ".") ? root : root->get_node_or_null(NodePath(node_path));
	if (!node) {
		return MCPCodec::make_tool_error(vformat("Node '%s' not found.", node_path));
	}

	String script_path = p_args.get("script_path", "");
	if (script_path.is_empty()) {
		node->set_script(Variant());
		ei->mark_scene_as_unsaved();
		Dictionary out;
		out["node_path"] = node_path;
		out["script"] = Variant();
		return MCPCodec::make_tool_ok(out);
	}

	script_path = MCPCodec::normalize_res_path(script_path);
	Ref<Script> scr = ResourceLoader::load(script_path);
	if (scr.is_null()) {
		return MCPCodec::make_tool_error(vformat("Failed to load script '%s'.", script_path));
	}
	node->set_script(scr);
	ei->mark_scene_as_unsaved();
	ei->inspect_object(node);

	if (p_args.get("open", false)) {
		ei->edit_script(scr, 1, 0, true);
	}

	Dictionary out;
	out["node_path"] = node_path;
	out["script"] = script_path;
	return MCPCodec::make_tool_ok(out);
}

static Dictionary _tool_open_in_script_editor(const Dictionary &p_args, void *p_userdata) {
	EditorInterface *ei = EditorInterface::get_singleton();
	if (!ei) {
		return MCPCodec::make_tool_error("EditorInterface not available.");
	}
	String path = MCPCodec::normalize_res_path(String(p_args.get("path", "")));
	Ref<Script> scr = ResourceLoader::load(path);
	if (scr.is_null()) {
		return MCPCodec::make_tool_error(vformat("Failed to load script '%s'.", path));
	}
	int line = p_args.has("line") ? (int)p_args["line"] : 1;
	int col = p_args.has("column") ? (int)p_args["column"] : 0;
	ei->edit_script(scr, line, col, true);

	Dictionary out;
	out["opened"] = path;
	out["line"] = line;
	return MCPCodec::make_tool_ok(out);
}

static Dictionary _tool_create_resource(const Dictionary &p_args, void *p_userdata) {
	String type = p_args.get("type", "");
	String save_path = MCPCodec::normalize_res_path(String(p_args.get("save_path", "")));
	if (type.is_empty() || save_path == "res://" || !_is_safe_project_path(save_path)) {
		return MCPCodec::make_tool_error("Parameters 'type' and valid 'save_path' (e.g. 'res://materials/hero.tres') are required.");
	}
	if (!ClassDB::class_exists(type) || !ClassDB::is_parent_class(type, "Resource") || !ClassDB::can_instantiate(type)) {
		return MCPCodec::make_tool_error(vformat("'%s' is not an instantiable Resource class.", type));
	}

	Ref<Resource> res = Object::cast_to<Resource>(ClassDB::instantiate(type));
	if (res.is_null()) {
		return MCPCodec::make_tool_error("Failed to instantiate Resource.");
	}

	Array errors;
	if (p_args.has("properties") && p_args["properties"].get_type() == Variant::DICTIONARY) {
		Dictionary props = p_args["properties"];
		Array keys = props.keys();
		for (int i = 0; i < keys.size(); i++) {
			String k = keys[i];
			String perr;
			if (!MCPCodec::set_object_property_from_json(res.ptr(), k, props[k], &perr)) {
				errors.push_back(perr);
			}
		}
	}

	String dir = save_path.get_base_dir();
	if (!dir.is_empty() && dir != "res://") {
		DirAccess::make_dir_recursive_absolute(ProjectSettings::get_singleton()->globalize_path(dir));
	}

	Error serr = ResourceSaver::save(res, save_path);
	if (serr != OK) {
		return MCPCodec::make_tool_error(vformat("ResourceSaver::save failed for '%s' (err=%d).", save_path, (int)serr));
	}
	_notify_file_updated(save_path);

	Dictionary out;
	out["type"] = type;
	out["path"] = save_path;
	if (!errors.is_empty()) {
		out["property_warnings"] = errors;
	}
	return MCPCodec::make_tool_ok(out);
}

static Dictionary _tool_inspect_resource(const Dictionary &p_args, void *p_userdata) {
	String path = MCPCodec::normalize_res_path(String(p_args.get("path", "")));
	Ref<Resource> res = ResourceLoader::load(path);
	if (res.is_null()) {
		return MCPCodec::make_tool_error(vformat("Failed to load resource '%s'.", path));
	}

	String filter = String(p_args.get("filter", "")).to_lower();
	Dictionary props_out;
	List<PropertyInfo> plist;
	res->get_property_list(&plist);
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
		props_out[pi.name] = MCPCodec::variant_to_json(res->get(pi.name));
	}

	Dictionary out;
	out["path"] = path;
	out["type"] = res->get_class();
	out["properties"] = props_out;
	return MCPCodec::make_tool_ok(out);
}

static Dictionary _tool_modify_resource(const Dictionary &p_args, void *p_userdata) {
	String path = MCPCodec::normalize_res_path(String(p_args.get("path", "")));
	Ref<Resource> res = ResourceLoader::load(path);
	if (res.is_null()) {
		return MCPCodec::make_tool_error(vformat("Failed to load resource '%s'.", path));
	}
	if (!p_args.has("properties") || p_args["properties"].get_type() != Variant::DICTIONARY) {
		return MCPCodec::make_tool_error("Parameter 'properties' is required.");
	}

	Dictionary props = p_args["properties"];
	Array keys = props.keys();
	Dictionary applied;
	Array errors;
	for (int i = 0; i < keys.size(); i++) {
		String k = keys[i];
		String perr;
		if (MCPCodec::set_object_property_from_json(res.ptr(), k, props[k], &perr)) {
			applied[k] = MCPCodec::variant_to_json(res->get(k));
		} else {
			errors.push_back(perr);
		}
	}

	Error serr = ResourceSaver::save(res, path);
	if (serr != OK) {
		return MCPCodec::make_tool_error(vformat("Failed to save resource '%s' (err=%d).", path, (int)serr));
	}
	_notify_file_updated(path);

	Dictionary out;
	out["path"] = path;
	out["applied"] = applied;
	if (!errors.is_empty()) {
		out["errors"] = errors;
	}
	return MCPCodec::make_tool_ok(out);
}

static Dictionary _tool_get_project_settings(const Dictionary &p_args, void *p_userdata) {
	ProjectSettings *ps = ProjectSettings::get_singleton();
	if (!ps) {
		return MCPCodec::make_tool_error("ProjectSettings not available.");
	}

	String setting = p_args.get("setting", "");
	if (!setting.is_empty()) {
		Dictionary out;
		out["setting"] = setting;
		out["exists"] = ps->has_setting(setting);
		out["value"] = ps->has_setting(setting) ? MCPCodec::variant_to_json(ps->get_setting(setting)) : Variant();
		return MCPCodec::make_tool_ok(out);
	}

	String prefix = p_args.get("prefix", "");
	int limit = p_args.has("limit") ? (int)p_args["limit"] : 150;
	Dictionary results;
	List<PropertyInfo> plist;
	ps->get_property_list(&plist);
	for (const PropertyInfo &pi : plist) {
		if (results.size() >= limit) {
			break;
		}
		if (!prefix.is_empty() && !pi.name.begins_with(prefix)) {
			continue;
		}
		if (pi.usage & (PROPERTY_USAGE_GROUP | PROPERTY_USAGE_CATEGORY | PROPERTY_USAGE_SUBGROUP)) {
			continue;
		}
		results[pi.name] = MCPCodec::variant_to_json(ps->get_setting(pi.name));
	}

	Dictionary out;
	out["prefix"] = prefix;
	out["count"] = results.size();
	out["settings"] = results;
	return MCPCodec::make_tool_ok(out);
}

static Dictionary _tool_set_project_settings(const Dictionary &p_args, void *p_userdata) {
	ProjectSettings *ps = ProjectSettings::get_singleton();
	if (!ps) {
		return MCPCodec::make_tool_error("ProjectSettings not available.");
	}
	if (!p_args.has("settings") || p_args["settings"].get_type() != Variant::DICTIONARY) {
		return MCPCodec::make_tool_error("Parameter 'settings' (JSON object) is required.");
	}

	Dictionary settings = p_args["settings"];
	Array keys = settings.keys();
	Array updated;
	for (int i = 0; i < keys.size(); i++) {
		String k = keys[i];
		Variant jv = settings[k];
		if (jv.get_type() == Variant::NIL) {
			ps->set_setting(k, Variant());
		} else {
			Variant::Type hint = ps->has_setting(k) ? ps->get_setting(k).get_type() : Variant::NIL;
			ps->set_setting(k, MCPCodec::json_to_variant(jv, hint));
		}
		updated.push_back(k);
	}

	Error err = ps->save();
	if (err != OK) {
		return MCPCodec::make_tool_error(vformat("Failed to save project.godot (err=%d).", (int)err));
	}

	Dictionary out;
	out["saved"] = true;
	out["updated"] = updated;
	return MCPCodec::make_tool_ok(out);
}

static Dictionary _tool_manage_input_map(const Dictionary &p_args, void *p_userdata) {
	ProjectSettings *ps = ProjectSettings::get_singleton();
	InputMap *im = InputMap::get_singleton();
	if (!ps || !im) {
		return MCPCodec::make_tool_error("ProjectSettings/InputMap not available.");
	}

	String action = String(p_args.get("action", "list")).to_lower();
	String name = p_args.get("name", "");

	if (action == "list") {
		Dictionary actions;
		List<PropertyInfo> plist;
		ps->get_property_list(&plist);
		for (const PropertyInfo &pi : plist) {
			if (!pi.name.begins_with("input/")) {
				continue;
			}
			String act_name = pi.name.substr(6);
			Dictionary d = ps->get_setting(pi.name);
			Dictionary info;
			info["deadzone"] = d.get("deadzone", 0.5);
			Array evs_out;
			Array evs = d.get("events", Array());
			for (int i = 0; i < evs.size(); i++) {
				Ref<InputEvent> ev = evs[i];
				if (ev.is_valid()) {
					evs_out.push_back(ev->as_text());
				}
			}
			info["events"] = evs_out;
			actions[act_name] = info;
		}
		Dictionary out;
		out["actions"] = actions;
		return MCPCodec::make_tool_ok(out);
	}

	if (name.is_empty()) {
		return MCPCodec::make_tool_error("Parameter 'name' (input action name) is required.");
	}

	String setting_key = "input/" + name;

	if (action == "remove_action") {
		ps->set_setting(setting_key, Variant());
		if (im->has_action(name)) {
			im->erase_action(name);
		}
		ps->save();
		Dictionary out;
		out["removed"] = name;
		return MCPCodec::make_tool_ok(out);
	}

	if (action == "add_action" || action == "add_event") {
		Dictionary entry;
		if (ps->has_setting(setting_key)) {
			entry = ps->get_setting(setting_key);
		} else {
			entry["deadzone"] = (double)p_args.get("deadzone", 0.2);
			entry["events"] = Array();
		}
		Array events = entry.get("events", Array());

		if (!im->has_action(name)) {
			im->add_action(name, (float)(double)entry["deadzone"]);
		}

		// Optional keys array (e.g. ["W", "Up"]) or single key/mouse_button/joypad_button.
		Array key_list;
		if (p_args.has("keys") && p_args["keys"].get_type() == Variant::ARRAY) {
			key_list = p_args["keys"];
		} else if (p_args.has("key")) {
			key_list.push_back(p_args["key"]);
		}
		for (int i = 0; i < key_list.size(); i++) {
			String ks = key_list[i];
			Key kc = find_keycode(ks);
			if (kc == Key::NONE) {
				return MCPCodec::make_tool_error(vformat("Unknown key name: '%s'.", ks));
			}
			Ref<InputEventKey> ev;
			ev.instantiate();
			ev->set_physical_keycode(kc);
			events.push_back(ev);
			im->action_add_event(name, ev);
		}

		if (p_args.has("mouse_button")) {
			Ref<InputEventMouseButton> ev;
			ev.instantiate();
			ev->set_button_index((MouseButton)(int)p_args["mouse_button"]);
			events.push_back(ev);
			im->action_add_event(name, ev);
		}

		if (p_args.has("joypad_button")) {
			Ref<InputEventJoypadButton> ev;
			ev.instantiate();
			ev->set_button_index((JoyButton)(int)p_args["joypad_button"]);
			events.push_back(ev);
			im->action_add_event(name, ev);
		}

		entry["events"] = events;
		ps->set_setting(setting_key, entry);
		ps->save();

		Dictionary out;
		out["action_name"] = name;
		out["event_count"] = events.size();
		return MCPCodec::make_tool_ok(out);
	}

	return MCPCodec::make_tool_error("Invalid action. Use 'list', 'add_action', 'add_event', or 'remove_action'.");
}

static Dictionary _tool_manage_autoloads(const Dictionary &p_args, void *p_userdata) {
	ProjectSettings *ps = ProjectSettings::get_singleton();
	if (!ps) {
		return MCPCodec::make_tool_error("ProjectSettings not available.");
	}

	String action = String(p_args.get("action", "list")).to_lower();

	if (action == "list") {
		Dictionary autoloads;
		List<PropertyInfo> plist;
		ps->get_property_list(&plist);
		for (const PropertyInfo &pi : plist) {
			if (!pi.name.begins_with("autoload/")) {
				continue;
			}
			String aname = pi.name.substr(9);
			String val = ps->get_setting(pi.name);
			Dictionary item;
			item["singleton"] = val.begins_with("*");
			item["path"] = val.trim_prefix("*");
			autoloads[aname] = item;
		}
		Dictionary out;
		out["autoloads"] = autoloads;
		return MCPCodec::make_tool_ok(out);
	}

	String name = p_args.get("name", "");
	if (name.is_empty()) {
		return MCPCodec::make_tool_error("Parameter 'name' is required.");
	}
	String key = "autoload/" + name;

	if (action == "add") {
		String path = MCPCodec::normalize_res_path(String(p_args.get("path", "")));
		if (path == "res://") {
			return MCPCodec::make_tool_error("Parameter 'path' is required for action='add'.");
		}
		bool singleton = p_args.get("singleton", true);
		ps->set_setting(key, (singleton ? "*" : "") + path);
		ps->save();
		if (ProjectSettingsEditor::get_singleton() && ProjectSettingsEditor::get_singleton()->get_autoload_settings()) {
			ProjectSettingsEditor::get_singleton()->get_autoload_settings()->update_autoload();
		}
		Dictionary out;
		out["added"] = name;
		out["path"] = path;
		out["singleton"] = singleton;
		return MCPCodec::make_tool_ok(out);
	}

	if (action == "remove") {
		ps->set_setting(key, Variant());
		ps->save();
		if (ProjectSettingsEditor::get_singleton() && ProjectSettingsEditor::get_singleton()->get_autoload_settings()) {
			ProjectSettingsEditor::get_singleton()->get_autoload_settings()->update_autoload();
		}
		Dictionary out;
		out["removed"] = name;
		return MCPCodec::make_tool_ok(out);
	}

	return MCPCodec::make_tool_error("Invalid action. Use 'list', 'add', or 'remove'.");
}

static Dictionary _tool_get_editor_settings(const Dictionary &p_args, void *p_userdata) {
	EditorSettings *es = EditorSettings::get_singleton();
	if (!es) {
		return MCPCodec::make_tool_error("EditorSettings not available.");
	}
	String setting = p_args.get("setting", "");
	if (!setting.is_empty()) {
		Dictionary out;
		out["setting"] = setting;
		out["exists"] = es->has_setting(setting);
		out["value"] = es->has_setting(setting) ? MCPCodec::variant_to_json(es->get_setting(setting)) : Variant();
		return MCPCodec::make_tool_ok(out);
	}

	String prefix = p_args.get("prefix", "");
	int limit = p_args.has("limit") ? (int)p_args["limit"] : 150;
	Dictionary results;
	List<PropertyInfo> plist;
	es->get_property_list(&plist);
	for (const PropertyInfo &pi : plist) {
		if (results.size() >= limit) {
			break;
		}
		if (!prefix.is_empty() && !pi.name.begins_with(prefix)) {
			continue;
		}
		if (pi.usage & (PROPERTY_USAGE_GROUP | PROPERTY_USAGE_CATEGORY | PROPERTY_USAGE_SUBGROUP)) {
			continue;
		}
		results[pi.name] = MCPCodec::variant_to_json(es->get_setting(pi.name));
	}
	Dictionary out;
	out["prefix"] = prefix;
	out["count"] = results.size();
	out["settings"] = results;
	return MCPCodec::make_tool_ok(out);
}

static Dictionary _tool_set_editor_settings(const Dictionary &p_args, void *p_userdata) {
	EditorSettings *es = EditorSettings::get_singleton();
	if (!es) {
		return MCPCodec::make_tool_error("EditorSettings not available.");
	}
	if (!p_args.has("settings") || p_args["settings"].get_type() != Variant::DICTIONARY) {
		return MCPCodec::make_tool_error("Parameter 'settings' (JSON object) is required.");
	}

	Dictionary settings = p_args["settings"];
	Array keys = settings.keys();
	Array updated;
	for (int i = 0; i < keys.size(); i++) {
		String k = keys[i];
		Variant::Type hint = es->has_setting(k) ? es->get_setting(k).get_type() : Variant::NIL;
		es->set_setting(k, MCPCodec::json_to_variant(settings[k], hint));
		updated.push_back(k);
	}
	EditorSettings::save();

	Dictionary out;
	out["saved"] = true;
	out["updated"] = updated;
	return MCPCodec::make_tool_ok(out);
}

static String _res_project_files(const String &p_uri, void *p_userdata, String *r_error) {
	Array dirs;
	Array files;
	_collect_dir_entries("res://", true, 0, 6, "", false, dirs, files, 500);
	Dictionary out;
	out["directories"] = dirs;
	out["files"] = files;
	return JSON::stringify(out, "  ", false);
}

void register_tools(MCPProtocol *p_protocol) {
	using namespace MCPCodec;

	// 1. list_directory
	{
		Dictionary props;
		props["path"] = schema_prop("string", "Directory path (default 'res://').");
		props["recursive"] = schema_prop("boolean", "Recurse into subdirectories (default false).");
		props["max_depth"] = schema_prop("integer", "Max recursion depth when recursive=true (default 4).");
		props["extension"] = schema_prop("string", "Optional file extension filter (e.g. 'gd', 'tscn', 'png').");
		props["include_hidden"] = schema_prop("boolean", "Include dot-files/folders like .godot (default false).");
		props["limit"] = schema_prop("integer", "Max entries returned (default 500).");
		p_protocol->register_tool("list_directory", "List files and directories inside the Godot project (res://).", schema_object(props), _tool_list_directory);
	}

	// 2. search_files
	{
		Dictionary props;
		props["path"] = schema_prop("string", "Root directory to search (default 'res://').");
		props["name_pattern"] = schema_prop("string", "Substring to match file names.");
		props["content_query"] = schema_prop("string", "Text to search inside files (grep).");
		props["case_sensitive"] = schema_prop("boolean", "Case-sensitive match (default false).");
		props["extensions"] = schema_prop("array", "Optional list of file extensions to search (e.g. ['gd', 'tscn']).");
		props["max_results"] = schema_prop("integer", "Maximum matches to return (default 100).");
		p_protocol->register_tool("search_files", "Search project files by filename or grep text content across scripts, scenes, shaders, and resources.", schema_object(props), _tool_search_files);
	}

	// 3. read_file
	{
		Dictionary props;
		props["path"] = schema_prop("string", "File path in res:// or user://.");
		props["start_line"] = schema_prop("integer", "1-based start line for partial reads.");
		props["end_line"] = schema_prop("integer", "1-based inclusive end line for partial reads.");
		props["binary"] = schema_prop("boolean", "If true, return base64-encoded binary content.");
		Array req;
		req.push_back("path");
		p_protocol->register_tool("read_file", "Read any text file (GDScript, .tscn, .tres, shaders, JSON, etc.) or binary file inside the Godot project.", schema_object(props, req), _tool_read_file);
	}

	// 4. write_file
	{
		Dictionary props;
		props["path"] = schema_prop("string", "Target file path in res:// or user://.");
		props["content"] = schema_prop("string", "Full UTF-8 file content to write.");
		Array req;
		req.push_back("path");
		req.push_back("content");
		p_protocol->register_tool("write_file", "Create or overwrite any text file in the project, automatically creating parent folders and notifying the Editor FileSystem.", schema_object(props, req), _tool_write_file);
	}

	// 4a. import_asset
	{
		Dictionary props;
		props["path"] = schema_prop("string", "Destination asset path inside res://, including its filename and extension.");
		props["base64"] = schema_prop("string", "Raw standard Base64-encoded binary asset bytes (no data URI prefix or whitespace; maximum 11 MiB decoded).");
		props["overwrite"] = schema_prop("boolean", "Allow replacing an existing file at this path (default false).");
		Array req;
		req.push_back("path");
		req.push_back("base64");
		p_protocol->register_tool("import_asset", "Write a generated or otherwise available binary asset (such as PNG, GLB, glTF, OBJ, WAV, or font data) directly into the Godot project, then request the Editor FileSystem to scan and import it. Import processing may finish asynchronously.", schema_object(props, req), _tool_import_asset);
	}

	// 5. edit_file
	{
		Dictionary props;
		props["path"] = schema_prop("string", "Target file path in res://.");
		props["old_text"] = schema_prop("string", "Exact existing text to replace.");
		props["new_text"] = schema_prop("string", "Replacement text.");
		props["replace_all"] = schema_prop("boolean", "Replace all occurrences (default false; requires unique match when false).");
		Array req;
		req.push_back("path");
		req.push_back("old_text");
		req.push_back("new_text");
		p_protocol->register_tool("edit_file", "Perform a targeted search-and-replace edit on an existing project file without rewriting the whole file.", schema_object(props, req), _tool_edit_file);
	}

	// 6. manage_file
	{
		Dictionary props;
		Array acts;
		acts.push_back("exists");
		acts.push_back("mkdir");
		acts.push_back("delete");
		acts.push_back("rename");
		acts.push_back("move");
		acts.push_back("copy");
		acts.push_back("reimport");
		props["action"] = schema_enum(acts, "Filesystem operation to perform.");
		props["path"] = schema_prop("string", "Source file or directory path in res://.");
		props["dest_path"] = schema_prop("string", "Destination path for rename/move/copy.");
		Array req;
		req.push_back("action");
		req.push_back("path");
		p_protocol->register_tool("manage_file", "Create directories, delete, move/rename, copy, check existence, or force-reimport assets in the Godot project.", schema_object(props, req), _tool_manage_file);
	}

	// 7. scan_filesystem
	{
		Dictionary props;
		props["full"] = schema_prop("boolean", "Perform a full filesystem rescan instead of incremental changes (default false).");
		p_protocol->register_tool("scan_filesystem", "Trigger Godot's EditorFileSystem to scan and import new or modified assets.", schema_object(props), _tool_scan_filesystem);
	}

	// 8. create_script
	{
		Dictionary props;
		props["path"] = schema_prop("string", "Destination script path (e.g. 'res://scripts/player.gd').");
		props["content"] = schema_prop("string", "Complete script source code. If omitted, generated from extends/class_name/body.");
		props["extends"] = schema_prop("string", "Base class when generating template (default 'Node').");
		props["class_name"] = schema_prop("string", "Optional global class_name.");
		props["body"] = schema_prop("string", "Optional script body when generating template.");
		props["tool"] = schema_prop("boolean", "Add @tool annotation when generating template.");
		props["attach_to_node"] = schema_prop("string", "Optional node path in active scene to attach this script to.");
		props["open"] = schema_prop("boolean", "Open the new script in Godot's Script Editor.");
		Array req;
		req.push_back("path");
		p_protocol->register_tool("create_script", "Create a GDScript file, automatically validate its syntax, and optionally attach it to a node and open it in the Script Editor.", schema_object(props, req), _tool_create_script);
	}

	// 9. attach_script
	{
		Dictionary props;
		props["node_path"] = schema_prop("string", "Target node path in the active scene.");
		props["script_path"] = schema_prop("string", "res:// script path to attach (empty string to detach).");
		props["open"] = schema_prop("boolean", "Also open the script in the Script Editor.");
		Array req;
		req.push_back("node_path");
		p_protocol->register_tool("attach_script", "Attach or detach a script on a node in the currently edited scene.", schema_object(props, req), _tool_attach_script);
	}

	// 10. open_in_script_editor
	{
		Dictionary props;
		props["path"] = schema_prop("string", "res:// script path.");
		props["line"] = schema_prop("integer", "1-based line number to jump to (default 1).");
		props["column"] = schema_prop("integer", "Column number (default 0).");
		Array req;
		req.push_back("path");
		p_protocol->register_tool("open_in_script_editor", "Open a script at a specific line in Godot's built-in Script Editor.", schema_object(props, req), _tool_open_in_script_editor);
	}

	// 11. validate_gdscript
	{
		Dictionary props;
		props["code"] = schema_prop("string", "Raw GDScript source code to validate.");
		props["path"] = schema_prop("string", "Alternatively, a res:// path to an existing .gd file.");
		p_protocol->register_tool("validate_gdscript", "Run Godot 4.8's live GDScript compiler/analyzer on code or a script file and return exact syntax/type errors, warnings, and functions.", schema_object(props), _tool_validate_gdscript);
	}

	// 12. create_resource
	{
		Dictionary props;
		props["type"] = schema_prop("string", "Godot Resource class name (e.g. 'StandardMaterial3D', 'StyleBoxFlat', 'Theme', 'Environment', 'ShaderMaterial').");
		props["save_path"] = schema_prop("string", "Destination path ending in .tres or .res.");
		props["properties"] = schema_prop("object", "Initial property values to set on the Resource.");
		Array req;
		req.push_back("type");
		req.push_back("save_path");
		p_protocol->register_tool("create_resource", "Create any Godot Resource, configure its properties, and save it to disk (.tres/.res).", schema_object(props, req), _tool_create_resource);
	}

	// 13. inspect_resource
	{
		Dictionary props;
		props["path"] = schema_prop("string", "res:// path to a saved Resource (.tres/.res).");
		props["filter"] = schema_prop("string", "Optional property name substring filter.");
		Array req;
		req.push_back("path");
		p_protocol->register_tool("inspect_resource", "Load and inspect all properties of any saved Godot Resource file.", schema_object(props, req), _tool_inspect_resource);
	}

	// 14. modify_resource
	{
		Dictionary props;
		props["path"] = schema_prop("string", "res:// path to an existing Resource.");
		props["properties"] = schema_prop("object", "Dictionary of properties to modify and save back to disk.");
		Array req;
		req.push_back("path");
		req.push_back("properties");
		p_protocol->register_tool("modify_resource", "Modify properties on a saved Godot Resource (.tres/.res) and persist the changes.", schema_object(props, req), _tool_modify_resource);
	}

	// 15. get_project_settings
	{
		Dictionary props;
		props["setting"] = schema_prop("string", "Exact ProjectSetting key (e.g. 'application/run/main_scene').");
		props["prefix"] = schema_prop("string", "Prefix to list multiple settings (e.g. 'display/window/', 'physics/2d/').");
		props["limit"] = schema_prop("integer", "Max settings returned when using prefix (default 150).");
		p_protocol->register_tool("get_project_settings", "Read one or more Godot Project Settings from project.godot.", schema_object(props), _tool_get_project_settings);
	}

	// 16. set_project_settings
	{
		Dictionary props;
		props["settings"] = schema_prop("object", "Map of setting keys to new values (use null to erase a setting).");
		Array req;
		req.push_back("settings");
		p_protocol->register_tool("set_project_settings", "Update one or more Godot Project Settings and save project.godot.", schema_object(props, req), _tool_set_project_settings);
	}

	// 17. manage_input_map
	{
		Dictionary props;
		Array acts;
		acts.push_back("list");
		acts.push_back("add_action");
		acts.push_back("add_event");
		acts.push_back("remove_action");
		props["action"] = schema_enum(acts, "InputMap operation.");
		props["name"] = schema_prop("string", "Input action name (e.g. 'move_left', 'jump').");
		props["deadzone"] = schema_prop("number", "Action deadzone (default 0.2).");
		props["key"] = schema_prop("string", "Single key name to bind (e.g. 'Space', 'W', 'Left').");
		props["keys"] = schema_prop("array", "List of key names to bind.");
		props["mouse_button"] = schema_prop("integer", "Mouse button index to bind (1=left, 2=right).");
		props["joypad_button"] = schema_prop("integer", "Joypad button index to bind.");
		Array req;
		req.push_back("action");
		p_protocol->register_tool("manage_input_map", "List, add, bind keys/buttons to, or remove InputMap actions in project.godot.", schema_object(props, req), _tool_manage_input_map);
	}

	// 18. manage_autoloads
	{
		Dictionary props;
		Array acts;
		acts.push_back("list");
		acts.push_back("add");
		acts.push_back("remove");
		props["action"] = schema_enum(acts, "Autoload operation.");
		props["name"] = schema_prop("string", "Autoload global name (e.g. 'GameManager').");
		props["path"] = schema_prop("string", "Script or scene path (e.g. 'res://autoloads/game_manager.gd').");
		props["singleton"] = schema_prop("boolean", "Enable as global singleton variable (default true).");
		Array req;
		req.push_back("action");
		p_protocol->register_tool("manage_autoloads", "List, register, or remove Autoload singletons in Project Settings.", schema_object(props, req), _tool_manage_autoloads);
	}

	// 19. get_editor_settings
	{
		Dictionary props;
		props["setting"] = schema_prop("string", "Exact EditorSetting key.");
		props["prefix"] = schema_prop("string", "Prefix to list multiple EditorSettings (e.g. 'network/mcp_server/').");
		props["limit"] = schema_prop("integer", "Max settings returned (default 150).");
		p_protocol->register_tool("get_editor_settings", "Inspect Godot Editor Settings.", schema_object(props), _tool_get_editor_settings);
	}

	// 20. set_editor_settings
	{
		Dictionary props;
		props["settings"] = schema_prop("object", "Map of EditorSetting keys to values.");
		Array req;
		req.push_back("settings");
		p_protocol->register_tool("set_editor_settings", "Modify and save Godot Editor Settings.", schema_object(props, req), _tool_set_editor_settings);
	}

	// MCP Resource
	p_protocol->register_resource("godot://project/files", "Project File Listing", "Files and directories in the Godot project (res://).", "application/json", _res_project_files);
}

} // namespace MCPToolsProject
