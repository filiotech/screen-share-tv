// SPDX-License-Identifier: GPL-3.0-or-later
package com.filiotech.screenshare

import android.media.AudioAttributes
import android.media.AudioFormat
import android.media.AudioTimestamp
import android.media.AudioTrack
import android.media.MediaCodec
import android.media.MediaCodecInfo
import android.media.MediaFormat
import android.os.Build
import android.os.SystemClock
import java.nio.ByteBuffer
import kotlin.math.pow

/**
 * Decodes the sender's audio with the platform AAC decoder and plays it
 * through an AudioTrack behind a small jitter buffer.
 *
 * During screen mirroring iOS sends AAC-ELD (compression type 8). AAC-LC
 * (4) and raw PCM (1) are handled too. ALAC (2) is used only by audio-only
 * AirPlay and is not supported, because Android does not guarantee a decoder.
 *
 * Wi-Fi delivers audio packets in uneven bursts. Playing them the moment they
 * arrive starves the speaker between bursts, which sounds like crackling and
 * dropouts (first test: about 9 s of underruns per minute). [PcmSink] keeps
 * a short cushion instead. There is no timestamp based A/V sync yet.
 */
class AudioPipeline(private val log: (String) -> Unit) {

    private val lock = Any()
    private var codec: MediaCodec? = null
    private var sink: PcmSink? = null
    private var outputThread: Thread? = null
    private var compressionType = 0
    @Volatile private var running = false
    @Volatile private var volume = 1.0f

    /** Called on a native thread when the sender sets up its audio stream. */
    fun configure(compressionType: Int, samplesPerFrame: Int) {
        synchronized(lock) {
            release()
            this.compressionType = compressionType
            when (compressionType) {
                CT_AAC_ELD -> startAac(MediaCodecInfo.CodecProfileLevel.AACObjectELD, AAC_ELD_CONFIG)
                CT_AAC_LC -> startAac(MediaCodecInfo.CodecProfileLevel.AACObjectLC, AAC_LC_CONFIG)
                CT_PCM -> sink = createSink()
                else -> log("Audio format ${describe(compressionType)} is not supported, so audio will be silent")
            }
            if (sink != null) {
                log("Audio started: ${describe(compressionType)}, $samplesPerFrame samples per frame")
            }
        }
    }

    /** Called on a native thread for every audio frame. buffer is reused after this returns. */
    fun onFrame(buffer: ByteBuffer, length: Int) {
        synchronized(lock) {
            if (compressionType == CT_PCM) {
                sink?.write(buffer.duplicate().apply { position(0); limit(length) }, length)
                return
            }
            val decoder = codec ?: return
            try {
                val index = decoder.dequeueInputBuffer(INPUT_TIMEOUT_US)
                if (index < 0) return  // decoder full: drop this frame rather than block the network thread
                val input = decoder.getInputBuffer(index) ?: return
                input.clear()
                if (input.remaining() < length) {
                    decoder.queueInputBuffer(index, 0, 0, 0, 0)
                    return
                }
                input.put(buffer.duplicate().apply { position(0); limit(length) })
                decoder.queueInputBuffer(index, 0, length, SystemClock.elapsedRealtimeNanos() / 1000, 0)
            } catch (e: IllegalStateException) {
                log("Audio decoder error: ${e.message}")
            }
        }
    }

    fun flush() {
        synchronized(lock) { sink?.flush() }
    }

    /** AirPlay volume in dB: -30 (quietest) to 0 (full), -144 for mute. */
    fun setVolumeDb(decibels: Float) {
        volume = when {
            decibels <= -144f -> 0f
            decibels >= 0f -> 1f
            else -> 10f.pow(decibels.coerceAtLeast(-30f) / 20f)
        }
        synchronized(lock) { sink?.setVolume(volume) }
    }

    fun release() {
        synchronized(lock) {
            running = false
            outputThread?.let {
                it.interrupt()
                it.join(500)
            }
            outputThread = null
            codec?.let {
                try {
                    it.stop()
                } catch (_: IllegalStateException) {
                }
                it.release()
            }
            codec = null
            sink?.release()
            sink = null
            compressionType = 0
        }
    }

