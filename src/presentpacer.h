// When the presenter presents for a game that isn't to wait for it, and presents wait for the
// refresh all the same (at vblanks, for a game that only blits to its primary; or without vsync,
// on Vulkan without an immediate mode on that display: DXVK then queues the frames, one a
// refresh). Two a refresh, as elsewhere, each held the device's lock for half of one, and the
// game's Direct3D calls with it (6 ms of every 12 at 85 Hz; a game that locks its target each
// frame ran at the refresh rate); a little over a refresh apart, one refresh in ten had no new
// frame, and the picture juddered. So: one a refresh, on a schedule a little faster than the
// refresh, which each wait felt puts back. A frame is then always queued ahead of the refresh,
// and no present waits long. Times in any one unit; no Windows here (tools/san_pixels.sh runs it
// against a queue).
#pragma once

#include <algorithm>
#include <cstdint>

namespace dd2d9 {

class PresentPacer {
public:
    bool Waits() const { return waits_; }  // presents were found to wait: Next's schedule applies
    void Reset() { *this = PresentPacer(); }

    // When the next present is due, now or later, a refresh being `period`. After one that came
    // late they come closer together until the queue has caught up (one waits again).
    int64_t Next(int64_t now, int64_t period) {
        due_ += behind_ ? period * 3 / 4 : period - period / 64;
        if (now > due_ + period / 4) {
            behind_ = true;
            due_ = now;
        }
        return due_;
    }

    // A present made from `from` to `to`. True: from this one on, presents are taken to wait.
    bool Presented(int64_t from, int64_t to, int64_t period) {
        const int64_t took = to - from;
        if (!waits_) {
            slow_ = took > period / 8 ? slow_ + 1 : std::max(slow_ - 1, 0);
            if (slow_ < 6) return false;
            waits_ = true;
            due_ = to;
            return true;
        }
        // What a present takes in any case (a busy GPU's) isn't the refresh's: the least the last
        // ones took. Put back by a little more than the wait, so that a wait all of them had
        // goes too.
        took_[at_++ % kLast] = took;
        const int64_t cost = *std::min_element(took_, took_ + std::min(at_, kLast));
        if (took - cost > period / 32) {
            due_ += took - cost + period / 32;
            behind_ = false;
        }
        return false;
    }

private:
    bool waits_ = false, behind_ = false;
    int slow_ = 0;  // the presents that waited lately
    int64_t due_ = 0;
    static constexpr unsigned kLast = 16;
    int64_t took_[kLast] = {};
    unsigned at_ = 0;
};

}  // namespace dd2d9
