// SPDX-License-Identifier: GPL-3.0-or-later

#include "receiver.h"

#include <android/log.h>

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>

#include "raop.h"
#include "dnssd.h"
#include "logger.h"
#include "dnssd_android.h"
#include "log_levels.h"

namespace {

constexpr const char *kTag = "MirrorReceiver";

constexpr int kErrorAlreadyRunning = -1;
constexpr int kErrorDnssd = -2;
constexpr int kErrorRaopInit = -3;
constexpr int kErrorIdentity = -4;
constexpr int kErrorHttpd = -5;
constexpr int kErrorRegister = -6;

// AirPlay feature bit 42 ("ScreenMultiCodec") lets the sender choose H.265.
constexpr int kFeatureScreenMultiCodec = 42;

// iOS posts /feedback about every 2 seconds while a session is active. If
// they stop for this long during mirroring, the session is assumed dead and
// the server is reset so the phone can reconnect cleanly.
constexpr int64_t kFeedbackTimeoutMs = 15000;

int64_t nowMs() {
    timespec ts{};
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return static_cast<int64_t>(ts.tv_sec) * 1000LL + ts.tv_nsec / 1000000;
}

Receiver *self(void *cls) {
    return static_cast<Receiver *>(cls);
}

// ---- UxPlay callbacks. raop calls some of these without NULL checks, so all
// ---- of them are implemented, even where the app has nothing to do.

void cbAudioProcess(void *cls, raop_ntp_t *, audio_decode_struct *data) {
    if (data && data->data && data->data_len > 0) {
        self(cls)->handleAudio(reinterpret_cast<const unsigned char *>(data->data), data->data_len,
                               data->ntp_time_local);
    }
}

void cbVideoProcess(void *cls, raop_ntp_t *, video_decode_struct *data) {
    if (!data || !data->data || data->data_len <= 0) {
        return;
    }
    const auto *bytes = reinterpret_cast<const uint8_t *>(data->data);
    if (bytes[0] != 0) {
        return;  // UxPlay marks frames it could not parse by setting the first byte
    }
    // ntp_time_local: the phone's capture time, converted by UxPlay to this
    // device's CLOCK_REALTIME in nanoseconds (0 until the clocks are synchronised).
    self(cls)->handleVideo(bytes, data->data_len, data->is_h265, data->ntp_time_local);
}

void cbVideoPause(void *cls) {
    self(cls)->handleLog(kLogInfo, "Sender paused the video stream");
}

void cbVideoResume(void *cls) {
    self(cls)->handleLog(kLogInfo, "Sender resumed the video stream");
}

void cbConnFeedback(void *cls) {
    self(cls)->handleFeedback();
}

void cbConnReset(void *cls, int reason) {
    self(cls)->handleConnectionReset(reason);
}

void cbVideoReset(void *cls, reset_type_t resetType) {
    self(cls)->handleVideoReset(static_cast<int>(resetType));
}

int cbVideoSetCodecAndSize(void *cls, video_codec_t codec, unsigned short widthSource,
                           unsigned short heightSource, unsigned short xOffset, unsigned short yOffset,
                           unsigned short width, unsigned short height) {
    char geometry[160];
    snprintf(geometry, sizeof(geometry), "Sender geometry: source %ux%u, offset %u,%u, size %ux%u",
             widthSource, heightSource, xOffset, yOffset, width, height);
    self(cls)->handleLog(kLogInfo, geometry);
    if (codec != VIDEO_CODEC_H264 && codec != VIDEO_CODEC_H265) {
        self(cls)->handleLog(kLogError, "Sender offered an unsupported video codec");
        return -1;
    }
    const bool hevc = codec == VIDEO_CODEC_H265;
    if (hevc && !self(cls)->config().h265) {
        self(cls)->handleLog(kLogError, "Sender chose H.265, which is switched off in settings");
        return -1;
    }
    self(cls)->handleCodec(hevc, widthSource ? widthSource : width, heightSource ? heightSource : height,
                           width, height);
    return 0;
}

void cbConnInit(void *cls) {
    self(cls)->handleConnectionOpened();
}

void cbConnDestroy(void *cls) {
    self(cls)->handleConnectionClosed();
}

void cbAudioFlush(void *cls) {
    self(cls)->listener()->onAudioFlush();
}

void cbVideoFlush(void *) {}

double cbAudioSetClientVolume(void *cls) {
    return self(cls)->clientVolume();
}

void cbAudioSetVolume(void *cls, float volume) {
    self(cls)->handleVolume(volume);
}

void cbAudioSetMetadata(void *, const void *, int) {}
void cbAudioSetCoverart(void *, const void *, int) {}
void cbAudioStopCoverartRendering(void *) {}
void cbAudioRemoteControlId(void *, const char *, const char *) {}
void cbAudioSetProgress(void *, uint32_t *, uint32_t *, uint32_t *) {}

void cbAudioGetFormat(void *cls, unsigned char *ct, unsigned short *spf, bool *, bool *, uint64_t *) {
    self(cls)->handleAudioFormat(ct ? *ct : 0, spf ? *spf : 0);
}

void cbMirrorVideoRunning(void *cls, bool running) {
    self(cls)->handleMirrorRunning(running);
}

void cbReportClientRequest(void *cls, char *deviceId, char *model, char *name, bool *admit) {
    if (admit) {
        *admit = true;
    }
    self(cls)->listener()->onClient(name ? name : "", model ? model : "", deviceId ? deviceId : "");
}

void cbDisplayPin(void *cls, char *pin) {
    if (pin && self(cls)->config().requirePin) {
        self(cls)->listener()->onPin(pin);
    }
}

void cbRegisterClient(void *cls, const char *deviceId, const char *publicKey, const char *name) {
    if (publicKey) {
        self(cls)->listener()->registerClient(deviceId ? deviceId : "", publicKey, name ? name : "");
    }
}

bool cbCheckRegister(void *cls, const char *publicKey) {
    return publicKey && self(cls)->listener()->isClientRegistered(publicKey);
}

// HLS ("AirPlay video" from apps such as YouTube) is not offered by this
// receiver. These stubs only guard against a sender trying it anyway.
void cbOnVideoPlay(void *cls, const char *, const float) {
    self(cls)->handleLog(kLogWarning, "Sender asked for HLS video playback, which is not supported");
}
void cbOnVideoScrub(void *, const float) {}
void cbOnVideoRate(void *, const float) {}
void cbOnVideoStop(void *) {}
void cbOnVideoAcquirePlaybackInfo(void *, playback_info_t *) {}
float cbOnVideoPlaylistRemove(void *) { return 0.0f; }
void cbGetCustomProfile(void *, const char **customProfile) {
    if (customProfile) {
        *customProfile = nullptr;
    }
}

void cbLog(void *cls, int level, const char *message) {
    self(cls)->handleLog(level, message ? message : "");
}

int hookRegisterService(void *cls, int service, const char *instanceName, const char *serviceType,
                        unsigned short port, const unsigned char *txt, int txtLength) {
    return self(cls)->listener()->registerService(service, instanceName, serviceType, port, txt, txtLength);
}

void hookUnregisterService(void *cls, int service) {
    self(cls)->listener()->unregisterService(service);
}

}  // namespace

