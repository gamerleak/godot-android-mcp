/**************************************************************************/
/*  mcp_editor_dock.cpp                                                   */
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

#include "mcp_editor_dock.h"

#include "mcp_editor_plugin.h"

#include "core/io/ip.h"
#include "core/object/callable_mp.h"
#include "core/os/time.h"
#include "editor/themes/editor_scale.h"
#include "scene/gui/box_container.h"
#include "scene/gui/button.h"
#include "scene/gui/check_button.h"
#include "scene/gui/label.h"
#include "scene/gui/line_edit.h"
#include "scene/gui/spin_box.h"
#include "scene/gui/text_edit.h"
#include "servers/display/display_server.h"

MCPEditorDock::MCPEditorDock(MCPEditorPlugin *p_plugin) {
	plugin = p_plugin;

	set_name("MCP");
	set_title(TTR("MCP"));
	set_layout_key("mcp_server");
	set_default_slot(EditorDock::DOCK_SLOT_BOTTOM);
	set_available_layouts(EditorDock::DOCK_LAYOUT_ALL);

	VBoxContainer *root_vb = memnew(VBoxContainer);
	root_vb->set_h_size_flags(SIZE_EXPAND_FILL);
	root_vb->set_v_size_flags(SIZE_EXPAND_FILL);
	add_child(root_vb);

	// Top control bar (wraps nicely on narrow Android screens).
	HBoxContainer *top_bar = memnew(HBoxContainer);
	top_bar->set_h_size_flags(SIZE_EXPAND_FILL);
	root_vb->add_child(top_bar);

	status_label = memnew(Label);
	status_label->set_text("MCP: Stopped");
	top_bar->add_child(status_label);

	toggle_btn = memnew(Button);
	toggle_btn->set_text(TTR("Start"));
	toggle_btn->connect(SceneStringName(pressed), callable_mp(this, &MCPEditorDock::_on_toggle_pressed));
	top_bar->add_child(toggle_btn);

	Label *port_lbl = memnew(Label);
	port_lbl->set_text(TTR("Port:"));
	top_bar->add_child(port_lbl);

	port_spin = memnew(SpinBox);
	port_spin->set_min(1024);
	port_spin->set_max(65535);
	port_spin->set_step(1);
	port_spin->set_value(6550);
	port_spin->set_custom_minimum_size(Size2(90 * EDSCALE, 0));
	port_spin->connect(SceneStringName(value_changed), callable_mp(this, &MCPEditorDock::_on_port_changed));
	top_bar->add_child(port_spin);

	lan_check = memnew(CheckButton);
	lan_check->set_text(TTR("Allow LAN (Wi-Fi)"));
	lan_check->set_tooltip_text(TTR("Bind on 0.0.0.0 so AI clients on another device on the same Wi-Fi network can connect."));
	lan_check->connect(SceneStringName(toggled), callable_mp(this, &MCPEditorDock::_on_lan_toggled));
	top_bar->add_child(lan_check);

	keep_alive_check = memnew(CheckButton);
	keep_alive_check->set_text(TTR("Keep Alive (BG)"));
	keep_alive_check->set_tooltip_text(TTR("On Android, run a Foreground Service and background poll loop so MCP stays responsive when switching to Termux/OpenCode."));
	keep_alive_check->connect(SceneStringName(toggled), callable_mp(this, &MCPEditorDock::_on_keep_alive_toggled));
	top_bar->add_child(keep_alive_check);

	stats_label = memnew(Label);
	stats_label->set_h_size_flags(SIZE_EXPAND_FILL);
	stats_label->set_horizontal_alignment(HORIZONTAL_ALIGNMENT_RIGHT);
	top_bar->add_child(stats_label);

	// Endpoint URL row.
	HBoxContainer *url_bar = memnew(HBoxContainer);
	url_bar->set_h_size_flags(SIZE_EXPAND_FILL);
	root_vb->add_child(url_bar);

	Label *ep_lbl = memnew(Label);
	ep_lbl->set_text(TTR("Endpoint:"));
	url_bar->add_child(ep_lbl);

	url_edit = memnew(LineEdit);
	url_edit->set_editable(false);
	url_edit->set_h_size_flags(SIZE_EXPAND_FILL);
	url_edit->set_text("http://127.0.0.1:6550/mcp");
	url_bar->add_child(url_edit);

	copy_url_btn = memnew(Button);
	copy_url_btn->set_text(TTR("Copy URL"));
	copy_url_btn->connect(SceneStringName(pressed), callable_mp(this, &MCPEditorDock::_on_copy_url_pressed));
	url_bar->add_child(copy_url_btn);

	clear_log_btn = memnew(Button);
	clear_log_btn->set_text(TTR("Clear Log"));
	clear_log_btn->connect(SceneStringName(pressed), callable_mp(this, &MCPEditorDock::_on_clear_log_pressed));
	url_bar->add_child(clear_log_btn);

	// LAN IPv4 addresses helper line (shown when Allow LAN is active).
	lan_urls_label = memnew(Label);
	lan_urls_label->set_visible(false);
	lan_urls_label->set_autowrap_mode(TextServer::AUTOWRAP_WORD_SMART);
	root_vb->add_child(lan_urls_label);

	// Live activity log.
	log_view = memnew(TextEdit);
	log_view->set_editable(false);
	log_view->set_h_size_flags(SIZE_EXPAND_FILL);
	log_view->set_v_size_flags(SIZE_EXPAND_FILL);
	log_view->set_custom_minimum_size(Size2(0, 120 * EDSCALE));
	log_view->set_placeholder(TTR("MCP activity log: AI tool calls and requests will appear here..."));
	root_vb->add_child(log_view);
}

