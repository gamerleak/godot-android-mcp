/**************************************************************************/
/*  mcp_http_server.cpp                                                   */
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

#include "mcp_http_server.h"

#include "mcp_protocol.h"

#include "core/config/project_settings.h"
#include "core/crypto/crypto_core.h"
#include "core/io/json.h"
#include "core/os/os.h"
#include "core/os/time.h"
#include "core/version.h"

#include <cstring>

static String _http_status_text(int p_status) {
	switch (p_status) {
		case 200:
			return "OK";
		case 202:
			return "Accepted";
		case 204:
			return "No Content";
		case 400:
			return "Bad Request";
		case 401:
			return "Unauthorized";
		case 404:
			return "Not Found";
		case 405:
			return "Method Not Allowed";
		case 413:
			return "Payload Too Large";
		case 503:
			return "Service Unavailable";
		default:
			return "OK";
	}
}

MCPHttpServer::~MCPHttpServer() {
	stop();
}

Error MCPHttpServer::start(int p_port, const String &p_host) {
	stop();
	bind_port = p_port;
	bind_host = p_host.is_empty() ? String("127.0.0.1") : p_host;

	server.instantiate();
	IPAddress ip = (bind_host == "0.0.0.0" || bind_host == "*") ? IPAddress("*") : IPAddress(bind_host);
	Error err = server->listen(p_port, ip);
	if (err != OK) {
		server.unref();
		return err;
	}
	return OK;
}

void MCPHttpServer::stop() {
	for (int i = 0; i < clients.size(); i++) {
		if (clients[i]->peer.is_valid()) {
			clients[i]->peer->disconnect_from_host();
		}
		memdelete(clients[i]);
	}
	clients.clear();

	if (server.is_valid()) {
		server->stop();
		server.unref();
	}
}

bool MCPHttpServer::is_listening() const {
	return server.is_valid() && server->is_listening();
}

String MCPHttpServer::_generate_session_id() const {
	uint8_t bytes[16];
	if (CryptoCore::generate_random(bytes, sizeof(bytes)) != OK) {
		uint64_t t = Time::get_singleton() ? Time::get_singleton()->get_ticks_usec() : 123456;
		memcpy(bytes, &t, sizeof(t));
		uint64_t t2 = t ^ 0x9e3779b97f4a7c15ULL;
		memcpy(bytes + 8, &t2, sizeof(t2));
	}
	return String::hex_encode_buffer(bytes, sizeof(bytes));
}

String MCPHttpServer::_get_query_param(const String &p_query, const String &p_key) const {
	if (p_query.is_empty()) {
		return String();
	}
	PackedStringArray pairs = p_query.split("&");
	for (int i = 0; i < pairs.size(); i++) {
		int eq = pairs[i].find("=");
		if (eq > 0 && pairs[i].substr(0, eq) == p_key) {
			return pairs[i].substr(eq + 1).uri_decode();
		}
	}
	return String();
}

bool MCPHttpServer::_check_auth(const HttpRequest &p_req) const {
	if (auth_token.is_empty()) {
		return true;
	}
	if (p_req.headers.has("authorization")) {
		String auth = p_req.headers["authorization"].strip_edges();
		if (auth.begins_with("Bearer ") && auth.substr(7).strip_edges() == auth_token) {
			return true;
		}
	}
	String q_token = _get_query_param(p_req.query, "token");
	if (!q_token.is_empty() && q_token == auth_token) {
		return true;
	}
	return false;
}

