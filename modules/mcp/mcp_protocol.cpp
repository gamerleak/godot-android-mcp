/**************************************************************************/
/*  mcp_protocol.cpp                                                      */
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

#include "mcp_protocol.h"

#include "mcp_variant_codec.h"

#include "core/crypto/crypto_core.h"
#include "core/io/json.h"
#include "core/templates/sort_array.h"
#include "core/version.h"

static const char *SUPPORTED_VERSIONS[] = {
	"2026-07-28",
	"2025-11-25",
	"2025-06-18",
	"2025-03-26",
	"2024-11-05",
};

bool MCPProtocol::_is_supported_version(const String &p_ver) {
	for (const char *v : SUPPORTED_VERSIONS) {
		if (p_ver == v) {
			return true;
		}
	}
	return false;
}

Array MCPProtocol::_get_supported_versions_array() {
	Array arr;
	for (const char *v : SUPPORTED_VERSIONS) {
		arr.push_back(String(v));
	}
	return arr;
}

Array MCPProtocol::get_supported_versions() {
	return _get_supported_versions_array();
}

// Decodes RFC 9110 plain ASCII values or MCP 2026-07-28 Base64 sentinel values:
// "=?base64?<base64>?="
bool MCPProtocol::_decode_mcp_header_value(const String &p_raw, String &r_decoded) {
	// Reject invalid control characters in header values.
	for (int i = 0; i < p_raw.length(); i++) {
		char32_t c = p_raw[i];
		if ((c < 0x20 && c != 0x09) || c == 0x7F || c > 0x7E) {
			return false;
		}
	}

	const String prefix = "=?base64?";
	const String suffix = "?=";
	if (p_raw.begins_with(prefix) && p_raw.ends_with(suffix) && p_raw.length() >= prefix.length() + suffix.length()) {
		String b64 = p_raw.substr(prefix.length(), p_raw.length() - prefix.length() - suffix.length());
		CharString cstr = b64.ascii();
		size_t out_len = 0;
		Vector<uint8_t> buf;
		buf.resize(cstr.length() + 4);
		Error err = CryptoCore::b64_decode(buf.ptrw(), buf.size(), &out_len, (const unsigned char *)cstr.get_data(), cstr.length());
		if (err != OK) {
			return false;
		}
		r_decoded = out_len > 0 ? String::utf8((const char *)buf.ptr(), (int)out_len) : String();
		return true;
	}

	r_decoded = p_raw;
	return true;
}

void MCPProtocol::register_tool(const String &p_name, const String &p_description, const Dictionary &p_input_schema, ToolHandler p_handler, void *p_userdata) {
	ToolDef def;
	def.name = p_name;
	def.description = p_description;
	def.input_schema = p_input_schema;
	def.handler = p_handler;
	def.userdata = p_userdata;

	if (tool_index.has(p_name)) {
		tools.write[tool_index[p_name]] = def;
	} else {
		tool_index[p_name] = tools.size();
		tools.push_back(def);
	}
}

void MCPProtocol::register_resource(const String &p_uri, const String &p_name, const String &p_description, const String &p_mime_type, ResourceHandler p_handler, void *p_userdata) {
	ResourceDef def;
	def.uri = p_uri;
	def.name = p_name;
	def.description = p_description;
	def.mime_type = p_mime_type;
	def.handler = p_handler;
	def.userdata = p_userdata;

	if (resource_index.has(p_uri)) {
		resources.write[resource_index[p_uri]] = def;
	} else {
		resource_index[p_uri] = resources.size();
		resources.push_back(def);
	}
}

void MCPProtocol::set_activity_callback(ActivityCallback p_cb, void *p_userdata) {
	activity_cb = p_cb;
	activity_userdata = p_userdata;
}

void MCPProtocol::_notify_activity(const String &p_method, const String &p_detail, bool p_is_error) const {
	if (activity_cb) {
		activity_cb(p_method, p_detail, p_is_error, activity_userdata);
	}
}

Dictionary MCPProtocol::_make_server_info() const {
	Dictionary server_info;
	server_info["name"] = "godot-mcp";
	server_info["version"] = "2.0.0";
	server_info["title"] = "Godot Engine Native MCP Server (" + String(GODOT_VERSION_FULL_CONFIG) + ")";
	return server_info;
}

