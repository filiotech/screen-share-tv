// SPDX-License-Identifier: GPL-3.0-or-later
package com.filiotech.screenshare

import android.view.Surface
import java.nio.ByteBuffer

/**
 * JNI entry points into the native receiver, and the up-calls it makes.
 *
 * Up-calls arrive on native threads. Text arrives as UTF-8 byte arrays.
 * The method names and signatures must match jni_bridge.cpp.
 */
object NativeBridge {

    interface Callbacks {
        fun registerService(service: Int, name: String, type: String, port: Int, txt: ByteArray): Boolean
        fun unregisterService(service: Int)
        fun onConnectionCount(count: Int)
        fun onClient(name: String, model: String, deviceId: String)
        fun onMirroring(active: Boolean)
        fun onVideoSize(width: Int, height: Int)
        fun onVideoStats(stats: VideoStats)
        fun onAudioFormat(compressionType: Int, samplesPerFrame: Int)
        fun onAudioFrame(buffer: ByteBuffer, length: Int)
        fun onAudioFlush()
        fun onVolume(decibels: Float)
    }

    /** Service identifiers used by UxPlay's DNS-SD layer. */
    const val SERVICE_RAOP = 0
    const val SERVICE_AIRPLAY = 1

    @Volatile
    var callbacks: Callbacks? = null

    /** Null when the native library loaded; otherwise the reason it did not. */
    val loadError: String? = try {
        System.loadLibrary("mirrorreceiver")
        null
    } catch (e: UnsatisfiedLinkError) {
        e.message ?: "Native library could not be loaded"
    }

    @JvmStatic
    external fun nativeStart(
        name: ByteArray,
        hwAddr: ByteArray,
        deviceId: String,
        keyFile: String,
    ): Int

    @JvmStatic
    external fun nativeStop()

    /** Ends the current session and waits for the next phone. */
    @JvmStatic
    external fun nativeDisconnect()

    @JvmStatic
    external fun nativePort(): Int

    @JvmStatic
    external fun nativeSetSurface(surface: Surface?)

    // ---- Up-calls from jni_bridge.cpp ----

    private fun text(bytes: ByteArray): String = String(bytes, Charsets.UTF_8)

    @JvmStatic
    fun registerService(service: Int, name: ByteArray, type: ByteArray, port: Int, txt: ByteArray): Boolean =
        callbacks?.registerService(service, text(name), text(type), port, txt) ?: false

    @JvmStatic
    fun unregisterService(service: Int) {
        callbacks?.unregisterService(service)
    }

    @JvmStatic
    fun onConnectionCount(count: Int) {
        callbacks?.onConnectionCount(count)
    }

    @JvmStatic
    fun onClient(name: ByteArray, model: ByteArray, deviceId: ByteArray) {
        callbacks?.onClient(text(name), text(model), text(deviceId))
    }

    @JvmStatic
    fun onMirroring(active: Boolean) {
        callbacks?.onMirroring(active)
    }

    @JvmStatic
    fun onVideoSize(width: Int, height: Int) {
        callbacks?.onVideoSize(width, height)
    }

    @JvmStatic
    fun onVideoStats(
        renderedFps: Float,
        receivedFps: Float,
        droppedTotal: Int,
        avgDecodeMs: Float,
        maxDecodeMs: Float,
        receivedKbps: Int,
        width: Int,
        height: Int,
        hevc: Boolean,
        displayDelayMs: Float,
    ) {
        callbacks?.onVideoStats(
            VideoStats(
                renderedFps, receivedFps, droppedTotal, avgDecodeMs, maxDecodeMs, receivedKbps,
                width, height, hevc, displayDelayMs,
            ),
        )
    }

    @JvmStatic
    fun onAudioFormat(compressionType: Int, samplesPerFrame: Int) {
        callbacks?.onAudioFormat(compressionType, samplesPerFrame)
    }

    @JvmStatic
    fun onAudioFrame(buffer: ByteBuffer, length: Int) {
        callbacks?.onAudioFrame(buffer, length)
    }

    @JvmStatic
    fun onAudioFlush() {
        callbacks?.onAudioFlush()
    }

    @JvmStatic
    fun onVolume(decibels: Float) {
        callbacks?.onVolume(decibels)
    }
}

/** Video statistics for the last second, reported by the native decoder. */
data class VideoStats(
    val renderedFps: Float,
    val receivedFps: Float,
    val droppedTotal: Int,
    val avgDecodeMs: Float,
    val maxDecodeMs: Float,
    val receivedKbps: Int,
    val width: Int,
    val height: Int,
    val hevc: Boolean,
    /** Smooth mode: delay from the phone capturing a frame to the TV showing it; 0 when not paced. */
    val displayDelayMs: Float,
)
