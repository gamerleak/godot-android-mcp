/**************************************************************************/
/*  mcp_editor_plugin.cpp                                                 */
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

#include "mcp_editor_plugin.h"

#include "mcp_editor_dock.h"
#include "mcp_http_server.h"
#include "mcp_log_capture.h"
#include "mcp_protocol.h"
#include "mcp_tools_debugger.h"
#include "mcp_tools_editor.h"
#include "mcp_tools_project.h"
#include "mcp_tools_scene.h"
#include "mcp_tools_subsystems.h"

#include "editor/editor_node.h"
#include "editor/settings/editor_settings.h"

MCPEditorPlugin::MCPEditorPlugin() {
	log_capture = memnew(MCPLogCapture);
	protocol = memnew(MCPProtocol);
	http_server = memnew(MCPHttpServer);

	protocol->set_activity_callback(&MCPEditorPlugin::_on_protocol_activity, this);
	MCPToolsEditor::register_tools(protocol, log_capture);
	MCPToolsScene::register_tools(protocol);
	MCPToolsProject::register_tools(protocol);
	MCPToolsDebugger::register_tools(protocol);
	MCPToolsSubsystems::register_tools(protocol);

	http_server->set_protocol(protocol);

	dock = memnew(MCPEditorDock(this));
	add_dock(dock);
}

MCPEditorPlugin::~MCPEditorPlugin() {
	if (http_server) {
		http_server->stop();
		memdelete(http_server);
		http_server = nullptr;
	}
	if (protocol) {
		memdelete(protocol);
		protocol = nullptr;
	}
	if (log_capture) {
		log_capture->detach();
		memdelete(log_capture);
		log_capture = nullptr;
	}
	if (dock) {
		remove_dock(dock);
		memdelete(dock);
		dock = nullptr;
	}
}

void MCPEditorPlugin::_register_editor_settings() {
	if (settings_initialized || !EditorSettings::get_singleton()) {
		return;
	}
	settings_initialized = true;

	EDITOR_DEF("network/mcp_server/enabled", true);
	EDITOR_DEF("network/mcp_server/host", "127.0.0.1");
	EDITOR_DEF("network/mcp_server/allow_lan", false);
	EDITOR_DEF("network/mcp_server/port", 6550);
	EditorSettings::get_singleton()->add_property_hint(PropertyInfo(Variant::INT, "network/mcp_server/port", PROPERTY_HINT_RANGE, "1024,65535,1"));
	EDITOR_DEF("network/mcp_server/auth_token", "");
	EDITOR_DEF("network/mcp_server/allow_script_execution", true);
	EDITOR_DEF("network/mcp_server/screenshot_max_width", 1280);
	EditorSettings::get_singleton()->add_property_hint(PropertyInfo(Variant::INT, "network/mcp_server/screenshot_max_width", PROPERTY_HINT_RANGE, "0,4096,16"));
}

void MCPEditorPlugin::_apply_settings_and_sync_server() {
	if (!EditorSettings::get_singleton() || !http_server) {
		return;
	}

	bool enabled = (bool)EDITOR_GET("network/mcp_server/enabled") && !manual_stopped;
	bool allow_lan = (bool)EDITOR_GET("network/mcp_server/allow_lan");
	String cfg_host = String(EDITOR_GET("network/mcp_server/host")).strip_edges();
	String bind_host = allow_lan ? String("0.0.0.0") : (cfg_host.is_empty() ? String("127.0.0.1") : cfg_host);
	int port = (int)EDITOR_GET("network/mcp_server/port");
	String token = String(EDITOR_GET("network/mcp_server/auth_token")).strip_edges();

	http_server->set_auth_token(token);

	if (!enabled) {
		if (http_server->is_listening()) {
			http_server->stop();
			if (dock) {
				dock->append_activity("server", "Stopped", false);
			}
		}
		_refresh_dock();
		return;
	}

	bool need_restart = !http_server->is_listening() || http_server->get_port() != port || http_server->get_host() != bind_host;
	if (need_restart) {
		Error err = http_server->start(port, bind_host);
		if (err == OK) {
			if (dock) {
				dock->append_activity("server", vformat("Listening on http://%s:%d/mcp", bind_host, port), false);
			}
		} else {
			if (dock) {
				dock->append_activity("server", vformat("Failed to bind %s:%d (err=%d)", bind_host, port, (int)err), true);
			}
		}
	}

	_refresh_dock();
}

