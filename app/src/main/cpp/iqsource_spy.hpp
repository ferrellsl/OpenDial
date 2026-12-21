// iqsource_spy.hpp - a receiver shared by SpyServer (Airspy's network server), as an iq::Source.
//
// WHAT IT IS
// SpyServer is the server SDR# and SDR++ use to share an Airspy R2 / Mini, an Airspy HF+ (or HF+
// Discovery) or an RTL-SDR over the network. This file is the app's end of that conversation. To
// the radio it looks like the USB dongle and rtl_tcp: cu8 samples at 1,488,375 a second in the
// same 262,144-byte blocks. Two things differ from rtl_tcp, and this file hides both:
//   - SpyServer streams at the RECEIVER's rates only: its full rate halved 0, 1, 2 ... times
//     (an HF+ gives 768,000, 384,000 ...; an RTL-SDR whatever its server was set to, e.g.
//     2,400,000, 1,200,000 ...). nrsc5 accepts nothing but 1,488,375, so the samples go through
//     a resampler (class Resampler below). We ask for the smallest rate at or above 1,488,375 and
//     resample DOWN; a receiver whose fastest rate is lower (the HF+: 768 kHz) is resampled UP -
//     768 kHz is plenty for an HD signal (FM: 400 kHz wide, AM: 30 kHz); the rest of the slice
//     is then simply empty.
//   - Its samples are 16-bit (we ask for INT16), the radio's are 8-bit. A slow digital level
//     control (DigitalLevel) scales them by their average level (2.1 test 2; see there), like a
//     well set gain on a dongle. The receiver's own gain is still worth setting: an HF+ offers
//     gain indexes 0 ... 8 (its 48 dB attenuator in 6 dB steps), shown as 0 ... 48 dB, so manual
//     gain works on it (2.1 test 2; test 1 left it to the server, issue #2). Auto leaves the
//     gain to the server: see autoGainIsReceivers(). An Airspy
//     R2 / Mini's indexes are linearity steps, not dB: those are still left to the server.
//
// THE PROTOCOL (the parts we use; spyserver_protocol.h of SDR++, 2017 Youssef Touil)
//   - Every message both ways starts with a little-endian header. Client -> server: command
//     (u32), body size (u32), body. Server -> client: protocol id, message type (low 16 bits;
//     the high 16 are the digital gain in dB already applied to IQ samples), stream type,
//     sequence number, body size - five u32 - then the body.
//   - We send HELLO (protocol version + our name). The server answers DEVICE_INFO (which
//     receiver, its fastest rate, how many halvings, gain range ...) and CLIENT_SYNC (may we
//     control it - only the first client may - and the frequency limits).
//   - Then SET_SETTING commands (setting id, value): IQ only, INT16, the halving, the frequency,
//     the digital gain, the receiver gain; and STREAMING_ENABLED 1. IQ messages follow.
//
// THE BUFFERING is the rtl_tcp source's (iqsource_tcp.hpp, "HOW THE BYTES FLOW"): one reader
// thread reads all the time; the resampled cu8 bytes collect in buf_; stream() hands them out in
// BLOCK pieces; flush() / readBurst() drop what was tuned before.
//
// Plain C++17 + POSIX sockets (Windows: windows/compat/win_posix.h). Header only.
#pragma once

#include "iqsource.hpp"
#include "iqsource_tcp.hpp"
#include <algorithm>
#include <atomic>
#include <cmath>
#include <complex>
#include <cstdio>

#define IQ_SPY_LOGI(...) __android_log_print(ANDROID_LOG_INFO,  IQ_TCP_TAG, __VA_ARGS__)
#define IQ_SPY_LOGE(...) __android_log_print(ANDROID_LOG_ERROR, IQ_TCP_TAG, __VA_ARGS__)

