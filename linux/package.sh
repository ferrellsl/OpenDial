#!/bin/bash
# Builds the Linux packages of OpenDial: a .deb and a .tar.gz, in dist/.
#
#   linux/package.sh [version]          (on Ubuntu 22.04 - the oldest glibc the packages support)
#
# Needs: build-essential cmake pkg-config nasm libgtk-3-dev libpulse-dev libfontconfig-dev
#        libjpeg-turbo8-dev libcurl4-openssl-dev dpkg-dev, and curl (to fetch FFmpeg's source once).
# FFmpeg is built here as a small static library (AAC encoder + MP4 muxer only) and linked in, as is
# libjpeg-turbo, so the packages need nothing beyond GTK 3, PulseAudio (or PipeWire) and fontconfig.
set -e
HERE=$(cd "$(dirname "$0")" && pwd)
VERSION=${1:-2.1}
DEBVERSION=${VERSION/-test/~test}      # 2.1-test4 -> 2.1~test4: sorts before 2.1 in apt
[ -z "$DEBREVISION" ] || DEBVERSION=$DEBVERSION-$DEBREVISION   # DEBREVISION=1: 2.1-1, newer than 2.1
ARCH=$(dpkg --print-architecture)
WORK=${WORK:-$HOME/opendial-pkg}
FFV=7.1.6
FFPREFIX=${FFMPEG_PREFIX:-$WORK/ffmpeg-$FFV-min}
mkdir -p "$WORK" "$HERE/../dist"

if [ ! -f "$FFPREFIX/lib/libavcodec.a" ]; then
    echo "== FFmpeg $FFV (minimal, static)"
    [ -f "$WORK/ffmpeg-$FFV.tar.xz" ] || curl -fL -o "$WORK/ffmpeg-$FFV.tar.xz" "https://ffmpeg.org/releases/ffmpeg-$FFV.tar.xz"
    rm -rf "$WORK/ffmpeg-$FFV" && tar -xf "$WORK/ffmpeg-$FFV.tar.xz" -C "$WORK"
    (cd "$WORK/ffmpeg-$FFV" && ./configure --prefix="$FFPREFIX" --enable-static --disable-shared --enable-pic \
        --disable-programs --disable-doc --disable-everything --disable-autodetect --disable-network \
        --disable-avdevice --disable-swscale --disable-postproc --disable-avfilter --disable-swresample \
        --enable-encoder=aac --enable-muxer=ipod --enable-muxer=mp4 --enable-protocol=file >/dev/null &&
        make -j"$(nproc)" >/dev/null && make install >/dev/null)
fi

echo "== OpenDial $VERSION"
BUILD=$WORK/build
cmake -S "$HERE" -B "$BUILD" -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX=/usr \
    -DOPENDIAL_VERSION="$VERSION" -DOPENDIAL_FFMPEG_PREFIX="$FFPREFIX" >/dev/null
cmake --build "$BUILD" -j"$(nproc)"

# ---- .deb
STAGE=$WORK/deb/opendial_${VERSION}_$ARCH
rm -rf "$STAGE" && DESTDIR="$STAGE" cmake --install "$BUILD" >/dev/null
strip "$STAGE/usr/bin/opendial"
install -m644 "$HERE/data/NOTICES-LINUX.txt" "$STAGE/usr/share/opendial/licenses/"
mkdir -p "$STAGE/DEBIAN" "$WORK/shlib/debian"
echo "Source: opendial" > "$WORK/shlib/debian/control"
DEPS=$(cd "$WORK/shlib" && dpkg-shlibdeps -O "$STAGE/usr/bin/opendial" 2>/dev/null | sed 's/^shlibs:Depends=//')
SIZE=$(du -sk "$STAGE/usr" | cut -f1)
cat > "$STAGE/DEBIAN/control" <<CTRL
Package: opendial
Version: $DEBVERSION
Section: hamradio
Priority: optional
Architecture: $ARCH
Installed-Size: $SIZE
Depends: $DEPS
Recommends: fonts-noto-core, fonts-noto-color-emoji
Maintainer: Steve Ferrell <ferrellsl@users.noreply.github.com>
Homepage: https://github.com/ferrellsl/OpenDial
Description: hybrid digital (HD Radio) and analog FM/AM radio for RTL-SDR
 OpenDial plays HD Radio (NRSC-5) stations and their HD2-HD8 sub-channels, blends to analog
 FM and AM, and shows station logos, album art and the traffic and weather maps the stations
 send. It works with an RTL-SDR dongle on USB, or a SpyServer receiver on the network, and
 records audio (.m4a) or IQ samples (.cu8).
CTRL
cat > "$STAGE/DEBIAN/postinst" <<'POST'
#!/bin/sh
set -e
# the RTL-SDR rule takes effect at once (a dongle already plugged in: unplug it and plug it in again)
if command -v udevadm >/dev/null 2>&1; then udevadm control --reload-rules 2>/dev/null || true; fi
POST
chmod 755 "$STAGE/DEBIAN/postinst"
dpkg-deb --root-owner-group --build "$STAGE" "$HERE/../dist/opendial_${VERSION}_$ARCH.deb" >/dev/null

# ---- .tar.gz: runs from wherever it is unpacked (bin/opendial finds ../share/opendial)
case $ARCH in amd64) TARCH=x86_64 ;; arm64) TARCH=aarch64 ;; *) TARCH=$ARCH ;; esac
NAME=opendial-$VERSION-linux-$TARCH
TSTAGE=$WORK/tar/$NAME
rm -rf "$WORK/tar" && mkdir -p "$TSTAGE"
cp -a "$STAGE/usr/bin" "$STAGE/usr/share" "$TSTAGE/"
cp "$HERE/data/60-opendial-rtlsdr.rules" "$TSTAGE/"
cp "$HERE/README-tarball.txt" "$TSTAGE/README.txt"
ln -s bin/opendial "$TSTAGE/opendial"
tar -C "$WORK/tar" -czf "$HERE/../dist/$NAME.tar.gz" "$NAME"
ls -la "$HERE/../dist/"