void MCPEditorPlugin::_refresh_dock() {
	if (!dock || !http_server || !protocol) {
		return;
	}
	bool allow_lan = EditorSettings::get_singleton() && EditorSettings::get_singleton()->has_setting("network/mcp_server/allow_lan")
			? (bool)EditorSettings::get_singleton()->get_setting("network/mcp_server/allow_lan")
			: false;
	int port = http_server->is_listening() ? http_server->get_port()
										   : (EditorSettings::get_singleton() && EditorSettings::get_singleton()->has_setting("network/mcp_server/port")
														   ? (int)EditorSettings::get_singleton()->get_setting("network/mcp_server/port")
														   : 6550);
	String host = http_server->is_listening() ? http_server->get_host() : (allow_lan ? String("0.0.0.0") : String("127.0.0.1"));
	int clients = http_server->get_client_count();
	last_client_count = clients;
	dock->update_status(http_server->is_listening(), host, port, clients, protocol->get_tool_count(), protocol->get_resource_count(), allow_lan);
}

void MCPEditorPlugin::_on_protocol_activity(const String &p_method, const String &p_detail, bool p_is_error, void *p_userdata) {
	MCPEditorPlugin *self = static_cast<MCPEditorPlugin *>(p_userdata);
	if (self && self->dock) {
		self->dock->append_activity(p_method, p_detail, p_is_error);
	}
}

void MCPEditorPlugin::_notification(int p_what) {
	switch (p_what) {
		case NOTIFICATION_ENTER_TREE: {
			_register_editor_settings();
			if (log_capture) {
				log_capture->attach();
			}
			_apply_settings_and_sync_server();
			set_process_internal(true);
		} break;

		case NOTIFICATION_EXIT_TREE: {
			set_process_internal(false);
			if (http_server) {
				http_server->stop();
			}
			if (log_capture) {
				log_capture->detach();
			}
		} break;

		case NOTIFICATION_INTERNAL_PROCESS: {
			if (http_server && http_server->is_listening()) {
				http_server->poll(8000);
				int cur_clients = http_server->get_client_count();
				if (cur_clients != last_client_count) {
					_refresh_dock();
				}
			}
		} break;

		case EditorSettings::NOTIFICATION_EDITOR_SETTINGS_CHANGED: {
			if (EditorSettings::get_singleton() && EditorSettings::get_singleton()->check_changed_settings_in_group("network/mcp_server")) {
				manual_stopped = false;
				_apply_settings_and_sync_server();
			}
		} break;
	}
}

void MCPEditorPlugin::toggle_server_from_ui() {
	if (!http_server) {
		return;
	}
	if (http_server->is_listening()) {
		manual_stopped = true;
		http_server->stop();
		if (dock) {
			dock->append_activity("server", "Stopped by user", false);
		}
		_refresh_dock();
	} else {
		manual_stopped = false;
		if (EditorSettings::get_singleton()) {
			EditorSettings::get_singleton()->set_setting("network/mcp_server/enabled", true);
		}
		_apply_settings_and_sync_server();
	}
}

void MCPEditorPlugin::set_allow_lan_from_ui(bool p_allow_lan) {
	if (EditorSettings::get_singleton()) {
		EditorSettings::get_singleton()->set_setting("network/mcp_server/allow_lan", p_allow_lan);
		EditorSettings::save();
	}
	_apply_settings_and_sync_server();
}

void MCPEditorPlugin::set_port_from_ui(int p_port) {
	if (p_port < 1024 || p_port > 65535) {
		return;
	}
	if (EditorSettings::get_singleton()) {
		EditorSettings::get_singleton()->set_setting("network/mcp_server/port", p_port);
		EditorSettings::save();
	}
	_apply_settings_and_sync_server();
}
