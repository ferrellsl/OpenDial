// rdssong.hpp - when the song on the screen should come from the analog's RDS, not from the HD.
//
// The HD's artist and title stay in memory when the HD goes away. On a weak signal the blend
// then plays the analog, the station plays its next song, and the screen still shows the old one
// (with its cover). Many stations tag the song in their RDS too (RT+), so once the analog has
// been playing for a while that is the better answer:
//
//   - you hear the analog (Analog only, or Auto on HD1 while the blend is on the analog), and
//   - have heard nothing else for WAIT_S seconds, so a signal that fades in and out doesn't make
//     the screen jump back and forth, and
//   - the station has tagged at least one song since the tune. From then on its RDS counts, also
//     between songs, when there is no tag: going back to the HD's old song would be wrong.
//
// It ends the moment the HD plays again. A station without any HD doesn't need this: there the
// screen shows the RDS from the start.
//
// Plain C++, no locks, no clock of its own (t = the samples' time in seconds): one thread calls it.
#pragma once

namespace rdssong {

constexpr double WAIT_S = 15.0;   // longer than a tune in Auto needs to get from the analog to the HD (~11 s)

class RdsSong {
public:
    void newTune() { *this = RdsSong(); }

    // t: seconds; analogHeard: you hear the analog now; tagged: the RDS has a song title now.
    bool tick(double t, bool analogHeard, bool tagged) {
        if (t < last_ || t - last_ > 1.0) since_ = -1;     // the demodulator was off meanwhile: start again
        last_ = t;
        if (tagged) tagged_ = true;
        if (!analogHeard) since_ = -1;
        else if (since_ < 0) since_ = t;
        return active_ = tagged_ && since_ >= 0 && t - since_ >= WAIT_S;
    }
    bool active() const { return active_; }

private:
    double last_ = 0, since_ = -1;
    bool tagged_ = false, active_ = false;
};

}  // namespace rdssong
