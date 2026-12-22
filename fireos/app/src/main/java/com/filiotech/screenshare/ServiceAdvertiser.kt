// SPDX-License-Identifier: GPL-3.0-or-later
package com.filiotech.screenshare

import android.content.Context
import android.net.nsd.NsdManager
import android.net.nsd.NsdServiceInfo
import java.util.concurrent.ConcurrentHashMap

/**
 * Publishes the receiver's `_airplay._tcp` and `_raop._tcp` services through
 * Android's system mDNS responder (NsdManager), using the TXT records built
 * by the native layer.
 */
class ServiceAdvertiser(context: Context, private val events: Events) {

    interface Events {
        fun onServiceRegistered(service: Int, name: String)
        fun onServiceFailed(service: Int, errorCode: Int)
        fun log(message: String)
    }

    private val nsd = context.applicationContext.getSystemService(Context.NSD_SERVICE) as NsdManager
    private val listeners = ConcurrentHashMap<Int, NsdManager.RegistrationListener>()

    fun register(service: Int, name: String, type: String, port: Int, txt: ByteArray): Boolean {
        unregister(service)
        val info = NsdServiceInfo().apply {
            serviceName = name
            serviceType = type
            setPort(port)
        }
        try {
            for ((key, value) in parseTxt(txt)) {
                info.setAttribute(key, value)
            }
        } catch (e: IllegalArgumentException) {
            events.log("TXT record rejected for $type: ${e.message}")
            return false
        }

        val listener = object : NsdManager.RegistrationListener {
            override fun onServiceRegistered(registered: NsdServiceInfo) {
                events.onServiceRegistered(service, registered.serviceName)
            }

            override fun onRegistrationFailed(failed: NsdServiceInfo, errorCode: Int) {
                listeners.remove(service, this)
                events.onServiceFailed(service, errorCode)
            }

            override fun onServiceUnregistered(unregistered: NsdServiceInfo) {}

            override fun onUnregistrationFailed(failed: NsdServiceInfo, errorCode: Int) {
                events.log("Unregistering $type failed with code $errorCode")
            }
        }
        return try {
            nsd.registerService(info, NsdManager.PROTOCOL_DNS_SD, listener)
            listeners[service] = listener
            true
        } catch (e: RuntimeException) {
            events.log("NsdManager refused $type: ${e.message}")
            false
        }
    }

    fun unregister(service: Int) {
        val listener = listeners.remove(service) ?: return
        try {
            nsd.unregisterService(listener)
        } catch (e: IllegalArgumentException) {
            // Already unregistered or never accepted.
        }
    }

    fun unregisterAll() {
        listeners.keys.toList().forEach(::unregister)
    }

    companion object {
        /** Splits DNS-SD TXT wire format into key/value pairs. */
        fun parseTxt(txt: ByteArray): List<Pair<String, String?>> {
            val entries = mutableListOf<Pair<String, String?>>()
            var offset = 0
            while (offset < txt.size) {
                val length = txt[offset].toInt() and 0xFF
                offset++
                if (length == 0 || offset + length > txt.size) {
                    offset += length
                    continue
                }
                val entry = String(txt, offset, length, Charsets.UTF_8)
                offset += length
                val separator = entry.indexOf('=')
                if (separator < 0) {
                    entries += entry to null
                } else {
                    entries += entry.substring(0, separator) to entry.substring(separator + 1)
                }
            }
            return entries
        }
    }
}