    private fun startAac(profile: Int, config: ByteArray) {
        val format = MediaFormat.createAudioFormat(MediaFormat.MIMETYPE_AUDIO_AAC, SAMPLE_RATE, CHANNELS).apply {
            setInteger(MediaFormat.KEY_AAC_PROFILE, profile)
            setInteger(MediaFormat.KEY_IS_ADTS, 0)
            setByteBuffer("csd-0", ByteBuffer.wrap(config))
        }
        val decoder = try {
            MediaCodec.createDecoderByType(MediaFormat.MIMETYPE_AUDIO_AAC)
        } catch (e: Exception) {
            log("No AAC decoder on this device: ${e.message}")
            return
        }
        try {
            decoder.configure(format, null, null, 0)
            decoder.start()
        } catch (e: Exception) {
            log("AAC decoder rejected ${describe(compressionType)}: ${e.message}")
            decoder.release()
            return
        }
        val output = createSink() ?: run {
            decoder.release()
            return
        }
        codec = decoder
        sink = output
        running = true
        outputThread = Thread({ drainLoop(decoder, output) }, "audio-output").apply {
            priority = Thread.MAX_PRIORITY
            start()
        }
    }

    private fun drainLoop(decoder: MediaCodec, output: PcmSink) {
        val info = MediaCodec.BufferInfo()
        while (running) {
            try {
                val index = decoder.dequeueOutputBuffer(info, OUTPUT_TIMEOUT_US)
                if (index >= 0) {
                    val pcm = decoder.getOutputBuffer(index)
                    if (pcm != null && info.size > 0) {
                        pcm.position(info.offset)
                        pcm.limit(info.offset + info.size)
                        output.write(pcm, info.size)
                    }
                    decoder.releaseOutputBuffer(index, false)
                } else if (index == MediaCodec.INFO_OUTPUT_FORMAT_CHANGED) {
                    log("Audio decoder output format: ${decoder.outputFormat}")
                }
            } catch (e: IllegalStateException) {
                if (running) log("Audio output stopped: ${e.message}")
                return
            }
        }
    }

