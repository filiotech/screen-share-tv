// SPDX-License-Identifier: GPL-3.0-or-later

#include "video_decoder.h"

#include <media/NdkMediaFormat.h>

#include <algorithm>
#include <chrono>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <unistd.h>

#include "log_levels.h"
#include "video_stream_info.h"

using namespace streaminfo;

namespace {

constexpr int64_t kInputTimeoutUs = 50000;   // wait up to 50 ms for a free input buffer
constexpr int64_t kOutputTimeoutUs = 10000;  // poll the output every 10 ms
constexpr int32_t kMaxInputSize = 2 * 1024 * 1024;

// Jitter queue (smooth mode). Each frame waits until capture time + delay,
// where delay = worst lateness over the last kJitterWindowNs + a margin.
// Testing showed late bursts every 10 to 15 s; a 2 s memory let the delay
// shrink between them, so each burst caused a visible hitch. 30 s covers
// them with room to spare. A new stream starts with extra headroom, because
// with no history yet every new worst case would otherwise cause a hitch.
constexpr int64_t kJitterWindowNs = 30000000000LL;  // 30 s of history
constexpr int64_t kStartHeadroomNs = 100000000;     // first frame: its lateness + 100 ms
constexpr int64_t kJitterMarginNs = 5000000;        // 5 ms of slack
constexpr int64_t kJitterDecayNs = 500000;          // ease down by 0.5 ms per frame (about 15 ms/s)
constexpr int64_t kMaxJitterDelayNs = 350000000;    // beyond 350 ms late, feed frames at once
constexpr int64_t kClockToleranceNs = 200000000;    // frames "from the future" beyond this: clocks not synced
constexpr size_t kMaxPendingFrames = 30;            // backlog guard: never hold more than this

int64_t nowNs() {
    timespec ts{};
    clock_gettime(CLOCK_MONOTONIC, &ts);  // the clock releaseOutputBufferAtTime uses
    return static_cast<int64_t>(ts.tv_sec) * 1000000000LL + ts.tv_nsec;
}

int64_t realtimeNs() {
    timespec ts{};
    clock_gettime(CLOCK_REALTIME, &ts);   // the clock UxPlay maps sender timestamps to
    return static_cast<int64_t>(ts.tv_sec) * 1000000000LL + ts.tv_nsec;
}

int64_t nowUs() {
    return nowNs() / 1000;
}

AMediaFormat *createFormat(const char *mime, int width, int height, bool lowLatency, bool realtimePriority) {
    AMediaFormat *format = AMediaFormat_new();
    AMediaFormat_setString(format, AMEDIAFORMAT_KEY_MIME, mime);
    AMediaFormat_setInt32(format, AMEDIAFORMAT_KEY_WIDTH, width);
    AMediaFormat_setInt32(format, AMEDIAFORMAT_KEY_HEIGHT, height);
    AMediaFormat_setInt32(format, AMEDIAFORMAT_KEY_MAX_INPUT_SIZE, kMaxInputSize);
    if (realtimePriority) {
        AMediaFormat_setInt32(format, "priority", 0);  // KEY_PRIORITY (API 23): 0 = real time
    }
    if (lowLatency) {
        // Output each frame as soon as it is decoded. This cut the average
        // decode delay from about 85 to 55 ms at 30 fps on a Fire TV Stick
        // 4K Max, but exposes uneven Wi-Fi delivery as judder in video
        // playback, so it is an opt-in setting.
        // KEY_LOW_LATENCY (API 30); ignored where unsupported.
        AMediaFormat_setInt32(format, "low-latency", 1);
        // MediaTek decoders, used by every Fire TV stick, read their own key
        // instead. On Fire OS it maps to Amazon's low-latency decode mode.
        // Source: Moonlight's MediaCodecHelper (moonlight-stream/moonlight-android, GPL-3.0).
        AMediaFormat_setInt32(format, "vdec-lowlatency", 1);
    }
    return format;
}

}  // namespace

