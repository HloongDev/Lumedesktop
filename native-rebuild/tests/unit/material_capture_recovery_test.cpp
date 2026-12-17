#include "platform/windows/material/capture_recovery.h"
#include <cstdlib>
#include <iostream>

namespace {
using Recovery = lume_glass::CaptureRecovery<int>;
constexpr lume_glass::CaptureTarget target{1, 2, 3, 4};
constexpr std::uint32_t invalid = 0xc000000du, unavailable = 0x80080005u, transient = 0x80004005u;
void Check(bool condition, const char* message) {
    if (!condition) {
        std::cerr << "FAIL: " << message << '\n';
        std::exit(1);
    }
}
}

int main() {
    lume_glass::CaptureActivity activity;
    unsigned checks = 0;
    for (std::uint64_t now = 0; now < 60000; ++now) {
        if (!activity.Delay(now)) {
            ++checks;
            activity.NoSource(now);
        }
    }
    Check(checks == 60, "a flood of notifications cannot spin a transparent scene");
    activity.Resume();
    Check(!activity.Delay(59001), "resume bypasses the fallback wait");
    activity.locked = true;
    activity.displayOff = true;
    activity.locked = false;
    Check(activity.Paused(), "unlock does not override display power state");
    activity.displayOff = false;
    activity.suspended = true;
    Check(activity.Paused(), "sleep suspends work without a display notification");
    activity.suspended = false;
    Check(!activity.Paused(), "active session resumes work");
    for (const auto error : {invalid, 0xd000000du, 0x80070057u, 0x80070006u, 0x80070005u, 0x80070578u, transient}) {
        Recovery policy;
        unsigned attempts = 0;
        for (std::uint64_t now = 0; now < 600000; now += 25) {
            for (int widget = 0; widget < 5; ++widget) {
                if (!policy.CanStart(1, target, now)) continue;
                policy.Starting(1);
                ++attempts;
                const auto failure = policy.Failed(1, target, error, now);
                Check(failure.count == attempts && failure.error == error, "the retry budget survives capture destruction");
            }
            policy.Prune([](int) { return true; });
        }
        Check(attempts == (error == transient ? 8u : 2u), "replaying ten minutes of failures stops on budget");
        Check(policy.CanStart(2, target, 600001), "a bad source cannot disable other windows");
        auto changed = target;
        ++changed.style;
        Check(policy.CanStart(1, changed, 600001), "style change permits a new probe");
    }
    Recovery policy;
    std::uint64_t now = 11;
    for (const unsigned delay : {1000, 2000, 4000, 8000, 16000, 30000, 60000}) {
        const auto failure = policy.Failed(1, target, transient, now);
        Check(failure.retryAt == now + delay, "transient failures back off");
        now += delay;
        Check(!policy.CanStart(1, target, now - 1) && policy.CanStart(1, target, now), "retry deadline is inclusive");
        policy.Starting(1);
        // A session that fails in the first dequeue still counts.
    }
    policy.FrameReady(1);
    Check(policy.Failed(1, target, invalid, now).count == 1, "usable pixels restore the source budget");
    policy.Prune([](int) { return false; });
    Check(policy.CanStart(1, target, now), "destroyed window releases its retry history");
    policy.Failed(1, target, invalid, now);
    auto reused = target;
    ++reused.process;
    Check(policy.CanStart(1, reused, now), "a recycled HWND is a different target");

    for (const auto rpc : {unavailable, 0x80010108u, 0x800706bau}) {
        Recovery outage;
        unsigned starts = 0;
        for (std::uint64_t tick = 0; tick < 600000; tick += 250) {
            for (int window = 1; window <= 5; ++window) {
                if (!outage.CanStart(window, target, tick)) continue;
                outage.Starting(window);
                ++starts;
                outage.Failed(window, target, rpc, tick);
            }
            outage.Prune([](int) { return true; });
        }
        Check(starts == 3, "five different windows share three attempts during a ten-minute service outage");

        Recovery service;
        service.Failed(1, target, rpc, 100);
        service.Failed(2, target, rpc, 101); // an already outstanding call
        service.Prune([](int) { return false; });
        Check(!service.CanStart(3, target, 30099), "RPC cooldown covers every target, even after pruning");
        Check(service.CanStart(3, target, 30100), "one probe is admitted after thirty seconds");
        service.Starting(3);
        Check(!service.CanStart(4, target, 30101), "workers do not stampede the recovering service");
        service.FrameReady(5);
        Check(!service.CanStart(4, target, 30102), "cached frames cannot reset a service failure");
        service.Failed(3, target, rpc, 30103);
        Check(!service.CanStart(4, target, 90102) && service.CanStart(4, target, 90103), "second outage waits a minute");
        service.Starting(4);
        Check(service.Failed(4, target, rpc, 90104).Stopped(), "third failed probe stops automatic activation");
        Check(!service.CanStart(5, target, 10000000), "service circuit stays open");
        service.Reset();
        Check(service.CanStart(5, target, 10000000), "display or resume generation can recover");
        service.Failed(5, target, rpc, 10000000);
        Check(service.CanStart(6, target, 10030000), "the next probe waits for the reset budget");
        service.Starting(6);
        service.FrameReady(6);
        Check(service.CanStart(7, target, 10030000), "a successful probe restores other windows");
        Check(service.Failed(7, target, rpc, 10040000).count == 1, "new outage gets a fresh service budget");
        Check(service.CanStart(8, target, 10070000), "another probe is due");
        service.Starting(8);
        service.Retired(8);
        Check(service.CanStart(9, target, 10070000), "retiring a probe cannot wedge recovery");
        service.Starting(9);
        Check(service.Failed(9, target, rpc, 10070001).count == 2, "first dequeue failure retains the service budget");
    }
    Check(policy.Failed(1, target, 0x80070422u, now).Stopped() && !policy.CanStart(2, target, now+1),
          "disabled service stops all activations immediately");
    std::cout << "PASS material capture retry budgets, cooldown, single probe and recovery\n";
}
