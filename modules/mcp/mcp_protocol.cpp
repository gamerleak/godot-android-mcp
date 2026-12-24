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

#include "core/io/json.h"
#include "core/version.h"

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

Dictionary MCPProtocol::_make_response(const Variant &p_id, const Variant &p_result) const {
	Dictionary resp;
	resp["jsonrpc"] = "2.0";
	resp["id"] = p_id;
	resp["result"] = p_result;
	return resp;
}

Dictionary MCPProtocol::_make_error(const Variant &p_id, int p_code, const String &p_message) const {
	Dictionary resp;
	resp["jsonrpc"] = "2.0";
	resp["id"] = p_id;
	Dictionary err;
	err["code"] = p_code;
	err["message"] = p_message;
	resp["error"] = err;
	return resp;
}

Dictionary MCPProtocol::_handle_initialize(const Dictionary &p_params) const {
	String client_ver = p_params.get("protocolVersion", "2025-03-26");
	String negotiated_ver = "2025-03-26";
	if (client_ver == "2025-06-18" || client_ver == "2025-03-26" || client_ver == "2024-11-05") {
		negotiated_ver = client_ver;
	}

	Dictionary capabilities;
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

	Dictionary server_info;
	server_info["name"] = "godot-mcp";
	server_info["version"] = "1.0.0";
	server_info["title"] = "Godot Engine Native MCP Server (" + String(GODOT_VERSION_FULL_CONFIG) + ")";

	Dictionary result;
	result["protocolVersion"] = negotiated_ver;
	result["capabilities"] = capabilities;
	result["serverInfo"] = server_info;
	result["instructions"] =
			"You are connected directly to a live Godot Engine Editor via its native C++ MCP server. "
			"Use capture_editor_screen or capture_viewport to visually inspect the editor and viewports, "
			"get_editor_state and get_scene_tree to understand the active scene, get_editor_log to check runtime/editor errors, "
			"scene/node tools (with full Undo/Redo) to build and modify scenes, file/script tools to write and validate GDScript/shaders, "
			"query_class_db to verify Godot 4.8 APIs, and execute_editor_script for advanced procedural editor operations.";
	return result;
}

Dictionary MCPProtocol::_handle_tools_list() const {
	Array list;
	for (int i = 0; i < tools.size(); i++) {
		const ToolDef &t = tools[i];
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

Dictionary MCPProtocol::_handle_resources_list() const {
	Array list;
	for (int i = 0; i < resources.size(); i++) {
		const ResourceDef &r = resources[i];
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

Dictionary MCPProtocol::_handle_resources_read(const Dictionary &p_params, int &r_err_code, String &r_err_msg) const {
	String uri = p_params.get("uri", "");
	if (!resource_index.has(uri)) {
		r_err_code = -32002;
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
		p["name"] = "inspect_editor_and_scene";
		p["description"] = "Capture the current Godot editor screen, inspect the scene tree and output logs, and summarize what is currently open and any issues.";
		list.push_back(p);
	}
	{
		Dictionary p;
		p["name"] = "debug_recent_errors";
		p["description"] = "Read recent Godot editor/runtime errors, inspect the offending scripts and scene nodes, and propose or apply a fix.";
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

Variant MCPProtocol::_dispatch_single(const Dictionary &p_req) {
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

	// Handle notifications (no response required).
	if (!has_id || method.begins_with("notifications/")) {
		_notify_activity(method, "notification", false);
		return Variant();
	}

	if (method == "initialize") {
		_notify_activity("initialize", String(params.get("protocolVersion", "")), false);
		return _make_response(id, _handle_initialize(params));
	}
	if (method == "ping") {
		return _make_response(id, Dictionary());
	}
	if (method == "tools/list") {
		_notify_activity("tools/list", itos(tools.size()) + " tools", false);
		return _make_response(id, _handle_tools_list());
	}
	if (method == "tools/call") {
		return _make_response(id, _handle_tools_call(params));
	}
	if (method == "resources/list") {
		return _make_response(id, _handle_resources_list());
	}
	if (method == "resources/read") {
		int err_code = 0;
		String err_msg;
		Dictionary res = _handle_resources_read(params, err_code, err_msg);
		if (err_code != 0) {
			return _make_error(id, err_code, err_msg);
		}
		return _make_response(id, res);
	}
	if (method == "prompts/list") {
		return _make_response(id, _handle_prompts_list());
	}
	if (method == "prompts/get") {
		int err_code = 0;
		String err_msg;
		Dictionary res = _handle_prompts_get(params, err_code, err_msg);
		if (err_code != 0) {
			return _make_error(id, err_code, err_msg);
		}
		return _make_response(id, res);
	}

	_notify_activity(method, "method not found", true);
	return _make_error(id, -32601, vformat("Method not found: '%s'", method));
}

String MCPProtocol::process_json_rpc(const String &p_body, bool &r_has_response) {
	r_has_response = false;
	Ref<JSON> parser;
	parser.instantiate();
	Error err = parser->parse(p_body);
	if (err != OK) {
		r_has_response = true;
		Dictionary err_resp = _make_error(Variant(), -32700, vformat("Parse error at line %d: %s", parser->get_error_line(), parser->get_error_message()));
		return JSON::stringify(err_resp, "", false);
	}

	Variant data = parser->get_data();
	if (data.get_type() == Variant::DICTIONARY) {
		Variant resp = _dispatch_single(data);
		if (resp.get_type() == Variant::DICTIONARY) {
			r_has_response = true;
			return JSON::stringify(resp, "", false);
		}
		return String();
	}

	if (data.get_type() == Variant::ARRAY) {
		Array batch = data;
		if (batch.is_empty()) {
			r_has_response = true;
			return JSON::stringify(_make_error(Variant(), -32600, "Empty batch request."), "", false);
		}
		Array responses;
		for (int i = 0; i < batch.size(); i++) {
			if (batch[i].get_type() != Variant::DICTIONARY) {
				responses.push_back(_make_error(Variant(), -32600, "Invalid Request in batch."));
				continue;
			}
			Variant resp = _dispatch_single(batch[i]);
			if (resp.get_type() == Variant::DICTIONARY) {
				responses.push_back(resp);
			}
		}
		if (!responses.is_empty()) {
			r_has_response = true;
			return JSON::stringify(responses, "", false);
		}
		return String();
	}

	r_has_response = true;
	return JSON::stringify(_make_error(Variant(), -32600, "JSON-RPC payload must be an object or array."), "", false);
}
