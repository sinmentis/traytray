// Taskbar numbers for separate pins (pins_mod.cpp). Header-only and Windows-free so the controller tests can cover it.
// Pins follow the taskbar's role, not the physical monitor: the primary taskbar is 1, the others are 2, 3, ... from
// left to right (then top to bottom). Windows can report the same physical monitor under another device ID (other
// port, dock, wake from sleep); numbering by role keeps the pins where the user put them.
#pragma once

#include <algorithm>
#include <map>
#include <vector>

namespace tt::pins {

struct MonitorPlace {
    bool primary = false;
    long left = 0;
    long top = 0;
};

// Role number (1-based) for each monitor, in input order.
inline std::vector<int> RoleNumbers(const std::vector<MonitorPlace>& monitors) {
    std::vector<size_t> order(monitors.size());
    for (size_t i = 0; i < order.size(); i++) order[i] = i;
    std::stable_sort(order.begin(), order.end(), [&](size_t a, size_t b) {
        const MonitorPlace& x = monitors[a];
        const MonitorPlace& y = monitors[b];
        if (x.primary != y.primary) return x.primary;
        if (x.left != y.left) return x.left < y.left;
        return x.top < y.top;
    });
    std::vector<int> numbers(monitors.size());
    for (size_t k = 0; k < order.size(); k++) numbers[order[k]] = static_cast<int>(k) + 1;
    return numbers;
}

// One-time migration of a pin mask from the old numbering (one number per physical monitor, 2.6.0) to role numbers.
// oldToRole: old number -> role number for the monitors connected now. Bits of monitors that are not connected any
// more go to the primary taskbar (1), like pins without a rule.
inline unsigned MigrateMask(unsigned oldMask, const std::map<int, int>& oldToRole) {
    unsigned out = 0;
    for (int n = 1; n <= 32; n++) {
        if (!(oldMask & (1u << (n - 1)))) continue;
        auto it = oldToRole.find(n);
        int role = it != oldToRole.end() ? it->second : 1;
        if (role >= 1 && role <= 32) out |= 1u << (role - 1);
    }
    return out;
}

}  // namespace tt::pins
