// util.hpp on Linux. Paths stay std::wstring with '\\' separators, as the shared Windows code
// builds them; they become UTF-8 with '/' where a file is touched (lxPath in winshim.cpp).
#include "util.hpp"
#include "windows.h"
#include <dirent.h>
#include <sys/stat.h>
#include <unistd.h>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cmath>
#include <ctime>
#include <climits>

std::wstring widen(const std::string &s) {
    std::wstring w;
    for (size_t i = 0; i < s.size();) {
        unsigned char c = s[i];
        uint32_t cp; int n;
        if (c < 0x80) { cp = c; n = 1; }
        else if ((c >> 5) == 6) { cp = c & 31; n = 2; }
        else if ((c >> 4) == 14) { cp = c & 15; n = 3; }
        else if ((c >> 3) == 30) { cp = c & 7; n = 4; }
        else { cp = 0xFFFD; n = 1; }
        if (i + n > s.size()) { w += (wchar_t)0xFFFD; break; }
        for (int k = 1; k < n; k++) cp = (cp << 6) | (s[i + k] & 63);
        w += (wchar_t)cp;
        i += n;
    }
    return w;
}
std::string narrow(const std::wstring &w) {
    std::string s;
    for (wchar_t wc : w) {
        uint32_t c = (uint32_t)wc;
        if (c < 0x80) s += (char)c;
        else if (c < 0x800) { s += (char)(0xC0 | (c >> 6)); s += (char)(0x80 | (c & 63)); }
        else if (c < 0x10000) { s += (char)(0xE0 | (c >> 12)); s += (char)(0x80 | ((c >> 6) & 63)); s += (char)(0x80 | (c & 63)); }
        else { s += (char)(0xF0 | (c >> 18)); s += (char)(0x80 | ((c >> 12) & 63)); s += (char)(0x80 | ((c >> 6) & 63)); s += (char)(0x80 | (c & 63)); }
    }
    return s;
}
std::string fmt(const char *format, ...) {
    char buf[1024];
    va_list ap;
    va_start(ap, format);
    int n = vsnprintf(buf, sizeof buf, format, ap);
    va_end(ap);
    if (n < 0) return {};
    if (n < (int)sizeof buf) return std::string(buf, n);
    std::string big(n + 1, 0);
    va_start(ap, format);
    vsnprintf(&big[0], n + 1, format, ap);
    va_end(ap);
    big.resize(n);
    return big;
}

std::wstring exeDir() {
    char p[PATH_MAX];
    ssize_t n = readlink("/proc/self/exe", p, sizeof p - 1);
    std::string s = n > 0 ? std::string(p, n) : std::string(".");
    return widen(s.substr(0, s.find_last_of('/')));
}
// Read-only data: next to the program (the tarball: bin/../share/opendial, or a build tree's
// data/), else the installed /usr/share/opendial.
std::wstring dataDir() {
    static std::wstring d = [] {
        std::string e = lxPath(exeDir());
        for (std::string c : {e + "/data", e + "/../share/opendial", std::string("/usr/share/opendial")}) {
            struct stat st;
            if (stat((c + "/stations").c_str(), &st) == 0) return widen(c);
        }
        return widen(e + "/data");
    }();
    return d;
}
static std::wstring xdg(const char *var, const char *fallback) {
    const char *v = getenv(var);
    std::string base = v && *v ? v : std::string(getenv("HOME") ? getenv("HOME") : "/tmp") + fallback;
    return widen(base + "/opendial");
}
std::wstring roamingDir() { static std::wstring d = xdg("XDG_CONFIG_HOME", "/.config"); makeDirs(d); return d; }
std::wstring localDir() { static std::wstring d = xdg("XDG_DATA_HOME", "/.local/share"); makeDirs(d); return d; }
void makeDirs(const std::wstring &path) {
    std::string p = lxPath(path);
    for (size_t i = 1; i <= p.size(); i++)
        if (i == p.size() || p[i] == '/') mkdir(p.substr(0, i).c_str(), 0755);
}

