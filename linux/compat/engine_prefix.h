// Force-included ahead of the Android app's native-lib.cpp on Linux (see CMakeLists.txt).
#pragma once
#ifdef __cplusplus
#include "rtl-sdr.h"
// Android hands the app an open USB file descriptor; on Linux the dongle is opened by its
// index (0 = the first RTL-SDR), and librtlsdr's own rtlsdr_open() does that.
#define rtlsdr_open_fd(dev, fd) rtlsdr_open((dev), (uint32_t)(fd))
#endif