namespace iq {

// ---- An arbitrary-ratio resampler for complex samples (windowed-sinc, polyphase) ----
// out[n] = sum_k in[k] * h(k - n*step), step = inRate / outRate. h is a Blackman-windowed sinc
// cut off at 45 % of the LOWER of the two rates, stored at PHASES points per input sample and
// looked up at the nearest one (1/1024 of a sample: the error is far below the 8-bit output).
// Each phase's taps are scaled to sum to 1, so a constant stays the same constant.
class Resampler {
public:
    static constexpr int PHASES = 1024;
    static constexpr double PI = 3.14159265358979323846;

    void setup(double inRate, double outRate) {
        step_ = inRate / outRate;
        const double down = std::max(1.0, step_);              // > 1 when resampling down
        taps_ = (int)std::ceil(32 * down);
        if (taps_ % 2) taps_++;
        const double fc = 0.45 / down;                         // cut-off, cycles per INPUT sample
        table_.assign((size_t)PHASES * taps_, 0.0f);
        for (int p = 0; p < PHASES; ++p) {
            const double frac = (double)p / PHASES;            // where the output falls between inputs
            double sum = 0;
            float *row = &table_[(size_t)p * taps_];
            for (int k = 0; k < taps_; ++k) {
                const double x = (k - (taps_ / 2 - 1)) - frac; // distance from the output, in inputs
                const double sinc = x == 0 ? 2 * fc : std::sin(2 * PI * fc * x) / (PI * x);
                const double w = (x + taps_ / 2.0) / taps_;    // 0..1 across the window
                const double win = 0.42 - 0.5 * std::cos(2 * PI * w) + 0.08 * std::cos(4 * PI * w);
                row[k] = (float)(sinc * win);
                sum += row[k];
            }
            for (int k = 0; k < taps_; ++k) row[k] = (float)(row[k] / sum);
        }
        hist_.assign((size_t)taps_, {0.0f, 0.0f});
        pos_ = 0;
    }
    double step() const { return step_; }

    // Appends the resampled `in` to `out`.
    void process(const std::complex<float> *in, size_t n, std::vector<std::complex<float>> &out) {
        hist_.insert(hist_.end(), in, in + n);
        if (hist_.size() < (size_t)taps_) return;
        // pos_ is the next output's place, in input samples counted from hist_[taps_/2 - 1].
        const size_t last = hist_.size() - (size_t)taps_;       // newest start index that has all its taps
        while (true) {
            const double i = std::floor(pos_);
            if (i > (double)last) break;
            const size_t base = (size_t)i;
            const int phase = std::min(PHASES - 1, (int)((pos_ - i) * PHASES + 0.5));
            const float *h = &table_[(size_t)phase * taps_];
            const std::complex<float> *x = &hist_[base];
            float re = 0, im = 0;
            for (int k = 0; k < taps_; ++k) { re += x[k].real() * h[k]; im += x[k].imag() * h[k]; }
            out.emplace_back(re, im);
            pos_ += step_;
        }
        const size_t used = (size_t)std::floor(pos_);           // inputs no output needs any more
        if (used > 0) {
            hist_.erase(hist_.begin(), hist_.begin() + (long)used);
            pos_ -= (double)used;
        }
    }

private:
    double step_ = 1, pos_ = 0;
    int taps_ = 32;
    std::vector<float> table_;
    std::vector<std::complex<float>> hist_;
};

// ---- 16-bit (or float) -> the radio's 8-bit cu8, at a slowly kept level ----
// Peaks are measured per chunk; the scale moves a tenth of the way toward "peak at TARGET" each
// chunk (about a second to settle), faster when the signal clips. A sudden jump would hurt
// nothing - nrsc5 equalizes, the FM demodulator ignores the level - but a steady level keeps the
// radio's signal readings steady.
class DigitalLevel {
public:
    // 2.1 test 2: the level follows the AVERAGE power (RMS), smoothly, and rare peaks clip.
    // Test 1 followed the PEAK and cut the level at once near clipping: on an HF+ (whose slice
    // holds the whole neighborhood), every impulse or strong neighbor keying up made the level
    // jump and then creep back, and each jump cost the HD equalizer a few frames: MER dipping
    // into the negatives every few seconds (issue #2). RMS at a quarter of the 8-bit range puts
    // Gaussian-like IQ four sigma from clipping.
    static constexpr float TARGET_RMS = 0.25f;
    static constexpr float DOWN = 0.05f, UP = 0.01f;   // per message (~10 ms): ~0.2 s down, ~1 s up

