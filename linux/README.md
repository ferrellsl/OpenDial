# OpenDial for Linux

The Android app's native engine (`app/src/main/cpp/native-lib.cpp` with nrsc5, FAAD2, FFTW and
librtlsdr), compiled unchanged, under the Windows window's own layout and painting code
(`windows/src/main.cpp`) drawn with GTK 3 + Cairo/Pango. Audio goes out through PulseAudio
(PipeWire serves it too), recordings are AAC in .m4a (FFmpeg), the same as on Windows and Android.

## Build

    sudo apt install build-essential cmake pkg-config libgtk-3-dev libpulse-dev libfontconfig-dev \
        libjpeg-turbo8-dev libcurl4-openssl-dev libavcodec-dev libavformat-dev libavutil-dev fonts-noto-core fonts-noto-color-emoji
    cmake -S linux -B build-linux -DCMAKE_BUILD_TYPE=Release
    cmake --build build-linux -j
    build-linux/opendial

Cover art online (Settings, off by default) uses libcurl; its unit tests are shared with Windows:
`cmake --build build-linux --target coverart_tests && build-linux/coverart_tests` (`--live` also
looks up real songs on iTunes and MusicBrainz). The cache is `~/.local/share/opendial/cover_art`.
It needs an internet connection. Since 2.2 it also works on analog FM stations that tag the song in
their RDS (RT+). When HD drops out, the song shown comes from the RDS too, without the internet.

## Packages

    linux/package.sh 2.2  # -> dist/opendial_2.2_amd64.deb and dist/opendial-2.2-linux-x86_64.tar.gz

Run it on Ubuntu 22.04 (the oldest glibc the packages support). It builds a small static FFmpeg
(AAC encoder and MP4 muxer only) and links it and libjpeg-turbo in, so the packages depend only on
GTK 3, PulseAudio and fontconfig and install on Ubuntu 22.04 and newer and Debian 12 and newer.

## What's where

- `src/` - the Linux parts: `util.cpp` (paths: `~/.config/opendial`, `~/.local/share/opendial`),
  `audio.cpp` (PulseAudio), `imaging.cpp` (gdk-pixbuf, libjpeg windows of the base map),
  `recorder.cpp` (FFmpeg AAC), and the window in `main_*.inc`.
- `src/main.cpp` is **generated** by `tools/gen_main.py` from `windows/src/main.cpp` and the
  `main_*.inc` files: run it again when the Windows window changes.
- `compat/` - stand-ins for the few Win32 calls the shared Windows sources make (INI files via GLib,
  SHA-256 via GLib, file calls via POSIX), and the engine's prefix header.
- `data/` - the menu entry, the icon, and the udev rule (`60-opendial-rtlsdr.rules`) that lets the
  signed-in user open an RTL-SDR. librtlsdr detaches the kernel's DVB-T driver by itself.
