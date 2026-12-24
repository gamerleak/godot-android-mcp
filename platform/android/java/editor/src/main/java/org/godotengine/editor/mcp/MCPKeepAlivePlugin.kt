/**************************************************************************/
/*  MCPKeepAlivePlugin.kt                                                 */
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

import android.util.Log
import org.godotengine.godot.Godot
import org.godotengine.godot.GodotLib
import org.godotengine.godot.plugin.GodotPlugin
import org.godotengine.godot.plugin.UsedByGodot
import java.util.concurrent.Executors
import java.util.concurrent.ScheduledExecutorService
import java.util.concurrent.ScheduledFuture
import java.util.concurrent.TimeUnit
import java.util.concurrent.atomic.AtomicBoolean

/**
 * Host GodotPlugin registered in BaseGodotEditor that manages:
 * 1) MCPKeepAliveService (Foreground Service) so Android does not freeze or kill the Editor.
 * 2) A throttled background poll loop dispatching GodotLib.mcpBackgroundPoll() onto the
 *    Godot render thread while the Editor Activity is paused in background.
 */
class MCPKeepAlivePlugin(godot: Godot) : GodotPlugin(godot) {

	companion object {
		private const val TAG = "GodotMCPKeepAlive"
		private const val BG_POLL_INTERVAL_MS = 35L
	}

	@Volatile
	private var keepAliveEnabled = false

	@Volatile
	private var isPaused = false

	@Volatile
	private var currentHost = "127.0.0.1"

	@Volatile
	private var currentPort = 6550

	private val pollInFlight = AtomicBoolean(false)
	private val schedulerLock = Any()
	private var scheduler: ScheduledExecutorService? = null
	private var pollTask: ScheduledFuture<*>? = null

	override fun getPluginName(): String = "GodotMCPKeepAlive"

	@UsedByGodot
	fun setKeepAlive(enabled: Boolean, host: String, port: Int) {
		keepAliveEnabled = enabled
		currentHost = host.ifBlank { "127.0.0.1" }
		currentPort = if (port in 1024..65535) port else 6550

		val act = activity ?: return
		val appCtx = act.applicationContext
		act.runOnUiThread {
			if (enabled) {
				MCPKeepAliveService.start(appCtx, currentHost, currentPort)
			} else {
				MCPKeepAliveService.stop(appCtx)
			}
		}

		if (enabled && isPaused) {
			startBackgroundPoller()
		} else if (!enabled) {
			stopBackgroundPoller()
		}
	}

	@UsedByGodot
	fun isKeepAliveActive(): Boolean = keepAliveEnabled

	override fun onMainPause() {
		super.onMainPause()
		isPaused = true
		if (keepAliveEnabled) {
			startBackgroundPoller()
		}
	}

	override fun onMainResume() {
		super.onMainResume()
		isPaused = false
		stopBackgroundPoller()
	}

	override fun onMainDestroy() {
		isPaused = false
		keepAliveEnabled = false
		stopBackgroundPoller()
		activity?.applicationContext?.let { MCPKeepAliveService.stop(it) }
		synchronized(schedulerLock) {
			scheduler?.shutdownNow()
			scheduler = null
		}
		super.onMainDestroy()
	}

	private fun startBackgroundPoller() {
		synchronized(schedulerLock) {
			if (pollTask != null && !pollTask!!.isCancelled) {
				return
			}
			if (scheduler == null || scheduler!!.isShutdown) {
				scheduler = Executors.newSingleThreadScheduledExecutor { runnable ->
					Thread(runnable, "GodotMCPBgPoller").apply { isDaemon = true }
				}
			}
			pollInFlight.set(false)
			pollTask = scheduler?.scheduleWithFixedDelay(
				{
					if (!keepAliveEnabled || !isPaused) {
						return@scheduleWithFixedDelay
					}
					if (!pollInFlight.compareAndSet(false, true)) {
						return@scheduleWithFixedDelay
					}
						try {
							runOnRenderThread {
								try {
									GodotLib.mcpBackgroundPoll()
								} catch (t: Throwable) {
								Log.w(TAG, "mcpBackgroundPoll error: ${t.message}")
							} finally {
								pollInFlight.set(false)
							}
						}
					} catch (t: Throwable) {
						pollInFlight.set(false)
						Log.w(TAG, "runOnRenderThread failed: ${t.message}")
					}
				},
				BG_POLL_INTERVAL_MS,
				BG_POLL_INTERVAL_MS,
				TimeUnit.MILLISECONDS
			)
		}
	}

	private fun stopBackgroundPoller() {
		synchronized(schedulerLock) {
			pollTask?.cancel(false)
			pollTask = null
		}
		pollInFlight.set(false)
	}
}
