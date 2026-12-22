// SPDX-License-Identifier: GPL-3.0-or-later
package com.filiotech.screenshare

import android.content.Context
import android.net.ConnectivityManager
import android.net.NetworkCapabilities
import java.util.Locale

/** Network, performance and version facts. */
object Diagnostics {

    /** True on Wi-Fi or Ethernet, the only connections a phone can reach. */
    fun hasLocalNetwork(context: Context): Boolean {
        val manager = context.getSystemService(ConnectivityManager::class.java)
        val capabilities = manager.getNetworkCapabilities(manager.activeNetwork) ?: return false
        return capabilities.hasTransport(NetworkCapabilities.TRANSPORT_WIFI) ||
            capabilities.hasTransport(NetworkCapabilities.TRANSPORT_ETHERNET)
    }

    fun formatStats(stats: VideoStats): String {
        val base = "%s %dx%d · shown %.0f fps · received %.0f fps · %d kbit/s · decode %.0f ms avg, %.0f ms max · dropped %d".format(
            Locale.UK,
            if (stats.hevc) "H.265" else "H.264",
            stats.width, stats.height,
            stats.renderedFps, stats.receivedFps, stats.receivedKbps,
            stats.avgDecodeMs, stats.maxDecodeMs, stats.droppedTotal,
        )
        return if (stats.displayDelayMs > 0) {
            "%s · phone to TV %.0f ms".format(Locale.UK, base, stats.displayDelayMs)
        } else {
            base
        }
    }

    fun appVersion(context: Context): String = try {
        context.packageManager.getPackageInfo(context.packageName, 0).versionName ?: "unknown"
    } catch (e: Exception) {
        "unknown"
    }
}