Receiver::Receiver(ReceiverListener *listener) : listener_(listener) {}

Receiver::~Receiver() {
    stop();
}

int Receiver::start(const ReceiverConfig &config) {
    if (raop_) {
        return kErrorAlreadyRunning;
    }
    config_ = config;

    static std::once_flag ntpInit;
    std::call_once(ntpInit, [] { ntp_global_init(); });  // required once per process

    video_.setLowLatency(config_.lowLatency);
    video_.setCallbacks(
        [this](const VideoStats &stats) { listener_->onVideoStats(stats); },
        [this](int width, int height) { listener_->onVideoSize(width, height); },
        [this](int level, const char *message) { handleLog(level, message); });

    int error = 0;
    dnssd_ = dnssd_init(config_.name.c_str(), static_cast<int>(config_.name.size()),
                        config_.hwAddr.data(), static_cast<int>(config_.hwAddr.size()),
                        config_.requirePin ? 1 : 0, &error);
    if (!dnssd_) {
        handleLog(kLogError, "DNS-SD set-up failed");
        return kErrorDnssd;
    }
    if (config_.h265) {
        dnssd_set_airplay_features(dnssd_, kFeatureScreenMultiCodec, 1);
    }

    raop_callbacks_t callbacks;
    std::memset(&callbacks, 0, sizeof(callbacks));
    callbacks.cls = this;
    callbacks.audio_process = cbAudioProcess;
    callbacks.video_process = cbVideoProcess;
    callbacks.video_pause = cbVideoPause;
    callbacks.video_resume = cbVideoResume;
    callbacks.conn_feedback = cbConnFeedback;
    callbacks.conn_reset = cbConnReset;
    callbacks.video_reset = cbVideoReset;
    callbacks.video_set_codec_and_size = cbVideoSetCodecAndSize;
    callbacks.conn_init = cbConnInit;
    callbacks.conn_destroy = cbConnDestroy;
    callbacks.audio_flush = cbAudioFlush;
    callbacks.video_flush = cbVideoFlush;
    callbacks.audio_set_client_volume = cbAudioSetClientVolume;
    callbacks.audio_set_volume = cbAudioSetVolume;
    callbacks.audio_set_metadata = cbAudioSetMetadata;
    callbacks.audio_set_coverart = cbAudioSetCoverart;
    callbacks.audio_stop_coverart_rendering = cbAudioStopCoverartRendering;
    callbacks.audio_remote_control_id = cbAudioRemoteControlId;
    callbacks.audio_set_progress = cbAudioSetProgress;
    callbacks.audio_get_format = cbAudioGetFormat;
    callbacks.mirror_video_running = cbMirrorVideoRunning;
    callbacks.report_client_request = cbReportClientRequest;
    callbacks.display_pin = cbDisplayPin;
    if (config_.requirePin) {
        callbacks.register_client = cbRegisterClient;
        callbacks.check_register = cbCheckRegister;
    }
    callbacks.on_video_play = cbOnVideoPlay;
    callbacks.on_video_scrub = cbOnVideoScrub;
    callbacks.on_video_rate = cbOnVideoRate;
    callbacks.on_video_stop = cbOnVideoStop;
    callbacks.on_video_acquire_playback_info = cbOnVideoAcquirePlaybackInfo;
    callbacks.on_video_playlist_remove = cbOnVideoPlaylistRemove;
    callbacks.get_custom_profile = cbGetCustomProfile;
    // passwd and export_dacp stay NULL: raop checks them before use.

    raop_ = raop_init(&callbacks);
    if (!raop_) {
        dnssd_destroy(dnssd_);
        dnssd_ = nullptr;
        handleLog(kLogError, "Receiver initialisation failed");
        return kErrorRaopInit;
    }
    raop_set_log_callback(raop_, cbLog, this);
    raop_set_log_level(raop_, config_.verboseLogging ? LOGGER_DEBUG : LOGGER_INFO);

    // nohold = 1: a new connection from a phone replaces a stale one, which
    // lets a phone reconnect straight away after a Wi-Fi drop.
    if (raop_init2(raop_, 1, config_.deviceId.c_str(), config_.keyFile.c_str()) != 0) {
        // Same clean-up as UxPlay's own front end after a failed raop_init2.
        free(raop_);
        raop_ = nullptr;
        dnssd_destroy(dnssd_);
        dnssd_ = nullptr;
        handleLog(kLogError, "Could not load or create the receiver identity key");
        return kErrorIdentity;
    }

    raop_set_plist(raop_, "width", config_.width);
    raop_set_plist(raop_, "height", config_.height);
    raop_set_plist(raop_, "refreshRate", config_.refreshRate);
    raop_set_plist(raop_, "maxFPS", config_.maxFps);
    raop_set_plist(raop_, "overscanned", 0);
    if (config_.verboseLogging) {
        raop_set_plist(raop_, "clientFPSdata", 1);
    }
    if (config_.requirePin) {
        raop_set_plist(raop_, "pin", 0);  // 0: raop_handler_pairpinstart picks a random 4-digit PIN
    }

    unsigned short tcpPorts[2] = {0, 0};     // 0: let the system choose
    unsigned short udpPorts[3] = {0, 0, 0};
    raop_set_tcp_ports(raop_, tcpPorts);
    raop_set_udp_ports(raop_, udpPorts);
    port_ = raop_get_port(raop_);
    if (raop_start_httpd(raop_, &port_) < 0) {
        handleLog(kLogError, "Could not open the network listener");
        stop();
        return kErrorHttpd;
    }
    raop_set_port(raop_, port_);
    raop_set_dnssd(raop_, dnssd_);  // also copies the public key into the TXT data

    dnssd_android_hooks_t hooks{};
    hooks.cls = this;
    hooks.register_service = hookRegisterService;
    hooks.unregister_service = hookUnregisterService;
    dnssd_android_set_hooks(&hooks);
    if (dnssd_register_raop(dnssd_, port_) != 0 || dnssd_register_airplay(dnssd_, port_) != 0) {
        handleLog(kLogError, "Could not advertise the receiver on the network");
        stop();
        return kErrorRegister;
    }

    {
        std::lock_guard<std::mutex> lock(controlMutex_);
        stopping_ = false;
        resetRequested_ = false;
    }
    controlThread_ = std::thread(&Receiver::controlLoop, this);

    char message[160];
    snprintf(message, sizeof(message), "Receiver \"%s\" listening on port %u", config_.name.c_str(), port_);
    handleLog(kLogNotice, message);
    return 0;
}

