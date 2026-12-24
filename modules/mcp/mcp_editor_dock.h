/**************************************************************************/
/*  mcp_editor_dock.h                                                     */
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

#include "editor/docks/editor_dock.h"

class Button;
class CheckButton;
class Label;
class LineEdit;
class MCPEditorPlugin;
class SpinBox;
class TextEdit;

class MCPEditorDock : public EditorDock {
	GDCLASS(MCPEditorDock, EditorDock);

	MCPEditorPlugin *plugin = nullptr;

	Label *status_label = nullptr;
	Label *stats_label = nullptr;
	LineEdit *url_edit = nullptr;
	Label *lan_urls_label = nullptr;
	Button *toggle_btn = nullptr;
	Button *copy_url_btn = nullptr;
	CheckButton *lan_check = nullptr;
	CheckButton *keep_alive_check = nullptr;
	SpinBox *port_spin = nullptr;
	Button *clear_log_btn = nullptr;
	TextEdit *log_view = nullptr;

	int log_line_count = 0;
	static constexpr int MAX_LOG_LINES = 200;

	void _on_toggle_pressed();
	void _on_copy_url_pressed();
	void _on_lan_toggled(bool p_pressed);
	void _on_keep_alive_toggled(bool p_pressed);
	void _on_port_changed(double p_val);
	void _on_clear_log_pressed();

protected:
	static void _bind_methods() {}

public:
	MCPEditorDock(MCPEditorPlugin *p_plugin = nullptr);

	void update_status(bool p_running, const String &p_host, int p_port, int p_clients, int p_tools, int p_resources, bool p_allow_lan, bool p_keep_alive);
	void append_activity(const String &p_method, const String &p_detail, bool p_is_error);
};
