#pragma once
#include <cstdint>
#include <memory>
#include <optional>

namespace lume::platform::windows::control_center {
enum class NetworkLink { Offline, Wifi, Ethernet };

// Track the physical link under a VPN. A local cable without a gateway
// remains a connection, but cannot displace a routed Wi-Fi connection.
struct NetworkSelection {
    bool wifi = false, ethernet = false;
    NetworkLink routed = NetworkLink::Offline;
    std::uint64_t bestCost = 0;

    void Consider(NetworkLink link, bool hardware, bool connected,
                  std::optional<std::uint64_t> defaultCost) {
        if (!hardware || !connected || link == NetworkLink::Offline) return;
        if (link == NetworkLink::Ethernet) ethernet = true;
        else wifi = true;
        if (defaultCost && (routed == NetworkLink::Offline || *defaultCost < bestCost ||
                            (*defaultCost == bestCost && link == NetworkLink::Ethernet))) {
            routed = link;
            bestCost = *defaultCost;
        }
    }
    NetworkLink Active() const {
        if (routed != NetworkLink::Offline) return routed;
        if (wifi) return NetworkLink::Wifi;
        return ethernet ? NetworkLink::Ethernet : NetworkLink::Offline;
    }
};

// Shared by all visible status surfaces. Network notifications update
// the snapshot off the UI thread; existing status ticks consume it.
class NetworkStatus {
public:
    NetworkLink Read();
    void Reset() { monitor_.reset(); }
private:
    struct Monitor;
    std::shared_ptr<Monitor> monitor_;
};
} // namespace lume::platform::windows::control_center
