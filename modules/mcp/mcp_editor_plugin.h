/**************************************************************************/
/*  mcp_editor_plugin.h                                                   */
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

#include "editor/plugins/editor_plugin.h"

class MCPEditorDock;
class MCPEditorDebuggerPlugin;
class MCPHttpServer;
class MCPLogCapture;
class MCPProtocol;
class MCPEditorPlugin;

class MCPBackgroundPoller : public Object {
	GDCLASS(MCPBackgroundPoller, Object);

	MCPEditorPlugin *plugin = nullptr;

protected:
	static void _bind_methods();

public:
	void set_plugin(MCPEditorPlugin *p_plugin) { plugin = p_plugin; }
	void poll_background();
};

class MCPEditorPlugin : public EditorPlugin {
	GDCLASS(MCPEditorPlugin, EditorPlugin);

	MCPLogCapture *log_capture = nullptr;
	MCPProtocol *protocol = nullptr;
	MCPHttpServer *http_server = nullptr;
	MCPEditorDock *dock = nullptr;
	Ref<MCPEditorDebuggerPlugin> debugger_plugin;
	MCPBackgroundPoller *bg_poller = nullptr;
	bool bg_poller_registered = false;

	bool settings_initialized = false;
	bool manual_stopped = false;
	int last_client_count = -1;

	void _register_editor_settings();
	void _apply_settings_and_sync_server();
	void _sync_android_keep_alive();
	void _refresh_dock();

	static void _on_protocol_activity(const String &p_method, const String &p_detail, bool p_is_error, void *p_userdata);

protected:
	void _notification(int p_what);
	static void _bind_methods() {}

public:
	MCPEditorPlugin();
	~MCPEditorPlugin();

	virtual String get_plugin_name() const override { return "MCPServer"; }

	void toggle_server_from_ui();
	void set_allow_lan_from_ui(bool p_allow_lan);
	void set_keep_alive_from_ui(bool p_keep_alive);
	void set_port_from_ui(int p_port);
	void poll_from_background();
};
