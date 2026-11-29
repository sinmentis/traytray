// identifyMonitors: large numbered overlay on every connected monitor.
#pragma once
#include <vector>

#include "monitors.h"

namespace tt {

void ShowIdentifyOverlays(const std::vector<Monitor>& monitors, unsigned ms);

}  // namespace tt
