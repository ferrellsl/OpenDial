// Linux stand-in for the few Win32 calls the shared Windows sources (windows/src store.cpp,
// mapfeed.cpp, radio.cpp, recorder helpers) make, so they compile unchanged. Paths are
// std::wstring with '\\' separators there; winshim.cpp turns them into UTF-8 with '/'.
#pragma once
#include <cstdint>
#include <string>

typedef uint32_t DWORD;
typedef int BOOL;
typedef unsigned char UCHAR, *PUCHAR;
typedef unsigned long ULONG;
typedef void *BCRYPT_ALG_HANDLE;
typedef long HRESULT;

#define INVALID_FILE_ATTRIBUTES ((DWORD)-1)
#define FILE_ATTRIBUTE_DIRECTORY 0x10
#define MOVEFILE_REPLACE_EXISTING 1
#define COINIT_MULTITHREADED 0
#define BCRYPT_SHA256_ALGORITHM L"SHA256"

struct FILETIME { DWORD dwLowDateTime, dwHighDateTime; };
union ULARGE_INTEGER { struct { DWORD LowPart, HighPart; }; unsigned long long QuadPart; };
struct WIN32_FILE_ATTRIBUTE_DATA { DWORD dwFileAttributes; FILETIME ftCreationTime, ftLastAccessTime, ftLastWriteTime; };
enum GET_FILEEX_INFO_LEVELS { GetFileExInfoStandard };

std::string lxPath(const std::wstring &w);      // UTF-8, '\\' -> '/'

DWORD GetPrivateProfileIntW(const wchar_t *sec, const wchar_t *key, int def, const wchar_t *file);
DWORD GetPrivateProfileStringW(const wchar_t *sec, const wchar_t *key, const wchar_t *def,
                               wchar_t *out, DWORD size, const wchar_t *file);
BOOL WritePrivateProfileStringW(const wchar_t *sec, const wchar_t *key, const wchar_t *value, const wchar_t *file);
BOOL MoveFileExW(const wchar_t *from, const wchar_t *to, DWORD flags);
BOOL DeleteFileW(const wchar_t *path);
DWORD GetFileAttributesW(const wchar_t *path);
BOOL GetFileAttributesExW(const wchar_t *path, GET_FILEEX_INFO_LEVELS, WIN32_FILE_ATTRIBUTE_DATA *out);
inline HRESULT CoInitializeEx(void *, DWORD) { return 0; }
inline void CoUninitialize() {}
long BCryptOpenAlgorithmProvider(BCRYPT_ALG_HANDLE *alg, const wchar_t *, const wchar_t *, ULONG);
long BCryptHash(BCRYPT_ALG_HANDLE, PUCHAR, ULONG, PUCHAR data, ULONG size, PUCHAR out, ULONG outSize);
long BCryptCloseAlgorithmProvider(BCRYPT_ALG_HANDLE, ULONG);
#include <ctime>
inline time_t _mkgmtime(struct tm *t) { return timegm(t); }
