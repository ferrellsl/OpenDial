#include "recorder.hpp"
#include "engine.hpp"
#include "util.hpp"
#include "windows.h"
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#include <ctime>
#include <glib.h>
extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/channel_layout.h>
}
// FFmpeg 5.1 replaced channels/channel_layout with ch_layout; Ubuntu 22.04 still has 4.4.
#if LIBAVUTIL_VERSION_INT >= AV_VERSION_INT(57, 24, 100)
#define SET_STEREO(x) av_channel_layout_default(&(x)->ch_layout, 2)
#else
#define SET_STEREO(x) ((x)->channels = 2, (x)->channel_layout = AV_CH_LAYOUT_STEREO)
#endif
#include <condition_variable>
#include <deque>
#include <regex>
#include <thread>
#include <vector>

extern "C" int __android_log_print(int, const char *, const char *, ...);
#define RECLOG(...) __android_log_print(4, "Recorder", __VA_ARGS__)

static const int RATE = 44100;
static const int IQ_RATE = 1488375;                // samples a second (native-lib.cpp SAMPLE_RATE)
static const int REASON_BY_YOU = 1, REASON_LIMIT = 2, REASON_WRITE_FAILED = 3, REASON_TOO_SLOW = 4;

// ------------------------------------------------------------------ the AAC file (AacWriter.kt)

// The audio thread hands chunks over (feed: a copy, never waits); a thread of its own gives
// them to FFmpeg's AAC encoder and MPEG-4 muxer (libavcodec / libavformat).
class AacFile {
public:
    explicit AacFile(const std::wstring &path) : path_(path) {}
    ~AacFile() { finish(); }

    bool start() {
        thread_ = std::thread([this] { run(); });
        std::unique_lock<std::mutex> l(m_);
        cv_.wait(l, [this] { return ready_ || failed_; });
        return !failed_;
    }
    void feed(const int16_t *v, int n) {
        std::lock_guard<std::mutex> l(m_);
        if (failed_ || closing_) return;
        if (queued_ > (size_t)RATE * 2 * 10) { failed_ = true; cv_.notify_all(); return; }   // 10 s behind: give up
        queue_.emplace_back(v, v + n);
        queued_ += n;
        cv_.notify_all();
    }
    void finish() {
        {
            std::lock_guard<std::mutex> l(m_);
            closing_ = true;
            cv_.notify_all();
        }
        if (thread_.joinable()) thread_.join();
    }
    bool failed() const { return failed_.load(); }
    long long bytes() const {
        struct stat st;
        return stat(lxPath(path_).c_str(), &st) == 0 ? (long long)st.st_size : 0;
    }

private:
    void run() {
        bool ok = open();
        {
            std::lock_guard<std::mutex> l(m_);
            if (ok) ready_ = true;
            else failed_ = true;
            cv_.notify_all();
        }
        while (ok) {
            std::vector<int16_t> chunk;
            {
                std::unique_lock<std::mutex> l(m_);
                cv_.wait(l, [this] { return closing_ || !queue_.empty(); });
                if (queue_.empty()) break;            // closing, all written
                chunk = std::move(queue_.front());
                queue_.pop_front();
                queued_ -= chunk.size();
            }
            pending_.insert(pending_.end(), chunk.begin(), chunk.end());
            if (!encodeReady(false)) { failed_ = true; ok = false; }
        }
        if (fmt_) {
            if (ok && (!encodeReady(true) || !sendFrame(nullptr))) failed_ = true;
            if (headerDone_ && av_write_trailer(fmt_) < 0) failed_ = true;
            if (fmt_->pb) avio_closep(&fmt_->pb);
            avformat_free_context(fmt_);
            fmt_ = nullptr;
        }
        if (frame_) av_frame_free(&frame_);
        if (pkt_) av_packet_free(&pkt_);
        if (enc_) avcodec_free_context(&enc_);
    }