    void toCu8(const std::vector<std::complex<float>> &in, std::vector<uint8_t> &out) {
        double sum = 0;
        for (const auto &c : in) sum += (double)c.real() * c.real() + (double)c.imag() * c.imag();
        if (!in.empty() && sum > 0) {
            const float power = (float)(sum / (2.0 * in.size()));       // per component
            if (power_ <= 0) power_ = power;
            else power_ += (power > power_ ? DOWN : UP) * (power - power_);
        }
        const float scale = power_ > 0 ? TARGET_RMS / std::sqrt(power_) : 1.0f;
        const float s = scale * 127.5f;
        out.resize(in.size() * 2);
        for (size_t i = 0; i < in.size(); ++i) {
            out[2 * i] = clip(127.5f + in[i].real() * s);
            out[2 * i + 1] = clip(127.5f + in[i].imag() * s);
        }
    }
    void reset() { power_ = 0; }

private:
    static uint8_t clip(float v) { return (uint8_t)std::min(255.0f, std::max(0.0f, std::round(v))); }
    float power_ = 0;
};

class SpySource final : public Source {
public:
    static constexpr size_t BLOCK = TcpSource::BLOCK;
    static constexpr double TUNE_DROP_S = 0.4, BURST_SETTLE_S = 0.12, IDLE_KEEP_S = 1.0, STREAM_KEEP_S = 3.0;
    static constexpr int CONNECT_TIMEOUT_MS = 4000, HELLO_TIMEOUT_MS = 4000;
    static constexpr uint32_t PROTOCOL_VERSION = (2u << 24) | (0u << 16) | 1700u;
    static constexpr uint32_t MAX_BODY = 1u << 20;
    static constexpr uint32_t RADIO_RATE = 1488375;
    static constexpr int DEFAULT_PORT = 5555;                 // SpyServer's own default

    enum : uint32_t {   // the protocol's numbers (see the top)
        CMD_HELLO = 0, CMD_SET = 2,
        SET_STREAMING_MODE = 0, SET_STREAMING_ENABLED = 1, SET_GAIN = 2,
        SET_IQ_FORMAT = 100, SET_IQ_FREQUENCY = 101, SET_IQ_DECIMATION = 102, SET_IQ_DIGITAL_GAIN = 103,
        MODE_IQ_ONLY = 1,
        FORMAT_UINT8 = 1, FORMAT_INT16 = 2, FORMAT_INT24 = 3, FORMAT_FLOAT = 4,
        MSG_DEVICE_INFO = 0, MSG_CLIENT_SYNC = 1,
        MSG_UINT8_IQ = 100, MSG_INT16_IQ = 101, MSG_INT24_IQ = 102, MSG_FLOAT_IQ = 103,
        DEV_AIRSPY_ONE = 1, DEV_AIRSPY_HF = 2, DEV_RTLSDR = 3,
    };

    struct DeviceInfo {   // DEVICE_INFO's body, in order
        uint32_t type, serial, maxRate, maxBandwidth, decimationStages, gainStages, maxGainIndex,
                 minFreq, maxFreq, resolution, minDecimation, forcedFormat;
    };
    struct Sync {         // CLIENT_SYNC's body, in order (the first nine fields)
        uint32_t canControl, gain, deviceFreq, iqFreq, fftFreq, minIqFreq, maxIqFreq, minFftFreq, maxFftFreq;
    };

