// Tono's automated tests: a minimal runner without dependencies.
//
//   TonoTests.exe
//
// Only the logic is tested here; nothing touches the real audio settings.

#include "core/headset.h"
#include "core/outputs.h"
#include "core/priority.h"
#include "core/settings.h"

#include <windows.h>

#include <functional>
#include <iostream>
#include <map>
#include <string>
#include <vector>

using namespace tono;

namespace {

struct TestCase {
    const char* name;
    std::function<void()> run;
};

std::vector<TestCase>& Tests() {
    static std::vector<TestCase> tests;
    return tests;
}

struct Registrar {
    Registrar(const char* name, std::function<void()> run) { Tests().push_back({name, std::move(run)}); }
};

struct Failure {
    std::string message;
};

#define TEST(name)                                  \
    static void name();                             \
    static Registrar name##_registrar(#name, name); \
    static void name()

#define CHECK(expression)                                                                                              \
    do {                                                                                                               \
        if (!(expression)) throw Failure{std::string(__FILE__) + ":" + std::to_string(__LINE__) + ": " + #expression}; \
    } while (false)

DeviceEntry Entry(const wchar_t* id, bool enabled = true) {
    DeviceEntry entry;
    entry.id = id;
    entry.name = id;
    entry.enabled = enabled;
    return entry;
}

std::function<Availability(const DeviceEntry&)> Table(std::map<std::wstring, Availability> table) {
    return [table](const DeviceEntry& entry) {
        const auto it = table.find(entry.id);
        return it == table.end() ? Availability::No : it->second;
    };
}

// What HeadsetControl 4.2.0 printed for a Logitech PRO X Wireless.
const char* kHeadsetOn = R"({
  "name": "HeadsetControl", "version": "4.2.0", "device_count": 1,
  "devices": [ { "status": "success", "device": "Logitech G PRO Series", "vendor": "Logitech",
      "product": "PRO X Wireless Gaming Headset", "id_vendor": "0x046d", "id_product": "0x0aba",
      "capabilities": [ "CAP_SIDETONE", "CAP_BATTERY_STATUS" ],
      "battery": { "status": "BATTERY_AVAILABLE", "level": 21 } } ] })";
const char* kHeadsetOff = R"({
  "devices": [ { "status": "partial", "id_vendor": "0x046d", "id_product": "0x0aba",
      "battery": { "status": "BATTERY_UNAVAILABLE", "level": -1 },
      "errors": { "battery": "Device is offline or not responding" } } ] })";
const char* kHeadsetTimeout = R"({
  "devices": [ { "status": "partial", "id_vendor": "0x046d", "id_product": "0x0aba",
      "battery": { "status": "BATTERY_UNAVAILABLE", "level": -1 },
      "errors": { "battery": "Operation timed out" } } ] })";

}  // namespace

// --- Choosing the output ------------------------------------------------------------------

TEST(ChoosesFirstAvailable) {
    const std::vector<DeviceEntry> list{Entry(L"jbl"), Entry(L"prox"), Entry(L"monitor")};
    const Choice choice = ChooseTarget(list, Table({{L"prox", Availability::Yes}, {L"monitor", Availability::Yes}}));
    CHECK(choice.decided);
    CHECK(choice.id == L"prox");
}

TEST(SkipsDisabled) {
    const std::vector<DeviceEntry> list{Entry(L"jbl", false), Entry(L"monitor")};
    const Choice choice = ChooseTarget(list, Table({{L"jbl", Availability::Yes}, {L"monitor", Availability::Yes}}));
    CHECK(choice.id == L"monitor");
}

TEST(UnknownAboveBlocksDecision) {
    // HeadsetControl did not answer for the PRO X: the monitor must not be picked.
    const std::vector<DeviceEntry> list{Entry(L"prox"), Entry(L"monitor")};
    const Choice choice = ChooseTarget(list, Table({{L"prox", Availability::Unknown}, {L"monitor", Availability::Yes}}));
    CHECK(!choice.decided);
}