bool MCPHttpServer::_decode_chunked_body(const uint8_t *p_data, int p_len, String &r_body, int &r_consumed) const {
	Vector<uint8_t> decoded;
	int pos = 0;
	while (true) {
		int line_end = -1;
		for (int i = pos; i + 1 < p_len; i++) {
			if (p_data[i] == '\r' && p_data[i + 1] == '\n') {
				line_end = i;
				break;
			}
		}
		if (line_end < 0) {
			return false; // Incomplete chunk size line.
		}
		String size_line = String::utf8((const char *)(p_data + pos), line_end - pos);
		int semi = size_line.find(";");
		if (semi >= 0) {
			size_line = size_line.substr(0, semi);
		}
		size_line = size_line.strip_edges();
		int64_t chunk_size = size_line.hex_to_int();
		pos = line_end + 2;

		if (chunk_size == 0) {
			if (pos + 2 > p_len) {
				return false;
			}
			if (p_data[pos] == '\r' && p_data[pos + 1] == '\n') {
				pos += 2;
			} else {
				int trailer_end = -1;
				for (int i = pos; i + 3 < p_len; i++) {
					if (p_data[i] == '\r' && p_data[i + 1] == '\n' && p_data[i + 2] == '\r' && p_data[i + 3] == '\n') {
						trailer_end = i + 4;
						break;
					}
				}
				if (trailer_end < 0) {
					return false;
				}
				pos = trailer_end;
			}
			r_consumed = pos;
			r_body = decoded.is_empty() ? String() : String::utf8((const char *)decoded.ptr(), decoded.size());
			return true;
		}

		if (chunk_size < 0 || decoded.size() + chunk_size > MAX_BODY_BYTES) {
			r_consumed = -1;
			return true;
		}
		if (pos + chunk_size + 2 > p_len) {
			return false;
		}
		int old_sz = decoded.size();
		decoded.resize(old_sz + (int)chunk_size);
		memcpy(decoded.ptrw() + old_sz, p_data + pos, (size_t)chunk_size);
		pos += (int)chunk_size + 2;
	}
}

// Returns: 1 = complete request parsed, 0 = need more data, -1 = malformed/too large.
int MCPHttpServer::_try_parse_request(Client *p_client, HttpRequest &r_req) const {
	const uint8_t *buf = p_client->recv_buf.ptr();
	int len = p_client->recv_buf.size();
	if (len < 4) {
		return 0;
	}

	int header_end = -1;
	for (int i = 0; i + 3 < len; i++) {
		if (buf[i] == '\r' && buf[i + 1] == '\n' && buf[i + 2] == '\r' && buf[i + 3] == '\n') {
			header_end = i;
			break;
		}
	}
	if (header_end < 0) {
		if (len > 65536) {
			return -1;
		}
		return 0;
	}

	String header_block = String::utf8((const char *)buf, header_end);
	PackedStringArray lines = header_block.split("\r\n");
	if (lines.is_empty()) {
		return -1;
	}

	PackedStringArray req_line = lines[0].split(" ");
	if (req_line.size() < 2) {
		return -1;
	}
	r_req.method = req_line[0].to_upper();
	String raw_target = req_line[1];
	int q_pos = raw_target.find("?");
	if (q_pos >= 0) {
		r_req.path = raw_target.substr(0, q_pos);
		r_req.query = raw_target.substr(q_pos + 1);
	} else {
		r_req.path = raw_target;
		r_req.query = String();
	}

	r_req.headers.clear();
	for (int i = 1; i < lines.size(); i++) {
		int colon = lines[i].find(":");
		if (colon > 0) {
			String k = lines[i].substr(0, colon).strip_edges().to_lower();
			String v = lines[i].substr(colon + 1).strip_edges();
			r_req.headers[k] = v;
		}
	}

	int body_start = header_end + 4;
	int remaining = len - body_start;

	if (r_req.headers.has("transfer-encoding") && r_req.headers["transfer-encoding"].to_lower().contains("chunked")) {
		int consumed = 0;
		if (!_decode_chunked_body(buf + body_start, remaining, r_req.body, consumed)) {
			return 0;
		}
		if (consumed < 0) {
			return -1;
		}
		int total_consumed = body_start + consumed;
		if (total_consumed >= len) {
			p_client->recv_buf.clear();
		} else {
			Vector<uint8_t> leftover;
			leftover.resize(len - total_consumed);
			memcpy(leftover.ptrw(), buf + total_consumed, len - total_consumed);
			p_client->recv_buf = leftover;
		}
		return 1;
	}

	int content_length = 0;
	if (r_req.headers.has("content-length")) {
		content_length = r_req.headers["content-length"].to_int();
		if (content_length < 0 || content_length > MAX_BODY_BYTES) {
			return -1;
		}
	}

	if (remaining < content_length) {
		return 0;
	}

	r_req.body = content_length > 0 ? String::utf8((const char *)(buf + body_start), content_length) : String();
	int total_consumed = body_start + content_length;
	if (total_consumed >= len) {
		p_client->recv_buf.clear();
	} else {
		Vector<uint8_t> leftover;
		leftover.resize(len - total_consumed);
		memcpy(leftover.ptrw(), buf + total_consumed, len - total_consumed);
		p_client->recv_buf = leftover;
	}
	return 1;
}