VideoDecoder::VideoDecoder() {
    feederThread_ = std::thread(&VideoDecoder::feederLoop, this);
}

VideoDecoder::~VideoDecoder() {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        feederStop_ = true;
    }
    feederWake_.notify_all();
    if (feederThread_.joinable()) {
        feederThread_.join();
    }
    std::lock_guard<std::mutex> lock(mutex_);
    clearPendingLocked();
    stopCodecLocked();
    if (window_) {
        ANativeWindow_release(window_);
        window_ = nullptr;
    }
}

void VideoDecoder::clearPendingLocked() {
    for (PendingFrame &frame : pending_) {
        if (spareBuffers_.size() < 8) spareBuffers_.push_back(std::move(frame.data));
    }
    pending_.clear();
    jitterDelayNs_ = 0;
    lateness_.clear();
}

// When should a frame that arrives now be handed to the decoder?
int64_t VideoDecoder::dueTimeLocked(int64_t monotonicNs, uint64_t senderTimeNs) {
    if (lowLatency_.load() || senderTimeNs == 0) {
        return monotonicNs;  // lower delay mode, or clocks not synchronised yet
    }
    const int64_t captureNs = static_cast<int64_t>(senderTimeNs) - (realtimeNs() - monotonicNs);
    const int64_t latenessNs = monotonicNs - captureNs;  // encode + network time
    if (latenessNs < -kClockToleranceNs || latenessNs > kMaxJitterDelayNs) {
        intervalLateFrames_.fetch_add(1);
        return monotonicNs;  // implausible or very late: do not hold it
    }
    if (lateness_.empty() && jitterDelayNs_ == 0) {
        // First frame of a stream: start high and ease down, rather than
        // start low and jump up (a hitch) at each new worst case.
        jitterDelayNs_ = std::min(std::max<int64_t>(latenessNs, 0) + kStartHeadroomNs, kMaxJitterDelayNs);
    }
    lateness_.emplace_back(monotonicNs, latenessNs);
    while (!lateness_.empty() && monotonicNs - lateness_.front().first > kJitterWindowNs) {
        lateness_.pop_front();
    }
    int64_t worst = 0;
    for (const auto &entry : lateness_) {
        worst = std::max(worst, entry.second);
    }
    const int64_t wanted = std::min(worst + kJitterMarginNs, kMaxJitterDelayNs);
    if (wanted - jitterDelayNs_ > 10000000) {
        intervalDelayJumps_.fetch_add(1);  // a jump over 10 ms shows as a short hitch
    }
    jitterDelayNs_ = wanted > jitterDelayNs_ ? wanted : std::max(wanted, jitterDelayNs_ - kJitterDecayNs);
    const int64_t due = captureNs + jitterDelayNs_;
    intervalHoldUs_.fetch_add(std::max<int64_t>(due - monotonicNs, 0) / 1000);
    intervalHeld_.fetch_add(1);
    currentDelayMs_.store(static_cast<int>(jitterDelayNs_ / 1000000));
    return due;
}

void VideoDecoder::feedLocked(PendingFrame &frame) {
    if (codec_) {
        int64_t ptsUs = nowUs();
        if (ptsUs <= lastPtsUs_) ptsUs = lastPtsUs_ + 1;  // unique, increasing: also the lookup key
        lastPtsUs_ = ptsUs;
        rememberSenderTime(ptsUs, frame.senderNs);
        if (!queueInputLocked(frame.data.data(), frame.data.size(), ptsUs, 0)) {
            droppedTotal_.fetch_add(1);
        }
    }
    if (spareBuffers_.size() < 8) spareBuffers_.push_back(std::move(frame.data));
}

void VideoDecoder::feederLoop() {
    std::unique_lock<std::mutex> lock(mutex_);
    while (!feederStop_) {
        if (pending_.empty()) {
            feederWake_.wait(lock);
            continue;
        }
        const int64_t now = nowNs();
        const int64_t due = pending_.front().dueNs;
        if (due > now && pending_.size() <= kMaxPendingFrames) {
            feederWake_.wait_for(lock, std::chrono::nanoseconds(due - now));
            continue;
        }
        PendingFrame frame = std::move(pending_.front());
        pending_.pop_front();
        feedLocked(frame);
    }
}

