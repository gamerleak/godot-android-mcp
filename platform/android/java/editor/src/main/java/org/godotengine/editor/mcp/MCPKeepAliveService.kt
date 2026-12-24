/**************************************************************************/
/*  MCPKeepAliveService.kt                                                */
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

package org.godotengine.editor.mcp

import android.app.Notification
import android.app.NotificationChannel
import android.app.NotificationManager
import android.app.PendingIntent
import android.app.Service
import android.content.Context
import android.content.Intent
import android.content.pm.ServiceInfo
import android.os.Build
import android.os.IBinder
import android.util.Log
import org.godotengine.editor.GodotEditor

/**
 * Lightweight Foreground Service keeping the Godot Android Editor process alive
 * while the user switches to Termux / OpenCode or another local MCP client.
 */
class MCPKeepAliveService : Service() {

	companion object {
		private const val TAG = "MCPKeepAliveService"
		private const val CHANNEL_ID = "godot_mcp_keep_alive"
		private const val NOTIFICATION_ID = 65501

		const val ACTION_START = "org.godotengine.editor.mcp.ACTION_START"
		const val ACTION_STOP = "org.godotengine.editor.mcp.ACTION_STOP"
		const val EXTRA_HOST = "host"
		const val EXTRA_PORT = "port"

		fun start(context: Context, host: String, port: Int) {
			try {
				val intent = Intent(context, MCPKeepAliveService::class.java).apply {
					action = ACTION_START
					putExtra(EXTRA_HOST, host)
					putExtra(EXTRA_PORT, port)
				}
				if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.O) {
					context.startForegroundService(intent)
				} else {
					context.startService(intent)
				}
			} catch (e: Exception) {
				Log.w(TAG, "Unable to start MCPKeepAliveService: ${e.message}")
			}
		}

		fun stop(context: Context) {
			try {
				val intent = Intent(context, MCPKeepAliveService::class.java).apply {
					action = ACTION_STOP
				}
				context.stopService(intent)
			} catch (e: Exception) {
				Log.w(TAG, "Unable to stop MCPKeepAliveService: ${e.message}")
			}
		}
	}

	override fun onBind(intent: Intent?): IBinder? = null

	override fun onStartCommand(intent: Intent?, flags: Int, startId: Int): Int {
		if (intent?.action == ACTION_STOP) {
			stopSelf()
			return START_NOT_STICKY
		}

		val host = intent?.getStringExtra(EXTRA_HOST)?.takeIf { it.isNotBlank() } ?: "127.0.0.1"
		val port = intent?.getIntExtra(EXTRA_PORT, 6550) ?: 6550
		val displayHost = if (host == "0.0.0.0") "0.0.0.0 (LAN)" else host

		ensureNotificationChannel()
		val notification = buildNotification(displayHost, port)
		try {
			if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.UPSIDE_DOWN_CAKE) {
				startForeground(
					NOTIFICATION_ID,
					notification,
					ServiceInfo.FOREGROUND_SERVICE_TYPE_SPECIAL_USE
				)
			} else {
				startForeground(NOTIFICATION_ID, notification)
			}
		} catch (e: Exception) {
			Log.w(TAG, "startForeground failed: ${e.message}")
			stopSelf()
			return START_NOT_STICKY
		}
		return START_NOT_STICKY
	}

	override fun onDestroy() {
		try {
			if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.N) {
				stopForeground(STOP_FOREGROUND_REMOVE)
			} else {
				@Suppress("DEPRECATION")
				stopForeground(true)
			}
		} catch (_: Exception) {
		}
		super.onDestroy()
	}

	private fun ensureNotificationChannel() {
		if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.O) {
			val mgr = getSystemService(Context.NOTIFICATION_SERVICE) as? NotificationManager ?: return
			val channel = NotificationChannel(
				CHANNEL_ID,
				"Godot MCP Server Keep-Alive",
				NotificationManager.IMPORTANCE_LOW
			).apply {
				description = "Keeps the Godot Editor MCP server active while switching to Termux or other AI clients."
				setShowBadge(false)
			}
			mgr.createNotificationChannel(channel)
		}
	}

	private fun buildNotification(displayHost: String, port: Int): Notification {
		val returnIntent = Intent(this, GodotEditor::class.java).apply {
			flags = Intent.FLAG_ACTIVITY_SINGLE_TOP or Intent.FLAG_ACTIVITY_REORDER_TO_FRONT
		}
		val pendingFlags = if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.M) {
			PendingIntent.FLAG_IMMUTABLE or PendingIntent.FLAG_UPDATE_CURRENT
		} else {
			PendingIntent.FLAG_UPDATE_CURRENT
		}
		val pendingIntent = PendingIntent.getActivity(this, 0, returnIntent, pendingFlags)

		val builder = if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.O) {
			Notification.Builder(this, CHANNEL_ID)
		} else {
			@Suppress("DEPRECATION")
			Notification.Builder(this)
		}

		return builder
			.setContentTitle("Godot MCP Server Active")
			.setContentText("http://$displayHost:$port/mcp — Background keep-alive enabled")
			.setSmallIcon(android.R.drawable.stat_notify_sync)
			.setOngoing(true)
			.setContentIntent(pendingIntent)
			.build()
	}
}
