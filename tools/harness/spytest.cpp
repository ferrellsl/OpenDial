// Harness only (2.1): iq::SpySource alone against spyserver_replay.py. Streams N seconds and
// writes what the radio would get (cu8, 1,488,375 S/s) to a file, for `nrsc5 -r` to decode.
//     spytest PORT SECONDS out.cu8 [expect-fail | peak=DBFS]
#include "iqsource_spy.hpp"
#include <cstdio>
#include <cstring>
#include <atomic>
static FILE *out;
static std::atomic<long> bytes{0};
// 2.1 test 3: the overload meter per block, as the radio measures it: the cu8 bytes' peak (what
// test 2 showed, whatever the gain) and the source's own peak (what the meter shows now).
static iq::Source *src;
static float cu8Max = -99, srcMax = -99, srcMin = 99;
static void cb(unsigned char *b, uint32_t len, void *) {
    fwrite(b, 1, len, out); bytes += len;
    uint8_t lo = 255, hi = 0;
    for (uint32_t i = 0; i < len; ++i) { lo = std::min(lo, b[i]); hi = std::max(hi, b[i]); }
    cu8Max = std::max(cu8Max, 20.0f * log10f((hi - lo + 1) / 256.0f));
    const float p = src->takePeakDbfs();
    srcMax = std::max(srcMax, p); srcMin = std::min(srcMin, p);
}
int fails = 0;
static void chk(bool ok, const char *w) { printf("[%s] %s\n", ok ? " ok " : "FAIL", w); if (!ok) fails++; }
int main(int argc, char **argv) {
#ifdef _WIN32
    WSADATA w; WSAStartup(MAKEWORD(2, 2), &w);
#endif
    const int port = atoi(argv[1]), seconds = atoi(argv[2]);
    std::string rep;
    auto s = iq::SpySource::open("127.0.0.1", port, &rep);
    printf("%s\n", rep.c_str());
    const bool peakArg = argc > 4 && strncmp(argv[4], "peak=", 5) == 0;
    if (argc > 4 && !peakArg) { chk(s == nullptr, "refused, as expected"); return fails; }
    chk(s != nullptr, "connected"); if (!s) return 1;
    s->setSampleRate(1488375); s->setFrequency(95500000); s->flush();
    {   // 2.1 test 2: an HF+ offers its 0 ... 8 gain indexes as 0 ... 48 dB (issue #2)
        auto steps = s->gainSteps();
        printf("   gain steps: %zu (%d ... %d tenths of a dB)\n", steps.size(), steps.empty() ? 0 : steps.front(), steps.empty() ? 0 : steps.back());
        if (steps.size() == 9) { s->setGain(240); chk(s->gain() == 240, "HF+ gain set to 24 dB (index 4)"); }
        chk(s->autoGainIsReceivers() && s->setGainMode(false) == 0, "auto: back to the server's gain");
    }
    std::vector<uint8_t> b(32768); int got = 0;
    chk(s->readBurst(b.data(), (int)b.size(), &got) && got == (int)b.size(), "readBurst got a full burst");
    out = fopen(argv[3], "wb");
    auto t0 = std::chrono::steady_clock::now();
    src = s.get();
    std::thread t([&] { s->stream(cb, nullptr); });
    std::this_thread::sleep_for(std::chrono::seconds(seconds));
    s->cancel(); t.join(); fclose(out);
    double secs = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    printf("   %ld bytes in %.1f s = %.0f S/s\n", bytes.load(), secs, bytes / 2.0 / secs);
    chk(bytes > 0 && bytes % 262144 == 0, "whole blocks streamed");
    chk(std::fabs(bytes / 2.0 / secs - 1488375) < 1488375 * 0.05, "about 1,488,375 S/s");
    chk(!s->lost(), "not lost");
    printf("   peak per block: cu8 up to %.1f dBFS, server's samples %.1f ... %.1f dBFS\n", cu8Max, srcMin, srcMax);
    if (peakArg) {    // peak=DBFS: the meter must show the server's own level
        const float want = (float)atof(argv[4] + 5);
        chk(std::fabs(srcMax - want) < 1.0f, "overload meter shows the server's peak");
    }
    s.reset(); chk(true, "closed cleanly");
    printf("%d failure(s)\n", fails); return fails;
}