void VideoDecoder::setCallbacks(StatsCallback stats, SizeCallback size, LogCallback log) {
    std::lock_guard<std::mutex> lock(mutex_);
    statsCallback_ = std::move(stats);
    sizeCallback_ = std::move(size);
    logCallback_ = std::move(log);
}

void VideoDecoder::setSurface(ANativeWindow *window) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (window != nullptr && window == window_) {
        ANativeWindow_release(window);  // already hold a reference
        return;
    }
    if (codec_) {
        const bool switched = window != nullptr && AMediaCodec_setOutputSurface(codec_, window) == AMEDIA_OK;
        if (!switched) {
            stopCodecLocked();
        }
    }
    if (window_) {
        ANativeWindow_release(window_);
    }
    window_ = window;
}

void VideoDecoder::configure(bool hevc, int shapeWidth, int shapeHeight, int frameWidth, int frameHeight) {
    std::lock_guard<std::mutex> lock(mutex_);
    clearPendingLocked();
    if (codec_ && hevc != hevc_) {
        stopCodecLocked();
        parameterSets_.clear();
        decoderParameterSets_.clear();
    }
    hevc_ = hevc;
    if (frameWidth > 0 && frameHeight > 0) {
        width_ = frameWidth;  // hint for the decoder; the SPS has the final say
        height_ = frameHeight;
    }
    reorderSeen_ = false;  // a new stream: judge the sender afresh
    resetStatsLocked();
    resetShapeLocked();
    log(kLogInfo, "Stream announced: %s, picture %dx%d, frame %dx%d", hevc ? "H.265" : "H.264",
        shapeWidth, shapeHeight, frameWidth, frameHeight);
    reportShapeLocked(shapeWidth, shapeHeight, "the sender's announcement");
}

void VideoDecoder::resetShapeLocked() {
    reportedWidth_.store(0);
    reportedHeight_.store(0);
}

void VideoDecoder::reportShapeLocked(int width, int height, const char *source) {
    if (width <= 0 || height <= 0) {
        return;
    }
    if (width == reportedWidth_.load() && height == reportedHeight_.load()) {
        return;
    }
    reportedWidth_.store(width);
    reportedHeight_.store(height);
    log(kLogInfo, "Picture shape %dx%d, from %s", width, height, source);
    if (sizeCallback_) {
        sizeCallback_(width, height);
    }
}

void VideoDecoder::updateShapeFromParameterSetsLocked() {
    if (hevc_) {
        // H.265 SPS parsing is not implemented yet; keep the announced shape.
        log(kLogInfo, "H.265 stream: using the sender's announced picture shape");
        return;
    }
    const uint8_t *sets = parameterSets_.data();
    const size_t length = parameterSets_.size();
    size_t startCode = 0;
    size_t pos = findStartCode(sets, length, 0, &startCode);
    while (pos < length) {
        const size_t header = pos + startCode;
        size_t nextStartCode = 0;
        const size_t next = findStartCode(sets, length, header + 1, &nextStartCode);
        if (header < length && (sets[header] & 0x1F) == 7) {
            SpsInfo sps;
            if (!parseH264Sps(sets + header, next - header, &sps)) {
                log(kLogWarning, "Could not read the stream's SPS; keeping the current picture shape");
                return;
            }
            log(kLogInfo, "SPS: frame %dx%d, pixel aspect %d:%d%s", sps.width, sps.height,
                sps.sarWidth, sps.sarHeight, sps.hasSar ? "" : " (not declared)");
            char restriction[64];
            if (sps.bitstreamRestriction) {
                snprintf(restriction, sizeof(restriction), "reorder %d, dpb %d",
                         sps.maxNumReorderFrames, sps.maxDecFrameBuffering);
            } else {
                snprintf(restriction, sizeof(restriction), "no bitstream restriction");
            }
            log(kLogInfo, "SPS: profile %d level %d.%d, refs %d, POC type %d, VUI %s, %s, %s range, colour %d/%d/%d",
                sps.profile, sps.level / 10, sps.level % 10, sps.maxRefFrames, sps.pocType,
                !sps.vuiPresent ? "absent" : (sps.vuiParsed ? "read" : "partly read"), restriction,
                sps.fullRange ? "full" : "limited", sps.colourPrimaries, sps.transfer, sps.matrix);
            // Configure the next decoder with the real size (it only matters as a hint).
            width_ = sps.width;
            height_ = sps.height;
            const int displayWidth = static_cast<int>(
                static_cast<double>(sps.width) * sps.sarWidth / sps.sarHeight + 0.5);
            reportShapeLocked(displayWidth, sps.height, "the stream");
            return;
        }
        pos = next;
        startCode = nextStartCode;
    }
}

