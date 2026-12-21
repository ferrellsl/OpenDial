// The Win32 stand-ins of windows.h, on POSIX + GLib.
#include "windows.h"
#include <glib.h>
#include <sys/stat.h>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <unistd.h>
#include "../src/util.hpp"

std::string lxPath(const std::wstring &w) {
    std::string s = narrow(w);
    for (char &c : s) if (c == '\\') c = '/';
    return s;
}
static std::string lx(const wchar_t *w) { return w ? lxPath(std::wstring(w)) : std::string(); }
static std::string u8(const wchar_t *w) { return w ? narrow(std::wstring(w)) : std::string(); }

// INI files: GLib's key files read and write the same [Section] / Key=Value format.
static std::mutex g_ini;
static GKeyFile *openIni(const std::string &path) {
    GKeyFile *kf = g_key_file_new();
    g_key_file_load_from_file(kf, path.c_str(), G_KEY_FILE_KEEP_COMMENTS, nullptr);
    return kf;
}
DWORD GetPrivateProfileIntW(const wchar_t *sec, const wchar_t *key, int def, const wchar_t *file) {
    std::lock_guard<std::mutex> l(g_ini);
    GKeyFile *kf = openIni(lx(file));
    gchar *v = g_key_file_get_value(kf, u8(sec).c_str(), u8(key).c_str(), nullptr);
    int r = def;
    if (v) { char *end = nullptr; long x = strtol(v, &end, 10); if (end != v) r = (int)x; g_free(v); }
    g_key_file_free(kf);
    return (DWORD)r;
}
DWORD GetPrivateProfileStringW(const wchar_t *sec, const wchar_t *key, const wchar_t *def,
                               wchar_t *out, DWORD size, const wchar_t *file) {
    std::lock_guard<std::mutex> l(g_ini);
    GKeyFile *kf = openIni(lx(file));
    gchar *v = g_key_file_get_value(kf, u8(sec).c_str(), u8(key).c_str(), nullptr);
    std::wstring w = v ? widen(v) : (def ? std::wstring(def) : std::wstring());
    if (v) g_free(v);
    g_key_file_free(kf);
    if (size == 0) return 0;
    size_t n = std::min<size_t>(w.size(), size - 1);
    wmemcpy(out, w.data(), n);
    out[n] = 0;
    return (DWORD)n;
}
BOOL WritePrivateProfileStringW(const wchar_t *sec, const wchar_t *key, const wchar_t *value, const wchar_t *file) {
    std::lock_guard<std::mutex> l(g_ini);
    std::string path = lx(file);
    GKeyFile *kf = openIni(path);
    if (!key) g_key_file_remove_group(kf, u8(sec).c_str(), nullptr);
    else if (!value) g_key_file_remove_key(kf, u8(sec).c_str(), u8(key).c_str(), nullptr);
    else g_key_file_set_value(kf, u8(sec).c_str(), u8(key).c_str(), u8(value).c_str());
    gsize len = 0;
    gchar *data = g_key_file_to_data(kf, &len, nullptr);
    g_key_file_free(kf);
    std::string tmp = path + ".tmp";
    bool ok = g_file_set_contents(tmp.c_str(), data, (gssize)len, nullptr) && rename(tmp.c_str(), path.c_str()) == 0;
    g_free(data);
    return ok;
}
BOOL MoveFileExW(const wchar_t *from, const wchar_t *to, DWORD flags) {
    std::string a = lx(from), b = lx(to);
    struct stat st;
    if (!(flags & MOVEFILE_REPLACE_EXISTING) && stat(b.c_str(), &st) == 0) return 0;
    return rename(a.c_str(), b.c_str()) == 0;
}
BOOL DeleteFileW(const wchar_t *path) { return unlink(lx(path).c_str()) == 0; }
DWORD GetFileAttributesW(const wchar_t *path) {
    struct stat st;
    if (stat(lx(path).c_str(), &st) != 0) return INVALID_FILE_ATTRIBUTES;
    return S_ISDIR(st.st_mode) ? FILE_ATTRIBUTE_DIRECTORY : 0x80;
}
BOOL GetFileAttributesExW(const wchar_t *path, GET_FILEEX_INFO_LEVELS, WIN32_FILE_ATTRIBUTE_DATA *out) {
    struct stat st;
    if (stat(lx(path).c_str(), &st) != 0) return 0;
    memset(out, 0, sizeof *out);
    out->dwFileAttributes = S_ISDIR(st.st_mode) ? FILE_ATTRIBUTE_DIRECTORY : 0x80;
    // FILETIME: 100 ns units since 1601, as the Windows code expects
    ULARGE_INTEGER u;
    u.QuadPart = ((unsigned long long)st.st_mtim.tv_sec + 11644473600ULL) * 10000000ULL + st.st_mtim.tv_nsec / 100;
    out->ftLastWriteTime.dwLowDateTime = u.LowPart;
    out->ftLastWriteTime.dwHighDateTime = u.HighPart;
    return 1;
}
long BCryptOpenAlgorithmProvider(BCRYPT_ALG_HANDLE *alg, const wchar_t *, const wchar_t *, ULONG) { *alg = (void *)1; return 0; }
long BCryptHash(BCRYPT_ALG_HANDLE, PUCHAR, ULONG, PUCHAR data, ULONG size, PUCHAR out, ULONG outSize) {
    GChecksum *c = g_checksum_new(G_CHECKSUM_SHA256);
    g_checksum_update(c, data, size);
    gsize n = outSize;
    g_checksum_get_digest(c, out, &n);
    g_checksum_free(c);
    return 0;
}
long BCryptCloseAlgorithmProvider(BCRYPT_ALG_HANDLE, ULONG) { return 0; }
