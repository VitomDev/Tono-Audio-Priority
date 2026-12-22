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
            if (!active_.contains(id)) connected_[id] = {nowMs};
        }
    }
    known_ = true;
    active_ = std::move(active);
    return changed;
}

void OutputTracker::Reconnected(uint64_t nowMs) {
    for (const std::wstring& id : active_) connected_[id] = {nowMs};
}

bool OutputTracker::TakeJustConnected(const std::wstring& id, uint64_t nowMs) {
    const auto it = connected_.find(id);
    if (it == connected_.end() || it->second.taken) return false;
    it->second.taken = true;
    return IsJustConnected(id, nowMs);
}

bool OutputTracker::IsJustConnected(const std::wstring& id, uint64_t nowMs) const {
    const auto it = connected_.find(id);
    return it != connected_.end() && nowMs - it->second.at <= kJustConnectedMs;
}

DefaultChange ClassifyChange(const std::wstring& now, const std::wstring& chosen, bool previousUsable, bool justConnected) {
    if (!now.empty() && now == chosen) return DefaultChange::Choice;
    if (justConnected) return DefaultChange::Jump;
    return previousUsable ? DefaultChange::Choice : DefaultChange::Fallback;
}

void CallsTracker::Update(const std::wstring& calls, const OutputTracker& outputs, uint64_t nowMs) {
    if (calls == calls_) return;
    if (!outputs.IsJustConnected(calls, nowMs)) {
        before_.clear();
    } else if (before_.empty()) {  // Several jumps in a row: from the first one
        before_ = calls_;
    }
    calls_ = calls;
}

}  // namespace tono
