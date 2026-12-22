#include "core/outputs.h"

namespace tono {

bool OutputTracker::Update(const std::vector<EndpointInfo>& endpoints, uint64_t nowMs) {
    std::set<std::wstring> active;
    for (const EndpointInfo& endpoint : endpoints) {
        if (endpoint.active) active.insert(endpoint.id);
    }
    const bool changed = known_ && active != active_;
    if (changed) {
        for (const std::wstring& id : active) {
            if (!active_.contains(id)) connected_[id] = nowMs;
        }
    }
    known_ = true;
    active_ = std::move(active);
    return changed;
}

bool OutputTracker::TakeJustConnected(const std::wstring& id, uint64_t nowMs) {
    const auto it = connected_.find(id);
    if (it == connected_.end()) return false;
    const bool recent = nowMs - it->second <= kJustConnectedMs;
    connected_.erase(it);
    return recent;
}

}  // namespace tono
