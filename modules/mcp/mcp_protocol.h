/**************************************************************************/
/*  mcp_protocol.h                                                        */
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

#pragma once

#include "core/string/ustring.h"
#include "core/templates/hash_map.h"
#include "core/templates/vector.h"
#include "core/variant/array.h"
#include "core/variant/dictionary.h"
#include "core/variant/variant.h"

class MCPLogCapture;

class MCPProtocol {
public:
	static constexpr const char *MODERN_PROTOCOL_VERSION = "2026-07-28";

	// MCP 2026-07-28 reserved protocol error codes.
	static constexpr int ERR_HEADER_MISMATCH = -32020;
	static constexpr int ERR_MISSING_CLIENT_CAPABILITY = -32021;
	static constexpr int ERR_UNSUPPORTED_PROTOCOL_VERSION = -32022;

	typedef Dictionary (*ToolHandler)(const Dictionary &p_args, void *p_userdata);
	typedef String (*ResourceHandler)(const String &p_uri, void *p_userdata, String *r_error);
	typedef void (*ActivityCallback)(const String &p_method, const String &p_detail, bool p_is_error, void *p_userdata);

	struct ToolDef {
		String name;
		String description;
		Dictionary input_schema;
		ToolHandler handler = nullptr;
		void *userdata = nullptr;
	};

	struct ResourceDef {
		String uri;
		String name;
		String description;
		String mime_type;
		ResourceHandler handler = nullptr;
		void *userdata = nullptr;
	};

	struct ProcessResult {
		bool has_response = false;
		int http_status = 200;
		bool is_modern = false;
		String protocol_version;
		String body;
	};

private:
	Vector<ToolDef> tools;
	HashMap<String, int> tool_index;

	Vector<ResourceDef> resources;
	HashMap<String, int> resource_index;

	ActivityCallback activity_cb = nullptr;
	void *activity_userdata = nullptr;

	static bool _is_supported_version(const String &p_ver);
	static Array _get_supported_versions_array();
	static bool _decode_mcp_header_value(const String &p_raw, String &r_decoded);

	Dictionary _make_server_info() const;
	Dictionary _make_capabilities(bool p_modern) const;
	String _make_instructions() const;
	Dictionary _decorate_modern_result(Dictionary p_result, int64_t p_ttl_ms = -1, const String &p_cache_scope = String()) const;

	Dictionary _make_response(const Variant &p_id, const Variant &p_result) const;
	Dictionary _make_error(const Variant &p_id, int p_code, const String &p_message, const Variant &p_data = Variant()) const;

	Variant _dispatch_single(const Dictionary &p_req, const HashMap<String, String> *p_http_headers, int &r_http_status, bool &r_is_modern, String &r_protocol_version);

	Dictionary _handle_discover() const;
	Dictionary _handle_initialize(const Dictionary &p_params, String &r_negotiated_version) const;
	Dictionary _handle_tools_list() const;
	Dictionary _handle_tools_call(const Dictionary &p_params);
	Dictionary _handle_resources_list() const;
	Dictionary _handle_resources_templates_list() const;
	Dictionary _handle_resources_read(const Dictionary &p_params, bool p_modern, int &r_err_code, String &r_err_msg) const;
	Dictionary _handle_prompts_list() const;
	Dictionary _handle_prompts_get(const Dictionary &p_params, int &r_err_code, String &r_err_msg) const;

	void _notify_activity(const String &p_method, const String &p_detail, bool p_is_error) const;

public:
	void register_tool(const String &p_name, const String &p_description, const Dictionary &p_input_schema, ToolHandler p_handler, void *p_userdata = nullptr);
	void register_resource(const String &p_uri, const String &p_name, const String &p_description, const String &p_mime_type, ResourceHandler p_handler, void *p_userdata = nullptr);

	void set_activity_callback(ActivityCallback p_cb, void *p_userdata);

	int get_tool_count() const { return tools.size(); }
	int get_resource_count() const { return resources.size(); }
	static Array get_supported_versions();

	// Direct internal tool invocation (used by batch_operations).
	Dictionary call_tool_direct(const String &p_name, const Dictionary &p_args);

	// Dual-era Streamable HTTP entry point (validates MCP 2026-07-28 standard headers when applicable).
	ProcessResult process_http_json_rpc(const String &p_body, const HashMap<String, String> &p_headers);

	// Transport-neutral entry point (used by legacy /messages SSE endpoint).
	String process_json_rpc(const String &p_body, bool &r_has_response);
};
