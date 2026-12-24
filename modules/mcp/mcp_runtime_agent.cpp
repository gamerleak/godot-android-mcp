/**************************************************************************/
/*  mcp_runtime_agent.cpp                                                 */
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

#include "mcp_runtime_agent.h"

#include "mcp_variant_codec.h"

#include "core/debugger/engine_debugger.h"
#include "core/input/input.h"
#include "core/input/input_event.h"
#include "core/input/input_map.h"
#include "core/io/json.h"
#include "core/object/callable_mp.h"
#include "core/object/class_db.h"
#include "core/object/script_language.h"
#include "core/os/time.h"
#include "scene/main/node.h"
#include "scene/main/scene_tree.h"
#include "scene/main/window.h"

MCPRuntimeAgent *MCPRuntimeAgent::singleton = nullptr;

void MCPRuntimeAgent::initialize() {
	if (singleton || !EngineDebugger::is_active()) {
		return;
	}
	singleton = memnew(MCPRuntimeAgent);
	EngineDebugger::register_message_capture("mcp", EngineDebugger::Capture(singleton, &MCPRuntimeAgent::_capture_message));
}

void MCPRuntimeAgent::deinitialize() {
	if (!singleton) {
		return;
	}
	if (EngineDebugger::is_active()) {
		EngineDebugger::unregister_message_capture("mcp");
	}
	if (singleton->hooked_scene_tree && SceneTree::get_singleton()) {
		Callable cb = callable_mp(singleton, &MCPRuntimeAgent::_on_process_frame);
		if (SceneTree::get_singleton()->is_connected("process_frame", cb)) {
			SceneTree::get_singleton()->disconnect("process_frame", cb);
		}
	}
	memdelete(singleton);
	singleton = nullptr;
}

void MCPRuntimeAgent::_ensure_scene_tree_hook() {
	if (hooked_scene_tree) {
		return;
	}
	SceneTree *st = SceneTree::get_singleton();
	if (!st) {
		return;
	}
	Callable cb = callable_mp(this, &MCPRuntimeAgent::_on_process_frame);
	if (!st->is_connected("process_frame", cb)) {
		st->connect("process_frame", cb);
	}
	hooked_scene_tree = true;
}

void MCPRuntimeAgent::_send_reply(int p_req_id, const Dictionary &p_payload) {
	if (!EngineDebugger::is_active()) {
		return;
	}
	Array data;
	data.push_back(p_req_id);
	data.push_back(JSON::stringify(p_payload));
	EngineDebugger::get_singleton()->send_message("mcp:reply", data);
}

Error MCPRuntimeAgent::_capture_message(void *p_user, const String &p_msg, const Array &p_args, bool &r_captured) {
	MCPRuntimeAgent *self = static_cast<MCPRuntimeAgent *>(p_user);
	if (!self) {
		return OK;
	}
	self->_ensure_scene_tree_hook();

	int req_id = p_args.size() >= 1 ? (int)p_args[0] : -1;
	Dictionary payload;
	if (p_args.size() >= 2 && p_args[1].get_type() == Variant::STRING) {
		Ref<JSON> json;
		json.instantiate();
		if (json->parse(String(p_args[1])) == OK && json->get_data().get_type() == Variant::DICTIONARY) {
			payload = json->get_data();
		}
	}

	if (p_msg == "input") {
		r_captured = true;
		self->_handle_single_input(req_id, payload);
		return OK;
	}
	if (p_msg == "input_sequence") {
		r_captured = true;
		self->_handle_input_sequence(req_id, payload);
		return OK;
	}
	if (p_msg == "cancel_inputs") {
		r_captured = true;
		self->_handle_cancel_inputs(req_id, payload);
		return OK;
	}
	if (p_msg == "input_status") {
		r_captured = true;
		self->_handle_input_status(req_id);
		return OK;
	}
	if (p_msg == "exec_script") {
		r_captured = true;
		self->_handle_exec_script(req_id, payload);
		return OK;
	}
	return OK;
}

