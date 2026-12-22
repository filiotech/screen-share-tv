// SPDX-License-Identifier: GPL-3.0-or-later
package com.filiotech.screenshare

import android.content.Context
import android.net.wifi.WifiManager
import android.os.Build
import android.os.Handler
import android.os.Looper
import android.util.Log
import android.view.Surface
import java.nio.ByteBuffer
import java.util.concurrent.ExecutorService
import java.util.concurrent.Executors

/**
 * Runs the receiver while the main screen is visible: starts and stops the
 * native server, advertises it, plays audio, holds the Wi-Fi locks, and turns
 * native events into a [State] for the UI. There is no background service:
 * the receiver exists only while the app is on screen.
 */
class ReceiverController(context: Context) : NativeBridge.Callbacks, ServiceAdvertiser.Events {

    enum class Phase { STOPPED, STARTING, READY, CONNECTED, MIRRORING, ERROR }

    data class State(
        val phase: Phase = Phase.STOPPED,
        val receiverName: String = "",
        val clientName: String? = null,
        val errorRes: Int? = null,
        val errorCode: Int = 0,
    )

    interface Listener {
        fun onStateChanged(state: State)
        fun onVideoSize(width: Int, height: Int)
        fun onVideoStats(stats: VideoStats)
    }

    private val app = context.applicationContext
    private val settings = ReceiverSettings(app)
    private val main = Handler(Looper.getMainLooper())
    private val worker: ExecutorService = Executors.newSingleThreadExecutor { Thread(it, "receiver-control") }
    private val advertiser = ServiceAdvertiser(app, this)
    private val audio = AudioPipeline(::log)

    @Volatile private var statsCount = 0
    private var multicastLock: WifiManager.MulticastLock? = null
    private var wifiLock: WifiManager.WifiLock? = null
    private var connections = 0

    /** Main thread only. */
    var listener: Listener? = null

    /** Main thread only. */
    var state = State()
        private set

    fun start() {
        if (state.phase != Phase.STOPPED && state.phase != Phase.ERROR) return
        val name = settings.receiverName
        if (NativeBridge.loadError != null) {
            log("Native library missing: ${NativeBridge.loadError}")
            update(State(Phase.ERROR, name, errorRes = R.string.error_native))
            return
        }
        if (!Diagnostics.hasLocalNetwork(app)) {
            log("No Wi-Fi or Ethernet connection")
            update(State(Phase.ERROR, name, errorRes = R.string.status_no_network))
            return
        }

        acquireLocks()
        connections = 0
        update(State(Phase.STARTING, name))
        NativeBridge.callbacks = this

        val hwAddr = settings.hardwareAddress
        val deviceId = settings.deviceId
        val keyFile = settings.keyFile.absolutePath
        worker.execute {
            val result = NativeBridge.nativeStart(name.toByteArray(Charsets.UTF_8), hwAddr, deviceId, keyFile)
            main.post {
                if (state.phase != Phase.STARTING) return@post  // stopped meanwhile
                if (result == 0) {
                    log("Receiver started on port ${NativeBridge.nativePort()}")
                    update(state.copy(phase = Phase.READY))
                } else {
                    log("Receiver failed to start (code $result)")
                    releaseLocks()
                    update(state.copy(phase = Phase.ERROR, errorRes = errorFor(result), errorCode = result))
                }
            }
        }
    }

    fun stop() {
        if (state.phase == Phase.STOPPED) return
        update(state.copy(phase = Phase.STOPPED, clientName = null))
        if (NativeBridge.loadError == null) {
            worker.execute {
                NativeBridge.nativeStop()
                advertiser.unregisterAll()
                audio.release()
            }
        }
        releaseLocks()
    }

    /** Starts again so that a new name takes effect. */
    fun restart() {
        stop()
        start()
    }

    /** Ends the current session; the receiver stays ready for the next phone. */
    fun disconnect() {
        if (NativeBridge.loadError == null) NativeBridge.nativeDisconnect()
    }

    /** Must run synchronously: the surface is gone once surfaceDestroyed returns. */
    fun setSurface(surface: Surface?) {
        if (NativeBridge.loadError == null) NativeBridge.nativeSetSurface(surface)
    }

    fun shutdown() {
        stop()
        worker.shutdown()
        if (NativeBridge.callbacks === this) NativeBridge.callbacks = null
    }

    // ---- Native call-backs (native threads) ----