void VideoDecoder::buildDecoderParameterSetsLocked() {
    decoderParameterSets_ = parameterSets_;
    if (hevc_ || reorderSeen_) {
        return;  // H.265 rewriting is not implemented; reordering senders need the original
    }
    const uint8_t *sets = parameterSets_.data();
    const size_t length = parameterSets_.size();
    size_t startCode = 0;
    size_t pos = findStartCode(sets, length, 0, &startCode);
    while (pos < length) {
        const size_t header = pos + startCode;
        size_t nextStartCode = 0;
        const size_t next = findStartCode(sets, length, header + 1, &nextStartCode);
        if (header < length && (sets[header] & 0x1F) == 7) {
            std::vector<uint8_t> patched;
            if (!buildNoReorderSps(sets + header, next - header, &patched)) {
                log(kLogWarning, "Could not rewrite the SPS; the decoder gets the original");
                return;
            }
            std::vector<uint8_t> rebuilt(sets, sets + header);
            rebuilt.insert(rebuilt.end(), patched.begin(), patched.end());
            rebuilt.insert(rebuilt.end(), sets + next, sets + length);
            decoderParameterSets_.swap(rebuilt);
            log(kLogInfo, "Told the decoder that frames arrive in display order (no reordering)");
            return;
        }
        pos = next;
        startCode = nextStartCode;
    }
}

void VideoDecoder::rememberSenderTime(int64_t ptsUs, int64_t senderNs) {
    std::lock_guard<std::mutex> lock(timesMutex_);
    times_[timesNext_] = {ptsUs, senderNs};
    timesNext_ = (timesNext_ + 1) % kTimeSlots;
}

int64_t VideoDecoder::senderTimeFor(int64_t ptsUs) {
    std::lock_guard<std::mutex> lock(timesMutex_);
    for (size_t i = 0; i < kTimeSlots; ++i) {
        const TimeEntry &entry = times_[(timesNext_ + kTimeSlots - 1 - i) % kTimeSlots];
        if (entry.ptsUs == ptsUs) {
            return entry.senderNs;
        }
    }
    return 0;
}

