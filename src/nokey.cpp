// Kerosene - No Key Needed: vehicles start without the Key Cloner (0.10.1, Gamen0ut, pull request #54).
//
// In GTA VI a modern car you didn't buy asks for "Clone Key" and its engine won't start until you clone it, and the
// Key Cloner only comes with the story (chapter 3). Spawned cars are such cars. What stops them is the car itself:
// its lock state and two immobilizer bits in its powertrain flags (component 18 +0x10, bits 12 and 13), not an item
// you carry (owning the car, forcing the engine on or giving the cloner item changed nothing; research/vehicles).
//
// The fix, as oakboat/gta6master (MIT, src/vehicle_spawn.cpp) and VISE (MIT, unlock_and_clear_hotwire) do it:
//   SET_VEHICLE_DOORS_LOCKED(vehicle, 1)   lock state 1 = unlocked
//   0xE0EF4FFB6A7C23C7(vehicle, FALSE)     clears immobilizer bit 13 (0x2000)
//   0xEF7185CF3B34C7C6(vehicle, FALSE)     clears bit 12 (0x1000)
// Checked in game on 1.0.2.1 (larp, before chapter 3, Gamen0ut): an Invetero Coquette D10 lost "Clone Key" and started.
//
// Every vehicle Kerosene spawns is unlocked (Vehicle Spawner > No Key Needed, on by default), again 1 s and 4 s later
// in case the game locks it after its first frames; Vehicle > Fuel & Keys > Unlock (No Key) does it for the car you're in.
// The calls run on the UI fiber (vehicles::tick, menu actions).
#include "kerosene.h"

#include <algorithm>

namespace vnokey {
namespace {
constexpr uint64_t kSetLockState = 0xF8A2AA2669087595ull;  // SET_VEHICLE_DOORS_LOCKED (vehicle, state)
constexpr uint64_t kImmobilizerA = 0xE0EF4FFB6A7C23C7ull;  // (vehicle, BOOL): FALSE clears bit 13
constexpr uint64_t kImmobilizerB = 0xEF7185CF3B34C7C6ull;  // (vehicle, BOOL): FALSE clears bit 12
constexpr uint64_t kEngineOn = 0x3465D18749B305EBull;     // SET_VEHICLE_ENGINE_ON (vehicle, on, instantly, ?)
constexpr uint64_t kUndriveable = 0x8EC5D56B9177B454ull;   // SET_VEHICLE_UNDRIVEABLE (vehicle, BOOL)
constexpr int kUnlocked = 1;
constexpr double kAgain[] = {0.0, 1.0, 4.0};                // seconds after the spawn
constexpr double kPumpAgain = 0.5;                          // seconds between Break Fuel Pump re-asserts
constexpr size_t kMaxJobs = 64;

struct Job {
    Vehicle v;
    double born = 0;
    int next = 0;  // index into kAgain
};
std::vector<Job> g_jobs;
Vehicle g_pump;      // the car with a cut fuel pump: engine off and undriveable, kept that way
double g_pumpAt = 0;  // next re-assert
bool g_on = true;
}  // namespace

bool supported() {
    return game::nativeOk(kSetLockState) && game::nativeOk(kImmobilizerA) && game::nativeOk(kImmobilizerB);
}

// Break Fuel Pump (0.15.6): the same two calls Nexus Toolkit's Stop Traffic (EMP) uses on every car it hits
// (extras/cars.h in VI-Nexus/Mission-Control, its 20 s timer left out): SET_VEHICLE_ENGINE_ON off and
// SET_VEHICLE_UNDRIVEABLE on. Nexus restores both after 20 s; here the state is kept on the car you're in
// until Engine Starts (or the car goes away). The engine-off call is made once — every call re-fires the
// starter — while UNDRIVEABLE is re-asserted every kPumpAgain seconds, the flag the game is prone to clearing.
bool pumpSupported() { return game::nativeOk(kEngineOn) && game::nativeOk(kUndriveable); }

static void pumpSet(const Vehicle& v, bool broken) {
    vh::invoke<void>(kUndriveable, v, broken ? TRUE : FALSE);
    if (broken) vh::invoke<void>(kEngineOn, v, FALSE, TRUE, TRUE);  // off, at once (Nexus's arguments)
}

bool unlock(const Vehicle& v) {
    if (!game::exists(v) || !supported()) return false;
    vh::invoke<void>(kSetLockState, v, kUnlocked);
    vh::invoke<void>(kImmobilizerA, v, FALSE);
    vh::invoke<void>(kImmobilizerB, v, FALSE);
    return true;
}

bool immobilizer(const Vehicle& v, bool on) {
    if (!game::exists(v) || !supported()) return false;
    const BOOL b = on ? TRUE : FALSE;
    vh::invoke<void>(kImmobilizerA, v, b);
    vh::invoke<void>(kImmobilizerB, v, b);
    return true;
}

bool breakPump(const Vehicle& v, bool on) {
    if (!game::exists(v) || !pumpSupported()) return false;
    if (on) {
        pumpSet(v, true);
        g_pump = v;
    } else {
        pumpSet(v, false);
        if (g_pump == v) g_pump = Vehicle{};
    }
    return true;
}

void watch(const Vehicle& v) {
    if (!g_on || !game::exists(v)) return;
    g_jobs.erase(std::remove_if(g_jobs.begin(), g_jobs.end(), [&](const Job& j) { return j.v == v; }), g_jobs.end());
    if (g_jobs.size() >= kMaxJobs) g_jobs.erase(g_jobs.begin());  // a burst of spawns: the oldest job goes
    g_jobs.push_back({v, util::now(), 0});
}

void tick(double now) {
    if (g_pump.valid()) {
        if (!game::exists(g_pump)) {
            g_pump = Vehicle{};
        } else if (now >= g_pumpAt) {
            g_pumpAt = now + kPumpAgain;
            vh::invoke<void>(kUndriveable, g_pump, TRUE);  // not pumpSet: ENGINE_ON again would re-crank
            // While the driver holds the starter (gas or brake) the engine-off is re-asserted, which keeps
            // it cranking; at idle the one-shot off is enough, and repeating it looped the crank animation.
            if (game::vehicle() == g_pump &&
                (PAD::GET_CONTROL_UNBOUND_NORMAL(0, util::joaat("INPUT_VEH_ACCELERATE")) > 0.5f ||
                 PAD::GET_CONTROL_UNBOUND_NORMAL(0, util::joaat("INPUT_VEH_BRAKE")) > 0.5f || ui::keyDown('W') ||
                 ui::keyDown('S')))
                vh::invoke<void>(kEngineOn, g_pump, FALSE, TRUE, TRUE);
        }
    }
    for (size_t i = 0; i < g_jobs.size();) {
        Job& j = g_jobs[i];
        bool done = !game::exists(j.v);
        if (!done && now >= j.born + kAgain[j.next]) {
            const bool ok = unlock(j.v);
            if (j.next == 0) util::log("nokey: spawned vehicle %s", ok ? "unlocked (lock state 1, immobilizer cleared)" : "not unlocked (natives missing)");
            done = !ok || ++j.next >= int(sizeof kAgain / sizeof kAgain[0]);
        }
        if (done) g_jobs.erase(g_jobs.begin() + long(i));
        else ++i;
    }
}

bool& enabled() { return g_on; }

}  // namespace vnokey
