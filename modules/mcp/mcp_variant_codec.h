/**************************************************************************/
/*  mcp_variant_codec.h                                                   */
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

#include "core/object/object.h"
#include "core/variant/array.h"
#include "core/variant/dictionary.h"
#include "core/variant/variant.h"

namespace MCPCodec {

// Convert any Godot Variant to a JSON-serializable Variant (Dictionary/Array/primitive).
Variant variant_to_json(const Variant &p_val, int p_depth = 0);

// Convert a JSON Variant to a Godot Variant, guided by an optional target type and class hint.
// Supports typed dicts ({"_type": "Vector2", ...}, {"_type": "RectangleShape2D", ...}),
// shorthand arrays ([x, y], [x, y, z]), hex colors ("#rrggbb"), and resource paths ("res://...").
Variant json_to_variant(const Variant &p_json, Variant::Type p_hint_type = Variant::NIL, const String &p_hint_class = String(), String *r_error = nullptr);

// Look up property type and class hint on a Godot Object.
bool get_object_property_hint(Object *p_obj, const StringName &p_prop, Variant::Type &r_type, String &r_class_hint);

// Set a property (including nested sub-resource paths like "shape:size" or "material:albedo_color").
bool set_object_property_from_json(Object *p_obj, const String &p_prop_path, const Variant &p_json_value, String *r_error = nullptr);

// MCP tool result helpers.
Dictionary make_tool_ok(const Variant &p_data);
Dictionary make_tool_text(const String &p_text);
Dictionary make_tool_error(const String &p_message);
Dictionary make_tool_image(const String &p_base64_data, const String &p_mime_type, const Dictionary &p_metadata = Dictionary());

// JSON Schema builders for concise tool registration.
Dictionary schema_object(const Dictionary &p_properties, const Array &p_required = Array());
Dictionary schema_prop(const String &p_type, const String &p_description);
Dictionary schema_enum(const Array &p_values, const String &p_description);
Dictionary schema_array(const String &p_item_type, const String &p_description);

// Normalize a project path (defaults relative paths to res://).
String normalize_res_path(const String &p_path);

} // namespace MCPCodec