Dictionary MCPProtocol::_make_capabilities(bool p_modern) const {
	Dictionary capabilities;
	if (p_modern) {
		capabilities["tools"] = Dictionary();
		capabilities["resources"] = Dictionary();
		capabilities["prompts"] = Dictionary();
	} else {
		Dictionary tools_cap;
		tools_cap["listChanged"] = false;
		capabilities["tools"] = tools_cap;

		Dictionary resources_cap;
		resources_cap["subscribe"] = false;
		resources_cap["listChanged"] = false;
		capabilities["resources"] = resources_cap;

		Dictionary prompts_cap;
		prompts_cap["listChanged"] = false;
		capabilities["prompts"] = prompts_cap;
	}
	return capabilities;
}

String MCPProtocol::_make_instructions() const {
	return "You are connected directly to a live Godot Engine Editor via its native C++ MCP server (dual-era MCP 2026-07-28 + legacy). "
		   "You have full access to everything inside the editor (excluding external compilation/APK export): "
		   "use capture_editor_screen, capture_viewport, and capture_game_screen to visually see both the editor and the running game; "
		   "use batch_operations to combine multiple scene/node/project edits in one call, and audit_project/find_references to diagnose broken scripts or references; "
			   "use scene/node/animation/SpriteFrames/AnimationTree/particles/tilemap/gridmap/audio/shader/theme/navigation tools to build and modify scenes; "
			   "use send_game_input, send_game_input_sequence, cancel_game_inputs, get_game_input_status, and execute_game_script to play, test, hold/release keys/actions/touch/mouse/joypad, run timed or overlapping input sequences, override movement live, and run arbitrary GDScript inside the running game; "
			   "use import_asset to write raw Base64 image/model/audio files into res:// and request the Editor FileSystem to scan and import them; "
			   "and use debugger tools (breakpoints, pause/step, stack/vars, remote tree, remote object editor, performance monitors) plus query_class_db or execute_editor_script for advanced Godot 4.8 operations.";
}

Dictionary MCPProtocol::_decorate_modern_result(Dictionary p_result, int64_t p_ttl_ms, const String &p_cache_scope) const {
	p_result["resultType"] = "complete";

	Dictionary meta;
	if (p_result.has("_meta") && p_result["_meta"].get_type() == Variant::DICTIONARY) {
		meta = p_result["_meta"];
	}
	meta["io.modelcontextprotocol/serverInfo"] = _make_server_info();
	p_result["_meta"] = meta;

	if (p_ttl_ms >= 0 && !p_cache_scope.is_empty()) {
		p_result["ttlMs"] = p_ttl_ms;
		p_result["cacheScope"] = p_cache_scope;
	}
	return p_result;
}

Dictionary MCPProtocol::_make_response(const Variant &p_id, const Variant &p_result) const {
	Dictionary resp;
	resp["jsonrpc"] = "2.0";
	resp["id"] = p_id;
	resp["result"] = p_result;
	return resp;
}

Dictionary MCPProtocol::_make_error(const Variant &p_id, int p_code, const String &p_message, const Variant &p_data) const {
	Dictionary resp;
	resp["jsonrpc"] = "2.0";
	resp["id"] = p_id;
	Dictionary err;
	err["code"] = p_code;
	err["message"] = p_message;
	if (p_data.get_type() != Variant::NIL) {
		err["data"] = p_data;
	}
	resp["error"] = err;
	return resp;
}

Dictionary MCPProtocol::_handle_discover() const {
	Dictionary result;
	result["supportedVersions"] = _get_supported_versions_array();
	result["capabilities"] = _make_capabilities(true);
	result["instructions"] = _make_instructions();
	return _decorate_modern_result(result, 3600000, "public");
}

Dictionary MCPProtocol::_handle_initialize(const Dictionary &p_params, String &r_negotiated_version) const {
	String client_ver = p_params.get("protocolVersion", "2025-11-25");
	String negotiated_ver = "2025-11-25";
	if (client_ver == "2025-11-25" || client_ver == "2025-06-18" || client_ver == "2025-03-26" || client_ver == "2024-11-05") {
		negotiated_ver = client_ver;
	}
	r_negotiated_version = negotiated_ver;

	Dictionary result;
	result["protocolVersion"] = negotiated_ver;
	result["capabilities"] = _make_capabilities(false);
	result["serverInfo"] = _make_server_info();
	result["instructions"] = _make_instructions();
	return result;
}

