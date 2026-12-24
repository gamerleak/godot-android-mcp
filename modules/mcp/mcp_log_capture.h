/**************************************************************************/
/*  mcp_log_capture.h                                                     */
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

#include "core/error/error_macros.h"
#include "core/os/mutex.h"
#include "core/string/print_string.h"
#include "core/string/ustring.h"
#include "core/templates/vector.h"
#include "core/variant/array.h"

class MCPLogCapture {
public:
	struct Entry {
		uint64_t seq = 0;
		uint64_t timestamp_msec = 0;
		String level; // "info", "warning", "error", "script_error", "shader_error"
		String message;
		String source_file;
		int source_line = 0;
		String source_function;
	};

private:
	static constexpr int MAX_ENTRIES = 1000;

	mutable Mutex mutex;
	Vector<Entry> entries;
	uint64_t next_seq = 1;
	bool attached = false;

	PrintHandlerList print_handler;
	ErrorHandlerList error_handler;

	static void _print_handler(void *p_userdata, const String &p_string, bool p_error, bool p_rich);
	static void _error_handler(void *p_userdata, const char *p_func, const char *p_file, int p_line, const char *p_error, const char *p_errorexp, bool p_editor_notify, ErrorHandlerType p_type);

	void _push_entry(const Entry &p_entry);

public:
	MCPLogCapture() = default;
	~MCPLogCapture();

	void attach();
	void detach();
	void clear();

	uint64_t get_current_seq() const;
	Array get_entries(int p_limit = 100, const String &p_level_filter = String(), uint64_t p_since_seq = 0) const;
};
