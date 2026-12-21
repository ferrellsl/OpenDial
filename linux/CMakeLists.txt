# OpenDial for Linux: the Android app's native engine (app/src/main/cpp/native-lib.cpp, unchanged),
# the platform-neutral parts of the Windows port (windows/src), and a GTK3 + Cairo window.
#
#   cmake -S linux -B build-linux -DCMAKE_BUILD_TYPE=Release && cmake --build build-linux -j
#
# Needs: cmake, g++, pkg-config, libgtk-3-dev, libpulse-dev,
# libjpeg-turbo8-dev (or libjpeg-dev), libfontconfig-dev, and libavcodec-dev libavformat-dev libavutil-dev
# (or a static FFmpeg: -DOPENDIAL_FFMPEG_PREFIX=..., which package.sh builds).
cmake_minimum_required(VERSION 3.22)
project(OpenDialLinux C CXX)

set(HIDEF_CPP "${CMAKE_SOURCE_DIR}/../app/src/main/cpp" CACHE PATH "The Android app's native sources")
set(WIN_SRC "${CMAKE_SOURCE_DIR}/../windows/src")
set(EXT ${HIDEF_CPP}/external)
if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Release)
endif()
set(CMAKE_C_FLAGS_RELEASE "-O2")
set(CMAKE_CXX_FLAGS_RELEASE "-O2")

find_package(PkgConfig REQUIRED)
pkg_check_modules(GTK REQUIRED IMPORTED_TARGET gtk+-3.0 fontconfig)
pkg_check_modules(PULSE REQUIRED IMPORTED_TARGET libpulse-simple libpulse)
pkg_check_modules(CURL REQUIRED IMPORTED_TARGET libcurl)   # cover art online (src/http_curl.cpp)
set(OPENDIAL_VERSION "2.0" CACHE STRING "The version the app and its packages show")
# Portable build (the .deb and the tarball): FFmpeg (a minimal static build: the AAC encoder and the
# MP4 muxer, see package.sh) and libjpeg-turbo are linked in, so the program runs on any distribution
# with GTK 3 - their shared-library versions differ between Ubuntu releases and Debian.
set(OPENDIAL_FFMPEG_PREFIX "" CACHE PATH "A static FFmpeg install (portable build); empty = the system's FFmpeg")
if(OPENDIAL_FFMPEG_PREFIX)
    add_library(av INTERFACE)
    target_include_directories(av INTERFACE ${OPENDIAL_FFMPEG_PREFIX}/include)
    target_link_libraries(av INTERFACE ${OPENDIAL_FFMPEG_PREFIX}/lib/libavformat.a
        ${OPENDIAL_FFMPEG_PREFIX}/lib/libavcodec.a ${OPENDIAL_FFMPEG_PREFIX}/lib/libavutil.a atomic m pthread)
    find_library(JPEG_STATIC NAMES libjpeg.a REQUIRED)
    find_path(JPEG_INC jpeglib.h REQUIRED)
    add_library(jpeg_dep INTERFACE)
    target_include_directories(jpeg_dep INTERFACE ${JPEG_INC})
    # Keep these JPEG functions out of the symbol table: otherwise gdk-pixbuf uses them instead of its
    # own libjpeg, and on Debian (Raspberry Pi OS too), whose libjpeg has another ABI, every JPEG fails.
    target_link_libraries(jpeg_dep INTERFACE ${JPEG_STATIC} -Wl,--exclude-libs,libjpeg.a)
else()
    pkg_check_modules(AVSYS REQUIRED IMPORTED_TARGET libavformat libavcodec libavutil)
    add_library(av INTERFACE)
    target_link_libraries(av INTERFACE PkgConfig::AVSYS)
    find_package(JPEG REQUIRED)
    add_library(jpeg_dep INTERFACE)
    target_link_libraries(jpeg_dep INTERFACE JPEG::JPEG)
endif()

# libusb - the bundled copy (librtlsdr needs 1.0.27+; Ubuntu 22.04 has 1.0.25), Linux backend
add_library(usb-1.0 STATIC
    ${EXT}/libusb/libusb/core.c ${EXT}/libusb/libusb/descriptor.c ${EXT}/libusb/libusb/hotplug.c
    ${EXT}/libusb/libusb/io.c ${EXT}/libusb/libusb/strerror.c ${EXT}/libusb/libusb/sync.c
    ${EXT}/libusb/libusb/os/linux_usbfs.c ${EXT}/libusb/libusb/os/linux_netlink.c
    ${EXT}/libusb/libusb/os/events_posix.c ${EXT}/libusb/libusb/os/threads_posix.c)