    private fun createSink(): PcmSink? {
        val channelMask = AudioFormat.CHANNEL_OUT_STEREO
        val minimum = AudioTrack.getMinBufferSize(SAMPLE_RATE, channelMask, AudioFormat.ENCODING_PCM_16BIT)
        if (minimum <= 0) {
            log("AudioTrack does not support $SAMPLE_RATE Hz")
            return null
        }
        val capacity = maxOf(minimum * 2, SAMPLE_RATE * FRAME_BYTES * CAPACITY_MS / 1000)
        return try {
            val track = AudioTrack.Builder()
                .setAudioAttributes(
                    AudioAttributes.Builder()
                        .setUsage(AudioAttributes.USAGE_MEDIA)
                        .setContentType(AudioAttributes.CONTENT_TYPE_MOVIE)
                        .build(),
                )
                .setAudioFormat(
                    AudioFormat.Builder()
                        .setSampleRate(SAMPLE_RATE)
                        .setChannelMask(channelMask)
                        .setEncoding(AudioFormat.ENCODING_PCM_16BIT)
                        .build(),
                )
                .setBufferSizeInBytes(capacity)
                .setTransferMode(AudioTrack.MODE_STREAM)
                .apply {
                    // The low-latency path avoids Fire TV's deep buffer output, which adds
                    // hundreds of milliseconds and would put sound behind the picture.
                    if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.O) {
                        setPerformanceMode(AudioTrack.PERFORMANCE_MODE_LOW_LATENCY)
                    }
                }
                .build()
            track.setVolume(volume)
            PcmSink(track, log)
        } catch (e: Exception) {
            log("AudioTrack could not be created: ${e.message}")
            null
        }
    }

    /**
     * Writes PCM into an AudioTrack with a small jitter buffer:
     * - playback starts only once [PREROLL_MS] of sound has been queued;
     * - when Android reports an underrun (the speaker ran dry), playback
     *   pauses and queues [PREROLL_MS] again, so a late Wi-Fi burst causes one
     *   short gap instead of continuous crackling;
     * - writes block while the track's buffer ([CAPACITY_MS]) is full, which
     *   backs up the decoder so the newest packets are dropped at its input.
     *   That bounds the delay even if the phone's clock runs faster than the TV's.
     *
     * The speaker's reported playback position is deliberately not used: on
     * Fire TV's deep buffer output it lags by hundreds of milliseconds, and a
     * first version that relied on it discarded almost all sound.
     */
    private class PcmSink(private val track: AudioTrack, private val log: (String) -> Unit) {
        private val prerollFrames = SAMPLE_RATE.toLong() * PREROLL_MS / 1000
        private var queuedSincePause = 0L
        private var framesWritten = 0L
        private var playing = false
        private var underrunsSeen = 0
        private var refills = 0
        private var lastReportedUnderruns = 0
        private var lastReport = SystemClock.elapsedRealtime()

        @Volatile private var released = false

        /** Called on the decoder's output thread only. */
        fun write(pcm: ByteBuffer, size: Int) {
            try {
                synchronized(this) {
                    if (released) return
                    if (playing) {
                        val underruns = track.underrunCount
                        if (underruns > underrunsSeen) {
                            track.pause()
                            playing = false
                            queuedSincePause = 0
                            refills++
                        }
                        underrunsSeen = underruns
                    }
                }
                // Outside the lock: this blocks while the buffer is full, and
                // release() must be able to stop the track meanwhile.
                val written = track.write(pcm, size, AudioTrack.WRITE_BLOCKING)
                synchronized(this) {
                    if (released) return
                    if (written > 0) framesWritten += written / FRAME_BYTES
                    if (!playing && written > 0) {
                        queuedSincePause += written / FRAME_BYTES
                        if (queuedSincePause >= prerollFrames) {
                            track.play()
                            playing = true
                            underrunsSeen = track.underrunCount
                        }
                    }
                    report()
                }
            } catch (e: IllegalStateException) {
                if (!released) log("Audio playback error: ${e.message}")
            }
        }

        @Synchronized
        fun flush() {
            if (released) return
            try {
                track.pause()
                track.flush()
            } catch (e: IllegalStateException) {
                log("Audio flush failed: ${e.message}")
            }
            queuedSincePause = 0
            framesWritten = 0
            playing = false
        }

        @Synchronized
        fun setVolume(volume: Float) {
            if (!released) track.setVolume(volume)
        }

        fun release() {
            released = true
            try {
                track.stop()  // also wakes a write() blocked on a full buffer
            } catch (_: IllegalStateException) {
            }
            synchronized(this) { track.release() }
        }

        /**
         * Time from writing a sample to hearing it, from the platform's audio
         * timestamp (which, unlike the playback position, includes the output
         * path's own latency). Null if the device does not report one yet.
         */
        private fun outputDelayMs(): Long? {
            val timestamp = AudioTimestamp()
            if (!playing || !track.getTimestamp(timestamp)) return null
            val queuedFrames = framesWritten - timestamp.framePosition
            val sinceStampMs = (System.nanoTime() - timestamp.nanoTime) / 1_000_000
            return queuedFrames * 1000 / SAMPLE_RATE - sinceStampMs
        }

        private fun report() {
            val now = SystemClock.elapsedRealtime()
            if (now - lastReport < REPORT_INTERVAL_MS) return
            val underruns = track.underrunCount
            val delay = outputDelayMs()?.let { "$it ms" } ?: "unknown"
            log("Audio: underruns +${underruns - lastReportedUnderruns}, refills $refills, playing $playing, output delay $delay")
            lastReportedUnderruns = underruns
            refills = 0
            lastReport = now
        }
    }

    companion object {
        const val CT_PCM = 1
        const val CT_ALAC = 2
        const val CT_AAC_LC = 4
        const val CT_AAC_ELD = 8

        private const val SAMPLE_RATE = 44100
        private const val CHANNELS = 2
        private const val FRAME_BYTES = 4          // 16-bit stereo
        private const val PREROLL_MS = 80          // cushion queued before playback starts or resumes
        private const val CAPACITY_MS = 200        // AudioTrack buffer; also the upper bound on queued sound
        private const val REPORT_INTERVAL_MS = 10_000L
        private const val INPUT_TIMEOUT_US = 5_000L
        private const val OUTPUT_TIMEOUT_US = 10_000L

        // AudioSpecificConfig values, as used by UxPlay's audio renderer.
        private val AAC_ELD_CONFIG = byteArrayOf(0xF8.toByte(), 0xE8.toByte(), 0x50, 0x00)
        private val AAC_LC_CONFIG = byteArrayOf(0x12, 0x10)

        fun describe(compressionType: Int): String = when (compressionType) {
            CT_PCM -> "PCM"
            CT_ALAC -> "ALAC"
            CT_AAC_LC -> "AAC-LC"
            CT_AAC_ELD -> "AAC-ELD"
            else -> "type $compressionType"
        }
    }
}