void Receiver::stop() {
    {
        std::lock_guard<std::mutex> lock(controlMutex_);
        stopping_ = true;
    }
    controlCondition_.notify_all();
    if (controlThread_.joinable()) {
        controlThread_.join();
    }

    if (dnssd_) {
        dnssd_unregister_raop(dnssd_);
        dnssd_unregister_airplay(dnssd_);
    }
    if (raop_) {
        raop_destroy(raop_);  // stops the listener and closes connections
        raop_ = nullptr;
    }
    if (dnssd_) {
        dnssd_destroy(dnssd_);
        dnssd_ = nullptr;
    }
    dnssd_android_set_hooks(nullptr);
    video_.stopStream();
    openConnections_.store(0);
    lastFeedbackMs_.store(0);
    setMirroring(false);
    port_ = 0;
}

void Receiver::disconnect() {
    handleLog(kLogNotice, "Session ended from the remote");
    requestReset();
}

void Receiver::setSurface(ANativeWindow *window) {
    video_.setSurface(window);
}

void Receiver::handleVideo(const uint8_t *data, int length, bool hevc, uint64_t senderTimeNs) {
    video_.queueFrame(data, static_cast<size_t>(length), hevc, senderTimeNs);
}

void Receiver::handleAudio(const unsigned char *data, int length, uint64_t senderTimeNs) {
    if (senderTimeNs > 0) {
        // How long after the phone captured this sound it reached the TV.
        timespec ts{};
        clock_gettime(CLOCK_REALTIME, &ts);
        const int64_t nowNs = static_cast<int64_t>(ts.tv_sec) * 1000000000LL + ts.tv_nsec;
        const int64_t ageMs = (nowNs - static_cast<int64_t>(senderTimeNs)) / 1000000;
        if (ageMs > -200 && ageMs < 5000) {
            audioAgeSumMs_.fetch_add(ageMs);
            audioAgeCount_.fetch_add(1);
        }
    }
    listener_->onAudioFrame(data, length);
}