TEST(UnknownBelowDoesNotMatter) {
    const std::vector<DeviceEntry> list{Entry(L"jbl"), Entry(L"prox")};
    const Choice choice = ChooseTarget(list, Table({{L"jbl", Availability::Yes}, {L"prox", Availability::Unknown}}));
    CHECK(choice.decided);
    CHECK(choice.id == L"jbl");
}

TEST(NothingAvailable) {
    const std::vector<DeviceEntry> list{Entry(L"jbl"), Entry(L"prox")};
    const Choice choice = ChooseTarget(list, Table({}));
    CHECK(choice.decided);
    CHECK(choice.id.empty());
}

TEST(FailedTestKeepsAWorkingDetection) {
    CHECK(AfterFailedTest(Detection::Automatic) == Detection::Automatic);
    CHECK(AfterFailedTest(Detection::HeadsetControl) == Detection::HeadsetControl);
    CHECK(AfterFailedTest(Detection::Manual) == Detection::Manual);
    CHECK(AfterFailedTest(Detection::Untested) == Detection::Manual);
}

// --- Telling Windows' jumps from somebody's choice --------------------------------------------

namespace {

EndpointInfo Output(const wchar_t* id, bool active = true) { return {id, id, active, true}; }

}  // namespace

TEST(OnlyOutputsTurningOnOrOffCount) {
    OutputTracker tracker;
    CHECK(!tracker.Update({Output(L"headset"), Output(L"monitor", false)}, 0));  // What there was
    CHECK(!tracker.TakeJustConnected(L"headset", 0));
    // A microphone connecting, or an output renamed: same outputs on.
    CHECK(!tracker.Update({Output(L"monitor", false), Output(L"headset")}, 1000));
    std::vector<EndpointInfo> renamed{Output(L"headset"), Output(L"monitor", false), Output(L"tv", false)};
    renamed[0].name = L"Renamed";
    CHECK(!tracker.Update(renamed, 2000));
    CHECK(tracker.Update({Output(L"headset"), Output(L"monitor")}, 3000));
    CHECK(tracker.Update({Output(L"monitor")}, 4000));
    CHECK(!tracker.TakeJustConnected(L"headset", 4000));  // It went away
}