void MCPHttpServer::_queue_bytes(Client *p_client, const uint8_t *p_data, int p_len) {
	if (p_len <= 0) {
		return;
	}
	int old_sz = p_client->send_buf.size();
	p_client->send_buf.resize(old_sz + p_len);
	memcpy(p_client->send_buf.ptrw() + old_sz, p_data, p_len);
}

void MCPHttpServer::_queue_string(Client *p_client, const String &p_str) {
	CharString utf8 = p_str.utf8();
	_queue_bytes(p_client, (const uint8_t *)utf8.get_data(), utf8.length());
}

void MCPHttpServer::_send_http_response(Client *p_client, int p_status, const String &p_status_text, const String &p_content_type, const String &p_body, const HashMap<String, String> &p_extra_headers, bool p_close) {
	CharString body_utf8 = p_body.utf8();
	String header = vformat("HTTP/1.1 %d %s\r\n", p_status, p_status_text);
	header += "Access-Control-Allow-Origin: *\r\n";
	header += "Access-Control-Allow-Methods: GET, POST, DELETE, OPTIONS\r\n";
	header += "Access-Control-Allow-Headers: Content-Type, Authorization, Accept, MCP-Protocol-Version, Mcp-Method, Mcp-Name, Mcp-Session-Id, Last-Event-ID\r\n";
	header += "Access-Control-Expose-Headers: MCP-Protocol-Version, Mcp-Session-Id\r\n";
	if (!p_content_type.is_empty()) {
		header += "Content-Type: " + p_content_type + "\r\n";
	}
	header += "Content-Length: " + itos(body_utf8.length()) + "\r\n";
	header += String("Connection: ") + (p_close ? "close\r\n" : "keep-alive\r\n");
	for (const KeyValue<String, String> &kv : p_extra_headers) {
		header += kv.key + ": " + kv.value + "\r\n";
	}
	header += "\r\n";

	_queue_string(p_client, header);
	if (body_utf8.length() > 0) {
		_queue_bytes(p_client, (const uint8_t *)body_utf8.get_data(), body_utf8.length());
	}
	if (p_close) {
		p_client->close_after_send = true;
	}
}

MCPHttpServer::Client *MCPHttpServer::_find_sse_client(const String &p_session_id) const {
	for (int i = 0; i < clients.size(); i++) {
		if (clients[i]->is_sse && clients[i]->session_id == p_session_id) {
			return clients[i];
		}
	}
	return nullptr;
}

