OpenDial for Linux
==================

Hybrid digital (HD Radio) and analog FM/AM radio for an RTL-SDR dongle, or a SpyServer on the network.

Run it:   ./opendial

Needs GTK 3 and PulseAudio or PipeWire (every desktop has them). For the symbols on its buttons,
install the Noto fonts if your distribution doesn't have them already
(Debian/Ubuntu: sudo apt install fonts-noto-core fonts-noto-color-emoji).

RTL-SDR without root: copy the udev rule once, then unplug the dongle and plug it in again:

    sudo cp 60-opendial-rtlsdr.rules /etc/udev/rules.d/
    sudo udevadm control --reload-rules

(If the rtl-sdr package is installed, its own rule already does this.)

Menu entry (optional): copy share/applications/io.github.ferrellsl.OpenDial.desktop to
~/.local/share/applications and share/icons/hicolor/256x256/apps/opendial.png to
~/.local/share/icons/hicolor/256x256/apps, and set Exec= to the full path of bin/opendial.

Settings: ~/.config/opendial   Logos, radar, log: ~/.local/share/opendial   Recordings: ~/Music/OpenDial

https://github.com/ferrellsl/OpenDial  -  GPL-3.0 (see share/opendial/licenses)