Dictionary MCPProtocol::_handle_tools_list() const {
	// MCP 2026-07-28 requires deterministic ordering for tools/list.
	Vector<int> order;
	order.resize(tools.size());
	for (int i = 0; i < tools.size(); i++) {
		order.write[i] = i;
	}

	struct ToolIndexCompare {
		const Vector<ToolDef> *tools_ptr = nullptr;
		_FORCE_INLINE_ bool operator()(int p_a, int p_b) const {
			return (*tools_ptr)[p_a].name < (*tools_ptr)[p_b].name;
		}
	};
	ToolIndexCompare cmp;
	cmp.tools_ptr = &tools;
	SortArray<int, ToolIndexCompare> sorter;
	sorter.compare = cmp;
	sorter.sort(order.ptrw(), order.size());

	Array list;
	for (int i = 0; i < order.size(); i++) {
		const ToolDef &t = tools[order[i]];
		Dictionary item;
		item["name"] = t.name;
		item["description"] = t.description;
		item["inputSchema"] = t.input_schema;
		list.push_back(item);
	}
	Dictionary result;
	result["tools"] = list;
	return result;
}

Dictionary MCPProtocol::_handle_tools_call(const Dictionary &p_params) {
	String tool_name = p_params.get("name", "");
	if (!tool_index.has(tool_name)) {
		_notify_activity("tools/call", tool_name + " (unknown)", true);
		return MCPCodec::make_tool_error(vformat("Unknown MCP tool: '%s'. Call tools/list to see available tools.", tool_name));
	}

	Dictionary args;
	if (p_params.has("arguments") && p_params["arguments"].get_type() == Variant::DICTIONARY) {
		args = p_params["arguments"];
	}

	const ToolDef &def = tools[tool_index[tool_name]];
	Dictionary result = def.handler(args, def.userdata);
	bool is_err = result.get("isError", false);
	_notify_activity("tools/call", tool_name, is_err);
	return result;
}

Dictionary MCPProtocol::call_tool_direct(const String &p_name, const Dictionary &p_args) {
	if (!tool_index.has(p_name)) {
		return MCPCodec::make_tool_error(vformat("Unknown MCP tool: '%s'.", p_name));
	}
	const ToolDef &def = tools[tool_index[p_name]];
	return def.handler(p_args, def.userdata);
}

Dictionary MCPProtocol::_handle_resources_list() const {
	Vector<int> order;
	order.resize(resources.size());
	for (int i = 0; i < resources.size(); i++) {
		order.write[i] = i;
	}

	struct ResIndexCompare {
		const Vector<ResourceDef> *res_ptr = nullptr;
		_FORCE_INLINE_ bool operator()(int p_a, int p_b) const {
			return (*res_ptr)[p_a].uri < (*res_ptr)[p_b].uri;
		}
	};
	ResIndexCompare cmp;
	cmp.res_ptr = &resources;
	SortArray<int, ResIndexCompare> sorter;
	sorter.compare = cmp;
	sorter.sort(order.ptrw(), order.size());

	Array list;
	for (int i = 0; i < order.size(); i++) {
		const ResourceDef &r = resources[order[i]];
		Dictionary item;
		item["uri"] = r.uri;
		item["name"] = r.name;
		item["description"] = r.description;
		item["mimeType"] = r.mime_type;
		list.push_back(item);
	}
	Dictionary result;
	result["resources"] = list;
	return result;
}

Dictionary MCPProtocol::_handle_resources_templates_list() const {
	Dictionary result;
	result["resourceTemplates"] = Array();
	return result;
}

Dictionary MCPProtocol::_handle_resources_read(const Dictionary &p_params, bool p_modern, int &r_err_code, String &r_err_msg) const {
	String uri = p_params.get("uri", "");
	if (!resource_index.has(uri)) {
		// MCP 2026-07-28 standardized resource-not-found to -32602 (Invalid Params).
		r_err_code = p_modern ? -32602 : -32002;
		r_err_msg = vformat("Resource not found: '%s'", uri);
		return Dictionary();
	}

	const ResourceDef &def = resources[resource_index[uri]];
	String err;
	String text = def.handler(uri, def.userdata, &err);
	if (!err.is_empty()) {
		r_err_code = -32603;
		r_err_msg = err;
		return Dictionary();
	}

	Array contents;
	Dictionary item;
	item["uri"] = def.uri;
	item["mimeType"] = def.mime_type;
	item["text"] = text;
	contents.push_back(item);

	Dictionary result;
	result["contents"] = contents;
	_notify_activity("resources/read", uri, false);
	return result;
}