void MCPHttpServer::_handle_request(Client *p_client, const HttpRequest &p_req) {
	bool want_close = p_req.headers.has("connection") && p_req.headers["connection"].to_lower().contains("close");

	// CORS preflight.
	if (p_req.method == "OPTIONS") {
		_send_http_response(p_client, 204, "No Content", "", "", HashMap<String, String>(), want_close);
		return;
	}

	// Public health / discovery endpoint.
	if (p_req.method == "GET" && (p_req.path == "/" || p_req.path == "/health")) {
		Dictionary info;
		info["status"] = "ok";
		info["server"] = "godot-mcp";
		info["version"] = "1.1.0";
		info["godot_version"] = String(GODOT_VERSION_FULL_CONFIG);
		info["platform"] = OS::get_singleton()->get_name();
		info["project_name"] = String(ProjectSettings::get_singleton()->get_setting("application/config/name", "Unnamed"));
		info["mcp_protocol_versions"] = MCPProtocol::get_supported_versions();
		info["mcp_2026_07_28_stateless"] = true;
		info["tools_count"] = protocol ? protocol->get_tool_count() : 0;
		info["resources_count"] = protocol ? protocol->get_resource_count() : 0;
		info["auth_required"] = !auth_token.is_empty();
		Dictionary endpoints;
		endpoints["streamable_http"] = "/mcp";
		endpoints["legacy_sse"] = "/sse";
		endpoints["legacy_messages"] = "/messages";
		info["endpoints"] = endpoints;
		_send_http_response(p_client, 200, "OK", "application/json; charset=utf-8", JSON::stringify(info, "  ", false), HashMap<String, String>(), want_close);
		return;
	}

	// Auth check for MCP endpoints.
	if (!_check_auth(p_req)) {
		_send_http_response(p_client, 401, "Unauthorized", "application/json; charset=utf-8", "{\"error\":\"Unauthorized: missing or invalid Bearer token\"}", HashMap<String, String>(), true);
		return;
	}

	// Dual-Era Streamable HTTP MCP endpoint: POST /mcp
	// Serves both MCP 2026-07-28 (stateless, per-request _meta + headers) and legacy 2024-11-05..2025-11-25 clients.
	if (p_req.path == "/mcp" && p_req.method == "POST") {
		if (!protocol) {
			_send_http_response(p_client, 503, "Service Unavailable", "application/json; charset=utf-8", "{\"error\":\"MCP protocol not initialized\"}", HashMap<String, String>(), want_close);
			return;
		}

		MCPProtocol::ProcessResult res = protocol->process_http_json_rpc(p_req.body, p_req.headers);
		HashMap<String, String> extra;
		if (!res.protocol_version.is_empty()) {
			extra["MCP-Protocol-Version"] = res.protocol_version;
		}
		// MCP 2026-07-28 is strictly stateless: do not mint or echo Mcp-Session-Id on modern requests.
		if (!res.is_modern) {
			String session_id = p_req.headers.has("mcp-session-id") ? p_req.headers["mcp-session-id"] : _generate_session_id();
			extra["Mcp-Session-Id"] = session_id;
		}

		if (!res.has_response) {
			_send_http_response(p_client, 202, "Accepted", "", "", extra, want_close);
			return;
		}

		// Protocol/header validation errors always return HTTP 400 + application/json per MCP 2026-07-28.
		if (res.http_status >= 400) {
			_send_http_response(p_client, res.http_status, _http_status_text(res.http_status), "application/json; charset=utf-8", res.body, extra, want_close);
			return;
		}

		// If client explicitly asks ONLY for text/event-stream, wrap response as SSE event.
		String accept = p_req.headers.has("accept") ? p_req.headers["accept"].to_lower() : String();
		if (accept.contains("text/event-stream") && !accept.contains("application/json") && !accept.contains("*/*")) {
			String sse_body = "event: message\ndata: " + res.body + "\n\n";
			_send_http_response(p_client, 200, "OK", "text/event-stream; charset=utf-8", sse_body, extra, want_close);
		} else {
			_send_http_response(p_client, 200, "OK", "application/json; charset=utf-8", res.body, extra, want_close);
		}
		return;
	}

	// Streamable HTTP GET /mcp:
	// - Modern 2026-07-28 clients get 405 Method Not Allowed (standalone GET SSE removed in 2026-07-28).
	// - Legacy clients (2025-03-26..2025-11-25) continue to get the optional SSE notification stream.
	if (p_req.path == "/mcp" && p_req.method == "GET") {
		if (p_req.headers.has("mcp-protocol-version") && p_req.headers["mcp-protocol-version"].strip_edges() == MCPProtocol::MODERN_PROTOCOL_VERSION) {
			HashMap<String, String> extra;
			extra["Allow"] = "POST, OPTIONS";
			_send_http_response(p_client, 405, "Method Not Allowed", "application/json; charset=utf-8", "{\"error\":\"GET /mcp SSE stream is not used in MCP 2026-07-28; use POST /mcp.\"}", extra, want_close);
			return;
		}

		String session_id = p_req.headers.has("mcp-session-id") ? p_req.headers["mcp-session-id"] : _generate_session_id();
		p_client->is_sse = true;
		p_client->session_id = session_id;
		p_client->last_sse_ping_msec = Time::get_singleton()->get_ticks_msec();

		String hdr = "HTTP/1.1 200 OK\r\n"
					 "Access-Control-Allow-Origin: *\r\n"
					 "Access-Control-Expose-Headers: Mcp-Session-Id\r\n"
					 "Content-Type: text/event-stream; charset=utf-8\r\n"
					 "Cache-Control: no-cache\r\n"
					 "Connection: keep-alive\r\n"
					 "Mcp-Session-Id: " +
				session_id + "\r\n\r\n"
							 ": connected\n\n";
		_queue_string(p_client, hdr);
		return;
	}

	// Streamable HTTP DELETE /mcp:
	// - Modern 2026-07-28 clients get 405 Method Not Allowed (stateless).
	// - Legacy clients terminate their session cleanly.
	if (p_req.path == "/mcp" && p_req.method == "DELETE") {
		if (p_req.headers.has("mcp-protocol-version") && p_req.headers["mcp-protocol-version"].strip_edges() == MCPProtocol::MODERN_PROTOCOL_VERSION) {
			HashMap<String, String> extra;
			extra["Allow"] = "POST, OPTIONS";
			_send_http_response(p_client, 405, "Method Not Allowed", "application/json; charset=utf-8", "{\"error\":\"DELETE /mcp is not used in stateless MCP 2026-07-28.\"}", extra, want_close);
			return;
		}
		if (p_req.headers.has("mcp-session-id")) {
			Client *sse = _find_sse_client(p_req.headers["mcp-session-id"]);
			if (sse && sse != p_client) {
				sse->close_after_send = true;
			}
		}
		_send_http_response(p_client, 200, "OK", "application/json; charset=utf-8", "{\"closed\":true}", HashMap<String, String>(), true);
		return;
	}

	// Legacy HTTP+SSE transport (MCP 2024-11-05): GET /sse
	if (p_req.path == "/sse" && p_req.method == "GET") {
		String session_id = _generate_session_id();
		p_client->is_sse = true;
		p_client->session_id = session_id;
		p_client->last_sse_ping_msec = Time::get_singleton()->get_ticks_msec();

		String endpoint_url = "/messages?sessionId=" + session_id;
		if (!auth_token.is_empty()) {
			endpoint_url += "&token=" + auth_token.uri_encode();
		}
		String hdr = "HTTP/1.1 200 OK\r\n"
					 "Access-Control-Allow-Origin: *\r\n"
					 "Content-Type: text/event-stream; charset=utf-8\r\n"
					 "Cache-Control: no-cache\r\n"
					 "Connection: keep-alive\r\n\r\n"
					 "event: endpoint\ndata: " +
				endpoint_url + "\n\n";
		_queue_string(p_client, hdr);
		return;
	}

	// Legacy HTTP+SSE message endpoint: POST /messages?sessionId=...
	if (p_req.path == "/messages" && p_req.method == "POST") {
		if (!protocol) {
			_send_http_response(p_client, 503, "Service Unavailable", "application/json; charset=utf-8", "{\"error\":\"MCP protocol not initialized\"}", HashMap<String, String>(), want_close);
			return;
		}
		String session_id = _get_query_param(p_req.query, "sessionId");
		Client *sse = _find_sse_client(session_id);
		if (!sse) {
			_send_http_response(p_client, 404, "Not Found", "application/json; charset=utf-8", "{\"error\":\"SSE session not found\"}", HashMap<String, String>(), want_close);
			return;
		}
		bool has_response = false;
		String resp_json = protocol->process_json_rpc(p_req.body, has_response);
		if (has_response) {
			_queue_string(sse, "event: message\ndata: " + resp_json + "\n\n");
			_flush_client(sse);
		}
		_send_http_response(p_client, 202, "Accepted", "text/plain; charset=utf-8", "Accepted", HashMap<String, String>(), want_close);
		return;
	}

	_send_http_response(p_client, 404, "Not Found", "application/json; charset=utf-8", "{\"error\":\"Not found. Use POST /mcp or GET /sse\"}", HashMap<String, String>(), want_close);
}

