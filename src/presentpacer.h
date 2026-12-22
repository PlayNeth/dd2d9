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
        if (!started_) {
            started_ = true;
            return due_ = now + period;  // (the queue has room by then)
        }
        due_ += behind_ ? period * 3 / 4 : period - period / 64;
        if (now > due_ + period / 4) {
            behind_ = true;
            due_ = now;
        }
        return due_;
    }

    // Whether Presented's `wait` is wanted, not only `call`: found out after the call, which
    // costs the presenter some looks at the GPU (Gpu::PresentWaited).
    bool WantsWait() const { return waits_ ? !inCall_ : !busy_; }

    // A present whose call took `call`, and which waited `wait` in all, the time after the call
    // too. True: from this one on, presents are taken to wait.
    bool Presented(int64_t call, int64_t wait, int64_t period) {
        // (Added up, less an eighth of a refresh each: every other one may wait a whole refresh
        // and the ones between not at all.)
        const auto add = [period](int64_t sum, int64_t t) {
            return std::max<int64_t>(sum + std::min(t, period) - period / 8, 0);
        };
        if (!waits_ || !inCall_) {
            // The calls say it best, and first: a GPU slow with every frame makes the time after
            // them look like a wait too, for which more is asked.
            waitedInCall_ = add(waitedInCall_, call);
            if (busy_) busy_--;
            else if (!waits_) waited_ = add(waited_, std::max(call, wait));
            const bool known = waits_;
            if (waitedInCall_ >= 2 * period) {
                waits_ = inCall_ = true;
                at_ = 0;
                return !known;
            }
            if (!waits_) return waits_ = waited_ >= 8 * period;
        }
        // Some of it isn't the refresh's (the presenter's looks are a quarter of a millisecond
        // apart, and the GPU's drawing may be in it), and varies: the refresh's wait is what
        // the last few all had more than the least of late (in the call: this one alone). Put
        // back by a little more than it, so that a wait all of them had goes too.
        const int64_t took = inCall_ ? call : wait;
        took_[at_++ % kLast] = took;
        since_++;
        const unsigned few = inCall_ || behind_ ? 1 : kFew;  // (catching up: at once, each wait is a quarter longer)
        if (since_ < few) return false;
        int64_t late = took, least = took, sum = took;
        for (unsigned i = 1; i < std::min(at_, kLast); i++) {
            const int64_t t = took_[(at_ - 1 - i) % kLast];
            sum += t;
            least = std::min(least, t);
            if (i < few) late = std::min(late, t);
        }
        // One a refresh, and they still take long to go through: it wasn't the refresh they waited
        // for, but a GPU busy with every frame. As before, then, and the time after the calls
        // not looked at again for some seconds.
        if (!inCall_ && at_ >= kLast && sum > period * 3 / 8 * int64_t(kLast)) {
            Reset();
            busy_ = 1000;
            return false;
        }
        if (late - least > period / 32) {
            due_ += late - least + period / 32;
            behind_ = false;
            since_ = 0;
        }
        return false;
    }

private:
    bool waits_ = false, started_ = false, behind_ = false;
    bool inCall_ = false;  // ...and in Present itself
    int64_t waited_ = 0, waitedInCall_ = 0;  // before waits_: see Presented
    unsigned busy_ = 0;  // presents until the time after the calls is looked at again
    int64_t due_ = 0;
    static constexpr unsigned kLast = 32, kFew = 3;
    int64_t took_[kLast] = {};     // the last presents' `call` or `wait`
    unsigned at_ = 0, since_ = 0;  // presents in took_; since the schedule was put back
};

}  // namespace dd2d9