    // Connects to SpyServer at host:port. Returns nullptr if it could not (*report says why).
    static std::unique_ptr<SpySource> open(const std::string &host, int port, std::string *report) {
        const std::string where = host + ":" + std::to_string(port);
        IQ_SPY_LOGI("SpyServer: connecting to %s...", where.c_str());
        if (host.empty() || port <= 0 || port > 65535) { *report = "SpyServer: no server address set"; return nullptr; }
        addrinfo hints{}, *res = nullptr;
        hints.ai_family = AF_UNSPEC;
        hints.ai_socktype = SOCK_STREAM;
        const std::string portText = std::to_string(port);
        int g = getaddrinfo(host.c_str(), portText.c_str(), &hints, &res);
        if (g != 0 || res == nullptr) {
            *report = "SpyServer: can't find " + host + " (" + gai_strerror(g) + ")";
            IQ_SPY_LOGE("%s", report->c_str());
            return nullptr;
        }
        int fd = -1;
        std::string why = "no address";
        for (addrinfo *a = res; a != nullptr && fd < 0; a = a->ai_next) {
            int s = socket(a->ai_family, a->ai_socktype, a->ai_protocol);
            if (s < 0) { why = strerror(errno); continue; }
            if (TcpSource::connectWithTimeout(s, a->ai_addr, a->ai_addrlen, CONNECT_TIMEOUT_MS, &why)) fd = s;
            else ::close(s);
        }
        freeaddrinfo(res);
        if (fd < 0) {
            *report = "SpyServer: can't connect to " + where + " (" + why + ")";
            IQ_SPY_LOGE("%s", report->c_str());
            return nullptr;
        }
        int one = 1;
        setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
        int rcv = 1 << 20;
        setsockopt(fd, SOL_SOCKET, SO_RCVBUF, &rcv, sizeof(rcv));

        std::unique_ptr<SpySource> src(new SpySource(fd, where));
        if (!src->hello(report)) return nullptr;              // (deleting src closes the socket)
        src->reader_ = std::thread([s = src.get()] { s->readLoop(); });
        *report = src->describe();
        return src;
    }

    ~SpySource() override {
        stop_ = true;
        ::shutdown(fd_, SHUT_RDWR);
        cv_.notify_all();
        if (reader_.joinable()) reader_.join();
        ::close(fd_);
        IQ_SPY_LOGI("SpyServer: disconnected from %s", where_.c_str());
    }

    const char *kind() const override { return "SpyServer"; }
    std::string describe() const override {
        char rate[64];
        snprintf(rate, sizeof(rate), "%u", serverRate_);
        return "SpyServer: connected to " + where_ + "\n" +
               "Receiver: " + deviceName(info_.type) + " (serial " + hex(info_.serial) + ")\n" +
               "Samples: " + rate + " a second, 16-bit, resampled to 1,488,375\n" +
               "Gain: " + (steps_.empty() ? std::string("kept by the server; level set digitally") :
                                            std::to_string(steps_.size()) + " steps");
    }
    bool lost() const override { return lost_.load(); }

    int setSampleRate(uint32_t rate) override {
        std::lock_guard<std::mutex> lock(mutex_);
        if (rate != outRate_) {
            outRate_ = rate;
            resampler_.setup(serverRate_, rate);
        }
        return 0;
    }
    uint32_t sampleRate() override { return outRate_; }
    int setFrequency(uint32_t hz) override {
        freq_ = hz;
        return set(SET_IQ_FREQUENCY, hz);
    }
    uint32_t frequency() override { return freq_; }
    void flush() override {
        std::lock_guard<std::mutex> lock(mutex_);
        buf_.clear(); head_ = 0;
        drop_ = bytesFor(TUNE_DROP_S);
    }
    bool directSampling() override { return false; }