bool readFile(const std::wstring &path, std::string &out) {
    FILE *f = fopen(lxPath(path).c_str(), "rb");
    if (!f) return false;
    out.clear();
    char buf[65536];
    size_t n;
    while ((n = fread(buf, 1, sizeof buf, f)) > 0) out.append(buf, n);
    bool ok = !ferror(f);
    fclose(f);
    return ok;
}
bool writeFile(const std::wstring &path, const std::string &data) {
    std::string p = lxPath(path), tmp = p + ".tmp";    // write, then rename: never a half file
    FILE *f = fopen(tmp.c_str(), "wb");
    if (!f) return false;
    bool ok = data.empty() || fwrite(data.data(), 1, data.size(), f) == data.size();
    ok = fclose(f) == 0 && ok;
    if (!ok) { unlink(tmp.c_str()); return false; }
    return rename(tmp.c_str(), p.c_str()) == 0;
}
static std::vector<std::wstring> listEntries(const std::wstring &dir, bool dirs) {
    std::vector<std::wstring> out;
    std::string d = lxPath(dir);
    DIR *h = opendir(d.c_str());
    if (!h) return out;
    while (dirent *e = readdir(h)) {
        std::string n = e->d_name;
        if (n == "." || n == "..") continue;
        struct stat st;
        if (stat((d + "/" + n).c_str(), &st) != 0) continue;
        if (S_ISDIR(st.st_mode) == dirs) out.push_back(widen(n));
    }
    closedir(h);
    return out;
}
std::vector<std::wstring> listFiles(const std::wstring &dir) { return listEntries(dir, false); }
std::vector<std::wstring> listDirs(const std::wstring &dir) { return listEntries(dir, true); }

std::vector<std::string> split(const std::string &s, char sep) {
    std::vector<std::string> out;
    size_t a = 0;
    while (true) {
        size_t b = s.find(sep, a);
        out.push_back(s.substr(a, b == std::string::npos ? std::string::npos : b - a));
        if (b == std::string::npos) break;
        a = b + 1;
    }
    return out;
}
std::string trim(const std::string &s) {
    size_t a = s.find_first_not_of(" \t\r\n");
    if (a == std::string::npos) return {};
    size_t b = s.find_last_not_of(" \t\r\n");
    return s.substr(a, b - a + 1);
}
std::string upper(std::string s) {
    for (auto &c : s) if (c >= 'a' && c <= 'z') c -= 32;
    return s;
}
bool startsWith(const std::string &s, const std::string &p) { return s.compare(0, p.size(), p) == 0; }
bool endsWith(const std::string &s, const std::string &p) {
    return s.size() >= p.size() && s.compare(s.size() - p.size(), p.size(), p) == 0;
}
long long nowMs() {
    timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (long long)t.tv_sec * 1000 + t.tv_nsec / 1000000;
}
long long wallMs() {
    timespec t;
    clock_gettime(CLOCK_REALTIME, &t);
    return (long long)t.tv_sec * 1000 + t.tv_nsec / 1000000;
}

namespace band {
static const int FM_FIRST = 87900000, FM_LAST = 107900000, FM_STEP = 200000, FM_EXTRA = 87750000;
static const int FM_MIN = 87750000, FM_MAX = 107900000;
static const int AM_FIRST = 530000, AM_LAST = 1700000, AM_STEP = 10000;

std::string mhzText(int hz) { return hz % 100000 == 0 ? fmt("%.1f", hz / 1e6) : fmt("%.2f", hz / 1e6); }
std::string freqText(int hz) { return isAm(hz) ? fmt("%d", hz / 1000) : mhzText(hz); }
std::string bandText(int hz) { return freqText(hz) + (isAm(hz) ? " AM" : " FM"); }
static std::vector<int> channels(bool am) {
    std::vector<int> v;
    if (am) {
        for (int f = AM_FIRST; f <= AM_LAST; f += AM_STEP) v.push_back(f);
    } else {
        v.push_back(FM_EXTRA);
        for (int f = FM_FIRST; f <= FM_LAST; f += FM_STEP) v.push_back(f);
    }
    return v;
}
int step(int hz, bool up) {
    static const std::vector<int> fm = channels(false), am = channels(true);
    const std::vector<int> &list = isAm(hz) ? am : fm;
    if (up) {
        for (int f : list) if (f > hz) return f;
        return list.front();
    }
    for (auto it = list.rbegin(); it != list.rend(); ++it) if (*it < hz) return *it;
    return list.back();
}
bool valid(int hz) {
    if (isAm(hz)) return hz >= AM_FIRST && hz <= AM_LAST && (hz - AM_FIRST) % AM_STEP == 0;
    return hz >= FM_MIN && hz <= FM_MAX;
}
int parseTyped(const std::string &text) {
    std::string t = trim(text);
    for (auto &c : t) if (c == ',') c = '.';
    if (t.empty()) return -1;
    char *end = nullptr;
    double v = strtod(t.c_str(), &end);
    if (end == t.c_str() || *end) return -1;
    int hz = -1;
    if (v >= 100.0 && v < 10000.0 && v >= AM_FIRST / 1000 - 50) hz = (int)lround(v) * 1000;
    else if (v >= 1.0 && v < 1000.0) hz = (int)lround(v * 20) * 50000;
    return hz > 0 && valid(hz) ? hz : -1;
}
}  // namespace band
