#include "core/priority.h"

#include <algorithm>
#include <cwctype>
#include <utility>

namespace tono {

Detection AfterFailedTest(Detection before) { return before == Detection::Untested ? Detection::Manual : before; }

Choice ChooseTarget(const std::vector<DeviceEntry>& entries, const std::function<Availability(const DeviceEntry&)>& available) {
    for (const DeviceEntry& entry : entries) {
        if (!entry.enabled) continue;
        switch (available(entry)) {
            case Availability::Yes: return {true, entry.id};
            case Availability::Unknown: return {false, {}};
            case Availability::No: break;
        }
    }
    return {true, {}};
}

bool IsHandsFree(const std::wstring& name) {
    std::wstring lower = name;
    std::transform(lower.begin(), lower.end(), lower.begin(), [](wchar_t c) { return static_cast<wchar_t>(std::towlower(c)); });
    return lower.find(L"hands-free") != std::wstring::npos || lower.find(L"handsfree") != std::wstring::npos;
}

bool ParseVidPid(const std::wstring& instanceId, uint16_t& vid, uint16_t& pid) {
    std::wstring upper = instanceId;
    std::transform(upper.begin(), upper.end(), upper.begin(), [](wchar_t c) { return static_cast<wchar_t>(std::towupper(c)); });
    const auto hex = [&upper](const wchar_t* tag, uint16_t& value) {
        const size_t at = upper.find(tag);
        if (at == std::wstring::npos || at + 8 > upper.size()) return false;
        try {
            size_t used = 0;
            const unsigned long parsed = std::stoul(upper.substr(at + 4, 4), &used, 16);
            if (used != 4) return false;
            value = static_cast<uint16_t>(parsed);
            return true;
        } catch (...) {
            return false;
        }
    };
    uint16_t v = 0, p = 0;
    if (!hex(L"VID_", v) || !hex(L"PID_", p)) return false;
    vid = v;
    pid = p;
    return true;
}

namespace {

// Drops the number Windows puts before the device when it meets another one
// or another USB port: "Altavoces (2- PRO X)" -> "Altavoces (PRO X)".
std::wstring WithoutNumber(std::wstring name) {
    const size_t open = name.find(L'(');
    if (open == std::wstring::npos) return name;
    size_t end = open + 1;
    while (end < name.size() && std::iswdigit(name[end])) ++end;
    if (end > open + 1 && name.compare(end, 2, L"- ") == 0) name.erase(open + 1, end + 2 - (open + 1));
    return name;
}

// The device part of a name: "Altavoces (2- PRO X)" -> "PRO X"; empty when there are no parentheses.
std::wstring DevicePart(const std::wstring& name) {
    const std::wstring plain = WithoutNumber(name);
    const size_t open = plain.find(L'(');
    if (open == std::wstring::npos || plain.back() != L')') return {};
    return plain.substr(open + 1, plain.size() - open - 2);
}

enum class Match { SameName, SameNameAnyNumber, SameUsbDevice };

// Whether `endpoint` can be the output of `entry` under a new id.
bool Fits(const DeviceEntry& entry, const EndpointInfo& endpoint, Match match) {
    const bool bothUsb = entry.vid && endpoint.vid;
    if (bothUsb && (entry.vid != endpoint.vid || entry.pid != endpoint.pid)) return false;
    switch (match) {
        case Match::SameName: return entry.name == endpoint.name;
        case Match::SameNameAnyNumber: return WithoutNumber(entry.name) == WithoutNumber(endpoint.name);
        // Renamed in Windows, which the new port does not know. The device part
        // still has to match: cheap adapters share their USB ids.
        case Match::SameUsbDevice:
            return bothUsb && !DevicePart(entry.name).empty() && DevicePart(entry.name) == DevicePart(endpoint.name);
    }
    return false;
}

}  // namespace

std::vector<std::wstring> MergeEndpoints(std::vector<DeviceEntry>& entries, const std::vector<EndpointInfo>& endpoints) {
    const auto findId = [&entries](const std::wstring& id) {
        return std::find_if(entries.begin(), entries.end(), [&id](const DeviceEntry& e) { return e.id == id; });
    };
    const auto known = [&endpoints](const std::wstring& id) {
        return std::any_of(endpoints.begin(), endpoints.end(), [&id](const EndpointInfo& e) { return e.id == id && e.present; });
    };

    // Entries whose output is gone take over its new id, the surest matches first.
    for (const Match match : {Match::SameName, Match::SameNameAnyNumber, Match::SameUsbDevice}) {
        std::vector<std::pair<DeviceEntry*, const EndpointInfo*>> moved;
        for (DeviceEntry& entry : entries) {
            if (known(entry.id)) continue;
            const EndpointInfo* only = nullptr;
            size_t fitting = 0;
            for (const EndpointInfo& endpoint : endpoints) {
                if (!endpoint.present || IsHandsFree(endpoint.name) || findId(endpoint.id) != entries.end()) continue;
                if (!Fits(entry, endpoint, match)) continue;
                only = &endpoint;
                ++fitting;
            }
            if (fitting != 1) continue;
            const auto rivals = std::count_if(entries.begin(), entries.end(), [&](const DeviceEntry& other) {
                return !known(other.id) && Fits(other, *only, match);
            });
            if (rivals == 1) moved.emplace_back(&entry, only);
        }
        for (const auto& [entry, endpoint] : moved) entry->id = endpoint->id;
    }

    std::vector<std::wstring> added;
    for (const EndpointInfo& endpoint : endpoints) {
        if (!endpoint.present || IsHandsFree(endpoint.name)) continue;
        if (auto it = findId(endpoint.id); it != entries.end()) {
            it->name = endpoint.name;
            if (endpoint.vid) {
                it->vid = endpoint.vid;
                it->pid = endpoint.pid;
            }
            continue;
        }
        // Only outputs that are on right now are worth asking about.
        if (!endpoint.active) continue;
        DeviceEntry entry;
        entry.id = endpoint.id;
        entry.name = endpoint.name;
        entry.detection = endpoint.needsTest ? Detection::Untested : Detection::Automatic;
        entry.vid = endpoint.vid;
        entry.pid = endpoint.pid;
        entries.push_back(entry);
        added.push_back(endpoint.id);
    }
    return added;
}

namespace {

std::wstring LabelPart(const std::wstring& name) {
    const size_t open = name.find(L'(');
    std::wstring label = open == std::wstring::npos ? name : name.substr(0, open);
    while (!label.empty() && label.back() == L' ') label.pop_back();
    return label;
}

}  // namespace

std::wstring DisplayName(const std::wstring& name, const std::vector<DeviceEntry>& all) {
    const std::wstring device = DevicePart(name);
    if (device.empty()) return name;
    const bool shared = std::any_of(all.begin(), all.end(), [&](const DeviceEntry& e) {
        return e.name != name && DevicePart(e.name) == device;
    });
    if (!shared) return device;
    const std::wstring label = LabelPart(name);
    return label.empty() ? name : label;
}

void MoveEntry(std::vector<DeviceEntry>& entries, size_t from, size_t to) {
    if (from >= entries.size() || to >= entries.size() || from == to) return;
    DeviceEntry entry = std::move(entries[from]);
    entries.erase(entries.begin() + static_cast<std::ptrdiff_t>(from));
    entries.insert(entries.begin() + static_cast<std::ptrdiff_t>(to), std::move(entry));
}

}  // namespace tono