    // An RTL-SDR behind SpyServer has librtlsdr's step list (its gain setting is the index into
    // it); an HF+ has 6 dB steps (see the top); an Airspy R2 / Mini's gains are linearity
    // indexes, not dB, so we leave those to the server and keep the level digitally.
    std::vector<int> gainSteps() override { return steps_; }
    // Auto = the gain the server had when we connected. The radio's own search can't work here:
    // DigitalLevel evens out the very level it measures, so every step would look the same.
    bool autoGainIsReceivers() const override { return true; }
    int setGainMode(bool manual) override {
        if (manual || !gainChanged_) return 0;
        gainChanged_ = false;
        return set(SET_GAIN, startGain_);
    }
    int setGain(int tenths) override {
        if (steps_.empty()) return 0;
        size_t best = 0;
        for (size_t i = 0; i < steps_.size(); ++i)
            if (std::abs(steps_[i] - tenths) < std::abs(steps_[best] - tenths)) best = i;
        gain_ = steps_[best];
        gainChanged_ = true;
        return set(SET_GAIN, (uint32_t)best);
    }
    int gain() override { return gain_; }

    bool readBurst(uint8_t *out, int len, int *got) override {
        *got = 0;
        std::unique_lock<std::mutex> lock(mutex_);
        buf_.clear(); head_ = 0;
        drop_ = bytesFor(BURST_SETTLE_S);
        const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(2);
        while (available() < (size_t)len && !lost_ && !stop_)
            if (cv_.wait_until(lock, until) == std::cv_status::timeout) break;
        const size_t n = std::min(available(), (size_t)len);
        if (n == 0) return false;
        memcpy(out, buf_.data() + head_, n);
        head_ += n;
        *got = (int)n;
        return true;
    }

    int stream(SampleFn fn, void *ctx) override {
        std::vector<uint8_t> block(BLOCK);
        int result = 0;
        { std::lock_guard<std::mutex> lock(mutex_); streaming_ = true; }
        for (;;) {
            {
                std::unique_lock<std::mutex> lock(mutex_);
                cv_.wait(lock, [&] { return cancel_ || stop_ || lost_ || available() >= BLOCK; });
                if (cancel_ || stop_) break;
                if (available() < BLOCK) { result = -1; break; }
                memcpy(block.data(), buf_.data() + head_, BLOCK);
                head_ += BLOCK;
            }
            fn(block.data(), (uint32_t)BLOCK, ctx);
        }
        std::lock_guard<std::mutex> lock(mutex_);
        streaming_ = false;
        cancel_ = false;
        if (result < 0) IQ_SPY_LOGE("SpyServer: connection to %s lost", where_.c_str());
        return result;
    }
    void cancel() override {
        std::lock_guard<std::mutex> lock(mutex_);
        cancel_ = true;
        cv_.notify_all();
    }

    static const char *deviceName(uint32_t t) {
        switch (t) {
            case DEV_AIRSPY_ONE: return "Airspy R2 / Mini";
            case DEV_AIRSPY_HF: return "Airspy HF+";
            case DEV_RTLSDR: return "RTL-SDR";
            default: return "unknown";
        }
    }
    // Which halving to ask for: the smallest rate at or above `want`, else the fastest there is.
    // Returns the decimation (number of halvings) and sets *rate.
    static uint32_t pickDecimation(const DeviceInfo &d, uint32_t want, uint32_t *rate) {
        uint32_t best = d.minDecimation;
        for (uint32_t i = d.minDecimation; i <= d.decimationStages && i < 31; ++i)
            if ((d.maxRate >> i) >= want) best = i;
        *rate = d.maxRate >> best;
        return best;
    }

private:
    SpySource(int fd, std::string where) : fd_(fd), where_(std::move(where)) {}
    SpySource(const SpySource &) = delete;
    SpySource &operator=(const SpySource &) = delete;

    static std::string hex(uint32_t v) { char b[16]; snprintf(b, sizeof(b), "%08X", v); return b; }
    size_t bytesFor(double s) const { return (size_t)(s * outRate_) * 2; }
    size_t available() const { return buf_.size() - head_; }