Dictionary MCPProtocol::_handle_prompts_list() const {
	Array list;

	{
		Dictionary p;
		p["name"] = "debug_live_game";
		p["description"] = "Inspect the running game: capture the live game screen, inspect the remote scene tree, check performance monitors and recent runtime errors, and diagnose issues.";
		list.push_back(p);
	}
	{
		Dictionary p;
		p["name"] = "debug_recent_errors";
		p["description"] = "Read recent Godot editor/runtime errors, inspect the offending scripts and scene nodes, and propose or apply a fix.";
		list.push_back(p);
	}
	{
		Dictionary p;
		p["name"] = "inspect_editor_and_scene";
		p["description"] = "Capture the current Godot editor screen, inspect the scene tree and output logs, and summarize what is currently open and any issues.";
		list.push_back(p);
	}

	Dictionary result;
	result["prompts"] = list;
	return result;
}

Dictionary MCPProtocol::_handle_prompts_get(const Dictionary &p_params, int &r_err_code, String &r_err_msg) const {
	String name = p_params.get("name", "");
	String prompt_text;
	if (name == "inspect_editor_and_scene") {
		prompt_text = "Call get_editor_state, capture_editor_screen, get_scene_tree, and get_editor_log (level='errors'). Then summarize the open scene, visual layout, and any warnings or errors.";
	} else if (name == "debug_recent_errors") {
		prompt_text = "Call get_editor_log with level='errors'. For each script error, read the referenced file around the reported line, call validate_gdscript, and fix the root cause.";
	} else if (name == "debug_live_game") {
		prompt_text = "Call get_debugger_status, capture_game_screen, get_remote_scene_tree, get_performance_monitors, and get_editor_log (level='errors'). Summarize the running game's visual state, live hierarchy, performance, and any runtime problems.";
	} else {
		r_err_code = -32602;
		r_err_msg = vformat("Unknown prompt: '%s'", name);
		return Dictionary();
	}

	Array messages;
	Dictionary msg;
	msg["role"] = "user";
	Dictionary content;
	content["type"] = "text";
	content["text"] = prompt_text;
	msg["content"] = content;
	messages.push_back(msg);

	Dictionary result;
	result["messages"] = messages;
	return result;
}

