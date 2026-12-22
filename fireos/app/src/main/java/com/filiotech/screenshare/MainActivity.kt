// SPDX-License-Identifier: GPL-3.0-or-later
package com.filiotech.screenshare

import android.app.Activity
import android.os.Bundle
import android.view.Gravity
import android.view.KeyEvent
import android.view.SurfaceHolder
import android.view.SurfaceView
import android.view.View
import android.view.WindowManager
import android.widget.FrameLayout
import android.widget.TextView

/**
 * The main screen: the start screen while waiting, and the mirrored picture
 * while mirroring, kept at its true shape (a portrait phone appears upright
 * with black bars either side).
 *
 * The SurfaceView is always in the layout, behind the start screen, so the
 * decoder can start on the very first frame the iPhone sends.
 */
class MainActivity : Activity(), ReceiverController.Listener, SurfaceHolder.Callback {

    private lateinit var controller: ReceiverController
    private lateinit var root: FrameLayout
    private lateinit var videoView: SurfaceView
    private lateinit var startScreen: StartScreen
    private lateinit var statsView: TextView

    private var videoWidth = 0
    private var videoHeight = 0
    private var statsVisible = false

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        setContentView(R.layout.activity_main)
        root = findViewById(R.id.root)
        videoView = findViewById(R.id.video)
        statsView = findViewById(R.id.stats)

        controller = ReceiverController(this)
        videoView.holder.addCallback(this)
        startScreen = StartScreen(this, ReceiverSettings(this), onRenamed = controller::restart)
        root.addOnLayoutChangeListener { _, _, _, _, _, _, _, _, _ -> fitVideo() }
    }

    override fun onStart() {
        super.onStart()
        controller.listener = this
        controller.start()
        render(controller.state)
    }

    override fun onStop() {
        // Amazon asks apps to release decoders and audio when not visible.
        controller.listener = null
        controller.stop()
        window.clearFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON)
        super.onStop()
    }

    override fun onDestroy() {
        controller.shutdown()
        super.onDestroy()
    }

    // ---- SurfaceHolder.Callback ----

    override fun surfaceCreated(holder: SurfaceHolder) = controller.setSurface(holder.surface)

    override fun surfaceChanged(holder: SurfaceHolder, format: Int, width: Int, height: Int) {}

    override fun surfaceDestroyed(holder: SurfaceHolder) = controller.setSurface(null)

    // ---- ReceiverController.Listener ----

    override fun onStateChanged(state: ReceiverController.State) = render(state)

    override fun onVideoSize(width: Int, height: Int) {
        videoWidth = width
        videoHeight = height
        fitVideo()
    }

    override fun onVideoStats(stats: VideoStats) {
        if (statsVisible) statsView.text = Diagnostics.formatStats(stats)
    }

    // ---- Remote control ----

    override fun onKeyDown(keyCode: Int, event: KeyEvent): Boolean {
        val mirroring = controller.state.phase == ReceiverController.Phase.MIRRORING
        when (keyCode) {
            KeyEvent.KEYCODE_MENU -> if (mirroring) {
                statsVisible = !statsVisible
                statsView.visibility = if (statsVisible) View.VISIBLE else View.GONE
                if (statsVisible) statsView.setText(R.string.stats_waiting)
                return true
            }
            KeyEvent.KEYCODE_BACK -> {
                if (mirroring) {
                    controller.disconnect()
                    return true
                }
                if (startScreen.back()) return true
            }
        }
        return super.onKeyDown(keyCode, event)
    }

    // ---- Rendering ----

    private fun render(state: ReceiverController.State) {
        val failed = state.phase == ReceiverController.Phase.ERROR
        startScreen.update(
            name = state.receiverName.ifEmpty { ReceiverSettings(this).receiverName },
            status = when (state.phase) {
                ReceiverController.Phase.STOPPED, ReceiverController.Phase.STARTING -> getString(R.string.status_starting)
                ReceiverController.Phase.READY -> getString(R.string.status_ready)
                ReceiverController.Phase.CONNECTED -> state.clientName
                    ?.let { getString(R.string.status_connected, it) }
                    ?: getString(R.string.status_connecting)
                ReceiverController.Phase.MIRRORING -> getString(R.string.status_mirroring)
                ReceiverController.Phase.ERROR -> getString(R.string.status_error)
            },
            ready = state.phase == ReceiverController.Phase.READY,
            error = if (failed) errorText(state) else null,
        )

        val mirroring = state.phase == ReceiverController.Phase.MIRRORING
        val wasHidden = startScreen.view.visibility != View.VISIBLE
        startScreen.view.visibility = if (mirroring) View.GONE else View.VISIBLE
        if (!mirroring) {
            statsVisible = false
            statsView.visibility = View.GONE
            if (wasHidden) startScreen.focus()
        }
        if (mirroring) {
            window.addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON)
        } else {
            window.clearFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON)
        }

    }

    private fun errorText(state: ReceiverController.State): String {
        val res = state.errorRes ?: R.string.error_init
        return if (res == R.string.error_advertise) getString(res, state.errorCode) else getString(res)
    }

    /** Letterboxes the picture to the stream's aspect ratio. */
    private fun fitVideo() {
        val parentWidth = root.width
        val parentHeight = root.height
        if (parentWidth == 0 || parentHeight == 0) return
        val params = videoView.layoutParams as FrameLayout.LayoutParams
        if (videoWidth <= 0 || videoHeight <= 0) {
            if (params.width != FrameLayout.LayoutParams.MATCH_PARENT) {
                params.width = FrameLayout.LayoutParams.MATCH_PARENT
                params.height = FrameLayout.LayoutParams.MATCH_PARENT
                videoView.layoutParams = params
            }
            return
        }
        val scale = minOf(parentWidth.toFloat() / videoWidth, parentHeight.toFloat() / videoHeight)
        val width = (videoWidth * scale).toInt()
        val height = (videoHeight * scale).toInt()
        if (params.width != width || params.height != height) {
            params.width = width
            params.height = height
            params.gravity = Gravity.CENTER
            videoView.layoutParams = params
        }
    }
}
