#pragma once

#include "core/priority.h"

#include <cstdint>
#include <map>
#include <set>
#include <string>
#include <vector>

namespace tono {

// Remembers which outputs are on, for two questions: did that really change
// (microphones and renames also send notifications), and is a new default
// output just Windows jumping to one that has this moment connected?
class OutputTracker {
public:
    // Windows switches to a new output right after it connects, or not at all.
    static constexpr uint64_t kJustConnectedMs = 5000;

    // True when an output turned on or off since the last call. The first
    // call only learns what there is.
    bool Update(const std::vector<EndpointInfo>& endpoints, uint64_t nowMs);

    // True once for each output that has just connected: Windows jumps to it
    // once, so a second change to the same output is somebody's choice.
    bool TakeJustConnected(const std::wstring& id, uint64_t nowMs);

    // A decision was taken, by Tono or by the user: from here on every change
    // of the default output is a choice.
    void Settle() { connected_.clear(); }

private:
    bool known_ = false;
    std::set<std::wstring> active_;
    std::map<std::wstring, uint64_t> connected_;  // When each one turned on
};

}  // namespace tono