target_include_directories(usb-1.0 PRIVATE ${CMAKE_SOURCE_DIR}/compat/libusb ${EXT}/libusb/libusb/os)
target_include_directories(usb-1.0 PUBLIC ${EXT}/libusb/libusb)
target_link_libraries(usb-1.0 PUBLIC pthread)

# librtlsdr - the RTL-SDR Blog fork (V4 support)
add_library(rtlsdr STATIC
    ${EXT}/rtl-sdr-blog/src/librtlsdr.c ${EXT}/rtl-sdr-blog/src/tuner_e4k.c
    ${EXT}/rtl-sdr-blog/src/tuner_fc0012.c ${EXT}/rtl-sdr-blog/src/tuner_fc0013.c
    ${EXT}/rtl-sdr-blog/src/tuner_fc2580.c ${EXT}/rtl-sdr-blog/src/tuner_r82xx.c)
target_include_directories(rtlsdr PUBLIC ${EXT}/rtl-sdr-blog/include)
target_compile_definitions(rtlsdr PUBLIC rtlsdr_STATIC PRIVATE DETACH_KERNEL_DRIVER)   # frees the dongle from the DVB-T driver
target_link_libraries(rtlsdr PUBLIC usb-1.0)

# FFTW 3.3.10, single precision. AVX stays off: FFTW's CMake puts -mavx on the whole library.
set(ENABLE_FLOAT ON CACHE BOOL "" FORCE)
set(ENABLE_SSE2 ON CACHE BOOL "" FORCE)
set(ENABLE_AVX OFF CACHE BOOL "" FORCE)
set(ENABLE_AVX2 OFF CACHE BOOL "" FORCE)
set(BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(BUILD_SHARED_LIBS OFF CACHE BOOL "" FORCE)
add_subdirectory(${EXT}/fftw fftw EXCLUDE_FROM_ALL)
target_include_directories(fftw3f PUBLIC $<BUILD_INTERFACE:${EXT}/fftw/api>)
set_target_properties(fftw3f PROPERTIES POSITION_INDEPENDENT_CODE ON)
# FFTW's NEON codelets on arm64: its CMake doesn't know NEON, so they are added by hand, as in the
# Android app's CMakeLists (see the note there).
if(CMAKE_SYSTEM_PROCESSOR MATCHES "aarch64|arm64")
    file(GLOB FFTW_NEON ${EXT}/fftw/dft/simd/neon/*.c ${EXT}/fftw/rdft/simd/neon/*.c)
    target_sources(fftw3f PRIVATE ${FFTW_NEON})
    target_compile_definitions(fftw3f PRIVATE HAVE_NEON=1)
endif()

# FAAD2 with nrsc5's HDC patch
set(FAAD_BUILD_CLI OFF CACHE BOOL "" FORCE)
add_subdirectory(${EXT}/faad2 faad2 EXCLUDE_FROM_ALL)

# nrsc5 3.2.0 (library only)
set(N ${EXT}/nrsc5/src)
add_library(nrsc5 STATIC
    ${N}/acquire.c ${N}/sync.c ${N}/decode.c ${N}/frame.c ${N}/output.c ${N}/pids.c
    ${N}/here_images.c ${N}/input.c ${N}/nrsc5.c ${N}/rtltcp.c ${N}/firdecim_q15.c
    ${N}/conv_dec.c ${N}/rs_init.c ${N}/rs_decode.c ${N}/unicode.c)
set_target_properties(nrsc5 PROPERTIES C_STANDARD 11 C_EXTENSIONS ON)
if(CMAKE_SYSTEM_PROCESSOR MATCHES "x86_64|AMD64|i.86")
    target_compile_definitions(nrsc5 PRIVATE HAVE_SSE2 HAVE_SSE3)
    target_compile_options(nrsc5 PRIVATE -msse2 -msse3 -mssse3)
elseif(CMAKE_SYSTEM_PROCESSOR MATCHES "aarch64|arm64")
    target_compile_definitions(nrsc5 PRIVATE HAVE_NEON)
endif()
target_compile_definitions(nrsc5 PRIVATE _GNU_SOURCE HAVE_FAAD2)
target_include_directories(nrsc5 PRIVATE ${CMAKE_SOURCE_DIR}/compat/nrsc5 ${N} PUBLIC ${EXT}/nrsc5/include)
target_link_libraries(nrsc5 PUBLIC faad_hdc fftw3f rtlsdr pthread m)

# The engine: native-lib.cpp exactly as the Android app builds it
add_library(engine STATIC ${HIDEF_CPP}/native-lib.cpp ${CMAKE_SOURCE_DIR}/../windows/compat/winlog.cpp)
set_target_properties(engine PROPERTIES CXX_STANDARD 17)
target_compile_options(engine PRIVATE -include ${CMAKE_SOURCE_DIR}/compat/engine_prefix.h)
target_include_directories(engine PUBLIC ${CMAKE_SOURCE_DIR}/../windows/compat/jni
    PRIVATE ${CMAKE_SOURCE_DIR}/compat/engine ${HIDEF_CPP})
target_link_libraries(engine PUBLIC nrsc5 rtlsdr fftw3f faad_hdc pthread)

# The app's core: shared Windows sources + the Linux parts
add_library(core STATIC
    ${WIN_SRC}/engine.cpp ${WIN_SRC}/signal.cpp ${WIN_SRC}/stations.cpp ${WIN_SRC}/store.cpp
    ${WIN_SRC}/mapfeed.cpp ${WIN_SRC}/radio.cpp
    ${WIN_SRC}/coverart.cpp src/http_curl.cpp
    src/util.cpp src/audio.cpp src/imaging.cpp src/recorder.cpp compat/winshim.cpp)
set_target_properties(core PROPERTIES CXX_STANDARD 17)
target_compile_definitions(core PUBLIC _USE_MATH_DEFINES)
# compat (windows.h stand-in) before the system; windows/src for the shared headers
target_include_directories(core PUBLIC ${CMAKE_SOURCE_DIR}/compat ${WIN_SRC} ${CMAKE_SOURCE_DIR}/src)
target_link_libraries(core PUBLIC engine PkgConfig::GTK PkgConfig::PULSE PkgConfig::CURL av jpeg_dep)

add_executable(opendial src/main.cpp ${WIN_SRC}/sigtext.cpp)
set_target_properties(opendial PROPERTIES CXX_STANDARD 17)
target_link_libraries(opendial core)
target_compile_definitions(opendial PRIVATE HIDEF_VERSION="${OPENDIAL_VERSION}")

# Cover art online: unit tests (shared with Windows); "coverart_tests --live" looks up real songs.
add_executable(coverart_tests EXCLUDE_FROM_ALL ${CMAKE_SOURCE_DIR}/../windows/tests/coverart_tests.cpp)
set_target_properties(coverart_tests PROPERTIES CXX_STANDARD 17)
target_link_libraries(coverart_tests core)

set(DATA_OUT ${CMAKE_BINARY_DIR}/data)
add_custom_command(TARGET opendial POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E make_directory ${DATA_OUT}/stations ${DATA_OUT}/fonts
    COMMAND ${CMAKE_COMMAND} -E copy_if_different ${HIDEF_CPP}/../assets/stations/fm.txt ${HIDEF_CPP}/../assets/stations/am.txt ${DATA_OUT}/stations
    COMMAND ${CMAKE_COMMAND} -E copy_if_different ${HIDEF_CPP}/../assets/usa_basemap.jpg ${DATA_OUT}
    COMMAND ${CMAKE_COMMAND} -E copy_if_different ${HIDEF_CPP}/../res/font/dseg7_classic_bold.ttf ${DATA_OUT}/fonts/DSEG7Classic-Bold.ttf
    COMMAND ${CMAKE_COMMAND} -E copy_directory ${HIDEF_CPP}/../assets/licenses ${DATA_OUT}/licenses
    COMMAND ${CMAKE_COMMAND} -E copy_if_different ${CMAKE_SOURCE_DIR}/data/opendial.png ${DATA_OUT})

# make install: /usr/bin/opendial, its data in /usr/share/opendial, the menu entry, the icon, and the
# udev rule that lets the signed-in user open an RTL-SDR
include(GNUInstallDirs)
install(TARGETS opendial RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
install(DIRECTORY ${DATA_OUT}/ DESTINATION ${CMAKE_INSTALL_DATADIR}/opendial)
install(FILES data/io.github.ferrellsl.OpenDial.desktop DESTINATION ${CMAKE_INSTALL_DATADIR}/applications)
install(FILES data/opendial.png DESTINATION ${CMAKE_INSTALL_DATADIR}/icons/hicolor/256x256/apps)
install(FILES data/60-opendial-rtlsdr.rules DESTINATION lib/udev/rules.d)
