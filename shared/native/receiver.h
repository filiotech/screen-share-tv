// SPDX-License-Identifier: GPL-3.0-or-later
//
// Owns the UxPlay server (raop) and its DNS-SD state, implements the UxPlay
// callbacks, and routes video to VideoDecoder and everything else to the
// app through ReceiverListener.

#ifndef RECEIVER_H
#define RECEIVER_H

#include <android/native_window.h>

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "video_decoder.h"

struct raop_s;
struct dnssd_s;

struct ReceiverConfig {
    std::string name;            // shown in the iPhone's Screen Mirroring list
    std::vector<char> hwAddr;    // 6 bytes, a stable locally administered address
    std::string deviceId;        // the same address as "aa:bb:cc:dd:ee:ff"
    std::string keyFile;         // PEM file for the persistent Ed25519 identity
    int width = 1920;
    int height = 1080;
    int refreshRate = 60;
    int maxFps = 60;
    bool h265 = true;
    bool requirePin = false;
    bool verboseLogging = false;
    bool lowLatency = false;     // decoder outputs frames at once; less smooth video
};

// Implemented by the JNI bridge. Methods are called on UxPlay's threads.
class ReceiverListener {
public:
    virtual ~ReceiverListener() = default;
    virtual int registerService(int service, const char *instanceName, const char *serviceType,
                                unsigned short port, const unsigned char *txt, int txtLength) = 0;
    virtual void unregisterService(int service) = 0;
    virtual void onConnectionCount(int count) = 0;
    virtual void onClient(const char *name, const char *model, const char *deviceId) = 0;
    virtual void onMirroring(bool active) = 0;
    virtual void onVideoSize(int width, int height) = 0;
    virtual void onVideoStats(const VideoStats &stats) = 0;
    virtual void onPin(const char *pin) = 0;
    virtual void onAudioFormat(int compressionType, int samplesPerFrame) = 0;
    virtual void onAudioFrame(const unsigned char *data, int length) = 0;
    virtual void onAudioFlush() = 0;
    virtual void onVolume(float decibels) = 0;
    virtual bool isClientRegistered(const char *publicKey) = 0;
    virtual void registerClient(const char *deviceId, const char *publicKey, const char *name) = 0;
    virtual void onLog(int level, const char *message) = 0;
};

class Receiver {
public:
    explicit Receiver(ReceiverListener *listener);
    ~Receiver();
    Receiver(const Receiver &) = delete;
    Receiver &operator=(const Receiver &) = delete;

    // Returns 0 on success or a negative error code (see kError* in receiver.cpp).
    int start(const ReceiverConfig &config);
    void stop();
    // Ends the current session and waits for the next phone. Safe on any thread.
    void disconnect();
    bool isRunning() const { return raop_ != nullptr; }
    unsigned short port() const { return port_; }

    // Takes ownership of one reference to window (null detaches).
    void setSurface(ANativeWindow *window);

    // UxPlay callback entry points (public so the C trampolines can reach them).
    void handleVideo(const uint8_t *data, int length, bool hevc, uint64_t senderTimeNs);
    void handleAudio(const unsigned char *data, int length, uint64_t senderTimeNs);
    void handleCodec(bool hevc, int shapeWidth, int shapeHeight, int frameWidth, int frameHeight);
    void handleConnectionOpened();
    void handleConnectionClosed();
    void handleFeedback();
    void handleConnectionReset(int reason);
    void handleVideoReset(int resetType);
    void handleMirrorRunning(bool running);
    void handleAudioFormat(int compressionType, int samplesPerFrame);
    void handleVolume(float volume);
    double clientVolume() const { return volume_.load(); }
    void handleLog(int level, const char *message);

    ReceiverListener *listener() const { return listener_; }
    const ReceiverConfig &config() const { return config_; }

private:
    void controlLoop();
    void restartServer();
    void setMirroring(bool active);
    void requestReset();

    ReceiverListener *listener_;
    ReceiverConfig config_;
    raop_s *raop_ = nullptr;
    dnssd_s *dnssd_ = nullptr;
    unsigned short port_ = 0;
    VideoDecoder video_;

    std::thread controlThread_;
    std::mutex controlMutex_;
    std::condition_variable controlCondition_;
    bool stopping_ = false;
    bool resetRequested_ = false;

    std::atomic<int> openConnections_{0};
    std::atomic<bool> mirroring_{false};
    std::atomic<int64_t> lastFeedbackMs_{0};
    std::atomic<double> volume_{0.0};
    std::atomic<int64_t> audioAgeSumMs_{0};
    std::atomic<int> audioAgeCount_{0};
};

#endif