Variant MCPProtocol::_dispatch_single(const Dictionary &p_req, const HashMap<String, String> *p_http_headers, int &r_http_status, bool &r_is_modern, String &r_protocol_version) {
	r_http_status = 200;
	bool has_id = p_req.has("id");
	Variant id = has_id ? p_req["id"] : Variant();

	if (!p_req.has("method") || p_req["method"].get_type() != Variant::STRING) {
		if (!has_id) {
			return Variant();
		}
		return _make_error(id, -32600, "Invalid JSON-RPC Request: missing 'method'.");
	}

	String method = p_req["method"];
	Dictionary params;
	if (p_req.has("params") && p_req["params"].get_type() == Variant::DICTIONARY) {
		params = p_req["params"];
	}

	// Extract modern per-request metadata & HTTP protocol version header.
	String meta_ver;
	if (params.has("_meta") && params["_meta"].get_type() == Variant::DICTIONARY) {
		Dictionary meta = params["_meta"];
		if (meta.has("io.modelcontextprotocol/protocolVersion") && meta["io.modelcontextprotocol/protocolVersion"].get_type() == Variant::STRING) {
			meta_ver = meta["io.modelcontextprotocol/protocolVersion"];
		}
	}

	String header_ver;
	if (p_http_headers && p_http_headers->has("mcp-protocol-version")) {
		header_ver = (*p_http_headers)["mcp-protocol-version"].strip_edges();
	}

	// Check header vs body _meta protocol version consistency.
	if (!header_ver.is_empty() && !meta_ver.is_empty() && header_ver != meta_ver) {
		r_http_status = 400;
		r_is_modern = true;
		_notify_activity(method, "header mismatch (protocolVersion)", true);
		return _make_error(id, ERR_HEADER_MISMATCH, vformat("Header mismatch: MCP-Protocol-Version header '%s' does not match _meta protocolVersion '%s'.", header_ver, meta_ver));
	}

	String requested_ver = !meta_ver.is_empty() ? meta_ver : header_ver;

	// Validate requested protocol version (except legacy 'initialize' which negotiates down).
	if (!requested_ver.is_empty() && method != "initialize" && !_is_supported_version(requested_ver)) {
		r_http_status = 400;
		r_is_modern = true;
		Dictionary err_data;
		err_data["supported"] = _get_supported_versions_array();
		err_data["requested"] = requested_ver;
		_notify_activity(method, "unsupported version " + requested_ver, true);
		return _make_error(id, ERR_UNSUPPORTED_PROTOCOL_VERSION, vformat("Unsupported MCP protocol version '%s'.", requested_ver), err_data);
	}

	bool modern = (requested_ver == MODERN_PROTOCOL_VERSION) || (method == "server/discover" && requested_ver.is_empty());
	r_is_modern = modern;
	if (!requested_ver.is_empty()) {
		r_protocol_version = requested_ver;
	} else if (modern) {
		r_protocol_version = MODERN_PROTOCOL_VERSION;
	}

	// MCP 2026-07-28 HTTP header-body validation (strict when client signals 2026-07-28 via header or _meta).
	bool enforce_modern_headers = p_http_headers != nullptr && (header_ver == MODERN_PROTOCOL_VERSION || meta_ver == MODERN_PROTOCOL_VERSION);
	if (enforce_modern_headers && has_id) {
		if (header_ver != MODERN_PROTOCOL_VERSION) {
			r_http_status = 400;
			_notify_activity(method, "missing MCP-Protocol-Version header", true);
			return _make_error(id, ERR_HEADER_MISMATCH, "Header mismatch: MCP-Protocol-Version header is required for MCP 2026-07-28 HTTP requests.");
		}
		if (!p_http_headers->has("mcp-method")) {
			r_http_status = 400;
			_notify_activity(method, "missing Mcp-Method header", true);
			return _make_error(id, ERR_HEADER_MISMATCH, "Header mismatch: Mcp-Method header is required for MCP 2026-07-28 HTTP requests.");
		}
		String hdr_method = (*p_http_headers)["mcp-method"];
		if (hdr_method != method) {
			r_http_status = 400;
			_notify_activity(method, "Mcp-Method mismatch", true);
			return _make_error(id, ERR_HEADER_MISMATCH, vformat("Header mismatch: Mcp-Method header '%s' does not match body method '%s'.", hdr_method, method));
		}

		bool needs_name = (method == "tools/call" || method == "prompts/get" || method == "resources/read");
		if (needs_name) {
			if (!p_http_headers->has("mcp-name")) {
				r_http_status = 400;
				_notify_activity(method, "missing Mcp-Name header", true);
				return _make_error(id, ERR_HEADER_MISMATCH, vformat("Header mismatch: Mcp-Name header is required for '%s'.", method));
			}
			String decoded_name;
			if (!_decode_mcp_header_value((*p_http_headers)["mcp-name"], decoded_name)) {
				r_http_status = 400;
				_notify_activity(method, "invalid Mcp-Name header encoding", true);
				return _make_error(id, ERR_HEADER_MISMATCH, "Header mismatch: Mcp-Name header contains invalid characters or malformed Base64 sentinel.");
			}
			String body_name = (method == "resources/read") ? String(params.get("uri", "")) : String(params.get("name", ""));
			if (decoded_name != body_name) {
				r_http_status = 400;
				_notify_activity(method, "Mcp-Name mismatch", true);
				return _make_error(id, ERR_HEADER_MISMATCH, vformat("Header mismatch: Mcp-Name header '%s' does not match body value '%s'.", decoded_name, body_name));
			}
		}
	}

	// Handle notifications (no response required).
	if (!has_id || method.begins_with("notifications/")) {
		_notify_activity(method, "notification", false);
		return Variant();
	}

	// MCP 2026-07-28 mandatory discovery RPC.
	if (method == "server/discover") {
		_notify_activity("server/discover", "2026-07-28", false);
		r_is_modern = true;
		r_protocol_version = MODERN_PROTOCOL_VERSION;
		return _make_response(id, _handle_discover());
	}

	// Legacy handshake RPC (2024-11-05 .. 2025-11-25).
	if (method == "initialize") {
		String negotiated;
		Dictionary res = _handle_initialize(params, negotiated);
		r_is_modern = false;
		r_protocol_version = negotiated;
		_notify_activity("initialize", negotiated, false);
		return _make_response(id, res);
	}

	if (method == "ping") {
		Dictionary res;
		return _make_response(id, modern ? _decorate_modern_result(res) : res);
	}

	if (method == "tools/list") {
		_notify_activity("tools/list", itos(tools.size()) + " tools", false);
		Dictionary res = _handle_tools_list();
		return _make_response(id, modern ? _decorate_modern_result(res, 3600000, "public") : res);
	}

	if (method == "tools/call") {
		Dictionary res = _handle_tools_call(params);
		return _make_response(id, modern ? _decorate_modern_result(res) : res);
	}

	if (method == "resources/list") {
		Dictionary res = _handle_resources_list();
		return _make_response(id, modern ? _decorate_modern_result(res, 5000, "private") : res);
	}

	if (method == "resources/templates/list") {
		Dictionary res = _handle_resources_templates_list();
		return _make_response(id, modern ? _decorate_modern_result(res, 3600000, "public") : res);
	}

	if (method == "resources/read") {
		int err_code = 0;
		String err_msg;
		Dictionary res = _handle_resources_read(params, modern, err_code, err_msg);
		if (err_code != 0) {
			return _make_error(id, err_code, err_msg);
		}
		return _make_response(id, modern ? _decorate_modern_result(res, 1000, "private") : res);
	}

	if (method == "prompts/list") {
		Dictionary res = _handle_prompts_list();
		return _make_response(id, modern ? _decorate_modern_result(res, 3600000, "public") : res);
	}

	if (method == "prompts/get") {
		int err_code = 0;
		String err_msg;
		Dictionary res = _handle_prompts_get(params, err_code, err_msg);
		if (err_code != 0) {
			return _make_error(id, err_code, err_msg);
		}
		return _make_response(id, modern ? _decorate_modern_result(res) : res);
	}

	_notify_activity(method, "method not found", true);
	return _make_error(id, -32601, vformat("Method not found: '%s'", method));
}

