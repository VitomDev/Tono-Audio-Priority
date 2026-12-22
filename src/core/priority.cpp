#include "core/priority.h"

#include <algorithm>
#include <cwctype>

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

// Whether `endpoint` can be the output of `entry` under a new id. Only the same
// name will do: one device can have several outputs, each with its own place.
bool Fits(const DeviceEntry& entry, const EndpointInfo& endpoint, bool exactName) {
    if (entry.vid && endpoint.vid && (entry.vid != endpoint.vid || entry.pid != endpoint.pid)) return false;
    return exactName ? entry.name == endpoint.name : WithoutNumber(entry.name) == WithoutNumber(endpoint.name);
}

}  // namespace

MergeResult MergeEndpoints(std::vector<DeviceEntry>& entries, const std::vector<EndpointInfo>& endpoints, bool settled) {
    const auto findId = [&entries](const std::wstring& id) {
        return std::find_if(entries.begin(), entries.end(), [&id](const DeviceEntry& e) { return e.id == id; });
    };
    const auto known = [&endpoints](const std::wstring& id) {
        return std::any_of(endpoints.begin(), endpoints.end(), [&id](const EndpointInfo& e) { return e.id == id && e.present; });
    };
    const auto isNew = [&](const EndpointInfo& e) { return e.present && !IsHandsFree(e.name) && findId(e.id) == entries.end(); };

    // Entries whose output is gone take over the id of a new one like it. The
    // same name first, then without the number, which changes with the USB port.
    MergeResult result;
    for (const bool exactName : {true, false}) {
        for (const EndpointInfo& endpoint : endpoints) {
            if (!isNew(endpoint)) continue;
            std::vector<const EndpointInfo*> arrived;
            for (const EndpointInfo& other : endpoints) {
                const bool alike = other.vid == endpoint.vid && other.pid == endpoint.pid &&
                                   (exactName ? other.name == endpoint.name : WithoutNumber(other.name) == WithoutNumber(endpoint.name));
                if (alike && isNew(other)) arrived.push_back(&other);
            }
            std::vector<DeviceEntry*> missing, recent, old;
            for (DeviceEntry& entry : entries) {
                if (known(entry.id) || !Fits(entry, endpoint, exactName)) continue;
                missing.push_back(&entry);
                (entry.replaced ? old : recent).push_back(&entry);
            }
            if (missing.empty()) continue;
            // As many as are missing: they are those, in the same order. With
            // different names only a single one is sure.
            const std::vector<DeviceEntry*>* taken = nullptr;
            if (arrived.size() == recent.size()) taken = &recent;
            else if (arrived.size() == missing.size()) taken = &missing;
            if (taken && !exactName && arrived.size() > 1) taken = nullptr;
            if (!taken && !exactName) {
                // Nobody knows which one it is. More may be on their way; if
                // not, a leftover is used again rather than adding one more.
                if (settled) taken = &old;
                else result.unsure = true;
            }
            if (!taken) continue;
            for (size_t i = 0; i < std::min(arrived.size(), taken->size()); ++i) (*taken)[i]->id = arrived[i]->id;
        }
    }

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
        if (!settled && std::any_of(entries.begin(), entries.end(), [&](const DeviceEntry& e) { return !known(e.id) && Fits(e, endpoint, false); })) {
            continue;  // Unsure: not yet
        }
        DeviceEntry entry;
        entry.id = endpoint.id;
        entry.name = endpoint.name;
        entry.detection = endpoint.needsTest ? Detection::Untested : Detection::Automatic;
        entry.vid = endpoint.vid;
        entry.pid = endpoint.pid;
        entries.push_back(entry);
        result.added.push_back(endpoint.id);
    }

    // An entry missing while another like it is around is most likely what that
    // one left behind at another port. It stays: it may also be a second device.
    for (DeviceEntry& entry : entries) {
        if (known(entry.id)) {
            entry.replaced = false;
        } else if (settled) {
            entry.replaced = entry.replaced || std::any_of(endpoints.begin(), endpoints.end(), [&](const EndpointInfo& e) {
                return !isNew(e) && e.present && Fits(entry, e, false);
            });
        }
    }
    return result;
}

namespace {

// The device part of a name: "Altavoces (2- PRO X)" -> "PRO X"; empty when there are no parentheses.
std::wstring DevicePart(const std::wstring& name) {
    const std::wstring plain = WithoutNumber(name);
    const size_t open = plain.find(L'(');
    if (open == std::wstring::npos || plain.back() != L')') return {};
    return plain.substr(open + 1, plain.size() - open - 2);
}

std::wstring LabelPart(const std::wstring& name) {
    const size_t open = name.find(L'(');
    std::wstring label = open == std::wstring::npos ? name : name.substr(0, open);
    while (!label.empty() && label.back() == L' ') label.pop_back();
    return label;
}

}  // namespace

bool IsHandsFreeOf(const std::wstring& handsFree, const std::wstring& name) {
    if (!IsHandsFree(handsFree) || IsHandsFree(name)) return false;
    const auto device = [](const std::wstring& full) {
        const std::wstring part = DevicePart(full);
        return part.empty() ? full : part;
    };
    // "WH-1000XM4 Stereo" or just "WH-1000XM4", and "WH-1000XM4 Hands-Free AG Audio".
    std::wstring stereo = device(name);
    if (stereo.ends_with(L" Stereo")) stereo.resize(stereo.size() - 7);
    return !stereo.empty() && device(handsFree).starts_with(stereo + L" Hands-Free");
}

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