void VideoDecoder::queueFrame(const uint8_t *data, size_t length, bool hevc, uint64_t senderTimeNs) {
    intervalReceived_.fetch_add(1);
    intervalBytes_.fetch_add(static_cast<int64_t>(length));

    std::lock_guard<std::mutex> lock(mutex_);
    if (!window_ || length == 0) {
        droppedTotal_.fetch_add(1);
        return;
    }

    const size_t prefix = parameterSetPrefixLength(data, length, hevc);
    if (prefix > 0) {
        const bool changed = hevc != hevc_ || parameterSets_.size() != prefix ||
                             std::memcmp(parameterSets_.data(), data, prefix) != 0;
        if (changed) {
            // Frames still queued belong to the previous stream; they cannot be decoded with the new SPS.
            clearPendingLocked();
            if (codec_) {
                // New SPS: the phone rotated, changed resolution or restarted the stream.
                log(kLogInfo, "Stream parameters changed, restarting the decoder");
                stopCodecLocked();
            }
            parameterSets_.assign(data, data + prefix);
            hevc_ = hevc;
            updateShapeFromParameterSetsLocked();
            buildDecoderParameterSetsLocked();
        }
    }

    if (!codec_) {
        if (parameterSets_.empty()) {
            // Nothing can be decoded before the first parameter sets arrive.
            droppedTotal_.fetch_add(1);
            return;
        }
        if (decoderParameterSets_.empty()) {
            decoderParameterSets_ = parameterSets_;
        }
        if (!startCodecLocked() ||
            !queueInputLocked(decoderParameterSets_.data(), decoderParameterSets_.size(), nowUs(),
                              AMEDIACODEC_BUFFER_FLAG_CODEC_CONFIG)) {
            stopCodecLocked();
            droppedTotal_.fetch_add(1);
            return;
        }
    }

    if (!hevc_ && framesScanned_ < kFramesToScan) {
        countFrameTypesLocked(data + prefix, length - prefix);
    }

    if (length > prefix) {
        PendingFrame frame;
        if (!spareBuffers_.empty()) {
            frame.data = std::move(spareBuffers_.back());
            spareBuffers_.pop_back();
        }
        frame.data.assign(data + prefix, data + length);
        frame.senderNs = static_cast<int64_t>(senderTimeNs);
        frame.dueNs = dueTimeLocked(nowNs(), senderTimeNs);
        pending_.push_back(std::move(frame));
        feederWake_.notify_one();
    }
}

void VideoDecoder::countFrameTypesLocked(const uint8_t *data, size_t length) {
    size_t startCode = 0;
    size_t pos = findStartCode(data, length, 0, &startCode);
    while (pos < length) {
        const size_t header = pos + startCode;
        size_t nextStartCode = 0;
        const size_t next = findStartCode(data, length, header + 1, &nextStartCode);
        if (header < length) {
            const int type = h264SliceType(data + header, next - header);
            if (type >= 0) {
                if (type == 0 || type == 3) ++frameTypeCounts_[1];       // P (or SP)
                else if (type == 1) ++frameTypeCounts_[2];               // B
                else ++frameTypeCounts_[0];                              // I (or SI)
                if (type == 1 && !reorderSeen_) {
                    reorderSeen_ = true;
                    log(kLogWarning, "Sender reorders frames: the original stream settings will be "
                                     "used from the next stream change");
                }
                if (++framesScanned_ == kFramesToScan) reportFrameTypesLocked();
                return;  // one picture per access unit
            }
        }
        pos = next;
        startCode = nextStartCode;
    }
}

void VideoDecoder::reportFrameTypesLocked() {
    if (framesScanned_ == 0) {
        return;
    }
    log(kLogInfo, "Frame types in the first %d frames: I %d, P %d, B %d%s", framesScanned_,
        frameTypeCounts_[0], frameTypeCounts_[1], frameTypeCounts_[2],
        frameTypeCounts_[2] == 0 ? " (no reordering seen)" : " (sender reorders frames)");
}

void VideoDecoder::stopStream() {
    std::lock_guard<std::mutex> lock(mutex_);
    clearPendingLocked();
    stopCodecLocked();
    parameterSets_.clear();
    decoderParameterSets_.clear();
    resetStatsLocked();
    resetShapeLocked();
}

