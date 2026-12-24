/**************************************************************************/
/*  mcp_tools_runtime.h                                                   */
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

#include "core/templates/hash_map.h"
#include "core/variant/dictionary.h"
#include "editor/debugger/editor_debugger_plugin.h"

class MCPProtocol;

class MCPEditorDebuggerPlugin : public EditorDebuggerPlugin {
	GDCLASS(MCPEditorDebuggerPlugin, EditorDebuggerPlugin);

	static MCPEditorDebuggerPlugin *singleton;
	HashMap<int, Dictionary> pending_replies;

protected:
	static void _bind_methods() {}

public:
	MCPEditorDebuggerPlugin();
	~MCPEditorDebuggerPlugin();

	static MCPEditorDebuggerPlugin *get_singleton() { return singleton; }

	virtual bool has_capture(const String &p_capture) const override { return p_capture == "mcp"; }
	virtual bool capture(const String &p_message, const Array &p_data, int p_session) override;

	bool take_reply(int p_req_id, Dictionary &r_reply);
};

class MCPToolsRuntime {
public:
	static void register_tools(MCPProtocol *p_protocol);
};