    override fun registerService(service: Int, name: String, type: String, port: Int, txt: ByteArray): Boolean {
        log("Advertising $type as \"$name\" on port $port")
        return advertiser.register(service, name, type, port, txt)
    }

    override fun unregisterService(service: Int) {
        advertiser.unregister(service)
    }

    override fun onConnectionCount(count: Int) {
        if (count == 0) audio.release()
        main.post {
            connections = count
            when {
                state.phase == Phase.STOPPED || state.phase == Phase.ERROR -> Unit
                count == 0 -> update(state.copy(phase = Phase.READY, clientName = null))
                state.phase == Phase.READY -> update(state.copy(phase = Phase.CONNECTED))
            }
        }
    }

    override fun onClient(name: String, model: String, deviceId: String) {
        log("Connection request from \"$name\" ($model)")
        main.post {
            if (state.phase == Phase.STOPPED) return@post
            update(state.copy(clientName = name.ifBlank { null }))
        }
    }

    override fun onMirroring(active: Boolean) {
        log(if (active) "Mirroring started" else "Mirroring stopped")
        main.post {
            if (state.phase == Phase.STOPPED || state.phase == Phase.ERROR) return@post
            val phase = when {
                active -> Phase.MIRRORING
                connections > 0 -> Phase.CONNECTED
                else -> Phase.READY
            }
            update(state.copy(phase = phase))
        }
    }

    override fun onVideoSize(width: Int, height: Int) {
        main.post { listener?.onVideoSize(width, height) }
    }

    override fun onVideoStats(stats: VideoStats) {
        // Native stats arrive once a second; log every tenth so test sessions leave a record.
        if (++statsCount % STATS_LOG_INTERVAL == 0) log("Video: ${Diagnostics.formatStats(stats)}")
        main.post { listener?.onVideoStats(stats) }
    }

    override fun onAudioFormat(compressionType: Int, samplesPerFrame: Int) {
        audio.configure(compressionType, samplesPerFrame)
    }

    override fun onAudioFrame(buffer: ByteBuffer, length: Int) {
        audio.onFrame(buffer, length)
    }

    override fun onAudioFlush() {
        audio.flush()
    }

    override fun onVolume(decibels: Float) {
        audio.setVolumeDb(decibels)
    }

    // ---- ServiceAdvertiser events ----

    override fun onServiceRegistered(service: Int, name: String) {
        log("Announced on the network as \"$name\"")
    }

    override fun onServiceFailed(service: Int, errorCode: Int) {
        log("Network announcement failed (NsdManager code $errorCode)")
        main.post {
            if (state.phase == Phase.STOPPED) return@post
            update(state.copy(phase = Phase.ERROR, errorRes = R.string.error_advertise, errorCode = errorCode))
        }
    }

    override fun log(message: String) {
        Log.i(TAG, message)
    }

    // ---- Helpers ----

    private fun update(newState: State) {
        state = newState
        listener?.onStateChanged(newState)
    }

    private fun acquireLocks() {
        val wifi = app.getSystemService(Context.WIFI_SERVICE) as WifiManager
        // Lets mDNS queries through when the Wi-Fi driver filters multicast to save power.
        multicastLock = wifi.createMulticastLock("mirror-receiver").apply {
            setReferenceCounted(false)
            acquire()
        }
        // Keeps the Wi-Fi radio out of power saving, which adds latency spikes.
        val mode = if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.Q) {
            WifiManager.WIFI_MODE_FULL_LOW_LATENCY
        } else {
            @Suppress("DEPRECATION")
            WifiManager.WIFI_MODE_FULL_HIGH_PERF
        }
        wifiLock = wifi.createWifiLock(mode, "mirror-receiver").apply {
            setReferenceCounted(false)
            acquire()
        }
    }

    private fun releaseLocks() {
        multicastLock?.takeIf { it.isHeld }?.release()
        multicastLock = null
        wifiLock?.takeIf { it.isHeld }?.release()
        wifiLock = null
    }

    private fun errorFor(code: Int): Int = when (code) {
        -2 -> R.string.error_dnssd
        -3 -> R.string.error_init
        -4 -> R.string.error_identity
        -5 -> R.string.error_port
        -6 -> R.string.error_advertise
        else -> R.string.error_init
    }

    private companion object {
        const val TAG = "MirrorReceiver"
        const val STATS_LOG_INTERVAL = 10
    }
}
