// The audio player on Linux: PulseAudio's simple API (PipeWire serves it too).
// Same behavior as the Windows (WASAPI) and Android players: 0.25 s pre-buffer, about
// 250 ms queued in the server, software volume, and a reopen when the server goes away.
#include "audio.hpp"
#include "engine.hpp"
#include "util.hpp"
#include <pulse/error.h>
#include <pulse/simple.h>
#include <algorithm>
#include <chrono>
#include <vector>

extern "C" int __android_log_print(int, const char *, const char *, ...);
#define ALOG(...) __android_log_print(4, "Audio", __VA_ARGS__)

static const int PREBUFFER_VALUES = AudioPlayer::SAMPLE_RATE * 2 / 4;   // 0.25 s, as on Android
static void napMs(int ms) { std::this_thread::sleep_for(std::chrono::milliseconds(ms)); }

void AudioPlayer::start() {
    if (running_) return;
    running_ = true;
    underruns = 0;
    startedAtMs = 0;
    thread_ = std::thread([this] { loop(); });
}

void AudioPlayer::stop() {
    running_ = false;
    if (thread_.joinable()) thread_.join();
    playing = false;
}

void AudioPlayer::loop() {
    pa_simple *pa = nullptr;
    auto open = [&]() -> bool {
        if (pa) { pa_simple_free(pa); pa = nullptr; }
        pa_sample_spec ss{PA_SAMPLE_S16LE, (uint32_t)SAMPLE_RATE, 2};
        pa_buffer_attr ba;
        ba.maxlength = (uint32_t)-1;
        // ~250 ms queued in the sound server: room for a busy desktop (or a remote/virtual audio
        // path such as WSLg) to be late without a gap; radio needs no low latency.
        ba.tlength = (uint32_t)pa_usec_to_bytes(250000, &ss);
        ba.prebuf = (uint32_t)-1;
        ba.minreq = (uint32_t)pa_usec_to_bytes(20000, &ss);
        ba.fragsize = (uint32_t)-1;
        int err = 0;
        pa = pa_simple_new(nullptr, "OpenDial", PA_STREAM_PLAYBACK, nullptr, "Radio", &ss, nullptr, &ba, &err);
        if (!pa) { ALOG("PulseAudio open failed: %s", pa_strerror(err)); return false; }
        ALOG("PulseAudio open");
        return true;
    };

    bool ok = open();
    while (running_ && eng::audioBuffered() < PREBUFFER_VALUES) napMs(20);

    std::vector<int16_t> chunk(SAMPLE_RATE / 50 * 2);    // 20 ms
    bool started = false;
    while (running_) {
        if (!ok) { napMs(500); ok = open(); continue; }
        int n = eng::readAudio(chunk.data(), (int)chunk.size(), started ? 30 : 200);
        if (n <= 0) { underruns++; continue; }
        {
            std::lock_guard<std::mutex> l(tapMutex_);
            if (tap_) tap_(chunk.data(), n);
        }
        float v = paused ? 0.0f : volume.load();
        if (v < 0.999f) for (int i = 0; i < n; i++) chunk[i] = (int16_t)(chunk[i] * v);
        int err = 0;
        if (pa_simple_write(pa, chunk.data(), (size_t)n * 2, &err) < 0) {
            ALOG("PulseAudio write failed: %s", pa_strerror(err));
            ok = open();
            continue;
        }
        if (!started) {
            started = true;
            playing = true;
            startedAtMs = nowMs();
            ALOG("Audio playback started");
        }
    }
    if (pa) { pa_simple_drain(pa, nullptr); pa_simple_free(pa); }
}
