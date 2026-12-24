/**************************************************************************/
/*  mcp_log_capture.cpp                                                   */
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

#include "mcp_log_capture.h"

#include "core/os/time.h"
#include "core/variant/dictionary.h"

MCPLogCapture::~MCPLogCapture() {
	detach();
}

void MCPLogCapture::attach() {
	if (attached) {
		return;
	}
	print_handler.printfunc = _print_handler;
	print_handler.userdata = this;
	add_print_handler(&print_handler);

	error_handler.errfunc = _error_handler;
	error_handler.userdata = this;
	add_error_handler(&error_handler);

	attached = true;
}

void MCPLogCapture::detach() {
	if (!attached) {
		return;
	}
	remove_print_handler(&print_handler);
	remove_error_handler(&error_handler);
	attached = false;
}

void MCPLogCapture::clear() {
	MutexLock lock(mutex);
	entries.clear();
}

uint64_t MCPLogCapture::get_current_seq() const {
	MutexLock lock(mutex);
	return next_seq - 1;
}

void MCPLogCapture::_push_entry(const Entry &p_entry) {
	MutexLock lock(mutex);
	Entry entry = p_entry;
	entry.seq = next_seq++;
	entry.timestamp_msec = Time::get_singleton() ? Time::get_singleton()->get_ticks_msec() : 0;
	if (entries.size() >= MAX_ENTRIES) {
		entries.remove_at(0);
	}
	entries.push_back(entry);
}

void MCPLogCapture::_print_handler(void *p_userdata, const String &p_string, bool p_error, bool p_rich) {
	MCPLogCapture *self = static_cast<MCPLogCapture *>(p_userdata);
	if (!self) {
		return;
	}
	Entry entry;
	entry.level = p_error ? "error" : "info";
	entry.message = p_string;
	self->_push_entry(entry);
}

void MCPLogCapture::_error_handler(void *p_userdata, const char *p_func, const char *p_file, int p_line, const char *p_error, const char *p_errorexp, bool p_editor_notify, ErrorHandlerType p_type) {
	MCPLogCapture *self = static_cast<MCPLogCapture *>(p_userdata);
	if (!self) {
		return;
	}
	Entry entry;
	switch (p_type) {
		case ERR_HANDLER_WARNING:
			entry.level = "warning";
			break;
		case ERR_HANDLER_SCRIPT:
			entry.level = "script_error";
			break;
		case ERR_HANDLER_SHADER:
			entry.level = "shader_error";
			break;
		default:
			entry.level = "error";
			break;
	}
	String err_text = (p_errorexp && p_errorexp[0]) ? String::utf8(p_errorexp) : String::utf8(p_error ? p_error : "");
	entry.message = err_text;
	entry.source_file = p_file ? String::utf8(p_file) : String();
	entry.source_line = p_line;
	entry.source_function = p_func ? String::utf8(p_func) : String();
	self->_push_entry(entry);
}

Array MCPLogCapture::get_entries(int p_limit, const String &p_level_filter, uint64_t p_since_seq) const {
	MutexLock lock(mutex);
	Array result;
	if (p_limit <= 0) {
		p_limit = 100;
	}

	Vector<int> matched_indices;
	for (int i = 0; i < entries.size(); i++) {
		const Entry &e = entries[i];
		if (e.seq <= p_since_seq) {
			continue;
		}
		if (!p_level_filter.is_empty() && p_level_filter != "all") {
			if (p_level_filter == "errors") {
				if (e.level != "error" && e.level != "script_error" && e.level != "shader_error") {
					continue;
				}
			} else if (e.level != p_level_filter) {
				continue;
			}
		}
		matched_indices.push_back(i);
	}

	int start = MAX(0, matched_indices.size() - p_limit);
	for (int i = start; i < matched_indices.size(); i++) {
		const Entry &e = entries[matched_indices[i]];
		Dictionary d;
		d["seq"] = (int64_t)e.seq;
		d["timestamp_msec"] = (int64_t)e.timestamp_msec;
		d["level"] = e.level;
		d["message"] = e.message;
		if (!e.source_file.is_empty()) {
			d["file"] = e.source_file;
			d["line"] = e.source_line;
			d["function"] = e.source_function;
		}
		result.push_back(d);
	}
	return result;
}