    bool open() {
        std::string path = lxPath(path_);
        const AVCodec *codec = avcodec_find_encoder(AV_CODEC_ID_AAC);
        if (!codec) { RECLOG("No AAC encoder"); return false; }
        if (avformat_alloc_output_context2(&fmt_, nullptr, "ipod", path.c_str()) < 0 || !fmt_) return false;
        enc_ = avcodec_alloc_context3(codec);
        enc_->sample_fmt = AV_SAMPLE_FMT_FLTP;          // FFmpeg's own AAC encoder takes planar float
        enc_->sample_rate = RATE;
        SET_STEREO(enc_);
        enc_->bit_rate = 128000;                         // 128 kbit/s, as on Android
        enc_->time_base = AVRational{1, RATE};
        if (fmt_->oformat->flags & AVFMT_GLOBALHEADER) enc_->flags |= AV_CODEC_FLAG_GLOBAL_HEADER;
        if (avcodec_open2(enc_, codec, nullptr) < 0) { RECLOG("AAC encoder open failed"); return false; }
        st_ = avformat_new_stream(fmt_, nullptr);
        avcodec_parameters_from_context(st_->codecpar, enc_);
        st_->time_base = enc_->time_base;
        if (avio_open(&fmt_->pb, path.c_str(), AVIO_FLAG_WRITE) < 0) { RECLOG("Can't open %s", path.c_str()); return false; }
        if (avformat_write_header(fmt_, nullptr) < 0) { unlink(path.c_str()); return false; }
        headerDone_ = true;
        frame_ = av_frame_alloc();
        pkt_ = av_packet_alloc();
        return true;
    }
    // Encodes every whole frame in pending_ (and, at the end, the last partial one).
    bool encodeReady(bool last) {
        const int fs = enc_->frame_size > 0 ? enc_->frame_size : 1024;
        size_t pos = 0;
        while (pending_.size() - pos >= (size_t)fs * 2 || (last && pending_.size() > pos)) {
            int n = (int)std::min<size_t>((size_t)fs, (pending_.size() - pos) / 2);
            av_frame_unref(frame_);
            frame_->format = AV_SAMPLE_FMT_FLTP;
            frame_->sample_rate = RATE;
            SET_STEREO(frame_);
            frame_->nb_samples = n;
            if (av_frame_get_buffer(frame_, 0) < 0) return false;
            float *l = (float *)frame_->data[0], *r = (float *)frame_->data[1];
            for (int i = 0; i < n; i++) {
                l[i] = pending_[pos + i * 2] / 32768.0f;
                r[i] = pending_[pos + i * 2 + 1] / 32768.0f;
            }
            frame_->pts = frames_;
            frames_ += n;
            pos += (size_t)n * 2;
            if (!sendFrame(frame_)) return false;
            if (n < fs) break;
        }
        pending_.erase(pending_.begin(), pending_.begin() + pos);
        return true;
    }
    bool sendFrame(AVFrame *f) {
        if (avcodec_send_frame(enc_, f) < 0) return false;
        while (true) {
            int r = avcodec_receive_packet(enc_, pkt_);
            if (r == AVERROR(EAGAIN) || r == AVERROR_EOF) return true;
            if (r < 0) return false;
            av_packet_rescale_ts(pkt_, enc_->time_base, st_->time_base);
            pkt_->stream_index = st_->index;
            if (av_interleaved_write_frame(fmt_, pkt_) < 0) return false;
        }
    }

    std::wstring path_;
    std::thread thread_;
    std::mutex m_;
    std::condition_variable cv_;
    std::deque<std::vector<int16_t>> queue_;
    size_t queued_ = 0;
    bool ready_ = false, closing_ = false, headerDone_ = false;
    std::atomic<bool> failed_{false};
    AVFormatContext *fmt_ = nullptr;
    AVCodecContext *enc_ = nullptr;
    AVStream *st_ = nullptr;
    AVFrame *frame_ = nullptr;
    AVPacket *pkt_ = nullptr;
    std::vector<int16_t> pending_;
    long long frames_ = 0;
};

// ------------------------------------------------------------------ helpers

namespace recordings {
std::wstring defaultFolder() {
    // ~/Music/OpenDial (the XDG music folder, in the desktop's language)
    // (no XDG music folder set up: GLib answers with the home folder itself; use ~/Music then)
    const char *m = g_get_user_special_dir(G_USER_DIRECTORY_MUSIC);
    std::string home = g_get_home_dir();
    std::string base = m && *m && std::string(m) != home ? m : home + "/Music";
    return widen(base + "/OpenDial");
}
std::string sizeText(long long b) {
    if (b >= 1000000000LL) return fmt("%.2f GB", b / 1e9);
    if (b >= 1000000) return fmt("%.1f MB", b / 1e6);
    if (b >= 1000) return fmt("%.0f kB", b / 1e3);
    return fmt("%lld B", b);
}
std::string limitText(int s) { return s % 60 == 0 && s >= 120 ? fmt("%d min", s / 60) : fmt("%d s", s); }
}  // namespace recordings