MCPProtocol::ProcessResult MCPProtocol::process_http_json_rpc(const String &p_body, const HashMap<String, String> &p_headers) {
	ProcessResult out;
	Ref<JSON> parser;
	parser.instantiate();
	Error err = parser->parse(p_body);
	if (err != OK) {
		out.has_response = true;
		out.http_status = 400;
		Dictionary err_resp = _make_error(Variant(), -32700, vformat("Parse error at line %d: %s", parser->get_error_line(), parser->get_error_message()));
		out.body = JSON::stringify(err_resp, "", false);
		return out;
	}

	Variant data = parser->get_data();
	if (data.get_type() == Variant::DICTIONARY) {
		Variant resp = _dispatch_single(data, &p_headers, out.http_status, out.is_modern, out.protocol_version);
		if (resp.get_type() == Variant::DICTIONARY) {
			out.has_response = true;
			out.body = JSON::stringify(resp, "", false);
		}
		return out;
	}

	if (data.get_type() == Variant::ARRAY) {
		Array batch = data;
		if (batch.is_empty()) {
			out.has_response = true;
			out.http_status = 400;
			out.body = JSON::stringify(_make_error(Variant(), -32600, "Empty batch request."), "", false);
			return out;
		}
		Array responses;
		for (int i = 0; i < batch.size(); i++) {
			if (batch[i].get_type() != Variant::DICTIONARY) {
				responses.push_back(_make_error(Variant(), -32600, "Invalid Request in batch."));
				continue;
			}
			int item_status = 200;
			bool item_modern = false;
			String item_ver;
			Variant resp = _dispatch_single(batch[i], &p_headers, item_status, item_modern, item_ver);
			if (item_modern) {
				out.is_modern = true;
			}
			if (!item_ver.is_empty()) {
				out.protocol_version = item_ver;
			}
			if (item_status >= 400 && out.http_status == 200) {
				out.http_status = item_status;
			}
			if (resp.get_type() == Variant::DICTIONARY) {
				responses.push_back(resp);
			}
		}
		if (!responses.is_empty()) {
			out.has_response = true;
			out.body = JSON::stringify(responses, "", false);
		}
		return out;
	}

	out.has_response = true;
	out.http_status = 400;
	out.body = JSON::stringify(_make_error(Variant(), -32600, "JSON-RPC payload must be an object or array."), "", false);
	return out;
}

String MCPProtocol::process_json_rpc(const String &p_body, bool &r_has_response) {
	HashMap<String, String> empty_headers;
	ProcessResult res = process_http_json_rpc(p_body, empty_headers);
	r_has_response = res.has_response;
	return res.body;
}
