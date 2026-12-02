#pragma once

#include <chrono>
#include <cmath>
#include <cstdint>
#include <mutex>

namespace ManualJog {
constexpr int kReady = -5016;  // Published by the matching resident program in neutral only.
constexpr int kArm = 5, kRun = 6, kMaxTicket = 1000000;
constexpr int kHoldMs = 100, kFeedbackMs = 120, kReplyMs = 220;
constexpr int kMaxHoldMs = 1920;
using Millis = std::int64_t;
inline Millis now() {
    using namespace std::chrono;
    return duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count();
}
inline bool fresh(Millis sample, Millis t, Millis limit) {
    return sample >= 0 && t >= sample && t - sample < limit;
}
inline bool valid(int axis, int sign) { return axis >= 0 && axis < 6 && (sign == -1 || sign == 1); }
struct Press { std::uint64_t id = 0; int axis = -1, sign = 0; Millis time = -1; };

// A released mouse cannot leave a queued start or backlog of renewals in the worker thread.
class Hold {
public:
    std::uint64_t press(int axis, int sign, Millis t) {
        std::lock_guard lock(mu_);
        if (held_.id || !valid(axis, sign)) return 0;
        started_ = t;
        held_ = {++serial_, axis, sign, t};
        return held_.id;
    }
    bool renew(std::uint64_t id, Millis t) {
        std::lock_guard lock(mu_);
        if (!id || id != held_.id) return false;
        if (!fresh(held_.time, t, kHoldMs) || !fresh(started_, t, kMaxHoldMs)) { held_ = {}; return false; }
        held_.time = t;
        return true;
    }
    void clear() { std::lock_guard lock(mu_); held_ = {}; }
    Press read() const { std::lock_guard lock(mu_); return held_; }
private:
    mutable std::mutex mu_;
    Press held_;
    Millis started_ = -1;
    std::uint64_t serial_ = 0;
};

struct Feedback { bool permitted = false, still = false; int ticket = 0; double robotTime = 0; };
enum class Action { None, Arm, Pulse, Stop };
struct Command { Action action = Action::None; int axis = -1, sign = 0, ticket = 0; };

class Session {
public:
    bool active() const { return active_; }
    static bool ready(const Feedback& f) { return f.permitted && f.still && f.ticket == kReady; }
    void reset() { active_ = false; }
    Command step(const Press& p, const Feedback& f, Millis t) {
        const bool down = p.id && valid(p.axis, p.sign) && fresh(p.time, t, kHoldMs);
        if (!active_) {
            if (!p.id || p.id == used_) return {};
            used_ = p.id;  // Never start later merely because feedback recovered under a held mouse.
            if (!down || !ready(f)) return {};
            active_ = true;
            ticket_ = 0;
            poll_ = sent_ = t;
            robotTime_ = f.robotTime;
            return {Action::Arm, p.axis, p.sign};
        }
        if (p.id && p.id != used_) { used_ = p.id; return stop(); }
        if (!down || !f.permitted || f.robotTime < robotTime_ ||
            !fresh(poll_, t, kHoldMs) || !fresh(sent_, t, kReplyMs)) return stop();
        poll_ = t;
        robotTime_ = f.robotTime;
        if (!ticket_ && f.ticket == kReady) return {};
        if (f.ticket <= 0 || f.ticket > kMaxTicket) return stop();
        if (f.ticket == ticket_) return {};
        if (ticket_ && f.ticket != ticket_ % kMaxTicket + 1) return stop();
        ticket_ = f.ticket;
        sent_ = t;
        return {Action::Pulse, p.axis, p.sign, ticket_};
    }
private:
    Command stop() { reset(); return {Action::Stop}; }
    std::uint64_t used_ = 0;
    int ticket_ = 0;
    double robotTime_ = 0;
    Millis sent_ = -1, poll_ = -1;
    bool active_ = false;
};
}