    // HELLO, then wait for DEVICE_INFO and CLIENT_SYNC, then set the stream up and start it.
    bool hello(std::string *report) {
        const char name[] = "OpenDial";
        std::vector<uint8_t> body(4 + sizeof(name) - 1);
        const uint32_t v = PROTOCOL_VERSION;
        memcpy(body.data(), &v, 4);
        memcpy(body.data() + 4, name, sizeof(name) - 1);
        if (command(CMD_HELLO, body.data(), (uint32_t)body.size()) != 0) {
            *report = "SpyServer: " + where_ + " closed the connection";
            return false;
        }
        bool gotInfo = false, gotSync = false;
        const auto until = std::chrono::steady_clock::now() + std::chrono::milliseconds(HELLO_TIMEOUT_MS);
        std::vector<uint8_t> msg;
        uint32_t type = 0;
        while (!(gotInfo && gotSync)) {
            const int left = (int)std::chrono::duration_cast<std::chrono::milliseconds>(until - std::chrono::steady_clock::now()).count();
            if (left <= 0 || !readMessage(&type, msg, left)) {
                *report = gotInfo ? "SpyServer: " + where_ + " didn't finish its greeting"
                                  : "SpyServer: " + where_ + " answered, but it isn't a SpyServer (or it is full)";
                IQ_SPY_LOGE("%s", report->c_str());
                return false;
            }
            if ((type & 0xFFFF) == MSG_DEVICE_INFO && msg.size() >= sizeof(DeviceInfo)) {
                memcpy(&info_, msg.data(), sizeof(DeviceInfo));
                gotInfo = true;
            } else if ((type & 0xFFFF) == MSG_CLIENT_SYNC && msg.size() >= sizeof(Sync)) {
                memcpy(&sync_, msg.data(), sizeof(Sync));
                gotSync = true;
            }
        }
        IQ_SPY_LOGI("SpyServer: %s - %s, max %u S/s, %u halvings (min %u), gain 0..%u, control %u",
                    where_.c_str(), deviceName(info_.type), info_.maxRate, info_.decimationStages,
                    info_.minDecimation, info_.maxGainIndex, sync_.canControl);
        if (info_.type != DEV_AIRSPY_ONE && info_.type != DEV_AIRSPY_HF && info_.type != DEV_RTLSDR) {
            *report = "SpyServer: " + where_ + " has a receiver this app doesn't know";
            return false;
        }
        if (!sync_.canControl) {
            *report = "SpyServer: " + where_ + " lets this app listen but not tune (another program is "
                      "connected first, or the server doesn't allow control). Close the other program, or set "
                      "allow_control = 1 in spyserver.config.";
            IQ_SPY_LOGE("%s", report->c_str());
            return false;
        }
        if (info_.type == DEV_RTLSDR && info_.maxGainIndex == 28)
            steps_ = TcpSource::knownSteps(5, 29);              // librtlsdr's R820T list
        else if (info_.type == DEV_AIRSPY_HF && info_.maxGainIndex > 0 && info_.maxGainIndex <= 16)
            for (uint32_t i = 0; i <= info_.maxGainIndex; ++i)
                steps_.push_back((int)i * 60);                  // 6 dB a step, in tenths
        startGain_ = sync_.gain;
        decimation_ = pickDecimation(info_, RADIO_RATE, &serverRate_);
        outRate_ = RADIO_RATE;
        resampler_.setup(serverRate_, outRate_);
        format_ = info_.forcedFormat ? info_.forcedFormat : FORMAT_INT16;
        IQ_SPY_LOGI("SpyServer: streaming at %u S/s (halving %u), format %u, resampled by %.4f",
                    serverRate_, decimation_, format_, resampler_.step());
        set(SET_STREAMING_MODE, MODE_IQ_ONLY);
        set(SET_IQ_FORMAT, format_);
        set(SET_IQ_DECIMATION, decimation_);
        set(SET_IQ_DIGITAL_GAIN, digitalGain());
        if (set(SET_STREAMING_ENABLED, 1) != 0) {
            *report = "SpyServer: " + where_ + " closed the connection";
            return false;
        }
        return true;
    }

