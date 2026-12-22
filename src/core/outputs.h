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
    // Longer would take a quick choice of the user for it.
    static constexpr uint64_t kJustConnectedMs = 1000;

    // True when an output turned on or off since the last call. The first
    // call only learns what there is.
    bool Update(const std::vector<EndpointInfo>& endpoints, uint64_t nowMs);

    // Every output went away for a moment and came back: Windows starts over
    // choosing one, as if they had all just connected.
    void Reconnected(uint64_t nowMs);

    // True once for each output that has just connected: Windows jumps to it
    // once, so a second change to the same output is somebody's choice.
    bool TakeJustConnected(const std::wstring& id, uint64_t nowMs);

    // The same question without using up the answer.
    bool IsJustConnected(const std::wstring& id, uint64_t nowMs) const;

    // A decision was taken, by Tono or by the user: from here on every change
    // of the default output is a choice.
    void Settle() { connected_.clear(); }

private:
    bool known_ = false;
    std::set<std::wstring> active_;
    struct Connection {
        uint64_t at = 0;
        bool taken = false;
    };
    std::map<std::wstring, Connection> connected_;
};

// What a change of the default output that Tono did not make means.
enum class DefaultChange {
    Choice,    // The user, a game or SteamVR picked it: it wins over a waiting decision
    Jump,      // Windows went to an output that has just connected: Tono decides
    Fallback,  // The one in use went away: Tono decides
};
// `chosen` is the last output picked by hand. It may blink or sleep: Windows
// going back to it is still that choice, not a jump.
DefaultChange ClassifyChange(const std::wstring& now, const std::wstring& chosen, bool previousUsable, bool justConnected);

// The last output picked by hand. It is kept while that output blinks or
// sleeps, and forgotten once the user has gone on without it for a while.
class ChosenOutput {
public:
    static constexpr int kForgetMinutes = 5;

    const std::wstring& Id() const { return id_; }

    void Pick(const std::wstring& id) {
        id_ = id;
        minutesAway_ = 0;
    }

    void Forget() { Pick(L""); }

    // It is around: whatever time it was away no longer counts.
    void Seen() { minutesAway_ = 0; }

    // Call it for every minute the output is away. Minutes with nobody at the
    // PC do not count: then the output is asleep like everything else.
    void MinuteAway(bool userActive) {
        if (userActive && ++minutesAway_ >= kForgetMinutes) Forget();
    }

private:
    std::wstring id_;
    int minutesAway_ = 0;
};

// Remembers where calls were before Windows took them to an output that has
// just connected, to put them back if Tono undoes that jump. A move at any
// other time is somebody's choice and forgets it.
class CallsTracker {
public:
    // `calls` is the default communications output now.
    void Update(const std::wstring& calls, const OutputTracker& outputs, uint64_t nowMs);

    const std::wstring& Now() const { return calls_; }

    // Where calls belong once the sound leaves `jumpedTo`; empty: leave them.
    // `handsFree`: they went to the hands-free output of those headphones.
    std::wstring Before(const std::wstring& jumpedTo, bool handsFree = false) const {
        return !jumpedTo.empty() && (calls_ == jumpedTo || handsFree) ? before_ : L"";
    }

    void Forget() { before_.clear(); }

private:
    std::wstring calls_;
    std::wstring before_;
};

}  // namespace tono