void Receiver::handleCodec(bool hevc, int shapeWidth, int shapeHeight, int frameWidth, int frameHeight) {
    video_.configure(hevc, shapeWidth, shapeHeight, frameWidth, frameHeight);
    lastFeedbackMs_.store(0);  // the watchdog arms on the first keep-alive of this stream
    setMirroring(true);
}

void Receiver::handleConnectionOpened() {
    listener_->onConnectionCount(openConnections_.fetch_add(1) + 1);
}

void Receiver::handleConnectionClosed() {
    int remaining = openConnections_.fetch_sub(1) - 1;
    if (remaining < 0) {
        openConnections_.store(0);
        remaining = 0;
    }
    if (remaining == 0) {
        video_.stopStream();
        lastFeedbackMs_.store(0);
        setMirroring(false);
    }
    listener_->onConnectionCount(remaining);
}

void Receiver::handleFeedback() {
    lastFeedbackMs_.store(nowMs());
}

void Receiver::handleConnectionReset(int reason) {
    char message[96];
    snprintf(message, sizeof(message), "Connection reset requested by the library (reason %d)", reason);
    handleLog(kLogWarning, message);
    requestReset();
}

void Receiver::handleVideoReset(int resetType) {
    switch (static_cast<reset_type_t>(resetType)) {
        case RESET_TYPE_NOHOLD:
        case RESET_TYPE_RTP_SHUTDOWN:
        case RESET_TYPE_RTP_TO_HLS_TEARDOWN:
            video_.stopStream();
            lastFeedbackMs_.store(0);
            setMirroring(false);
            break;
        default:
            break;  // HLS related; HLS is not offered
    }
}