TEST(WindowsJumpsOnceToWhatJustConnected) {
    OutputTracker tracker;
    tracker.Update({Output(L"headset")}, 0);
    tracker.Update({Output(L"headset"), Output(L"pad")}, 10'000);
    CHECK(!tracker.TakeJustConnected(L"headset", 10'100));  // Already there: a choice
    CHECK(tracker.TakeJustConnected(L"pad", 10'100));
    CHECK(!tracker.TakeJustConnected(L"pad", 10'200));  // Picked again: a choice

    // Too late, or after Tono or the user decided: a choice.
    tracker.Update({Output(L"headset")}, 20'000);
    tracker.Update({Output(L"headset"), Output(L"pad")}, 21'000);
    CHECK(!tracker.TakeJustConnected(L"pad", 21'001 + OutputTracker::kJustConnectedMs));
    tracker.Update({Output(L"headset")}, 30'000);
    tracker.Update({Output(L"headset"), Output(L"pad")}, 31'000);
    tracker.Settle();
    CHECK(!tracker.TakeJustConnected(L"pad", 31'100));
}

TEST(TheChosenMonitorMayBlink) {
    OutputTracker outputs;
    outputs.Update({Output(L"headset"), Output(L"monitor")}, 0);
    // Picked by hand; then a mode change turns it off and on again.
    CHECK(ClassifyChange(L"monitor", L"", true, outputs.TakeJustConnected(L"monitor", 100)) == DefaultChange::Choice);
    outputs.Update({Output(L"headset")}, 10'000);
    CHECK(ClassifyChange(L"headset", L"monitor", false, outputs.TakeJustConnected(L"headset", 10'000)) == DefaultChange::Fallback);
    outputs.Update({Output(L"headset"), Output(L"monitor")}, 10'400);
    CHECK(ClassifyChange(L"monitor", L"monitor", true, outputs.TakeJustConnected(L"monitor", 10'400)) == DefaultChange::Choice);
    // Not chosen, the same is a jump; and 1.5 s after connecting, a choice.
    outputs.Update({Output(L"headset")}, 20'000);
    outputs.Update({Output(L"headset"), Output(L"monitor")}, 20'400);
    CHECK(ClassifyChange(L"monitor", L"", true, outputs.TakeJustConnected(L"monitor", 20'400)) == DefaultChange::Jump);
    outputs.Update({Output(L"headset")}, 30'000);
    outputs.Update({Output(L"headset"), Output(L"monitor")}, 31'000);
    CHECK(ClassifyChange(L"monitor", L"", true, outputs.TakeJustConnected(L"monitor", 32'500)) == DefaultChange::Choice);
}

TEST(GoingBackIsAChoiceToo) {
    // The headset connects and Tono picks it; the user tries the monitor and
    // goes back. When the headset leaves, the monitor is only a fallback.
    std::wstring chosen;
    for (const wchar_t* pick : {L"monitor", L"headset"}) {
        CHECK(ClassifyChange(pick, chosen, true, false) == DefaultChange::Choice);
        chosen = pick;
    }
    CHECK(ClassifyChange(L"monitor", chosen, false, false) == DefaultChange::Fallback);
}

TEST(TheChoiceIsForgottenOnlyWhenTheUserMovesOn) {
    const auto away = [](ChosenOutput& chosen, int minutes, bool userActive) {
        for (int i = 0; i < minutes; ++i) chosen.MinuteAway(userActive);
    };
    // When it comes back and Windows goes to it.
    const auto back = [](const ChosenOutput& chosen) { return ClassifyChange(L"earbuds", chosen.Id(), true, true); };
    ChosenOutput chosen;

    // Unplugged, and four hours of work on another output.
    chosen.Pick(L"earbuds");
    away(chosen, 4 * 60, true);
    CHECK(back(chosen) == DefaultChange::Jump);

    // Eight hours asleep, with the last minute before and the first one after.
    chosen.Pick(L"earbuds");
    away(chosen, 1, true);
    away(chosen, 8 * 60, false);
    away(chosen, 1, true);
    CHECK(back(chosen) == DefaultChange::Choice);

    // Short absences do not add up.
    for (int i = 0; i < 10; ++i) {
        chosen.Seen();
        away(chosen, ChosenOutput::kForgetMinutes - 1, true);
    }
    CHECK(back(chosen) == DefaultChange::Choice);

    // The list is reordered while it is away.
    chosen.Forget();
    CHECK(back(chosen) == DefaultChange::Jump);
}

TEST(CallsGoBackOnlyAfterTheSameJump) {
    OutputTracker outputs;
    CallsTracker calls;
    outputs.Update({Output(L"headset"), Output(L"speakers")}, 0);
    calls.Update(L"headset", outputs, 0);
    outputs.Update({Output(L"headset"), Output(L"speakers"), Output(L"pad")}, 10'000);
    calls.Update(L"pad", outputs, 10'100);
    CHECK(calls.Before(L"pad") == L"headset");
    CHECK(calls.Before(L"speakers").empty() && calls.Before(L"").empty());  // Another jump, or none
    // Another output, unless it is the hands-free one of the same headphones.
    CHECK(calls.Before(L"stereo").empty() && calls.Before(L"stereo", true) == L"headset");
    // Moved by hand afterwards, even back to the same one: not ours to touch.
    calls.Update(L"speakers", outputs, 10'500);
    CHECK(calls.Before(L"pad").empty());
    calls.Update(L"pad", outputs, 12'000);
    CHECK(calls.Before(L"pad").empty());
}

// --- Keeping the list up to date ------------------------------------------------------------

TEST(HandsFreeIsRecognized) {
    CHECK(IsHandsFree(L"Auriculares con micrófono (JBL Tune Buds 2 Hands-Free)"));
    CHECK(!IsHandsFree(L"Auriculares (JBL Tune Buds 2)"));
    const wchar_t* handsFree = L"Auriculares con micrófono (2- WH-1000XM4 Hands-Free AG Audio)";
    CHECK(IsHandsFreeOf(handsFree, L"Auriculares (WH-1000XM4 Stereo)"));
    CHECK(IsHandsFreeOf(handsFree, L"Auriculares (WH-1000XM4)"));
    CHECK(!IsHandsFreeOf(handsFree, L"Auriculares (WH-1000)") && !IsHandsFreeOf(handsFree, L"Altavoces (Realtek)"));
    CHECK(!IsHandsFreeOf(L"Auriculares (WH-1000XM4)", L"Auriculares (WH-1000XM4)"));
}

TEST(VidPidFromInstanceId) {
    uint16_t vid = 0, pid = 0;
    CHECK(ParseVidPid(L"{1}.USB\\VID_046D&PID_0ABA&MI_00\\6&3B87A6D9&0&0000", vid, pid));
    CHECK(vid == 0x046d && pid == 0x0aba);
    CHECK(!ParseVidPid(L"{1}.HDAUDIO\\FUNC_01&VEN_10DE", vid, pid));
}

TEST(MergeAddsNewSkipsHandsFreeAndRebindsByName) {
    std::vector<DeviceEntry> list;
    DeviceEntry prox = Entry(L"old-prox");
    prox.name = L"Altavoces (Logitech PRO X)";
    prox.detection = Detection::HeadsetControl;
    list.push_back(prox);

    std::vector<EndpointInfo> endpoints;
    endpoints.push_back({L"new-prox", L"Altavoces (Logitech PRO X)", true, true, true, 0x046d, 0x0aba});
    endpoints.push_back({L"jbl", L"Auriculares (JBL Tune Buds 2)", true, true, true});
    endpoints.push_back({L"jbl-hf", L"Auriculares con micrófono (JBL Tune Buds 2 Hands-Free)", true, true, true});
    endpoints.push_back({L"monitor", L"VG2791R (NVIDIA High Definition Audio)", true, true, false});
    endpoints.push_back({L"iphone", L"Altavoces (iPhone Hands-Free HF Audio)", false, true, true});

    const std::vector<std::wstring> added = MergeEndpoints(list, endpoints).added;
    CHECK(list.size() == 3);
    CHECK(list[0].id == L"new-prox");  // Same name, new USB port: kept its place and settings
    CHECK(list[0].detection == Detection::HeadsetControl);
    CHECK(list[0].vid == 0x046d);
    CHECK(list[1].id == L"jbl");
    CHECK(list[1].detection == Detection::Untested);
    CHECK(list[2].id == L"monitor");
    CHECK(list[2].detection == Detection::Automatic);
    CHECK(added.size() == 2);

    // Unplugged outputs already on the list stay; nothing is added twice.
    endpoints[1].active = false;
    CHECK(MergeEndpoints(list, endpoints).added.empty());
    CHECK(list.size() == 3);
}

TEST(MovedToAnotherUsbPortKeepsItsPlace) {
    std::vector<DeviceEntry> list{Entry(L"prox-port1"), Entry(L"monitor")};
    list[0].name = L"Altavoces (Logitech PRO X)";
    list[0].detection = Detection::HeadsetControl;
    list[0].vid = 0x046d;
    list[0].pid = 0x0aba;
    std::vector<EndpointInfo> endpoints{Output(L"monitor"), {L"prox-port2", L"Altavoces (2- Logitech PRO X)", true, true, true, 0x046d, 0x0aba}};
    CHECK(MergeEndpoints(list, endpoints).added.empty());
    CHECK(list.size() == 2 && list[0].id == L"prox-port2" && list[0].detection == Detection::HeadsetControl);
    CHECK(list[0].name == L"Altavoces (2- Logitech PRO X)");

    // And from there to a third one, even if it was saved before its USB ids were known.
    list[0].vid = list[0].pid = 0;
    endpoints[1].id = L"prox-port3";
    endpoints[1].name = L"Altavoces (13- Logitech PRO X)";
    CHECK(MergeEndpoints(list, endpoints).added.empty());
    CHECK(list[0].id == L"prox-port3" && list[0].vid == 0x046d);

    // Another device with the same name is not it.
    endpoints[1].id = L"other";
    endpoints[1].pid = 0x0aaa;
    CHECK(MergeEndpoints(list, endpoints).added.size() == 1);
    CHECK(list.size() == 3 && list[0].id == L"prox-port3" && list[2].id == L"other");
}

TEST(IdenticalDevicesKeepTheirOwnPlaces) {
    const auto pad = [](const wchar_t* id, const wchar_t* name) { return EndpointInfo{id, name, true, true, true, 1, 2}; };
    std::vector<DeviceEntry> list;
    MergeEndpoints(list, {pad(L"a", L"Speakers (Pad)"), pad(L"b", L"Speakers (2- Pad)")});
    CHECK(list.size() == 2);

    // Both unplugged and one comes back on a new port: nobody knows which.
    std::vector<DeviceEntry> unsure = list;
    CHECK(MergeEndpoints(unsure, {pad(L"c", L"Speakers (3- Pad)")}).added.size() == 1);
    CHECK(unsure.size() == 3 && unsure[0].id == L"a" && unsure[1].id == L"b" && unsure[2].id == L"c");

    // One stays plugged in: only the other can have moved.
    std::vector<DeviceEntry> one = list;
    CHECK(MergeEndpoints(one, {pad(L"a", L"Speakers (Pad)"), pad(L"c", L"Speakers (3- Pad)")}).added.empty());
    CHECK(one.size() == 2 && one[0].id == L"a" && one[1].id == L"c");

    // New drivers for both: each keeps its own name and place.
    std::vector<DeviceEntry> both = list;
    CHECK(MergeEndpoints(both, {pad(L"d", L"Speakers (2- Pad)"), pad(L"c", L"Speakers (Pad)")}).added.empty());
    CHECK(both[0].id == L"c" && both[1].id == L"d");

    // Two new ones for a single entry that is gone: neither takes it.
    std::vector<DeviceEntry> single{list[0]};
    CHECK(MergeEndpoints(single, {pad(L"c", L"Speakers (2- Pad)"), pad(L"d", L"Speakers (3- Pad)")}).added.size() == 2);
    CHECK(single[0].id == L"a");
}

TEST(EqualMonitorsKeepTheirPlacesWithNewDrivers) {
    const wchar_t* dell = L"DELL (NVIDIA High Definition Audio)";
    const auto monitor = [&](const wchar_t* id) { return EndpointInfo{id, dell, true, true}; };
    const EndpointInfo speakers{L"spk", L"Speakers (Realtek)", true, true};
    std::vector<DeviceEntry> list;
    MergeEndpoints(list, {monitor(L"m1"), monitor(L"m2"), speakers});
    list[0].detection = list[1].detection = Detection::Manual;

    CHECK(MergeEndpoints(list, {speakers, monitor(L"m3"), monitor(L"m4")}).added.empty());
    CHECK(list.size() == 3 && list[0].id == L"m3" && list[1].id == L"m4" && list[0].detection == Detection::Manual);

    // The new ones may come one at a time: wait for the second.
    const MergeResult first = MergeEndpoints(list, {speakers, monitor(L"m5")}, false);
    CHECK(first.unsure && first.added.empty() && list.size() == 3 && list[0].id == L"m3");
    const MergeResult both = MergeEndpoints(list, {speakers, monitor(L"m5"), monitor(L"m6")}, false);
    CHECK(!both.unsure && both.added.empty() && list[0].id == L"m5" && list[1].id == L"m6");

    // Only one ever comes: it is added, and both others stay.
    CHECK(MergeEndpoints(list, {speakers, monitor(L"m7")}).added.size() == 1);
    CHECK(list.size() == 4 && list[0].id == L"m5" && list[1].id == L"m6" && list[3].id == L"m7");
    // From here on the list does not grow, however often the id changes.
    for (const wchar_t* id : {L"m8", L"m9", L"m10"}) CHECK(MergeEndpoints(list, {speakers, monitor(id)}).added.empty());
    CHECK(list.size() == 4 && list[3].id == L"m10");
    CHECK(MergeEndpoints(list, {speakers, monitor(L"m11"), monitor(L"m12")}).added.empty());
    CHECK(list.size() == 4);
}

TEST(OldDuplicatesDoNotBlockTheOneInUse) {
    const auto pro = [](const wchar_t* id, const wchar_t* name) { return EndpointInfo{id, name, true, true, true, 1, 2}; };
    // Saved by 1.0.4: the same headset at two ports.
    std::vector<DeviceEntry> list{Entry(L"p1"), Entry(L"monitor"), Entry(L"p2")};
    list[0].name = L"Altavoces (PRO X)";
    list[2].name = L"Altavoces (2- PRO X)";
    MergeEndpoints(list, {pro(L"p2", L"Altavoces (2- PRO X)"), Output(L"monitor")});
    CHECK(list[0].replaced && !list[2].replaced);
    DeviceEntry back;
    CHECK(ParseEntry(SerializeEntry(list[0]), back) && back == list[0]);
    CHECK(MergeEndpoints(list, {pro(L"p3", L"Altavoces (3- PRO X)"), Output(L"monitor")}).added.empty());
    CHECK(list.size() == 3 && list[0].id == L"p1" && list[2].id == L"p3");
    // Back at the first port it is itself again.
    MergeEndpoints(list, {pro(L"p1", L"Altavoces (PRO X)"), Output(L"monitor")});
    CHECK(list.size() == 3 && list[0].id == L"p1" && !list[0].replaced && list[2].replaced);
}

TEST(OutputsOfOneDeviceKeepTheirOwnPlaces) {
    const auto usb = [](const wchar_t* id, const wchar_t* name, bool active = true) { return EndpointInfo{id, name, active, true, true, 1, 2}; };
    // A DAC whose speakers are disabled in Windows: the empty optical jack is not them.
    std::vector<DeviceEntry> dac;
    MergeEndpoints(dac, {usb(L"spk", L"Speakers (DAC)"), usb(L"opt", L"Optical (DAC)", false)});
    dac[0].detection = Detection::Manual;
    CHECK(MergeEndpoints(dac, {usb(L"opt", L"Optical (DAC)", false)}).added.empty());
    CHECK(dac.size() == 1 && dac[0].id == L"spk");
    CHECK(MergeEndpoints(dac, {usb(L"spk", L"Speakers (DAC)"), usb(L"opt", L"Optical (DAC)", false)}).added.empty());
    CHECK(dac.size() == 1 && dac[0].id == L"spk" && dac[0].detection == Detection::Manual);

    // A headset whose Chat output arrives before the Game one on the list.
    std::vector<DeviceEntry> headset;
    MergeEndpoints(headset, {usb(L"game", L"Game (Arctis)")});
    CHECK(MergeEndpoints(headset, {usb(L"chat", L"Chat (Arctis)")}, false).added.size() == 1);
    CHECK(MergeEndpoints(headset, {usb(L"chat", L"Chat (Arctis)"), usb(L"game", L"Game (Arctis)")}).added.empty());
    CHECK(headset.size() == 2 && headset[0].id == L"game" && headset[1].id == L"chat");
}

TEST(DisplayNames) {
    std::vector<DeviceEntry> list{Entry(L"a"), Entry(L"b"), Entry(L"c")};
    list[0].name = L"Altavoces (2- Logitech PRO X Wireless Gaming Headset)";
    list[1].name = L"VG2791R (NVIDIA High Definition Audio)";
    list[2].name = L"MAG 274 X30MV (NVIDIA High Definition Audio)";
    CHECK(DisplayName(list[0].name, list) == L"Logitech PRO X Wireless Gaming Headset");
    CHECK(DisplayName(list[1].name, list) == L"VG2791R");
    CHECK(DisplayName(list[2].name, list) == L"MAG 274 X30MV");
    CHECK(DisplayName(L"Speakers", list) == L"Speakers");
}

TEST(MoveEntryReorders) {
    std::vector<DeviceEntry> list{Entry(L"a"), Entry(L"b"), Entry(L"c")};
    MoveEntry(list, 2, 0);
    CHECK(list[0].id == L"c" && list[1].id == L"a" && list[2].id == L"b");
    MoveEntry(list, 0, 2);
    CHECK(list[0].id == L"a" && list[2].id == L"c");
}

// --- HeadsetControl ----------------------------------------------------------------------------

TEST(HeadsetJsonOnOffTimeout) {
    auto readings = ParseHeadsetJson(kHeadsetOn);
    CHECK(readings.size() == 1);
    CHECK(readings[0].vid == 0x046d && readings[0].pid == 0x0aba);
    CHECK(readings[0].state == HeadsetState::On);
    readings = ParseHeadsetJson(kHeadsetOff);
    CHECK(readings.size() == 1 && readings[0].state == HeadsetState::Off);
    // While waking up it once timed out: that must never read as off.
    readings = ParseHeadsetJson(kHeadsetTimeout);
    CHECK(readings.size() == 1 && readings[0].state == HeadsetState::Unknown);
    CHECK(ParseHeadsetJson("").empty());
    CHECK(ParseHeadsetJson("garbage {").empty());
}

// --- Settings --------------------------------------------------------------------------------

TEST(EntryRoundTrip) {
    DeviceEntry entry = Entry(L"{0.0.0.00000000}.{2adf6346}");
    entry.name = L"Altavoces (Logitech PRO X Wireless Gaming Headset)";
    entry.enabled = false;
    entry.detection = Detection::Manual;
    entry.manualOn = false;
    entry.vid = 0x046d;
    entry.pid = 0x0aba;
    DeviceEntry back;
    CHECK(ParseEntry(SerializeEntry(entry), back));
    CHECK(back == entry);
    CHECK(!ParseEntry(L"broken", back));
}

TEST(SettingsRoundTrip) {
    const wchar_t* key = L"Software\\Tono Audio Priority Tests";
    RegDeleteTreeW(HKEY_CURRENT_USER, key);
    CHECK(!Settings::Load(key).configured);
    Settings settings;
    settings.devices = {Entry(L"a"), Entry(L"b", false)};
    settings.paused = true;
    settings.communications = true;
    CHECK(settings.Save(key));
    const Settings loaded = Settings::Load(key);
    CHECK(loaded.configured);
    CHECK(loaded.paused && loaded.communications);
    CHECK(loaded.devices.size() == 2);
    CHECK(loaded.devices[1].id == L"b" && !loaded.devices[1].enabled);
    RegDeleteTreeW(HKEY_CURRENT_USER, key);
}

TEST(EmptyListIsNotAList) {
    const wchar_t* key = L"Software\\Tono Audio Priority Tests";
    RegDeleteTreeW(HKEY_CURRENT_USER, key);
    // Paused before any output was found: the pause is kept, no list is.
    Settings settings;
    settings.paused = true;
    CHECK(settings.Save(key));
    CHECK(Settings::Load(key).paused && !Settings::Load(key).configured);
    // Everything removed by the user: the old list must not come back.
    settings.devices = {Entry(L"a")};
    settings.configured = true;
    CHECK(settings.Save(key) && Settings::Load(key).configured);
    settings.devices.clear();
    CHECK(settings.Save(key));
    CHECK(Settings::Load(key).devices.empty() && !Settings::Load(key).configured);
    RegDeleteTreeW(HKEY_CURRENT_USER, key);
}

// --- Runner ------------------------------------------------------------------------------------

int wmain() {
    SetConsoleOutputCP(CP_UTF8);
    int passed = 0, failed = 0;
    for (const auto& test : Tests()) {
        try {
            test.run();
            ++passed;
            std::cout << "PASS " << test.name << "\n";
        } catch (const Failure& failure) {
            ++failed;
            std::cout << "FAIL " << test.name << ": " << failure.message << "\n";
        } catch (const std::exception& e) {
            ++failed;
            std::cout << "FAIL " << test.name << ": exception: " << e.what() << "\n";
        }
    }
    std::cout << "\n" << passed << " passed, " << failed << " failed\n";
    return failed == 0 ? 0 : 1;
}
