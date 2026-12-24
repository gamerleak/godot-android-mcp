/**************************************************************************/
/*  mcp_variant_codec.cpp                                                 */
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

#include "mcp_variant_codec.h"

#include "core/io/json.h"
#include "core/io/resource.h"
#include "core/io/resource_loader.h"
#include "core/object/class_db.h"
#include "core/variant/variant_utility.h"
#include "scene/main/node.h"

namespace MCPCodec {

static constexpr int MAX_SERIALIZE_DEPTH = 6;
static constexpr int MAX_ARRAY_ELEMENTS = 256;

static Array _vec2_to_arr(const Vector2 &p_v) {
	Array a;
	a.push_back(p_v.x);
	a.push_back(p_v.y);
	return a;
}

static Array _vec3_to_arr(const Vector3 &p_v) {
	Array a;
	a.push_back(p_v.x);
	a.push_back(p_v.y);
	a.push_back(p_v.z);
	return a;
}

static bool _extract_vec2(const Variant &p_json, Vector2 &r_out) {
	if (p_json.get_type() == Variant::ARRAY) {
		Array a = p_json;
		if (a.size() >= 2) {
			r_out = Vector2((real_t)(double)a[0], (real_t)(double)a[1]);
			return true;
		}
	} else if (p_json.get_type() == Variant::DICTIONARY) {
		Dictionary d = p_json;
		if (d.has("x") && d.has("y")) {
			r_out = Vector2((real_t)(double)d["x"], (real_t)(double)d["y"]);
			return true;
		}
	}
	return false;
}

static bool _extract_vec3(const Variant &p_json, Vector3 &r_out) {
	if (p_json.get_type() == Variant::ARRAY) {
		Array a = p_json;
		if (a.size() >= 3) {
			r_out = Vector3((real_t)(double)a[0], (real_t)(double)a[1], (real_t)(double)a[2]);
			return true;
		}
	} else if (p_json.get_type() == Variant::DICTIONARY) {
		Dictionary d = p_json;
		if (d.has("x") && d.has("y") && d.has("z")) {
			r_out = Vector3((real_t)(double)d["x"], (real_t)(double)d["y"], (real_t)(double)d["z"]);
			return true;
		}
	}
	return false;
}

static bool _extract_vec4(const Variant &p_json, Vector4 &r_out) {
	if (p_json.get_type() == Variant::ARRAY) {
		Array a = p_json;
		if (a.size() >= 4) {
			r_out = Vector4((real_t)(double)a[0], (real_t)(double)a[1], (real_t)(double)a[2], (real_t)(double)a[3]);
			return true;
		}
	} else if (p_json.get_type() == Variant::DICTIONARY) {
		Dictionary d = p_json;
		if (d.has("x") && d.has("y") && d.has("z") && d.has("w")) {
			r_out = Vector4((real_t)(double)d["x"], (real_t)(double)d["y"], (real_t)(double)d["z"], (real_t)(double)d["w"]);
			return true;
		}
	}
	return false;
}

static bool _extract_color(const Variant &p_json, Color &r_out) {
	if (p_json.get_type() == Variant::STRING) {
		String s = p_json;
		if (Color::html_is_valid(s)) {
			r_out = Color::html(s);
			return true;
		}
		int idx = Color::find_named_color(s);
		if (idx >= 0) {
			r_out = Color::get_named_color(idx);
			return true;
		}
	} else if (p_json.get_type() == Variant::ARRAY) {
		Array a = p_json;
		if (a.size() >= 3) {
			float a_val = a.size() >= 4 ? (float)(double)a[3] : 1.0f;
			r_out = Color((float)(double)a[0], (float)(double)a[1], (float)(double)a[2], a_val);
			return true;
		}
	} else if (p_json.get_type() == Variant::DICTIONARY) {
		Dictionary d = p_json;
		if (d.has("html")) {
			String s = d["html"];
			if (Color::html_is_valid(s)) {
				r_out = Color::html(s);
				return true;
			}
		}
		if (d.has("r") && d.has("g") && d.has("b")) {
			float a_val = d.has("a") ? (float)(double)d["a"] : 1.0f;
			r_out = Color((float)(double)d["r"], (float)(double)d["g"], (float)(double)d["b"], a_val);
			return true;
		}
	}
	return false;
}

Variant variant_to_json(const Variant &p_val, int p_depth) {
	if (p_depth > MAX_SERIALIZE_DEPTH) {
		return String("<max_depth>");
	}

	switch (p_val.get_type()) {
		case Variant::NIL:
			return Variant();
		case Variant::BOOL:
		case Variant::INT:
		case Variant::FLOAT:
		case Variant::STRING:
			return p_val;
		case Variant::STRING_NAME:
			return String(p_val);
		case Variant::NODE_PATH:
			return String(NodePath(p_val));
		case Variant::VECTOR2: {
			Vector2 v = p_val;
			Dictionary d;
			d["_type"] = "Vector2";
			d["x"] = v.x;
			d["y"] = v.y;
			return d;
		}
		case Variant::VECTOR2I: {
			Vector2i v = p_val;
			Dictionary d;
			d["_type"] = "Vector2i";
			d["x"] = v.x;
			d["y"] = v.y;
			return d;
		}
		case Variant::RECT2: {
			Rect2 r = p_val;
			Dictionary d;
			d["_type"] = "Rect2";
			d["position"] = _vec2_to_arr(r.position);
			d["size"] = _vec2_to_arr(r.size);
			return d;
		}
		case Variant::RECT2I: {
			Rect2i r = p_val;
			Dictionary d;
			d["_type"] = "Rect2i";
			Array pos;
			pos.push_back(r.position.x);
			pos.push_back(r.position.y);
			Array sz;
			sz.push_back(r.size.x);
			sz.push_back(r.size.y);
			d["position"] = pos;
			d["size"] = sz;
			return d;
		}
		case Variant::VECTOR3: {
			Vector3 v = p_val;
			Dictionary d;
			d["_type"] = "Vector3";
			d["x"] = v.x;
			d["y"] = v.y;
			d["z"] = v.z;
			return d;
		}
		case Variant::VECTOR3I: {
			Vector3i v = p_val;
			Dictionary d;
			d["_type"] = "Vector3i";
			d["x"] = v.x;
			d["y"] = v.y;
			d["z"] = v.z;
			return d;
		}
		case Variant::VECTOR4: {
			Vector4 v = p_val;
			Dictionary d;
			d["_type"] = "Vector4";
			d["x"] = v.x;
			d["y"] = v.y;
			d["z"] = v.z;
			d["w"] = v.w;
			return d;
		}
		case Variant::VECTOR4I: {
			Vector4i v = p_val;
			Dictionary d;
			d["_type"] = "Vector4i";
			d["x"] = v.x;
			d["y"] = v.y;
			d["z"] = v.z;
			d["w"] = v.w;
			return d;
		}
		case Variant::COLOR: {
			Color c = p_val;
			Dictionary d;
			d["_type"] = "Color";
			d["r"] = c.r;
			d["g"] = c.g;
			d["b"] = c.b;
			d["a"] = c.a;
			d["html"] = "#" + c.to_html(true);
			return d;
		}
		case Variant::QUATERNION: {
			Quaternion q = p_val;
			Dictionary d;
			d["_type"] = "Quaternion";
			d["x"] = q.x;
			d["y"] = q.y;
			d["z"] = q.z;
			d["w"] = q.w;
			return d;
		}
		case Variant::AABB: {
			AABB box = p_val;
			Dictionary d;
			d["_type"] = "AABB";
			d["position"] = _vec3_to_arr(box.position);
			d["size"] = _vec3_to_arr(box.size);
			return d;
		}
		case Variant::PLANE: {
			Plane p = p_val;
			Dictionary d;
			d["_type"] = "Plane";
			d["normal"] = _vec3_to_arr(p.normal);
			d["d"] = p.d;
			return d;
		}
		case Variant::TRANSFORM2D: {
			Transform2D t = p_val;
			Dictionary d;
			d["_type"] = "Transform2D";
			d["x"] = _vec2_to_arr(t.columns[0]);
			d["y"] = _vec2_to_arr(t.columns[1]);
			d["origin"] = _vec2_to_arr(t.columns[2]);
			return d;
		}
		case Variant::BASIS: {
			Basis b = p_val;
			Dictionary d;
			d["_type"] = "Basis";
			d["x"] = _vec3_to_arr(b.get_column(0));
			d["y"] = _vec3_to_arr(b.get_column(1));
			d["z"] = _vec3_to_arr(b.get_column(2));
			return d;
		}
		case Variant::TRANSFORM3D: {
			Transform3D t = p_val;
			Dictionary d;
			d["_type"] = "Transform3D";
			d["basis"] = variant_to_json(t.basis, p_depth + 1);
			d["origin"] = _vec3_to_arr(t.origin);
			return d;
		}
		case Variant::ARRAY: {
			Array src = p_val;
			Array dst;
			int count = MIN(src.size(), MAX_ARRAY_ELEMENTS);
			for (int i = 0; i < count; i++) {
				dst.push_back(variant_to_json(src[i], p_depth + 1));
			}
			if (src.size() > MAX_ARRAY_ELEMENTS) {
				dst.push_back(vformat("<... %d more items>", src.size() - MAX_ARRAY_ELEMENTS));
			}
			return dst;
		}
		case Variant::DICTIONARY: {
			Dictionary src = p_val;
			Dictionary dst;
			for (const KeyValue<Variant, Variant> &kv : src) {
				dst[String(kv.key)] = variant_to_json(kv.value, p_depth + 1);
			}
			return dst;
		}
		case Variant::PACKED_STRING_ARRAY: {
			PackedStringArray src = p_val;
			Array dst;
			int count = MIN(src.size(), MAX_ARRAY_ELEMENTS);
			for (int i = 0; i < count; i++) {
				dst.push_back(src[i]);
			}
			return dst;
		}
		case Variant::PACKED_INT32_ARRAY: {
			PackedInt32Array src = p_val;
			Array dst;
			int count = MIN(src.size(), MAX_ARRAY_ELEMENTS);
			for (int i = 0; i < count; i++) {
				dst.push_back(src[i]);
			}
			return dst;
		}
		case Variant::PACKED_INT64_ARRAY: {
			PackedInt64Array src = p_val;
			Array dst;
			int count = MIN(src.size(), MAX_ARRAY_ELEMENTS);
			for (int i = 0; i < count; i++) {
				dst.push_back(src[i]);
			}
			return dst;
		}
		case Variant::PACKED_FLOAT32_ARRAY: {
			PackedFloat32Array src = p_val;
			Array dst;
			int count = MIN(src.size(), MAX_ARRAY_ELEMENTS);
			for (int i = 0; i < count; i++) {
				dst.push_back(src[i]);
			}
			return dst;
		}
		case Variant::PACKED_FLOAT64_ARRAY: {
			PackedFloat64Array src = p_val;
			Array dst;
			int count = MIN(src.size(), MAX_ARRAY_ELEMENTS);
			for (int i = 0; i < count; i++) {
				dst.push_back(src[i]);
			}
			return dst;
		}
		case Variant::PACKED_VECTOR2_ARRAY: {
			PackedVector2Array src = p_val;
			Array dst;
			int count = MIN(src.size(), MAX_ARRAY_ELEMENTS);
			for (int i = 0; i < count; i++) {
				dst.push_back(_vec2_to_arr(src[i]));
			}
			return dst;
		}
		case Variant::PACKED_VECTOR3_ARRAY: {
			PackedVector3Array src = p_val;
			Array dst;
			int count = MIN(src.size(), MAX_ARRAY_ELEMENTS);
			for (int i = 0; i < count; i++) {
				dst.push_back(_vec3_to_arr(src[i]));
			}
			return dst;
		}
		case Variant::PACKED_BYTE_ARRAY: {
			PackedByteArray src = p_val;
			Dictionary d;
			d["_type"] = "PackedByteArray";
			d["size"] = src.size();
			return d;
		}
		case Variant::OBJECT: {
			Object *obj = p_val.get_validated_object();
			if (!obj) {
				return Variant();
			}
			Dictionary d;
			d["class"] = obj->get_class();
			Resource *res = Object::cast_to<Resource>(obj);
			if (res) {
				String path = res->get_path();
				if (!path.is_empty() && !path.contains("::")) {
					d["_type"] = "Resource";
					d["path"] = path;
				} else {
					d["_type"] = "SubResource";
					if (!path.is_empty()) {
						d["path"] = path;
					}
					if (!res->get_name().is_empty()) {
						d["name"] = res->get_name();
					}
				}
				return d;
			}
			Node *node = Object::cast_to<Node>(obj);
			if (node) {
				d["_type"] = "Node";
				d["name"] = String(node->get_name());
				return d;
			}
			d["_type"] = "Object";
			return d;
		}
		default:
			return String(p_val);
	}
}

Variant json_to_variant(const Variant &p_json, Variant::Type p_hint_type, const String &p_hint_class, String *r_error) {
	if (p_json.get_type() == Variant::NIL) {
		return Variant();
	}

	// Handle explicit "_type" dicts first (works regardless of hint).
	if (p_json.get_type() == Variant::DICTIONARY) {
		Dictionary d = p_json;
		if (d.has("_type")) {
			String type_name = d["_type"];
			if (type_name == "Vector2") {
				Vector2 v;
				if (_extract_vec2(d, v)) {
					return v;
				}
			} else if (type_name == "Vector2i") {
				Vector2 v;
				if (_extract_vec2(d, v)) {
					return Vector2i((int)v.x, (int)v.y);
				}
			} else if (type_name == "Vector3") {
				Vector3 v;
				if (_extract_vec3(d, v)) {
					return v;
				}
			} else if (type_name == "Vector3i") {
				Vector3 v;
				if (_extract_vec3(d, v)) {
					return Vector3i((int)v.x, (int)v.y, (int)v.z);
				}
			} else if (type_name == "Vector4") {
				Vector4 v;
				if (_extract_vec4(d, v)) {
					return v;
				}
			} else if (type_name == "Color") {
				Color c;
				if (_extract_color(d, c)) {
					return c;
				}
			} else if (type_name == "Rect2") {
				Vector2 pos, sz;
				if (d.has("position") && d.has("size") && _extract_vec2(d["position"], pos) && _extract_vec2(d["size"], sz)) {
					return Rect2(pos, sz);
				}
			} else if (type_name == "Rect2i") {
				Vector2 pos, sz;
				if (d.has("position") && d.has("size") && _extract_vec2(d["position"], pos) && _extract_vec2(d["size"], sz)) {
					return Rect2i((int)pos.x, (int)pos.y, (int)sz.x, (int)sz.y);
				}
			} else if (type_name == "Quaternion") {
				Vector4 q;
				if (_extract_vec4(d, q)) {
					return Quaternion(q.x, q.y, q.z, q.w);
				}
			} else if (type_name == "AABB") {
				Vector3 pos, sz;
				if (d.has("position") && d.has("size") && _extract_vec3(d["position"], pos) && _extract_vec3(d["size"], sz)) {
					return AABB(pos, sz);
				}
			} else if (type_name == "NodePath" && d.has("path")) {
				return NodePath(String(d["path"]));
			} else if (type_name == "Resource" && d.has("path")) {
				String path = normalize_res_path(String(d["path"]));
				Error err = OK;
				Ref<Resource> res = ResourceLoader::load(path, "", ResourceFormatLoader::CACHE_MODE_REUSE, &err);
				if (res.is_null()) {
					if (r_error) {
						*r_error = vformat("Failed to load resource '%s' (err=%d).", path, (int)err);
					}
					return Variant();
				}
				return res;
			} else if (ClassDB::class_exists(type_name) && ClassDB::is_parent_class(type_name, "Resource")) {
				// Instantiate inline Resource sub-object and populate its properties!
				Variant inst = ClassDB::instantiate(type_name);
				Ref<Resource> res = inst;
				if (res.is_null()) {
					if (r_error) {
						*r_error = vformat("Failed to instantiate Resource class '%s'.", type_name);
					}
					return Variant();
				}
				for (const KeyValue<Variant, Variant> &kv : d) {
					String key = kv.key;
					if (key == "_type") {
						continue;
					}
					String sub_err;
					if (!set_object_property_from_json(res.ptr(), key, kv.value, &sub_err)) {
						if (r_error) {
							*r_error = vformat("Sub-resource '%s' property '%s': %s", type_name, key, sub_err);
						}
					}
				}
				return res;
			}
		}
	}

	// Guided conversion by target property hint type.
	switch (p_hint_type) {
		case Variant::BOOL:
			return (bool)p_json;
		case Variant::INT:
			return (int64_t)p_json;
		case Variant::FLOAT:
			return (double)p_json;
		case Variant::STRING:
			return String(p_json);
		case Variant::STRING_NAME:
			return StringName(String(p_json));
		case Variant::NODE_PATH:
			return NodePath(String(p_json));
		case Variant::VECTOR2: {
			Vector2 v;
			if (_extract_vec2(p_json, v)) {
				return v;
			}
		} break;
		case Variant::VECTOR2I: {
			Vector2 v;
			if (_extract_vec2(p_json, v)) {
				return Vector2i((int)v.x, (int)v.y);
			}
		} break;
		case Variant::VECTOR3: {
			Vector3 v;
			if (_extract_vec3(p_json, v)) {
				return v;
			}
		} break;
		case Variant::VECTOR3I: {
			Vector3 v;
			if (_extract_vec3(p_json, v)) {
				return Vector3i((int)v.x, (int)v.y, (int)v.z);
			}
		} break;
		case Variant::VECTOR4: {
			Vector4 v;
			if (_extract_vec4(p_json, v)) {
				return v;
			}
		} break;
		case Variant::VECTOR4I: {
			Vector4 v;
			if (_extract_vec4(p_json, v)) {
				return Vector4i((int)v.x, (int)v.y, (int)v.z, (int)v.w);
			}
		} break;
		case Variant::COLOR: {
			Color c;
			if (_extract_color(p_json, c)) {
				return c;
			}
		} break;
		case Variant::RECT2: {
			if (p_json.get_type() == Variant::ARRAY) {
				Array a = p_json;
				if (a.size() >= 4) {
					return Rect2((real_t)(double)a[0], (real_t)(double)a[1], (real_t)(double)a[2], (real_t)(double)a[3]);
				}
			} else if (p_json.get_type() == Variant::DICTIONARY) {
				Dictionary d = p_json;
				Vector2 pos, sz;
				if (d.has("position") && d.has("size") && _extract_vec2(d["position"], pos) && _extract_vec2(d["size"], sz)) {
					return Rect2(pos, sz);
				}
			}
		} break;
		case Variant::RECT2I: {
			if (p_json.get_type() == Variant::ARRAY) {
				Array a = p_json;
				if (a.size() >= 4) {
					return Rect2i((int)a[0], (int)a[1], (int)a[2], (int)a[3]);
				}
			}
		} break;
		case Variant::QUATERNION: {
			Vector4 q;
			if (_extract_vec4(p_json, q)) {
				return Quaternion(q.x, q.y, q.z, q.w);
			}
		} break;
		case Variant::PACKED_STRING_ARRAY: {
			if (p_json.get_type() == Variant::ARRAY) {
				Array a = p_json;
				PackedStringArray out;
				for (int i = 0; i < a.size(); i++) {
					out.push_back(String(a[i]));
				}
				return out;
			}
		} break;
		case Variant::PACKED_VECTOR2_ARRAY: {
			if (p_json.get_type() == Variant::ARRAY) {
				Array a = p_json;
				PackedVector2Array out;
				for (int i = 0; i < a.size(); i++) {
					Vector2 v;
					if (_extract_vec2(a[i], v)) {
						out.push_back(v);
					}
				}
				return out;
			}
		} break;
		case Variant::PACKED_VECTOR3_ARRAY: {
			if (p_json.get_type() == Variant::ARRAY) {
				Array a = p_json;
				PackedVector3Array out;
				for (int i = 0; i < a.size(); i++) {
					Vector3 v;
					if (_extract_vec3(a[i], v)) {
						out.push_back(v);
					}
				}
				return out;
			}
		} break;
		case Variant::PACKED_INT32_ARRAY: {
			if (p_json.get_type() == Variant::ARRAY) {
				Array a = p_json;
				PackedInt32Array out;
				for (int i = 0; i < a.size(); i++) {
					out.push_back((int32_t)(int64_t)a[i]);
				}
				return out;
			}
		} break;
		case Variant::PACKED_FLOAT32_ARRAY: {
			if (p_json.get_type() == Variant::ARRAY) {
				Array a = p_json;
				PackedFloat32Array out;
				for (int i = 0; i < a.size(); i++) {
					out.push_back((float)(double)a[i]);
				}
				return out;
			}
		} break;
		case Variant::OBJECT: {
			if (p_json.get_type() == Variant::STRING) {
				String s = p_json;
				if (s.is_empty()) {
					return Variant();
				}
				String path = normalize_res_path(s);
				Error err = OK;
				Ref<Resource> res = ResourceLoader::load(path, p_hint_class, ResourceFormatLoader::CACHE_MODE_REUSE, &err);
				if (res.is_null()) {
					if (r_error) {
						*r_error = vformat("Failed to load resource '%s' (err=%d).", path, (int)err);
					}
					return Variant();
				}
				return res;
			}
		} break;
		default:
			break;
	}

	// Fallback: try Godot's str_to_var for strings like "Vector2(10, 20)".
	if (p_json.get_type() == Variant::STRING && p_hint_type != Variant::STRING && p_hint_type != Variant::NIL) {
		String s = p_json;
		if (s.contains("(") && s.ends_with(")")) {
			Variant parsed = VariantUtilityFunctions::str_to_var(s);
			if (parsed.get_type() == p_hint_type) {
				return parsed;
			}
		}
	}

	return p_json;
}

bool get_object_property_hint(Object *p_obj, const StringName &p_prop, Variant::Type &r_type, String &r_class_hint) {
	if (!p_obj) {
		return false;
	}
	List<PropertyInfo> props;
	p_obj->get_property_list(&props);
	for (const PropertyInfo &pi : props) {
		if (pi.name == String(p_prop)) {
			r_type = pi.type;
			if (pi.hint == PROPERTY_HINT_RESOURCE_TYPE) {
				r_class_hint = pi.hint_string.get_slice(",", 0);
			} else {
				r_class_hint = pi.class_name;
			}
			return true;
		}
	}
	return false;
}

bool set_object_property_from_json(Object *p_obj, const String &p_prop_path, const Variant &p_json_value, String *r_error) {
	if (!p_obj) {
		if (r_error) {
			*r_error = "Target object is null.";
		}
		return false;
	}

	// Support nested property paths like "shape:size" or "material_override:albedo_color".
	if (p_prop_path.contains(":")) {
		PackedStringArray parts = p_prop_path.split(":");
		Object *cur = p_obj;
		for (int i = 0; i < parts.size() - 1; i++) {
			bool valid = false;
			Variant sub = cur->get(parts[i], &valid);
			if (!valid || sub.get_type() != Variant::OBJECT) {
				if (r_error) {
					*r_error = vformat("Sub-property '%s' is not an Object.", parts[i]);
				}
				return false;
			}
			cur = sub.get_validated_object();
			if (!cur) {
				if (r_error) {
					*r_error = vformat("Sub-property '%s' is null.", parts[i]);
				}
				return false;
			}
		}
		return set_object_property_from_json(cur, parts[parts.size() - 1], p_json_value, r_error);
	}

	Variant::Type hint_type = Variant::NIL;
	String hint_class;
	get_object_property_hint(p_obj, p_prop_path, hint_type, hint_class);

	String conv_err;
	Variant val = json_to_variant(p_json_value, hint_type, hint_class, &conv_err);
	if (!conv_err.is_empty()) {
		if (r_error) {
			*r_error = conv_err;
		}
		return false;
	}

	bool valid = false;
	p_obj->set(p_prop_path, val, &valid);
	if (!valid) {
		if (r_error) {
			*r_error = vformat("Property '%s' could not be set on '%s'.", p_prop_path, p_obj->get_class());
		}
		return false;
	}
	return true;
}

Dictionary make_tool_ok(const Variant &p_data) {
	Dictionary res;
	Array content;
	Dictionary item;
	item["type"] = "text";
	item["text"] = JSON::stringify(p_data, "  ", false);
	content.push_back(item);
	res["content"] = content;
	res["isError"] = false;
	return res;
}

Dictionary make_tool_text(const String &p_text) {
	Dictionary res;
	Array content;
	Dictionary item;
	item["type"] = "text";
	item["text"] = p_text;
	content.push_back(item);
	res["content"] = content;
	res["isError"] = false;
	return res;
}

Dictionary make_tool_error(const String &p_message) {
	Dictionary res;
	Array content;
	Dictionary item;
	item["type"] = "text";
	item["text"] = p_message;
	content.push_back(item);
	res["content"] = content;
	res["isError"] = true;
	return res;
}

Dictionary make_tool_image(const String &p_base64_data, const String &p_mime_type, const Dictionary &p_metadata) {
	Dictionary res;
	Array content;
	Dictionary img_item;
	img_item["type"] = "image";
	img_item["data"] = p_base64_data;
	img_item["mimeType"] = p_mime_type;
	content.push_back(img_item);
	if (!p_metadata.is_empty()) {
		Dictionary meta_item;
		meta_item["type"] = "text";
		meta_item["text"] = JSON::stringify(p_metadata, "  ", false);
		content.push_back(meta_item);
	}
	res["content"] = content;
	res["isError"] = false;
	return res;
}

Dictionary schema_object(const Dictionary &p_properties, const Array &p_required) {
	Dictionary schema;
	schema["type"] = "object";
	schema["properties"] = p_properties;
	if (!p_required.is_empty()) {
		schema["required"] = p_required;
	}
	return schema;
}

Dictionary schema_prop(const String &p_type, const String &p_description) {
	Dictionary p;
	p["type"] = p_type;
	p["description"] = p_description;
	return p;
}

Dictionary schema_enum(const Array &p_values, const String &p_description) {
	Dictionary p;
	p["type"] = "string";
	p["enum"] = p_values;
	p["description"] = p_description;
	return p;
}

Dictionary schema_array(const String &p_item_type, const String &p_description) {
	Dictionary p;
	p["type"] = "array";
	Dictionary items;
	items["type"] = p_item_type;
	p["items"] = items;
	p["description"] = p_description;
	return p;
}

String normalize_res_path(const String &p_path) {
	String p = p_path.strip_edges();
	if (p.is_empty()) {
		return "res://";
	}
	if (p.begins_with("res://") || p.begins_with("user://")) {
		return p;
	}
	if (p.begins_with("/")) {
		return "res://" + p.substr(1);
	}
	return "res://" + p;
}

} // namespace MCPCodec
