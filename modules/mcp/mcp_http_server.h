/**************************************************************************/
/*  mcp_http_server.h                                                     */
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

#include "core/io/stream_peer_tcp.h"
#include "core/io/tcp_server.h"
#include "core/string/ustring.h"
#include "core/templates/hash_map.h"
#include "core/templates/vector.h"

class MCPProtocol;

class MCPHttpServer {
public:
	struct Client {
		Ref<StreamPeerTCP> peer;
		Vector<uint8_t> recv_buf;
		Vector<uint8_t> send_buf;
		int send_offset = 0;

		bool is_sse = false;
		bool close_after_send = false;
		String session_id;
		uint64_t last_activity_msec = 0;
		uint64_t last_sse_ping_msec = 0;
	};

	struct HttpRequest {
		String method;
		String path;
		String query;
		HashMap<String, String> headers; // lowercased keys
		String body;
	};

private:
	static constexpr int MAX_CLIENTS = 32;
	static constexpr int MAX_BODY_BYTES = 16 * 1024 * 1024; // 16 MB
	static constexpr uint64_t IDLE_TIMEOUT_MSEC = 60000;
	static constexpr uint64_t SSE_PING_INTERVAL_MSEC = 15000;

	Ref<TCPServer> server;
	MCPProtocol *protocol = nullptr;
	Vector<Client *> clients;

	String bind_host = "127.0.0.1";
	int bind_port = 6550;
	String auth_token;

	String _generate_session_id() const;
	String _get_query_param(const String &p_query, const String &p_key) const;
	bool _check_auth(const HttpRequest &p_req) const;
	bool _decode_chunked_body(const uint8_t *p_data, int p_len, String &r_body, int &r_consumed) const;
	int _try_parse_request(Client *p_client, HttpRequest &r_req) const;

	void _queue_bytes(Client *p_client, const uint8_t *p_data, int p_len);
	void _queue_string(Client *p_client, const String &p_str);
	void _send_http_response(Client *p_client, int p_status, const String &p_status_text, const String &p_content_type, const String &p_body, const HashMap<String, String> &p_extra_headers = HashMap<String, String>(), bool p_close = false);
	void _handle_request(Client *p_client, const HttpRequest &p_req);
	bool _flush_client(Client *p_client);
	Client *_find_sse_client(const String &p_session_id) const;

public:
	MCPHttpServer() = default;
	~MCPHttpServer();

	void set_protocol(MCPProtocol *p_protocol) { protocol = p_protocol; }
	void set_auth_token(const String &p_token) { auth_token = p_token; }

	Error start(int p_port, const String &p_host = "127.0.0.1");
	void stop();
	bool is_listening() const;
	int get_port() const { return bind_port; }
	String get_host() const { return bind_host; }
	int get_client_count() const { return clients.size(); }

	void poll(int p_limit_usec = 8000);
};