// "KRTH-FM" stays, "K-Love 99.5/HD" -> "K-Love_99.5_HD": safe in a file name everywhere.
static std::string clean(const std::string &text) {
    static const std::regex bad("[^A-Za-z0-9.+-]+");
    std::string s = std::regex_replace(trim(text), bad, "_");
    while (!s.empty() && s.front() == '_') s.erase(s.begin());
    while (!s.empty() && s.back() == '_') s.pop_back();
    return s.substr(0, 40);
}

static std::wstring fileName(const std::wstring &path) { return path.substr(path.find_last_of(L"\\/") + 1); }

static long long fileSize(const std::wstring &path) {
    struct stat st;
    return stat(lxPath(path).c_str(), &st) == 0 ? (long long)st.st_size : 0;
}

// ------------------------------------------------------------------ Recorder

Recorder::~Recorder() {
    stop(true);
    for (auto &t : finishers_) if (t.joinable()) t.join();
}

void Recorder::finishLater(std::function<void()> job) {
    // drop the threads that are done (all of them are short: a file being closed)
    for (auto &t : finishers_) if (t.joinable()) t.join();
    finishers_.clear();
    finishers_.emplace_back(std::move(job));
}

std::string Recorder::start(int what, const std::wstring &folder, int iqLimitS, int hz,
                            const std::string &station, int program) {
    if (recording()) return "";
    if (folder.empty()) return "Choose a folder for recordings first (Settings > Recording).";
    makeDirs(folder);
    DWORD attr = GetFileAttributesW(folder.c_str());
    if (attr == INVALID_FILE_ATTRIBUTES || !(attr & FILE_ATTRIBUTE_DIRECTORY))
        return "Couldn't create the recordings folder. Please choose it again in Settings > Recording.";
    long long dummy;
    int dummyReason;
    eng::takeIqRecord(dummy, dummyReason);   // one that ended while nobody looked: free it

    time_t now = ::time(nullptr);
    struct tm t;
    localtime_r(&now, &t);
    std::string time = fmt("%04d-%02d-%02d_%02d-%02d-%02d", t.tm_year + 1900, t.tm_mon + 1, t.tm_mday, t.tm_hour, t.tm_min, t.tm_sec);
    std::string freq = band::isAm(hz) ? band::freqText(hz) + "kHz" : band::freqText(hz) + "MHz";
    bool wantAudio = what != IQ, wantIq = what != AUDIO;
    std::string problem;

    if (wantIq) {
        iqLimitS_ = iqLimitS;
        std::wstring path = folder + L"\\" + widen(fmt("OpenDial_%s_%s_%dsps.cu8", time.c_str(), freq.c_str(), IQ_RATE));
        int fd = ::open(lxPath(path).c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
        if (fd < 0) problem = "Couldn't open the recording file for writing.";
        else {
            int r = eng::startIqRecord(fd, iqLimitS);    // the engine owns the fd now
            if (r == 0) {
                iqOn_ = true;
                iqPath_ = path;
                iqStartMs_ = nowMs();
            } else {
                DeleteFileW(path.c_str());               // an empty file helps nobody
                problem = r == 1 ? "Recording starts once the station is playing."
                        : r == 3 ? "Not enough free memory for an IQ recording right now."
                                 : "Couldn't open the recording file for writing.";
            }
        }
    }
    if (wantAudio && problem.empty()) {
        std::string tag = clean(station);
        tag = (tag.empty() ? "" : "_" + tag) + (program > 0 ? fmt("_HD%d", program + 1) : "");
        std::wstring path = folder + L"\\" + widen("HiDefRadio_" + time + "_" + freq + tag + ".m4a");
        auto file = std::make_shared<AacFile>(path);
        if (!file->start()) problem = "Couldn't start the AAC encoder for the audio recording.";
        else {
            audio_ = file;
            audioPath_ = path;
            audioStartMs_ = nowMs();
            std::weak_ptr<AacFile> weak = file;
            player_.setTap([weak](const int16_t *v, int n) {
                if (auto f = weak.lock()) f->feed(v, n);
            });
        }
    }
    if (!problem.empty()) {
        stop(true);                                      // the half that did start: removed again
        return problem;
    }
    RECLOG("Recording started: %s %s", narrow(audioPath_).c_str(), iqOn_ ? narrow(iqPath_).c_str() : "");
    return "";
}

std::string Recorder::iqLine(long long bytes, int reason) {
    std::string name = narrow(fileName(iqPath_));
    if (bytes == 0) {
        DeleteFileW(iqPath_.c_str());
        return "The IQ recording couldn't be saved.";
    }
    std::string size = recordings::sizeText(bytes);
    if (reason == REASON_LIMIT) return "IQ recording reached the " + recordings::limitText(iqLimitS_) + " limit. Saved " + size + ": " + name;
    if (reason == REASON_TOO_SLOW) return "IQ recording stopped: the disk couldn't keep up. Saved " + size + ": " + name;
    if (reason == REASON_WRITE_FAILED) return "IQ recording stopped: couldn't write any more (is the disk full?). Saved " + size + ": " + name;
    return "Saved " + size + ": " + name;
}

void Recorder::stop(bool quiet) {
    std::shared_ptr<AacFile> writer = audio_;
    bool wasIq = iqOn_;
    if (!writer && !wasIq) return;
    player_.setTap(nullptr);
    audio_.reset();
    iqOn_ = false;
    std::wstring audioPath = audioPath_, iqPath = iqPath_;
    // Finishing (the last AAC frames, the rest of the IQ ring) takes a moment: not on the
    // window's thread. The message comes through takeMessage().
    finishLater([this, writer, wasIq, quiet, audioPath, iqPath] {
        std::string lines;
        if (writer) {
            writer->finish();
            long long b = writer->bytes();
            if (quiet) DeleteFileW(audioPath.c_str());
            else if (b == 0) { DeleteFileW(audioPath.c_str()); lines += "The audio recording couldn't be saved."; }
            else lines += (writer->failed() ? "Audio recording stopped: couldn't encode or write any more. Saved "
                                            : "Saved ") + recordings::sizeText(b) + ": " + narrow(fileName(audioPath));
        }
        if (wasIq) {
            eng::stopIqRecord();                         // waits until the file is complete
            long long bytes = 0;
            int reason = REASON_BY_YOU;
            if (!eng::takeIqRecord(bytes, reason)) bytes = fileSize(iqPath);
            if (quiet) DeleteFileW(iqPath.c_str());
            else {
                std::string l = iqLine(bytes, reason);
                lines += (lines.empty() ? "" : "\n") + l;
            }
        }
        if (!quiet && !lines.empty()) say(lines);
    });
}

void Recorder::tick() {
    if (iqOn_) {
        long long state = 0, written = 0;
        if (eng::iqRecordState(state, written) && state == 2) {   // ended by itself
            long long bytes = 0;
            int reason = 0;
            if (eng::takeIqRecord(bytes, reason)) {
                iqOn_ = false;
                say(iqLine(bytes, reason) + (audio_ ? "\nAudio keeps recording." : ""));
            }
        }
    }
    if (audio_ && audio_->failed()) {
        std::shared_ptr<AacFile> writer = audio_;
        player_.setTap(nullptr);
        audio_.reset();
        std::wstring path = audioPath_;
        finishLater([this, writer, path] {
            writer->finish();
            say("Audio recording stopped: couldn't encode or write any more. Saved " +
                recordings::sizeText(writer->bytes()) + ": " + narrow(fileName(path)));
        });
    }
}

long long Recorder::elapsedMs() const {
    long long now = nowMs(), start = 0;
    if (audio_) start = audioStartMs_;
    if (iqOn_ && (start == 0 || iqStartMs_ < start)) start = iqStartMs_;
    return start ? now - start : 0;
}

void Recorder::say(const std::string &text) {
    std::lock_guard<std::mutex> l(msgMutex_);
    message_ = message_.empty() ? text : message_ + "\n" + text;
}

std::string Recorder::takeMessage() {
    std::lock_guard<std::mutex> l(msgMutex_);
    std::string m = std::move(message_);
    message_.clear();
    return m;
}
