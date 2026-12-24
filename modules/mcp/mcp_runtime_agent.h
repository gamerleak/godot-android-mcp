/**************************************************************************/
/*  mcp_runtime_agent.h                                                   */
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

#include "core/input/input_enums.h"
#include "core/math/vector2.h"
#include "core/object/object.h"
#include "core/os/keyboard.h"
#include "core/string/string_name.h"
#include "core/string/ustring.h"
#include "core/templates/vector.h"
#include "core/variant/array.h"
#include "core/variant/dictionary.h"

class MCPRuntimeAgent : public Object {
	GDCLASS(MCPRuntimeAgent, Object);

public:
	enum HoldKind {
		HOLD_ACTION,
		HOLD_KEY,
		HOLD_MOUSE_BUTTON,
		HOLD_TOUCH,
		HOLD_JOY_BUTTON,
		HOLD_JOY_AXIS,
	};

	struct ActiveHold {
		HoldKind kind = HOLD_ACTION;
		String id_key; // Unique dedup key (e.g. "action:ui_right", "key:69", "touch:0").
		StringName action;
		Key keycode = Key::NONE;
		bool physical = false;
		bool shift = false;
		bool ctrl = false;
		bool alt = false;
		bool meta = false;
		MouseButton mouse_button = MouseButton::LEFT;
		int touch_index = 0;
		Vector2 position;
		int joy_device = 0;
		JoyButton joy_button = JoyButton::A;
		JoyAxis joy_axis = JoyAxis::LEFT_X;
		float value = 1.0f;
		uint64_t started_ms = 0;
		uint64_t release_at_ms = 0; // 0 = indefinite hold until explicitly released.
		int seq_id = 0; // 0 = manual/standalone hold.
	};

	struct ActiveDrag {
		bool is_touch = false;
		int touch_index = 0;
		MouseButton mouse_button = MouseButton::LEFT;
		Vector2 from_pos;
		Vector2 to_pos;
		Vector2 last_pos;
		uint64_t start_ms = 0;
		uint64_t end_ms = 0;
		int seq_id = 0;
	};

	struct ScheduledEvent {
		uint64_t fire_at_ms = 0;
		Dictionary step;
	};

	struct ActiveSequence {
		int seq_id = 0;
		int reply_req_id = -1; // >= 0 when waiting to reply on completion.
		uint64_t start_ms = 0;
		uint64_t expected_end_ms = 0;
		int executed_steps = 0;
		int total_steps = 0;
		Vector<ScheduledEvent> events;
	};

private:
	static MCPRuntimeAgent *singleton;

	bool hooked_scene_tree = false;
	int next_seq_id = 1;
	Vector2 last_mouse_pos;
	Vector<ActiveHold> active_holds;
	Vector<ActiveDrag> active_drags;
	Vector<ActiveSequence> active_sequences;

	void _ensure_scene_tree_hook();
	void _on_process_frame();

	static Error _capture_message(void *p_user, const String &p_msg, const Array &p_args, bool &r_captured);
	void _send_reply(int p_req_id, const Dictionary &p_payload);

	void _handle_single_input(int p_req_id, const Dictionary &p_payload);
	void _handle_input_sequence(int p_req_id, const Dictionary &p_payload);
	void _handle_cancel_inputs(int p_req_id, const Dictionary &p_payload);
	void _handle_input_status(int p_req_id);
	void _handle_exec_script(int p_req_id, const Dictionary &p_payload);

	bool _execute_step(const Dictionary &p_step, uint64_t p_now_ms, int p_seq_id, String *r_error = nullptr);
	void _upsert_hold(const ActiveHold &p_hold);
	void _release_hold_by_key(const String &p_id_key);
	void _emit_hold_release(const ActiveHold &p_hold);
	int _release_all_holds(int p_only_seq_id = -1);
	int _cancel_sequences(int p_only_seq_id = -1, bool p_release_holds = true);

	static Key _parse_key(const String &p_name);
	static MouseButton _parse_mouse_button(const String &p_name);
	static JoyButton _parse_joy_button(const Variant &p_val);
	static JoyAxis _parse_joy_axis(const Variant &p_val);
	static Vector2 _parse_vec2(const Dictionary &p_dict, const String &p_key, const Vector2 &p_default = Vector2());

	void _dispatch_action(const StringName &p_action, bool p_pressed, float p_strength);
	void _dispatch_key(Key p_key, bool p_pressed, bool p_physical, bool p_shift, bool p_ctrl, bool p_alt, bool p_meta, char32_t p_unicode = 0);
	void _dispatch_mouse_button(MouseButton p_btn, bool p_pressed, const Vector2 &p_pos, bool p_double_click = false);
	void _dispatch_mouse_motion(const Vector2 &p_pos, const Vector2 &p_rel);
	void _dispatch_touch(int p_index, bool p_pressed, const Vector2 &p_pos);
	void _dispatch_touch_drag(int p_index, const Vector2 &p_pos, const Vector2 &p_rel);
	void _dispatch_joy_button(int p_device, JoyButton p_btn, bool p_pressed);
	void _dispatch_joy_axis(int p_device, JoyAxis p_axis, float p_value);

protected:
	static void _bind_methods() {}

public:
	static void initialize();
	static void deinitialize();
	static MCPRuntimeAgent *get_singleton() { return singleton; }
};
