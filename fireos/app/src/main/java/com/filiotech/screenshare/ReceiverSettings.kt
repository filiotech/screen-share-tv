// SPDX-License-Identifier: GPL-3.0-or-later
package com.filiotech.screenshare

import android.content.Context
import java.io.File
import java.security.SecureRandom

/** The receiver's name and identity, stored in app-private SharedPreferences. */
class ReceiverSettings(private val context: Context) {

    private val prefs = context.getSharedPreferences("receiver", Context.MODE_PRIVATE)

    /**
     * The name iPhones and iPads show. Until the user types their own, it ends
     * in a number that stays the same and tells apart two TVs in one home. A
     * blank value goes back to that name.
     */
    var receiverName: String
        get() = prefs.getString(KEY_NAME, null)?.let(::cleanName)?.ifEmpty { null } ?: automaticName()
        set(value) {
            val name = cleanName(value)
            if (name.isEmpty()) {
                prefs.edit().remove(KEY_NAME).apply()
            } else {
                prefs.edit().putString(KEY_NAME, name).apply()
            }
        }

    /** Counts launches from 0, so each one can show the next background. */
    fun nextLaunch(): Int {
        val launch = prefs.getInt(KEY_LAUNCHES, 0)
        prefs.edit().putInt(KEY_LAUNCHES, (launch + 1) % 1_000_000).apply()
        return launch
    }

    /**
     * A random, locally administered hardware address, created once and kept.
     * It identifies the receiver to iPhones without exposing the real MAC address.
     */
    val hardwareAddress: ByteArray
        get() {
            prefs.getString(KEY_HW_ADDR, null)?.let { stored ->
                val bytes = stored.split(':').mapNotNull { it.toIntOrNull(16)?.toByte() }
                if (bytes.size == 6) return bytes.toByteArray()
            }
            val bytes = ByteArray(6).also { SecureRandom().nextBytes(it) }
            bytes[0] = ((bytes[0].toInt() and 0xFE) or 0x02).toByte()  // unicast, locally administered
            prefs.edit().putString(KEY_HW_ADDR, formatAddress(bytes)).apply()
            return bytes
        }

    val deviceId: String
        get() = formatAddress(hardwareAddress)

    /** PEM file holding the receiver's Ed25519 key, so iPhones see the same receiver after restarts. */
    val keyFile: File
        get() = File(context.filesDir, "receiver_identity.pem")

    private fun automaticName(): String {
        val address = hardwareAddress
        val number = 100 + ((address[4].toInt() and 0xFF) * 256 + (address[5].toInt() and 0xFF)) % 900
        return "${context.getString(R.string.app_name)} $number"
    }

    companion object {
        /** A network name holds 63 bytes, and 13 go on the address. */
        private const val MAX_NAME_BYTES = 48

        private const val KEY_NAME = "receiver_name"
        private const val KEY_LAUNCHES = "launches"
        private const val KEY_HW_ADDR = "hardware_address"

        /** Makes typed text safe to use as a network name. */
        fun cleanName(text: String): String {
            val words = text.split(Regex("[\\s\\p{Cntrl}.]+")).filter { it.isNotEmpty() }.joinToString(" ")
            val name = StringBuilder()
            var bytes = 0
            for (character in words.codePoints()) {
                val part = String(Character.toChars(character))
                bytes += part.toByteArray(Charsets.UTF_8).size
                if (bytes > MAX_NAME_BYTES) break
                name.append(part)
            }
            return name.toString().trim()
        }

        fun formatAddress(bytes: ByteArray): String =
            bytes.joinToString(":") { "%02x".format(it.toInt() and 0xFF) }
    }
}