void Receiver::handleMirrorRunning(bool running) {
    if (!running) {
        video_.stopStream();
        lastFeedbackMs_.store(0);
    }
    setMirroring(running);
}

void Receiver::handleAudioFormat(int compressionType, int samplesPerFrame) {
    listener_->onAudioFormat(compressionType, samplesPerFrame);
}

void Receiver::handleVolume(float volume) {
    volume_.store(volume);
    listener_->onVolume(volume);
}

void Receiver::handleLog(int level, const char *message) {
    int priority = ANDROID_LOG_DEBUG;
    if (level <= kLogError) {
        priority = ANDROID_LOG_ERROR;
    } else if (level == kLogWarning) {
        priority = ANDROID_LOG_WARN;
    } else if (level <= kLogInfo) {
        priority = ANDROID_LOG_INFO;
    }
    __android_log_write(priority, kTag, message);
    if (level <= kLogInfo) {
        listener_->onLog(level, message);
    }
}

void Receiver::setMirroring(bool active) {
    if (mirroring_.exchange(active) != active) {
        listener_->onMirroring(active);
    }
}

void Receiver::requestReset() {
    {
        std::lock_guard<std::mutex> lock(controlMutex_);
        resetRequested_ = true;
    }
    controlCondition_.notify_all();
}

void Receiver::controlLoop() {
    std::unique_lock<std::mutex> lock(controlMutex_);
    int64_t lastAudioReportMs = nowMs();
    while (!stopping_) {
        controlCondition_.wait_for(lock, std::chrono::seconds(1),
                                   [this] { return stopping_ || resetRequested_; });
        if (stopping_) {
            break;
        }
        if (nowMs() - lastAudioReportMs >= 10000) {
            lastAudioReportMs = nowMs();
            const int count = audioAgeCount_.exchange(0);
            const int64_t sum = audioAgeSumMs_.exchange(0);
            if (count > 0) {
                char message[96];
                snprintf(message, sizeof(message), "Audio arrives %lld ms after the phone captured it (average)",
                         static_cast<long long>(sum / count));
                handleLog(kLogInfo, message);
            }
        }
        bool reset = resetRequested_;
        resetRequested_ = false;
        const int64_t lastFeedback = lastFeedbackMs_.load();
        if (!reset && mirroring_.load() && lastFeedback > 0 && nowMs() - lastFeedback > kFeedbackTimeoutMs) {
            handleLog(kLogWarning, "No keep-alive from the sender for 15 seconds, resetting the receiver");
            reset = true;
        }
        if (reset) {
            lock.unlock();
            restartServer();  // never from a UxPlay callback thread: it joins those threads
            lock.lock();
        }
    }
}

void Receiver::restartServer() {
    video_.stopStream();
    lastFeedbackMs_.store(0);
    setMirroring(false);
    listener_->onAudioFlush();

    raop_stop_httpd(raop_);
    raop_remove_known_connections(raop_);
    unsigned short port = port_;
    if (raop_start_httpd(raop_, &port) < 0) {
        // The old port may still be held by the closed session: take any free one.
        handleLog(kLogWarning, "Could not reopen the same network port, trying another");
        port = 0;
        if (raop_start_httpd(raop_, &port) < 0) {
            handleLog(kLogError, "Could not reopen the network listener after a reset");
            return;
        }
    }
    raop_set_port(raop_, port);
    if (port != port_) {
        port_ = port;
        dnssd_unregister_raop(dnssd_);
        dnssd_unregister_airplay(dnssd_);
        dnssd_register_raop(dnssd_, port_);
        dnssd_register_airplay(dnssd_, port_);
    }
    handleLog(kLogNotice, "Receiver reset and ready for a new connection");
}