    // SDR++'s rule for the digital gain that makes up for the halvings (3 dB each); for an Airspy
    // R2 / Mini also for the gain index not used.
    uint32_t digitalGain() const {
        double g = decimation_ * 3.01;
        if (info_.type == DEV_AIRSPY_ONE) g += (double)info_.maxGainIndex - sync_.gain;
        return (uint32_t)std::max(0.0, g);
    }

    int set(uint32_t setting, uint32_t value) {
        uint32_t body[2] = { setting, value };
        return command(CMD_SET, body, sizeof(body));
    }
    int command(uint32_t cmd, const void *body, uint32_t size) {
        if (lost_) return -1;
        std::vector<uint8_t> msg(8 + size);
        memcpy(msg.data(), &cmd, 4);
        memcpy(msg.data() + 4, &size, 4);
        if (size) memcpy(msg.data() + 8, body, size);
        std::lock_guard<std::mutex> lock(sendMutex_);
        size_t done = 0;
        while (done < msg.size()) {
            ssize_t n = ::send(fd_, msg.data() + done, msg.size() - done, MSG_NOSIGNAL);
            if (n < 0 && errno == EINTR) continue;
            if (n <= 0) { IQ_SPY_LOGE("SpyServer: command %u failed: %s", cmd, strerror(errno)); return -1; }
            done += (size_t)n;
        }
        return 0;
    }

    // One whole message (header + body). With ms > 0 (the greeting): false if the connection broke
    // or ms passed. With ms = 0 (the reader thread): waits as long as it takes, and returns false
    // only when the connection broke or the source is being closed - it never gives up halfway
    // through a message, which would lose the place in the stream.
    bool readMessage(uint32_t *type, std::vector<uint8_t> &body, int ms) {
        uint32_t h[5];
        if (!readAll((uint8_t *)h, sizeof(h), ms)) return false;
        if (h[4] > MAX_BODY) { IQ_SPY_LOGE("SpyServer: message of %u bytes - not SpyServer?", h[4]); return false; }
        *type = h[1];
        body.resize(h[4]);
        return h[4] == 0 || readAll(body.data(), h[4], ms);
    }
    bool readAll(uint8_t *out, size_t len, int ms) {
        if (ms > 0) return TcpSource::readExact(fd_, out, len, ms);
        size_t done = 0;
        while (done < len) {
            if (stop_) return false;
            pollfd p{fd_, POLLIN, 0};
            int r = ::poll(&p, 1, 200);
            if (r < 0 && errno == EINTR) continue;
            if (r == 0) continue;
            ssize_t n = ::recv(fd_, out + done, len - done, 0);
            if (n < 0 && (errno == EINTR || errno == EAGAIN)) continue;
            if (n <= 0) return false;
            done += (size_t)n;
        }
        return true;
    }