bool VideoDecoder::startCodecLocked() {
    const char *mime = hevc_ ? "video/hevc" : "video/avc";
    // First attempt with the chosen options; if a decoder rejects them, retry plain.
    for (int attempt = 0; attempt < 2; ++attempt) {
        const bool lowLatency = attempt == 0 && lowLatency_;
        const bool realtimePriority = attempt == 0;
        AMediaCodec *codec = AMediaCodec_createDecoderByType(mime);
        if (!codec) {
            log(kLogError, "This device has no decoder for %s", mime);
            return false;
        }
        AMediaFormat *format = createFormat(mime, width_, height_, lowLatency, realtimePriority);
        media_status_t status = AMediaCodec_configure(codec, format, window_, nullptr, 0);
        AMediaFormat_delete(format);
        if (status == AMEDIA_OK) {
            status = AMediaCodec_start(codec);
        }
        if (status != AMEDIA_OK) {
            log(kLogWarning, "Decoder %s failed to start (status %d, lower delay %s)",
                mime, static_cast<int>(status), lowLatency ? "on" : "off");
            AMediaCodec_delete(codec);
            continue;
        }
        codec_ = codec;
        outputRunning_.store(true);
        outputThread_ = std::thread(&VideoDecoder::outputLoop, this, codec);
        log(kLogInfo, "Decoder %s started at %dx%d, lower delay %s",
            mime, width_, height_, lowLatency ? "on" : "off");
        return true;
    }
    return false;
}

void VideoDecoder::stopCodecLocked() {
    if (!codec_) {
        return;
    }
    outputRunning_.store(false);
    if (outputThread_.joinable()) {
        outputThread_.join();
    }
    AMediaCodec_stop(codec_);
    AMediaCodec_delete(codec_);
    codec_ = nullptr;
    outputWidth_.store(0);
    outputHeight_.store(0);
}

bool VideoDecoder::queueInputLocked(const uint8_t *data, size_t length, int64_t ptsUs, uint32_t flags) {
    const ssize_t index = AMediaCodec_dequeueInputBuffer(codec_, kInputTimeoutUs);
    if (index < 0) {
        return false;  // decoder is backed up
    }
    size_t capacity = 0;
    uint8_t *buffer = AMediaCodec_getInputBuffer(codec_, static_cast<size_t>(index), &capacity);
    if (!buffer || capacity < length) {
        log(kLogWarning, "Frame of %zu bytes does not fit the decoder input (%zu bytes)", length, capacity);
        AMediaCodec_queueInputBuffer(codec_, static_cast<size_t>(index), 0, 0, ptsUs, 0);
        return false;
    }
    std::memcpy(buffer, data, length);
    return AMediaCodec_queueInputBuffer(codec_, static_cast<size_t>(index), 0, length,
                                        static_cast<uint64_t>(ptsUs), flags) == AMEDIA_OK;
}