Key MCPRuntimeAgent::_parse_key(const String &p_name) {
	String s = p_name.strip_edges();
	if (s.is_empty()) {
		return Key::NONE;
	}
	String lower = s.to_lower();
	if (lower == "space" || lower == "spacebar" || s == " ") {
		return Key::SPACE;
	}
	if (lower == "enter" || lower == "return") {
		return Key::ENTER;
	}
	if (lower == "esc" || lower == "escape") {
		return Key::ESCAPE;
	}
	if (lower == "tab") {
		return Key::TAB;
	}
	if (lower == "backspace") {
		return Key::BACKSPACE;
	}
	if (lower == "shift" || lower == "lshift" || lower == "rshift") {
		return Key::SHIFT;
	}
	if (lower == "ctrl" || lower == "control" || lower == "lctrl") {
		return Key::CTRL;
	}
	if (lower == "alt" || lower == "lalt") {
		return Key::ALT;
	}
	if (lower == "meta" || lower == "cmd" || lower == "super") {
		return Key::META;
	}
	if (lower == "up" || lower == "arrow_up") {
		return Key::UP;
	}
	if (lower == "down" || lower == "arrow_down") {
		return Key::DOWN;
	}
	if (lower == "left" || lower == "arrow_left") {
		return Key::LEFT;
	}
	if (lower == "right" || lower == "arrow_right") {
		return Key::RIGHT;
	}
	if (s.length() == 1) {
		char32_t c = s.to_upper()[0];
		if ((c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9')) {
			return (Key)c;
		}
	}
	Key k = find_keycode(s);
	if (k != Key::NONE) {
		return k;
	}
	// Try capitalized form (e.g. "f1" -> "F1", "pageup" -> "PageUp").
	k = find_keycode(s.capitalize().replace(" ", ""));
	return k;
}

MouseButton MCPRuntimeAgent::_parse_mouse_button(const String &p_name) {
	String lower = p_name.strip_edges().to_lower();
	if (lower == "right" || lower == "2") {
		return MouseButton::RIGHT;
	}
	if (lower == "middle" || lower == "3") {
		return MouseButton::MIDDLE;
	}
	if (lower == "wheel_up" || lower == "4") {
		return MouseButton::WHEEL_UP;
	}
	if (lower == "wheel_down" || lower == "5") {
		return MouseButton::WHEEL_DOWN;
	}
	if (lower == "wheel_left" || lower == "6") {
		return MouseButton::WHEEL_LEFT;
	}
	if (lower == "wheel_right" || lower == "7") {
		return MouseButton::WHEEL_RIGHT;
	}
	if (lower == "xbutton1" || lower == "8") {
		return MouseButton::MB_XBUTTON1;
	}
	if (lower == "xbutton2" || lower == "9") {
		return MouseButton::MB_XBUTTON2;
	}
	return MouseButton::LEFT;
}

JoyButton MCPRuntimeAgent::_parse_joy_button(const Variant &p_val) {
	if (p_val.get_type() == Variant::INT || p_val.get_type() == Variant::FLOAT) {
		return (JoyButton)(int)p_val;
	}
	String s = String(p_val).strip_edges().to_lower();
	if (s == "a" || s == "cross" || s == "south") {
		return JoyButton::A;
	}
	if (s == "b" || s == "circle" || s == "east") {
		return JoyButton::B;
	}
	if (s == "x" || s == "square" || s == "west") {
		return JoyButton::X;
	}
	if (s == "y" || s == "triangle" || s == "north") {
		return JoyButton::Y;
	}
	if (s == "back" || s == "select" || s == "share") {
		return JoyButton::BACK;
	}
	if (s == "guide" || s == "home") {
		return JoyButton::GUIDE;
	}
	if (s == "start" || s == "options") {
		return JoyButton::START;
	}
	if (s == "left_stick" || s == "l3") {
		return JoyButton::LEFT_STICK;
	}
	if (s == "right_stick" || s == "r3") {
		return JoyButton::RIGHT_STICK;
	}
	if (s == "left_shoulder" || s == "lb" || s == "l1") {
		return JoyButton::LEFT_SHOULDER;
	}
	if (s == "right_shoulder" || s == "rb" || s == "r1") {
		return JoyButton::RIGHT_SHOULDER;
	}
	if (s == "dpad_up" || s == "up") {
		return JoyButton::DPAD_UP;
	}
	if (s == "dpad_down" || s == "down") {
		return JoyButton::DPAD_DOWN;
	}
	if (s == "dpad_left" || s == "left") {
		return JoyButton::DPAD_LEFT;
	}
	if (s == "dpad_right" || s == "right") {
		return JoyButton::DPAD_RIGHT;
	}
	return JoyButton::A;
}

JoyAxis MCPRuntimeAgent::_parse_joy_axis(const Variant &p_val) {
	if (p_val.get_type() == Variant::INT || p_val.get_type() == Variant::FLOAT) {
		return (JoyAxis)(int)p_val;
	}
	String s = String(p_val).strip_edges().to_lower();
	if (s == "left_x" || s == "lx") {
		return JoyAxis::LEFT_X;
	}
	if (s == "left_y" || s == "ly") {
		return JoyAxis::LEFT_Y;
	}
	if (s == "right_x" || s == "rx") {
		return JoyAxis::RIGHT_X;
	}
	if (s == "right_y" || s == "ry") {
		return JoyAxis::RIGHT_Y;
	}
	if (s == "trigger_left" || s == "lt" || s == "l2") {
		return JoyAxis::TRIGGER_LEFT;
	}
	if (s == "trigger_right" || s == "rt" || s == "r2") {
		return JoyAxis::TRIGGER_RIGHT;
	}
	return JoyAxis::LEFT_X;
}

Vector2 MCPRuntimeAgent::_parse_vec2(const Dictionary &p_dict, const String &p_key, const Vector2 &p_default) {
	if (p_dict.has(p_key)) {
		Variant v = p_dict[p_key];
		if (v.get_type() == Variant::ARRAY) {
			Array a = v;
			if (a.size() >= 2) {
				return Vector2((real_t)(double)a[0], (real_t)(double)a[1]);
			}
		} else if (v.get_type() == Variant::DICTIONARY) {
			Dictionary d = v;
			return Vector2((real_t)(double)d.get("x", 0.0), (real_t)(double)d.get("y", 0.0));
		}
	}
	if (p_key == "position" && (p_dict.has("x") || p_dict.has("y"))) {
		return Vector2((real_t)(double)p_dict.get("x", p_default.x), (real_t)(double)p_dict.get("y", p_default.y));
	}
	return p_default;
}

void MCPRuntimeAgent::_dispatch_action(const StringName &p_action, bool p_pressed, float p_strength) {
	Input *inp = Input::get_singleton();
	if (!inp) {
		return;
	}
	if (p_pressed) {
		inp->action_press(p_action, p_strength);
	} else {
		inp->action_release(p_action);
	}
	Ref<InputEventAction> ev;
	ev.instantiate();
	ev->set_action(p_action);
	ev->set_pressed(p_pressed);
	ev->set_strength(p_pressed ? p_strength : 0.0f);
	inp->parse_input_event(ev);
}

void MCPRuntimeAgent::_dispatch_key(Key p_key, bool p_pressed, bool p_physical, bool p_shift, bool p_ctrl, bool p_alt, bool p_meta, char32_t p_unicode) {
	Input *inp = Input::get_singleton();
	if (!inp) {
		return;
	}
	Ref<InputEventKey> ev;
	ev.instantiate();
	ev->set_pressed(p_pressed);
	ev->set_keycode(p_key);
	if (p_physical || p_key != Key::NONE) {
		ev->set_physical_keycode(p_key);
	}
	if (p_unicode != 0) {
		ev->set_unicode(p_unicode);
	} else if (p_pressed && (int)p_key >= 32 && (int)p_key < 127) {
		char32_t ch = (char32_t)p_key;
		if (!p_shift && ch >= 'A' && ch <= 'Z') {
			ch = ch - 'A' + 'a';
		}
		ev->set_unicode(ch);
	}
	ev->set_shift_pressed(p_shift);
	ev->set_ctrl_pressed(p_ctrl);
	ev->set_alt_pressed(p_alt);
	ev->set_meta_pressed(p_meta);
	inp->parse_input_event(ev);
}

void MCPRuntimeAgent::_dispatch_mouse_button(MouseButton p_btn, bool p_pressed, const Vector2 &p_pos, bool p_double_click) {
	Input *inp = Input::get_singleton();
	if (!inp) {
		return;
	}
	last_mouse_pos = p_pos;
	Ref<InputEventMouseButton> ev;
	ev.instantiate();
	ev->set_button_index(p_btn);
	ev->set_pressed(p_pressed);
	ev->set_position(p_pos);
	ev->set_global_position(p_pos);
	ev->set_double_click(p_double_click);
	inp->parse_input_event(ev);
}

void MCPRuntimeAgent::_dispatch_mouse_motion(const Vector2 &p_pos, const Vector2 &p_rel) {
	Input *inp = Input::get_singleton();
	if (!inp) {
		return;
	}
	last_mouse_pos = p_pos;
	Ref<InputEventMouseMotion> ev;
	ev.instantiate();
	ev->set_position(p_pos);
	ev->set_global_position(p_pos);
	ev->set_relative(p_rel);
	ev->set_relative_screen_position(p_rel);
	inp->parse_input_event(ev);
}

void MCPRuntimeAgent::_dispatch_touch(int p_index, bool p_pressed, const Vector2 &p_pos) {
	Input *inp = Input::get_singleton();
	if (!inp) {
		return;
	}
	Ref<InputEventScreenTouch> ev;
	ev.instantiate();
	ev->set_index(p_index);
	ev->set_pressed(p_pressed);
	ev->set_position(p_pos);
	inp->parse_input_event(ev);
}

void MCPRuntimeAgent::_dispatch_touch_drag(int p_index, const Vector2 &p_pos, const Vector2 &p_rel) {
	Input *inp = Input::get_singleton();
	if (!inp) {
		return;
	}
	Ref<InputEventScreenDrag> ev;
	ev.instantiate();
	ev->set_index(p_index);
	ev->set_position(p_pos);
	ev->set_relative(p_rel);
	ev->set_relative_screen_position(p_rel);
	inp->parse_input_event(ev);
}

void MCPRuntimeAgent::_dispatch_joy_button(int p_device, JoyButton p_btn, bool p_pressed) {
	Input *inp = Input::get_singleton();
	if (!inp) {
		return;
	}
	Ref<InputEventJoypadButton> ev;
	ev.instantiate();
	ev->set_device(p_device);
	ev->set_button_index(p_btn);
	ev->set_pressed(p_pressed);
	inp->parse_input_event(ev);
}

void MCPRuntimeAgent::_dispatch_joy_axis(int p_device, JoyAxis p_axis, float p_value) {
	Input *inp = Input::get_singleton();
	if (!inp) {
		return;
	}
	Ref<InputEventJoypadMotion> ev;
	ev.instantiate();
	ev->set_device(p_device);
	ev->set_axis(p_axis);
	ev->set_axis_value(p_value);
	inp->parse_input_event(ev);
}

void MCPRuntimeAgent::_upsert_hold(const ActiveHold &p_hold) {
	for (int i = 0; i < active_holds.size(); i++) {
		if (active_holds[i].id_key == p_hold.id_key) {
			active_holds.write[i] = p_hold;
			return;
		}
	}
	active_holds.push_back(p_hold);
}

void MCPRuntimeAgent::_emit_hold_release(const ActiveHold &p_hold) {
	switch (p_hold.kind) {
		case HOLD_ACTION:
			_dispatch_action(p_hold.action, false, 0.0f);
			break;
		case HOLD_KEY:
			_dispatch_key(p_hold.keycode, false, p_hold.physical, p_hold.shift, p_hold.ctrl, p_hold.alt, p_hold.meta);
			break;
		case HOLD_MOUSE_BUTTON:
			_dispatch_mouse_button(p_hold.mouse_button, false, p_hold.position);
			break;
		case HOLD_TOUCH:
			_dispatch_touch(p_hold.touch_index, false, p_hold.position);
			break;
		case HOLD_JOY_BUTTON:
			_dispatch_joy_button(p_hold.joy_device, p_hold.joy_button, false);
			break;
		case HOLD_JOY_AXIS:
			_dispatch_joy_axis(p_hold.joy_device, p_hold.joy_axis, 0.0f);
			break;
	}
}

void MCPRuntimeAgent::_release_hold_by_key(const String &p_id_key) {
	for (int i = active_holds.size() - 1; i >= 0; i--) {
		if (active_holds[i].id_key == p_id_key) {
			ActiveHold h = active_holds[i];
			active_holds.remove_at(i);
			_emit_hold_release(h);
		}
	}
}

int MCPRuntimeAgent::_release_all_holds(int p_only_seq_id) {
	int released = 0;
	for (int i = active_holds.size() - 1; i >= 0; i--) {
		if (p_only_seq_id >= 0 && active_holds[i].seq_id != p_only_seq_id) {
			continue;
		}
		ActiveHold h = active_holds[i];
		active_holds.remove_at(i);
		_emit_hold_release(h);
		released++;
	}
	for (int i = active_drags.size() - 1; i >= 0; i--) {
		if (p_only_seq_id >= 0 && active_drags[i].seq_id != p_only_seq_id) {
			continue;
		}
		ActiveDrag d = active_drags[i];
		active_drags.remove_at(i);
		if (d.is_touch) {
			_dispatch_touch(d.touch_index, false, d.last_pos);
		} else {
			_dispatch_mouse_button(d.mouse_button, false, d.last_pos);
		}
		released++;
	}
	return released;
}

int MCPRuntimeAgent::_cancel_sequences(int p_only_seq_id, bool p_release_holds) {
	int cancelled = 0;
	uint64_t now = Time::get_singleton()->get_ticks_msec();
	for (int i = active_sequences.size() - 1; i >= 0; i--) {
		if (p_only_seq_id >= 0 && active_sequences[i].seq_id != p_only_seq_id) {
			continue;
		}
		ActiveSequence seq = active_sequences[i];
		active_sequences.remove_at(i);
		if (p_release_holds) {
			_release_all_holds(seq.seq_id);
		}
		if (seq.reply_req_id >= 0) {
			Dictionary reply;
			reply["ok"] = true;
			reply["cancelled"] = true;
			reply["seq_id"] = seq.seq_id;
			reply["executed_steps"] = seq.executed_steps;
			reply["total_steps"] = seq.total_steps;
			reply["elapsed_ms"] = (int64_t)(now - seq.start_ms);
			_send_reply(seq.reply_req_id, reply);
		}
		cancelled++;
	}
	return cancelled;
}

bool MCPRuntimeAgent::_execute_step(const Dictionary &p_step, uint64_t p_now_ms, int p_seq_id, String *r_error) {
	String type = String(p_step.get("type", "")).strip_edges().to_lower();
	if (type.is_empty()) {
		// Allow shorthand without explicit type.
		if (p_step.has("action")) {
			type = p_step.has("duration_ms") ? "action_hold" : (p_step.has("pressed") ? ((bool)p_step["pressed"] ? "action_press" : "action_release") : "action_tap");
		} else if (p_step.has("key")) {
			type = p_step.has("duration_ms") ? "key_hold" : (p_step.has("pressed") ? ((bool)p_step["pressed"] ? "key_press" : "key_release") : "key_tap");
		} else if (p_step.has("text")) {
			type = "type_text";
		} else if (p_step.has("wait_ms")) {
			type = "wait";
		}
	}

	if (type == "wait") {
		return true;
	}

	if (type == "release_all") {
		_release_all_holds(-1);
		return true;
	}

	// ---- InputMap Actions ----
	if (type == "action" || type == "action_press" || type == "action_release" || type == "action_tap" || type == "action_hold") {
		String action_str = String(p_step.get("action", "")).strip_edges();
		if (action_str.is_empty()) {
			if (r_error) {
				*r_error = "Action input requires non-empty 'action' name.";
			}
			return false;
		}
		StringName action_name(action_str);
		float strength = (float)(double)p_step.get("strength", 1.0);
		String hold_key = "action:" + action_str;

		bool is_release = (type == "action_release") || (type == "action" && p_step.has("pressed") && !(bool)p_step["pressed"]);
		if (is_release) {
			_release_hold_by_key(hold_key);
			_dispatch_action(action_name, false, 0.0f);
			return true;
		}

		int duration_ms = (int)p_step.get("duration_ms", (type == "action_tap" || type == "action") ? 60 : 0);
		if (type == "action_press" && !p_step.has("duration_ms")) {
			duration_ms = 0; // Indefinite hold until released.
		}

		_dispatch_action(action_name, true, strength);
		ActiveHold h;
		h.kind = HOLD_ACTION;
		h.id_key = hold_key;
		h.action = action_name;
		h.value = strength;
		h.started_ms = p_now_ms;
		h.release_at_ms = duration_ms > 0 ? (p_now_ms + (uint64_t)duration_ms) : 0;
		h.seq_id = p_seq_id;
		_upsert_hold(h);
		return true;
	}

	// ---- Keyboard ----
	if (type == "key" || type == "key_press" || type == "key_release" || type == "key_tap" || type == "key_hold") {
		String key_str = String(p_step.get("key", "")).strip_edges();
		Key k = _parse_key(key_str);
		if (k == Key::NONE) {
			if (r_error) {
				*r_error = vformat("Unknown key name: '%s'.", key_str);
			}
			return false;
		}
		bool physical = (bool)p_step.get("physical", false);
		bool shift = (bool)p_step.get("shift", false);
		bool ctrl = (bool)p_step.get("ctrl", false);
		bool alt = (bool)p_step.get("alt", false);
		bool meta = (bool)p_step.get("meta", false);
		String hold_key = "key:" + itos((int)k);

		bool is_release = (type == "key_release") || (type == "key" && p_step.has("pressed") && !(bool)p_step["pressed"]);
		if (is_release) {
			_release_hold_by_key(hold_key);
			_dispatch_key(k, false, physical, shift, ctrl, alt, meta);
			return true;
		}

		int duration_ms = (int)p_step.get("duration_ms", (type == "key_tap" || type == "key") ? 60 : 0);
		if (type == "key_press" && !p_step.has("duration_ms")) {
			duration_ms = 0; // Indefinite hold until released.
		}

		_dispatch_key(k, true, physical, shift, ctrl, alt, meta);
		ActiveHold h;
		h.kind = HOLD_KEY;
		h.id_key = hold_key;
		h.keycode = k;
		h.physical = physical;
		h.shift = shift;
		h.ctrl = ctrl;
		h.alt = alt;
		h.meta = meta;
		h.started_ms = p_now_ms;
		h.release_at_ms = duration_ms > 0 ? (p_now_ms + (uint64_t)duration_ms) : 0;
		h.seq_id = p_seq_id;
		_upsert_hold(h);
		return true;
	}

	if (type == "type_text") {
		String text = String(p_step.get("text", ""));
		for (int i = 0; i < text.length(); i++) {
			char32_t ch = text[i];
			Key k = Key::NONE;
			if (ch == '\n' || ch == '\r') {
				k = Key::ENTER;
			} else if (ch == '\t') {
				k = Key::TAB;
			} else if (ch == ' ') {
				k = Key::SPACE;
			} else if (ch >= 'a' && ch <= 'z') {
				k = (Key)(ch - 'a' + 'A');
			} else if (ch >= 32 && ch < 127) {
				k = (Key)ch;
			}
			bool need_shift = (ch >= 'A' && ch <= 'Z');
			_dispatch_key(k, true, false, need_shift, false, false, false, ch);
			_dispatch_key(k, false, false, need_shift, false, false, false, 0);
		}
		return true;
	}

	// ---- Mouse ----
	if (type == "mouse_move") {
		Vector2 pos = _parse_vec2(p_step, "position", last_mouse_pos);
		Vector2 rel = p_step.has("relative") ? _parse_vec2(p_step, "relative") : (pos - last_mouse_pos);
		_dispatch_mouse_motion(pos, rel);
		return true;
	}

	if (type == "mouse_wheel") {
		Vector2 pos = _parse_vec2(p_step, "position", last_mouse_pos);
		double delta = (double)p_step.get("delta", 1.0);
		MouseButton btn = delta >= 0 ? MouseButton::WHEEL_UP : MouseButton::WHEEL_DOWN;
		int steps = MAX(1, (int)Math::round(Math::abs(delta)));
		for (int i = 0; i < steps; i++) {
			_dispatch_mouse_button(btn, true, pos);
			_dispatch_mouse_button(btn, false, pos);
		}
		return true;
	}

	if (type == "mouse_click" || type == "mouse_press" || type == "mouse_release" || type == "mouse_hold") {
		MouseButton btn = _parse_mouse_button(String(p_step.get("button", "left")));
		Vector2 pos = _parse_vec2(p_step, "position", last_mouse_pos);
		bool dbl = (bool)p_step.get("double_click", false);
		String hold_key = "mouse:" + itos((int)btn);

		if (type == "mouse_release") {
			_release_hold_by_key(hold_key);
			_dispatch_mouse_button(btn, false, pos);
			return true;
		}

		int duration_ms = (int)p_step.get("duration_ms", (type == "mouse_click") ? 50 : 0);
		if (type == "mouse_press" && !p_step.has("duration_ms")) {
			duration_ms = 0;
		}

		_dispatch_mouse_motion(pos, pos - last_mouse_pos);
		_dispatch_mouse_button(btn, true, pos, dbl);

		ActiveHold h;
		h.kind = HOLD_MOUSE_BUTTON;
		h.id_key = hold_key;
		h.mouse_button = btn;
		h.position = pos;
		h.started_ms = p_now_ms;
		h.release_at_ms = duration_ms > 0 ? (p_now_ms + (uint64_t)duration_ms) : 0;
		h.seq_id = p_seq_id;
		_upsert_hold(h);
		return true;
	}

	if (type == "mouse_drag") {
		MouseButton btn = _parse_mouse_button(String(p_step.get("button", "left")));
		Vector2 from_pos = _parse_vec2(p_step, "from", last_mouse_pos);
		Vector2 to_pos = _parse_vec2(p_step, "to", from_pos);
		int duration_ms = MAX(16, (int)p_step.get("duration_ms", 250));

		_dispatch_mouse_motion(from_pos, from_pos - last_mouse_pos);
		_dispatch_mouse_button(btn, true, from_pos);

		ActiveDrag d;
		d.is_touch = false;
		d.mouse_button = btn;
		d.from_pos = from_pos;
		d.to_pos = to_pos;
		d.last_pos = from_pos;
		d.start_ms = p_now_ms;
		d.end_ms = p_now_ms + (uint64_t)duration_ms;
		d.seq_id = p_seq_id;
		active_drags.push_back(d);
		return true;
	}

	// ---- Touch / Multi-Touch ----
	if (type == "touch_tap" || type == "touch_press" || type == "touch_release" || type == "touch_hold" || type == "touch_move") {
		int finger = (int)p_step.get("finger", (int)p_step.get("index", 0));
		Vector2 pos = _parse_vec2(p_step, "position", Vector2(100, 100));
		String hold_key = "touch:" + itos(finger);

		if (type == "touch_move") {
			Vector2 prev = pos;
			for (int i = 0; i < active_holds.size(); i++) {
				if (active_holds[i].id_key == hold_key) {
					prev = active_holds[i].position;
					active_holds.write[i].position = pos;
					break;
				}
			}
			_dispatch_touch_drag(finger, pos, pos - prev);
			return true;
		}

		if (type == "touch_release") {
			_release_hold_by_key(hold_key);
			_dispatch_touch(finger, false, pos);
			return true;
		}

		int duration_ms = (int)p_step.get("duration_ms", (type == "touch_tap") ? 60 : 0);
		if (type == "touch_press" && !p_step.has("duration_ms")) {
			duration_ms = 0;
		}

		_dispatch_touch(finger, true, pos);
		ActiveHold h;
		h.kind = HOLD_TOUCH;
		h.id_key = hold_key;
		h.touch_index = finger;
		h.position = pos;
		h.started_ms = p_now_ms;
		h.release_at_ms = duration_ms > 0 ? (p_now_ms + (uint64_t)duration_ms) : 0;
		h.seq_id = p_seq_id;
		_upsert_hold(h);
		return true;
	}

	if (type == "touch_swipe" || type == "touch_drag") {
		int finger = (int)p_step.get("finger", (int)p_step.get("index", 0));
		Vector2 from_pos = _parse_vec2(p_step, "from", Vector2(200, 200));
		Vector2 to_pos = _parse_vec2(p_step, "to", from_pos + Vector2(200, 0));
		int duration_ms = MAX(16, (int)p_step.get("duration_ms", 250));

		_dispatch_touch(finger, true, from_pos);
		ActiveDrag d;
		d.is_touch = true;
		d.touch_index = finger;
		d.from_pos = from_pos;
		d.to_pos = to_pos;
		d.last_pos = from_pos;
		d.start_ms = p_now_ms;
		d.end_ms = p_now_ms + (uint64_t)duration_ms;
		d.seq_id = p_seq_id;
		active_drags.push_back(d);
		return true;
	}

	// ---- Joypad ----
	if (type == "joy_button_tap" || type == "joy_button_press" || type == "joy_button_release" || type == "joy_button_hold") {
		int device = (int)p_step.get("device", 0);
		JoyButton btn = _parse_joy_button(p_step.get("button", "a"));
		String hold_key = vformat("joybtn:%d:%d", device, (int)btn);

		if (type == "joy_button_release") {
			_release_hold_by_key(hold_key);
			_dispatch_joy_button(device, btn, false);
			return true;
		}

		int duration_ms = (int)p_step.get("duration_ms", (type == "joy_button_tap") ? 60 : 0);
		if (type == "joy_button_press" && !p_step.has("duration_ms")) {
			duration_ms = 0;
		}

		_dispatch_joy_button(device, btn, true);
		ActiveHold h;
		h.kind = HOLD_JOY_BUTTON;
		h.id_key = hold_key;
		h.joy_device = device;
		h.joy_button = btn;
		h.started_ms = p_now_ms;
		h.release_at_ms = duration_ms > 0 ? (p_now_ms + (uint64_t)duration_ms) : 0;
		h.seq_id = p_seq_id;
		_upsert_hold(h);
		return true;
	}

	if (type == "joy_axis") {
		int device = (int)p_step.get("device", 0);
		JoyAxis axis = _parse_joy_axis(p_step.get("axis", "left_x"));
		float value = CLAMP((float)(double)p_step.get("value", 0.0), -1.0f, 1.0f);
		int duration_ms = (int)p_step.get("duration_ms", 0);
		String hold_key = vformat("joyaxis:%d:%d", device, (int)axis);

		_dispatch_joy_axis(device, axis, value);
		if (Math::is_zero_approx(value)) {
			// Clear existing axis hold without double-dispatching.
			for (int i = active_holds.size() - 1; i >= 0; i--) {
				if (active_holds[i].id_key == hold_key) {
					active_holds.remove_at(i);
				}
			}
		} else {
			ActiveHold h;
			h.kind = HOLD_JOY_AXIS;
			h.id_key = hold_key;
			h.joy_device = device;
			h.joy_axis = axis;
			h.value = value;
			h.started_ms = p_now_ms;
			h.release_at_ms = duration_ms > 0 ? (p_now_ms + (uint64_t)duration_ms) : 0;
			h.seq_id = p_seq_id;
			_upsert_hold(h);
		}
		return true;
	}

	if (r_error) {
		*r_error = vformat("Unknown input type: '%s'.", type);
	}
	return false;
}

void MCPRuntimeAgent::_handle_single_input(int p_req_id, const Dictionary &p_payload) {
	uint64_t now = Time::get_singleton()->get_ticks_msec();

	int cancelled_seqs = 0;
	int released_holds = 0;
	bool override_prev = (bool)p_payload.get("override", false) || (bool)p_payload.get("cancel_sequences", false);
	if (override_prev) {
		cancelled_seqs = _cancel_sequences(-1, true);
	}
	if ((bool)p_payload.get("release_previous_holds", false)) {
		released_holds = _release_all_holds(-1);
	}

	String err;
	bool ok = _execute_step(p_payload, now, 0, &err);

	Dictionary reply;
	reply["ok"] = ok;
	if (!ok) {
		reply["error"] = err;
	} else {
		reply["type"] = p_payload.get("type", "");
		reply["active_holds"] = active_holds.size();
		reply["active_sequences"] = active_sequences.size();
		if (cancelled_seqs > 0) {
			reply["cancelled_sequences"] = cancelled_seqs;
		}
		if (released_holds > 0) {
			reply["released_previous_holds"] = released_holds;
		}
	}
	_send_reply(p_req_id, reply);
}

void MCPRuntimeAgent::_handle_input_sequence(int p_req_id, const Dictionary &p_payload) {
	Array steps;
	if (p_payload.has("steps") && p_payload["steps"].get_type() == Variant::ARRAY) {
		steps = p_payload["steps"];
	}
	if (steps.is_empty()) {
		Dictionary reply;
		reply["ok"] = false;
		reply["error"] = "Input sequence requires a non-empty 'steps' array.";
		_send_reply(p_req_id, reply);
		return;
	}

	bool override_prev = (bool)p_payload.get("override", false) || (bool)p_payload.get("cancel_previous", false);
	int cancelled = 0;
	if (override_prev) {
		cancelled = _cancel_sequences(-1, true);
		if ((bool)p_payload.get("release_all_holds", false)) {
			_release_all_holds(-1);
		}
	}

	uint64_t now = Time::get_singleton()->get_ticks_msec();
	int seq_id = next_seq_id++;

	ActiveSequence seq;
	seq.seq_id = seq_id;
	seq.start_ms = now;
	seq.total_steps = steps.size();

	uint64_t cursor_offset_ms = 0;
	uint64_t max_end_offset_ms = 0;

	for (int i = 0; i < steps.size(); i++) {
		if (steps[i].get_type() != Variant::DICTIONARY) {
			continue;
		}
		Dictionary st = steps[i];
		String st_type = String(st.get("type", "")).strip_edges().to_lower();

		uint64_t fire_offset_ms = cursor_offset_ms;
		if (st.has("at_ms")) {
			fire_offset_ms = (uint64_t)MAX(0, (int)st["at_ms"]);
		} else if (st.has("delay_ms")) {
			fire_offset_ms += (uint64_t)MAX(0, (int)st["delay_ms"]);
		}

		int dur_ms = 0;
		if (st.has("duration_ms")) {
			dur_ms = MAX(0, (int)st["duration_ms"]);
		} else if (st_type == "wait" && st.has("ms")) {
			dur_ms = MAX(0, (int)st["ms"]);
		} else if (st_type == "wait" && st.has("wait_ms")) {
			dur_ms = MAX(0, (int)st["wait_ms"]);
		} else if (st_type.ends_with("_tap") || st_type == "mouse_click") {
			dur_ms = 60;
		} else if (st_type == "touch_swipe" || st_type == "touch_drag" || st_type == "mouse_drag") {
			dur_ms = 250;
		}

		if (st_type != "wait") {
			ScheduledEvent ev;
			ev.fire_at_ms = now + fire_offset_ms;
			ev.step = st;
			seq.events.push_back(ev);
		}

		uint64_t step_end_offset = fire_offset_ms + (uint64_t)dur_ms;
		if (step_end_offset > max_end_offset_ms) {
			max_end_offset_ms = step_end_offset;
		}

		// Advance sequential cursor unless parallel=true or explicit at_ms was used.
		bool is_parallel = (bool)st.get("parallel", false);
		if (!is_parallel && !st.has("at_ms")) {
			cursor_offset_ms = step_end_offset;
		}
	}

	seq.expected_end_ms = now + max_end_offset_ms;
	bool wait_for_completion = (bool)p_payload.get("wait_for_completion", true);
	seq.reply_req_id = wait_for_completion ? p_req_id : -1;

	active_sequences.push_back(seq);

	// Execute any t=0 steps immediately on the current frame.
	_on_process_frame();

	if (!wait_for_completion) {
		Dictionary reply;
		reply["ok"] = true;
		reply["seq_id"] = seq_id;
		reply["status"] = "running";
		reply["total_steps"] = steps.size();
		reply["scheduled_events"] = seq.events.size();
		reply["estimated_duration_ms"] = (int64_t)max_end_offset_ms;
		if (cancelled > 0) {
			reply["cancelled_previous_sequences"] = cancelled;
		}
		_send_reply(p_req_id, reply);
	}
}

void MCPRuntimeAgent::_handle_cancel_inputs(int p_req_id, const Dictionary &p_payload) {
	int only_seq_id = p_payload.has("seq_id") ? (int)p_payload["seq_id"] : -1;
	bool cancel_seqs = (bool)p_payload.get("cancel_sequences", true);
	bool release_holds = (bool)p_payload.get("release_holds", true);

	int cancelled = cancel_seqs ? _cancel_sequences(only_seq_id, release_holds) : 0;
	int released = 0;
	if (release_holds) {
		if (p_payload.has("action")) {
			String act = String(p_payload["action"]).strip_edges();
			_release_hold_by_key("action:" + act);
			_dispatch_action(StringName(act), false, 0.0f);
			released = 1;
		} else if (p_payload.has("key")) {
			Key k = _parse_key(String(p_payload["key"]));
			if (k != Key::NONE) {
				_release_hold_by_key("key:" + itos((int)k));
				_dispatch_key(k, false, false, false, false, false, false);
				released = 1;
			}
		} else if (only_seq_id < 0) {
			released = _release_all_holds(-1);
		}
	}

	Dictionary reply;
	reply["ok"] = true;
	reply["cancelled_sequences"] = cancelled;
	reply["released_holds"] = released;
	reply["remaining_holds"] = active_holds.size();
	reply["remaining_sequences"] = active_sequences.size();
	_send_reply(p_req_id, reply);
}

void MCPRuntimeAgent::_handle_input_status(int p_req_id) {
	uint64_t now = Time::get_singleton()->get_ticks_msec();

	Array holds_arr;
	for (int i = 0; i < active_holds.size(); i++) {
		const ActiveHold &h = active_holds[i];
		Dictionary d;
		d["id"] = h.id_key;
		d["held_ms"] = (int64_t)(now - h.started_ms);
		d["indefinite"] = (h.release_at_ms == 0);
		if (h.release_at_ms > now) {
			d["remaining_ms"] = (int64_t)(h.release_at_ms - now);
		}
		if (h.seq_id > 0) {
			d["seq_id"] = h.seq_id;
		}
		holds_arr.push_back(d);
	}

	Array seqs_arr;
	for (int i = 0; i < active_sequences.size(); i++) {
		const ActiveSequence &s = active_sequences[i];
		Dictionary d;
		d["seq_id"] = s.seq_id;
		d["executed_steps"] = s.executed_steps;
		d["total_steps"] = s.total_steps;
		d["pending_events"] = s.events.size();
		d["elapsed_ms"] = (int64_t)(now - s.start_ms);
		d["remaining_ms"] = s.expected_end_ms > now ? (int64_t)(s.expected_end_ms - now) : 0;
		seqs_arr.push_back(d);
	}

	Array actions_arr;
	if (InputMap::get_singleton()) {
		TypedArray<StringName> acts = InputMap::get_singleton()->get_actions();
		for (int i = 0; i < acts.size(); i++) {
			String name = String(acts[i]);
			if (!name.begins_with("ui_")) {
				actions_arr.push_back(name);
			}
		}
		// Include standard ui_ actions after custom game actions for convenience.
		for (int i = 0; i < acts.size(); i++) {
			String name = String(acts[i]);
			if (name.begins_with("ui_")) {
				actions_arr.push_back(name);
			}
		}
	}

	Dictionary reply;
	reply["ok"] = true;
	reply["active_holds"] = holds_arr;
	reply["active_drags"] = active_drags.size();
	reply["active_sequences"] = seqs_arr;
	reply["input_map_actions"] = actions_arr;
	_send_reply(p_req_id, reply);
}

void MCPRuntimeAgent::_handle_exec_script(int p_req_id, const Dictionary &p_payload) {
	String code = String(p_payload.get("code", "")).strip_edges();
	if (code.is_empty()) {
		Dictionary reply;
		reply["ok"] = false;
		reply["error"] = "Missing 'code' parameter.";
		_send_reply(p_req_id, reply);
		return;
	}

	String full_source;
	if (code.contains("func _mcp_run")) {
		full_source = code;
	} else {
		full_source =
				"extends RefCounted\n"
				"var _mcp_logs: Array = []\n"
				"func mcp_log(v) -> void:\n"
				"\t_mcp_logs.append(str(v))\n"
				"func _mcp_run(tree: SceneTree, root: Window, current_scene: Node):\n";
		PackedStringArray lines = code.split("\n");
		for (int i = 0; i < lines.size(); i++) {
			full_source += "\t" + lines[i] + "\n";
		}
	}

	Variant script_var = ClassDB::instantiate("GDScript");
	Ref<Script> script = script_var;
	if (script.is_null()) {
		Dictionary reply;
		reply["ok"] = false;
		reply["error"] = "GDScript runtime is not available inside the running game.";
		_send_reply(p_req_id, reply);
		return;
	}

	script->set_source_code(full_source);
	Error reload_err = script->reload();
	if (reload_err != OK) {
		Dictionary reply;
		reply["ok"] = false;
		reply["error"] = vformat("GDScript compilation failed in live game (err=%d).", (int)reload_err);
		_send_reply(p_req_id, reply);
		return;
	}

	Ref<RefCounted> instance;
	instance.instantiate();
	instance->set_script(script);

	SceneTree *tree = SceneTree::get_singleton();
	Window *root = tree ? tree->get_root() : nullptr;
	Node *current_scene = tree ? tree->get_current_scene() : nullptr;

	Callable::CallError ce;
	Variant result;
	if (code.contains("func _mcp_run")) {
		result = instance->callp("_mcp_run", nullptr, 0, ce);
	} else {
		Variant arg0 = tree;
		Variant arg1 = root;
		Variant arg2 = current_scene;
		const Variant *args[3] = { &arg0, &arg1, &arg2 };
		result = instance->callp("_mcp_run", args, 3, ce);
	}

	Dictionary reply;
	if (ce.error != Callable::CallError::CALL_OK) {
		reply["ok"] = false;
		reply["error"] = vformat("Runtime call error (%d) executing live game script.", (int)ce.error);
	} else {
		reply["ok"] = true;
		reply["result"] = MCPCodec::variant_to_json(result);
		Variant logs_var = instance->get("_mcp_logs");
		if (logs_var.get_type() == Variant::ARRAY) {
			reply["logs"] = logs_var;
		}
	}
	_send_reply(p_req_id, reply);
}

void MCPRuntimeAgent::_on_process_frame() {
	if (active_holds.is_empty() && active_drags.is_empty() && active_sequences.is_empty()) {
		return;
	}

	uint64_t now = Time::get_singleton()->get_ticks_msec();

	// 1. Release expired timed holds.
	for (int i = active_holds.size() - 1; i >= 0; i--) {
		if (active_holds[i].release_at_ms > 0 && now >= active_holds[i].release_at_ms) {
			ActiveHold h = active_holds[i];
			active_holds.remove_at(i);
			_emit_hold_release(h);
		}
	}

	// 2. Interpolate active smooth drags / swipes.
	for (int i = active_drags.size() - 1; i >= 0; i--) {
		ActiveDrag &d = active_drags.write[i];
		double dur = (double)MAX((uint64_t)1, d.end_ms - d.start_ms);
		double t = CLAMP((double)(now - d.start_ms) / dur, 0.0, 1.0);
		Vector2 cur = d.from_pos.lerp(d.to_pos, (real_t)t);
		Vector2 rel = cur - d.last_pos;
		d.last_pos = cur;

		if (d.is_touch) {
			if (!rel.is_zero_approx()) {
				_dispatch_touch_drag(d.touch_index, cur, rel);
			}
			if (now >= d.end_ms) {
				_dispatch_touch(d.touch_index, false, d.to_pos);
				active_drags.remove_at(i);
			}
		} else {
			if (!rel.is_zero_approx()) {
				_dispatch_mouse_motion(cur, rel);
			}
			if (now >= d.end_ms) {
				_dispatch_mouse_button(d.mouse_button, false, d.to_pos);
				active_drags.remove_at(i);
			}
		}
	}

	// 3. Fire due sequence events & complete finished sequences.
	for (int i = active_sequences.size() - 1; i >= 0; i--) {
		ActiveSequence &seq = active_sequences.write[i];
		for (int j = 0; j < seq.events.size();) {
			if (now >= seq.events[j].fire_at_ms) {
				Dictionary st = seq.events[j].step;
				seq.events.remove_at(j);
				_execute_step(st, now, seq.seq_id, nullptr);
				seq.executed_steps++;
			} else {
				j++;
			}
		}

		// Sequence is complete when all events fired AND expected_end_ms reached (all holds/drags done).
		if (seq.events.is_empty() && now >= seq.expected_end_ms) {
			ActiveSequence done = seq;
			active_sequences.remove_at(i);
			if (done.reply_req_id >= 0) {
				Dictionary reply;
				reply["ok"] = true;
				reply["completed"] = true;
				reply["seq_id"] = done.seq_id;
				reply["executed_steps"] = done.executed_steps;
				reply["total_steps"] = done.total_steps;
				reply["elapsed_ms"] = (int64_t)(now - done.start_ms);
				_send_reply(done.reply_req_id, reply);
			}
		}
	}
}