    // The reader thread: messages -> complex floats -> resampler -> cu8 -> buf_.
    void readLoop() {
        std::vector<uint8_t> msg, cu8;
        std::vector<std::complex<float>> in, out;
        uint32_t type = 0;
        while (!stop_) {
            if (!readMessage(&type, msg, 0)) break;            // closed, or we are closing
            const uint32_t kindOf = type & 0xFFFF;
            const float undo = std::pow(10.0f, -(float)(type >> 16) / 20.0f);   // the server's digital gain
            in.clear();
            if (kindOf == MSG_INT16_IQ) {
                const size_t n = msg.size() / 4;
                in.resize(n);
                const int16_t *s = (const int16_t *)msg.data();
                for (size_t i = 0; i < n; ++i) in[i] = { s[2 * i] / 32768.0f * undo, s[2 * i + 1] / 32768.0f * undo };
            } else if (kindOf == MSG_UINT8_IQ) {
                const size_t n = msg.size() / 2;
                in.resize(n);
                for (size_t i = 0; i < n; ++i) in[i] = { (msg[2 * i] - 128) / 128.0f * undo, (msg[2 * i + 1] - 128) / 128.0f * undo };
            } else if (kindOf == MSG_FLOAT_IQ) {
                const size_t n = msg.size() / 8;
                in.resize(n);
                const float *f = (const float *)msg.data();
                for (size_t i = 0; i < n; ++i) in[i] = { f[2 * i] * undo, f[2 * i + 1] * undo };
            } else if (kindOf == MSG_INT24_IQ) {
                const size_t n = msg.size() / 6;
                in.resize(n);
                auto s24 = [&](size_t o) { int32_t v = msg[o] | (msg[o + 1] << 8) | (msg[o + 2] << 16); if (v & 0x800000) v -= 0x1000000; return v / 8388608.0f * undo; };
                for (size_t i = 0; i < n; ++i) in[i] = { s24(6 * i), s24(6 * i + 3) };
            } else if (kindOf == MSG_CLIENT_SYNC && msg.size() >= sizeof(Sync)) {
                memcpy(&sync_, msg.data(), sizeof(Sync));
                continue;
            } else {
                continue;                                       // FFT, audio, pong ...: not ours
            }
            notePeak(in, undo);
            std::lock_guard<std::mutex> lock(mutex_);
            out.clear();
            resampler_.process(in.data(), in.size(), out);
            level_.toCu8(out, cu8);
            size_t from = 0, len = cu8.size();
            if (drop_ > 0) {                                    // after a retune / before a burst (even: whole pairs)
                const size_t d = std::min(drop_, len);
                drop_ -= d; from = d; len -= d;
            }
            if (len == 0) continue;
            if (head_ > 0 && head_ >= buf_.size() / 2) {
                buf_.erase(buf_.begin(), buf_.begin() + (long)head_);
                head_ = 0;
            }
            buf_.insert(buf_.end(), cu8.begin() + (long)from, cu8.begin() + (long)(from + len));
            const size_t keep = bytesFor(streaming_ ? STREAM_KEEP_S : IDLE_KEEP_S);
            if (available() > keep) head_ += (available() - keep) & ~(size_t)1;
            cv_.notify_all();
        }
        if (!stop_) { lost_ = true; IQ_SPY_LOGE("SpyServer: the server closed the connection"); }
        std::lock_guard<std::mutex> lock(mutex_);
        cv_.notify_all();
    }

    // 2.1 test 3: the overload meter's peak. `in` has the server's digital gain undone, so
    // dividing by `undo` gives the samples as sent, where 1.0 is full scale: the INT16 stream
    // clips there, and SpyServer gives a receiver's ADC full scale as 1.0 (FLOAT may go over).
    void notePeak(const std::vector<std::complex<float>> &in, float undo) {
        float m = 0;
        for (const auto &c : in) m = std::max(m, std::max(std::fabs(c.real()), std::fabs(c.imag())));
        m /= undo;
        float was = peak_.load();
        while (m > was && !peak_.compare_exchange_weak(was, m)) {}
    }
    float takePeakDbfs() override {
        const float m = peak_.exchange(0.0f);
        return m > 0 ? 20.0f * std::log10(m) : -99.0f;
    }

    const int fd_;
    const std::string where_;
    DeviceInfo info_{};
    Sync sync_{};
    std::vector<int> steps_;
    uint32_t decimation_ = 0, serverRate_ = 0, format_ = FORMAT_INT16;
    uint32_t outRate_ = RADIO_RATE;            // under mutex_ once streaming
    Resampler resampler_;                      // under mutex_
    DigitalLevel level_;                       // reader thread only
    std::atomic<float> peak_{0.0f};            // reader thread raises it, takePeakDbfs() resets it
    std::thread reader_;
    std::mutex mutex_, sendMutex_;
    std::condition_variable cv_;
    std::vector<uint8_t> buf_;
    size_t head_ = 0, drop_ = 0;
    bool streaming_ = false, cancel_ = false;
    std::atomic<bool> stop_{false}, lost_{false};
    std::atomic<uint32_t> freq_{0};
    std::atomic<int> gain_{0};
    uint32_t startGain_ = 0;                   // the server's gain index when we connected
    bool gainChanged_ = false;                 // we set another one (manual gain)
};

}  // namespace iq