void VideoDecoder::outputLoop(AMediaCodec *codec) {
    const bool hevc = hevc_;
    int64_t intervalStart = nowUs();
    int rendered = 0;
    double decodeSumMs = 0;
    float decodeMaxMs = 0;
    double delaySumMs = 0;
    int delayCount = 0;
    int statsIntervals = 0;

    while (outputRunning_.load()) {
        AMediaCodecBufferInfo info{};
        const ssize_t index = AMediaCodec_dequeueOutputBuffer(codec, &info, kOutputTimeoutUs);
        if (index >= 0) {
            // Show at once: any pacing already happened in the jitter queue,
            // and holding decoded frames would starve the decoder of buffers.
            AMediaCodec_releaseOutputBuffer(codec, static_cast<size_t>(index), true);
            const int64_t senderNs = senderTimeFor(info.presentationTimeUs);
            if (senderNs > 0) {
                const int64_t ageNs = realtimeNs() - senderNs;  // phone capture to decoded output
                if (ageNs > -kClockToleranceNs && ageNs < 2000000000) {
                    delaySumMs += static_cast<double>(ageNs) / 1e6;
                    ++delayCount;
                }
            }
            const float decodeMs = static_cast<float>(nowUs() - info.presentationTimeUs) / 1000.0f;
            decodeSumMs += decodeMs;
            if (decodeMs > decodeMaxMs) {
                decodeMaxMs = decodeMs;
            }
            ++rendered;
        } else if (index == AMEDIACODEC_INFO_OUTPUT_FORMAT_CHANGED) {
            AMediaFormat *format = AMediaCodec_getOutputFormat(codec);
            int32_t width = 0, height = 0, left = 0, top = 0, right = 0, bottom = 0;
            AMediaFormat_getInt32(format, AMEDIAFORMAT_KEY_WIDTH, &width);
            AMediaFormat_getInt32(format, AMEDIAFORMAT_KEY_HEIGHT, &height);
            if (AMediaFormat_getInt32(format, "crop-left", &left) &&
                AMediaFormat_getInt32(format, "crop-top", &top) &&
                AMediaFormat_getInt32(format, "crop-right", &right) &&
                AMediaFormat_getInt32(format, "crop-bottom", &bottom)) {
                width = right - left + 1;
                height = bottom - top + 1;
            }
            log(kLogInfo, "Decoder output %dx%d: %s", width, height, AMediaFormat_toString(format));
            AMediaFormat_delete(format);
            outputWidth_.store(width);
            outputHeight_.store(height);
            // The decoded frame size ignores the pixel aspect ratio, so it is
            // only a last resort when nothing better has been reported.
            if (reportedWidth_.load() == 0 && sizeCallback_ && width > 0 && height > 0) {
                reportedWidth_.store(width);
                reportedHeight_.store(height);
                sizeCallback_(width, height);
            }
        } else if (index != AMEDIACODEC_INFO_TRY_AGAIN_LATER &&
                   index != AMEDIACODEC_INFO_OUTPUT_BUFFERS_CHANGED) {
            log(kLogWarning, "Decoder output error %zd", index);
            usleep(10000);
        }

        const int64_t now = nowUs();
        if (now - intervalStart >= 1000000) {
            const double seconds = static_cast<double>(now - intervalStart) / 1e6;
            VideoStats stats;
            stats.renderedFps = static_cast<float>(rendered / seconds);
            stats.receivedFps = static_cast<float>(intervalReceived_.exchange(0) / seconds);
            stats.receivedKbps = static_cast<int>(static_cast<double>(intervalBytes_.exchange(0)) * 8.0 / 1000.0 / seconds);
            stats.droppedTotal = droppedTotal_.load();
            stats.avgDecodeMs = rendered > 0 ? static_cast<float>(decodeSumMs / rendered) : 0.0f;
            stats.maxDecodeMs = decodeMaxMs;
            stats.width = outputWidth_.load();
            stats.height = outputHeight_.load();
            stats.hevc = hevc;
            stats.displayDelayMs = delayCount > 0 ? static_cast<float>(delaySumMs / delayCount) : 0.0f;
            if (statsCallback_) {
                statsCallback_(stats);
            }
            intervalStart = now;
            rendered = 0;
            decodeSumMs = 0;
            decodeMaxMs = 0;
            delaySumMs = 0;
            delayCount = 0;

            if (++statsIntervals % 10 == 0 && !lowLatency_.load()) {
                const int held = intervalHeld_.exchange(0);
                const int64_t holdUs = intervalHoldUs_.exchange(0);
                log(kLogInfo, "Jitter queue: delay %d ms, frames held %lld ms on average, %d jumps over 10 ms, "
                              "%d frames too late to smooth (last 10 s)",
                    currentDelayMs_.load(), static_cast<long long>(held > 0 ? holdUs / held / 1000 : 0),
                    intervalDelayJumps_.exchange(0), intervalLateFrames_.exchange(0));
            }
        }
    }
}

void VideoDecoder::resetStatsLocked() {
    intervalReceived_.store(0);
    intervalBytes_.store(0);
    droppedTotal_.store(0);
    if (framesScanned_ > 0 && framesScanned_ < kFramesToScan) {
        reportFrameTypesLocked();  // stream ended early: report what was seen
    }
    framesScanned_ = 0;
    frameTypeCounts_[0] = frameTypeCounts_[1] = frameTypeCounts_[2] = 0;
}

void VideoDecoder::log(int level, const char *format, ...) {
    char message[512];
    va_list args;
    va_start(args, format);
    vsnprintf(message, sizeof(message), format, args);
    va_end(args);
    if (logCallback_) {
        logCallback_(level, message);
    }
}