void MCPEditorDock::_on_toggle_pressed() {
	if (plugin) {
		plugin->toggle_server_from_ui();
	}
}

void MCPEditorDock::_on_copy_url_pressed() {
	if (url_edit && DisplayServer::get_singleton()) {
		DisplayServer::get_singleton()->clipboard_set(url_edit->get_text());
	}
}

void MCPEditorDock::_on_lan_toggled(bool p_pressed) {
	if (plugin) {
		plugin->set_allow_lan_from_ui(p_pressed);
	}
}

void MCPEditorDock::_on_keep_alive_toggled(bool p_pressed) {
	if (plugin) {
		plugin->set_keep_alive_from_ui(p_pressed);
	}
}

void MCPEditorDock::_on_port_changed(double p_val) {
	if (plugin) {
		plugin->set_port_from_ui((int)p_val);
	}
}

void MCPEditorDock::_on_clear_log_pressed() {
	if (log_view) {
		log_view->clear();
		log_line_count = 0;
	}
}

void MCPEditorDock::update_status(bool p_running, const String &p_host, int p_port, int p_clients, int p_tools, int p_resources, bool p_allow_lan, bool p_keep_alive) {
	if (status_label) {
		status_label->set_text(p_running ? TTR("MCP: Running") : TTR("MCP: Stopped"));
	}
	if (toggle_btn) {
		toggle_btn->set_text(p_running ? TTR("Stop") : TTR("Start"));
	}
	if (port_spin) {
		port_spin->set_value_no_signal(p_port);
	}
	if (lan_check) {
		lan_check->set_pressed_no_signal(p_allow_lan);
	}
	if (keep_alive_check) {
		keep_alive_check->set_pressed_no_signal(p_keep_alive);
	}
	if (stats_label) {
		stats_label->set_text(vformat("%d tools | %d resources | %d clients", p_tools, p_resources, p_clients));
	}

	String display_host = (p_host == "0.0.0.0" || p_host.is_empty()) ? String("127.0.0.1") : p_host;
	String primary_url = vformat("http://%s:%d/mcp", display_host, p_port);
	if (url_edit) {
		url_edit->set_text(primary_url);
	}

	if (lan_urls_label) {
		if (p_allow_lan && p_running && IP::get_singleton()) {
			List<IPAddress> addrs;
			IP::get_singleton()->get_local_addresses(&addrs);
			PackedStringArray lan_list;
			for (const IPAddress &addr : addrs) {
				if (!addr.is_ipv4()) {
					continue;
				}
				String s = String(addr);
				if (s.begins_with("127.") || s.begins_with("169.254.")) {
					continue;
				}
				lan_list.push_back(vformat("http://%s:%d/mcp", s, p_port));
			}
			if (!lan_list.is_empty()) {
				lan_urls_label->set_text(vformat("Wi-Fi / LAN URLs (SSE legacy: /sse): %s", String("  |  ").join(lan_list)));
				lan_urls_label->set_visible(true);
				// Prefer the first LAN URL in the copyable field when Allow LAN is on.
				if (url_edit) {
					url_edit->set_text(lan_list[0]);
				}
			} else {
				lan_urls_label->set_text(TTR("Allow LAN enabled (0.0.0.0), no active Wi-Fi IPv4 address detected."));
				lan_urls_label->set_visible(true);
			}
		} else {
			lan_urls_label->set_visible(false);
		}
	}
}

void MCPEditorDock::append_activity(const String &p_method, const String &p_detail, bool p_is_error) {
	if (!log_view) {
		return;
	}
	String ts = Time::get_singleton() ? Time::get_singleton()->get_time_string_from_system() : String("00:00:00");
	String line = vformat("[%s] %s%s%s\n",
			ts,
			p_is_error ? "[ERR] " : "",
			p_method,
			p_detail.is_empty() ? String() : (" -> " + p_detail));

	if (log_line_count >= MAX_LOG_LINES) {
		log_view->clear();
		log_line_count = 0;
	}
	log_view->insert_text_at_caret(line);
	log_view->set_caret_line(log_view->get_line_count());
	log_line_count++;
}