bool MCPHttpServer::_flush_client(Client *p_client) {
	if (p_client->send_offset >= p_client->send_buf.size()) {
		return true;
	}
	int remaining = p_client->send_buf.size() - p_client->send_offset;
	int sent = 0;
	Error err = p_client->peer->put_partial_data(p_client->send_buf.ptr() + p_client->send_offset, remaining, sent);
	if (err != OK && err != ERR_BUSY) {
		return false;
	}
	if (sent > 0) {
		p_client->send_offset += sent;
		p_client->last_activity_msec = Time::get_singleton()->get_ticks_msec();
	}
	if (p_client->send_offset >= p_client->send_buf.size()) {
		p_client->send_buf.clear();
		p_client->send_offset = 0;
	}
	return true;
}

void MCPHttpServer::poll(int p_limit_usec) {
	if (!is_listening()) {
		return;
	}

	uint64_t start_usec = Time::get_singleton()->get_ticks_usec();
	uint64_t now_msec = Time::get_singleton()->get_ticks_msec();

	// Accept incoming connections.
	while (server->is_connection_available()) {
		Ref<StreamPeerTCP> peer = server->take_connection();
		if (peer.is_null()) {
			break;
		}
		if (clients.size() >= MAX_CLIENTS) {
			peer->disconnect_from_host();
			continue;
		}
		peer->set_no_delay(true);
		Client *c = memnew(Client);
		c->peer = peer;
		c->last_activity_msec = now_msec;
		c->last_sse_ping_msec = now_msec;
		clients.push_back(c);
	}

	// Process existing clients.
	uint8_t tmp[16384];
	for (int i = clients.size() - 1; i >= 0; i--) {
		Client *c = clients[i];
		c->peer->poll();
		StreamPeerSocket::Status st = c->peer->get_status();

		if (st == StreamPeerSocket::STATUS_ERROR || st == StreamPeerSocket::STATUS_NONE) {
			memdelete(c);
			clients.remove_at(i);
			continue;
		}

		if (st == StreamPeerSocket::STATUS_CONNECTED) {
			if (!c->is_sse) {
				int avail = c->peer->get_available_bytes();
				while (avail > 0) {
					int to_read = MIN(avail, (int)sizeof(tmp));
					int got = 0;
					Error err = c->peer->get_partial_data(tmp, to_read, got);
					if (err != OK && err != ERR_BUSY) {
						c->close_after_send = true;
						break;
					}
					if (got <= 0) {
						break;
					}
					int old_sz = c->recv_buf.size();
					if (old_sz + got > MAX_BODY_BYTES + 65536) {
						_send_http_response(c, 413, "Payload Too Large", "application/json; charset=utf-8", "{\"error\":\"Payload too large\"}", HashMap<String, String>(), true);
						break;
					}
					c->recv_buf.resize(old_sz + got);
					memcpy(c->recv_buf.ptrw() + old_sz, tmp, got);
					c->last_activity_msec = now_msec;
					avail = c->peer->get_available_bytes();
				}

				if (!c->close_after_send) {
					HttpRequest req;
					int parse_res = _try_parse_request(c, req);
					if (parse_res == 1) {
						_handle_request(c, req);
					} else if (parse_res < 0) {
						_send_http_response(c, 400, "Bad Request", "application/json; charset=utf-8", "{\"error\":\"Malformed HTTP request\"}", HashMap<String, String>(), true);
					}
				}
			} else {
				if (now_msec - c->last_sse_ping_msec >= SSE_PING_INTERVAL_MSEC) {
					_queue_string(c, ": ping\n\n");
					c->last_sse_ping_msec = now_msec;
				}
			}

			if (!_flush_client(c)) {
				c->peer->disconnect_from_host();
				memdelete(c);
				clients.remove_at(i);
				continue;
			}

			bool send_done = c->send_buf.is_empty();
			if ((c->close_after_send && send_done) || (!c->is_sse && send_done && (now_msec - c->last_activity_msec > IDLE_TIMEOUT_MSEC))) {
				c->peer->disconnect_from_host();
				memdelete(c);
				clients.remove_at(i);
				continue;
			}
		}

		if (p_limit_usec > 0 && (int64_t)(Time::get_singleton()->get_ticks_usec() - start_usec) >= p_limit_usec) {
			break;
		}
	}
}
