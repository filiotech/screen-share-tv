// SPDX-License-Identifier: GPL-3.0-or-later
//
// Hardware video decoding for the mirrored screen.
//
// Frames arrive from UxPlay as decrypted Annex-B H.264 or H.265 access units,
// with the parameter sets (SPS/PPS, plus VPS for H.265) in front of the frame
// that follows a codec change.
//
// Pipeline:
//   UxPlay thread -> [jitter queue of compressed frames] -> feeder thread
//                 -> AMediaCodec -> output thread -> display at once
//
// In the default (smooth) mode each compressed frame waits in the jitter queue
// until "phone capture time + a steady delay", so uneven Wi-Fi delivery does
// not reach the screen. The delay follows the latest frames' worst lateness
// over a short window. Pacing happens before the decoder on purpose: holding
// decoded frames instead starves the decoder of output buffers and makes the
// delay grow (seen in testing on a Fire TV Stick 4K Max). In lower delay mode
// frames go to the decoder as soon as they arrive.

#ifndef VIDEO_DECODER_H
#define VIDEO_DECODER_H

#include <android/native_window.h>
#include <media/NdkMediaCodec.h>

#include <atomic>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <mutex>
#include <thread>
#include <utility>
#include <vector>

struct VideoStats {
    float renderedFps = 0;     // frames released to the display per second
    float receivedFps = 0;     // frames received from the sender per second
    int droppedTotal = 0;      // frames dropped since the stream started
    float avgDecodeMs = 0;     // mean time from decoder input to output
    float maxDecodeMs = 0;     // worst time in the last interval
    int receivedKbps = 0;      // video bitrate received
    int width = 0;             // decoded picture size after cropping
    int height = 0;
    bool hevc = false;
    float displayDelayMs = 0;  // phone capture to decoded output (0 if clocks are not synced)
};

class VideoDecoder {
public:
    using StatsCallback = std::function<void(const VideoStats &)>;
    using SizeCallback = std::function<void(int width, int height)>;
    using LogCallback = std::function<void(int level, const char *message)>;

    VideoDecoder();
    ~VideoDecoder();
    VideoDecoder(const VideoDecoder &) = delete;
    VideoDecoder &operator=(const VideoDecoder &) = delete;

    void setCallbacks(StatsCallback stats, SizeCallback size, LogCallback log);

    // Takes ownership of one reference to window (may be null to detach).
    void setSurface(ANativeWindow *window);

    // Lower delay: no jitter queue, and the decoder's own low-latency mode.
    // Applies from the next stream.
    void setLowLatency(bool enabled) { lowLatency_ = enabled; }

    // Called when UxPlay reports a new stream: the picture's shape as the
    // sender announced it, and the encoded frame size.
    void configure(bool hevc, int shapeWidth, int shapeHeight, int frameWidth, int frameHeight);

    // Called on UxPlay's mirroring thread for every access unit. senderTimeNs
    // is the phone's capture time on this device's CLOCK_REALTIME (0 if the
    // clocks are not synchronised yet).
    void queueFrame(const uint8_t *data, size_t length, bool hevc, uint64_t senderTimeNs);

    // Stops decoding and forgets the parameter sets (end of stream).
    void stopStream();

private:
    struct PendingFrame {
        std::vector<uint8_t> data;
        int64_t senderNs = 0;
        int64_t dueNs = 0;  // monotonic time to hand it to the decoder
    };

    bool startCodecLocked();
    void stopCodecLocked();
    bool queueInputLocked(const uint8_t *data, size_t length, int64_t ptsUs, uint32_t flags);
    void feedLocked(PendingFrame &frame);
    void feederLoop();
    void clearPendingLocked();
    int64_t dueTimeLocked(int64_t nowNs, uint64_t senderTimeNs);
    void outputLoop(AMediaCodec *codec);
    void resetStatsLocked();
    void resetShapeLocked();
    void reportShapeLocked(int width, int height, const char *source);
    void updateShapeFromParameterSetsLocked();
    void countFrameTypesLocked(const uint8_t *data, size_t length);
    void reportFrameTypesLocked();
    void buildDecoderParameterSetsLocked();
    void rememberSenderTime(int64_t ptsUs, int64_t senderNs);
    int64_t senderTimeFor(int64_t ptsUs);
    void log(int level, const char *format, ...);

    std::mutex mutex_;
    ANativeWindow *window_ = nullptr;
    AMediaCodec *codec_ = nullptr;
    std::thread outputThread_;
    std::atomic<bool> outputRunning_{false};

    std::atomic<bool> lowLatency_{false};
    bool hevc_ = false;
    int width_ = 1920;
    int height_ = 1080;
    std::vector<uint8_t> parameterSets_;         // as sent (used to detect changes)
    std::vector<uint8_t> decoderParameterSets_;  // as given to the decoder (SPS may be rewritten)
    bool reorderSeen_ = false;                   // sender used B frames: do not rewrite the SPS
    int64_t lastPtsUs_ = 0;

    // Jitter queue (guarded by mutex_) and the thread that feeds the decoder.
    std::deque<PendingFrame> pending_;
    std::vector<std::vector<uint8_t>> spareBuffers_;
    std::condition_variable feederWake_;
    bool feederStop_ = false;
    std::thread feederThread_;
    int64_t jitterDelayNs_ = 0;                          // current queue delay target
    std::deque<std::pair<int64_t, int64_t>> lateness_;   // (arrival time, lateness) window

    // Jitter queue statistics, logged every 10 s by the output thread.
    std::atomic<int64_t> intervalHoldUs_{0};
    std::atomic<int> intervalHeld_{0};
    std::atomic<int> intervalDelayJumps_{0};
    std::atomic<int> intervalLateFrames_{0};
    std::atomic<int> currentDelayMs_{0};

    // Sender capture time per decoder input, looked up again at output.
    struct TimeEntry {
        int64_t ptsUs;
        int64_t senderNs;
    };
    static constexpr size_t kTimeSlots = 256;
    std::mutex timesMutex_;
    TimeEntry times_[kTimeSlots] = {};
    size_t timesNext_ = 0;

    // H.264 frame types in the first frames of a stream (I, P, B). Any B
    // frame means the sender reorders frames, which forces decoder buffering.
    static constexpr int kFramesToScan = 600;
    int framesScanned_ = 0;
    int frameTypeCounts_[3] = {0, 0, 0};

    // Shape of the picture as it should be displayed: first as the sender
    // announces it, then from each SPS (pixel aspect applied if declared).
    std::atomic<int> reportedWidth_{0};
    std::atomic<int> reportedHeight_{0};

    // Statistics, shared between threads.
    std::atomic<int> intervalReceived_{0};
    std::atomic<int64_t> intervalBytes_{0};
    std::atomic<int> droppedTotal_{0};
    std::atomic<int> outputWidth_{0};
    std::atomic<int> outputHeight_{0};

    StatsCallback statsCallback_;
    SizeCallback sizeCallback_;
    LogCallback logCallback_;
};

#endif
