// Kerosene - Snowfall FX: the camera and indoors state for snowfx_render's drawn snow (ported from
// gta6master-vodka's src/snow.cpp, MIT, github.com/dliedke/gta6master-vodka).
#include "snowfx.h"
#include "snowfx/snowfx_render.h"
#include "kerosene.h"

#include <Windows.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <string>

// The shape-test and interior natives get __try/__except like engine_vicehook's probes: one fault turns them off.
#if defined(_MSC_VER) && defined(_M_X64)
#define SNOWFX_TRY __try
#define SNOWFX_EXCEPT __except (EXCEPTION_EXECUTE_HANDLER)
#else
#define SNOWFX_TRY if (true)
#define SNOWFX_EXCEPT else
#endif

namespace snowfx {
namespace {

std::atomic<bool> g_enabled{};
std::atomic<float> g_falling{0.8f}, g_ground{1.0f};
bool g_install_failed{};
// Script thread.
unsigned g_frame{};
int g_roof_probe{};
unsigned g_roof_wait{};
bool g_roofed{};
bool g_inside{};
bool g_inside_seen{};
ULONGLONG g_inside_since{};
bool g_camera_logged{};
bool g_probe_faulted{};

void logLine(const std::string& line) { util::log("%s", line.c_str()); }

bool hasNative(uint64_t id) {
    // nativeExists directly (no cache): available() can run on the menu's thread while tick probes on the script thread.
    return nativeExists(id) != FALSE;
}

bool finite(const Vector3& v) { return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z); }

// Something above the camera within 25 m: a bridge, a porch, the roof of the car.
// The result native writes four 16-byte cells and they must be 16-byte aligned (engine_vicehook's losProbe).
void probeRoof(const Vector3& camera, const Entity& ped) {
    if (g_roof_probe) {
        alignas(16) uint64_t hit[2]{}, pos[2]{}, nrm[2]{}, ent[2]{};
        const auto state = int(SHAPETEST::GET_SHAPE_TEST_RESULT(g_roof_probe, reinterpret_cast<Any>(hit),
            reinterpret_cast<Any>(pos), reinterpret_cast<Any>(nrm), reinterpret_cast<Any>(ent), FALSE));
        if (state != 2 && ++g_roof_wait < 8) return;
        g_roof_probe = 0;
        if (state == 2) g_roofed = (hit[0] & 0xFF) != 0;
        return;
    }
    if (g_frame % 10) return;
    g_roof_wait = 0;
    g_roof_probe = SHAPETEST::START_EXPENSIVE_SYNCHRONOUS_SHAPE_TEST_LOS_PROBE(
        Vector3{camera.x, camera.y, camera.z + 0.1f, 0.0f}, Vector3{camera.x, camera.y, camera.z + 25.0f, 0.0f},
        31, ped, 0);
}

// The game's interior volumes reach over porches, terraces and gardens, so an interior only counts below
// a roof, and only once it has lasted: the answers flicker in doorways.
void checkInside(const Entity& ped) {
    const auto interior = INTERIOR::GET_INTERIOR_FROM_ENTITY(ped);
    const bool seen = interior != 0 && g_roofed;
    const auto now = GetTickCount64();
    if (seen != g_inside_seen) {
        g_inside_seen = seen;
        g_inside_since = now;
    }
    if (seen == g_inside || now - g_inside_since < 700) return;
    g_inside = seen;
    std::string line = seen ? "Snowfall FX: inside a building" : "Snowfall FX: outside again";
    line += " (interior " + std::to_string(interior);
    if (hasNative(0x14AD5039F891B91Full))
        line += ", room " + std::to_string(INTERIOR::GET_ROOM_KEY_FROM_ENTITY(ped));
    logLine(line + (g_roofed ? ", roof above)." : ", open sky)."));
}

} // namespace

bool available() {
    return hasNative(0x13D4BE90ACAD1FDAull) && hasNative(0x7A22D9359FD97A42ull) &&
        hasNative(0xE1AF7095FB508868ull) && hasNative(0x5C1AA3DF0CD60C71ull) &&
        GetModuleHandleW(L"d3d12.dll") != nullptr;
}

bool enabled() { return g_enabled.load(std::memory_order_acquire); }

bool setEnabled(bool value) {
    if (value && !available()) return false;
    if (g_enabled.exchange(value, std::memory_order_acq_rel) != value)
        util::log("weather: snowfall fx %s", value ? "on" : "off");
    return true;
}

void setAmounts(float falling, float ground) {
    g_falling.store(std::clamp(falling, 0.1f, 1.0f), std::memory_order_release);
    g_ground.store(std::clamp(ground, 0.0f, 1.0f), std::memory_order_release);
}

void tick(double now) {
    (void)now;
    const bool wanted = enabled();
    if (wanted && !snowfx_render::installed() && !g_install_failed) {
        if (!snowfx_render::install(logLine)) {
            g_install_failed = true;
            g_enabled.store(false, std::memory_order_release);
            util::log("weather: snowfall fx could not hook the frame; off");
            return;
        }
        util::log("weather: snowfall fx hooks in");
    }
    if (!wanted && snowfx_render::installed() && snowfx_render::melted())
        snowfx_render::remove();
    if (snowfx_render::installed()) snowfx_render::update();
    snowfx_render::set_amounts(wanted ? g_falling.load(std::memory_order_acquire) : 0.0f,
        wanted ? g_ground.load(std::memory_order_acquire) : 0.0f);
    if (!wanted) return;

    ++g_frame;
    const auto position = CAM::GET_FINAL_RENDERED_CAM_COORD();
    const auto rotation = CAM::GET_FINAL_RENDERED_CAM_ROT(2);
    auto fov = CAM::GET_FINAL_RENDERED_CAM_FOV();
    const auto near_plane = CAM::GET_FINAL_RENDERED_CAM_NEAR_CLIP();
    if (!std::isfinite(near_plane) || near_plane <= 0.0f || near_plane > 5.0f) return;
    if (!finite(position) || !finite(rotation) || !std::isfinite(fov) || fov <= 0.0f) return;
    if (!g_camera_logged) {
        g_camera_logged = true;
        util::log("weather: snowfall fx camera at %.1f, %.1f, %.1f fov %.1f near %.2f", position.x, position.y,
                  position.z, fov, near_plane);
    }
    if (fov > 3.1f) fov *= 0.01745329252f;  // degrees

    const auto ped = PLAYER::PLAYER_PED_ID();
    if (ped.valid() && !g_probe_faulted) {
        SNOWFX_TRY {
            if (hasNative(0x5CE1AA79C886F927ull) && hasNative(0xAEF704E212175383ull)) probeRoof(position, ped);
            if (g_frame % 10 == 5 && hasNative(0xA89B909E4BE89767ull)) checkInside(ped);
        } SNOWFX_EXCEPT {
            g_probe_faulted = true;
            g_roof_probe = 0;
            util::log("weather: snowfall fx probes faulted; roof and indoors detection off");
        }
    }

    // Rotation in radians: x pitch, y roll, z yaw; yaw 0 looks along +Y.
    const float sp = std::sin(rotation.x), cp = std::cos(rotation.x);
    const float sr = std::sin(rotation.y), cr = std::cos(rotation.y);
    const float sy = std::sin(rotation.z), cy = std::cos(rotation.z);
    const float level_right[3]{cy, sy, 0.0f};
    const float level_up[3]{sy * sp, -cy * sp, cp};
    snowfx_render::Camera camera{};
    camera.position[0] = position.x;
    camera.position[1] = position.y;
    camera.position[2] = position.z;
    camera.forward[0] = -sy * cp;
    camera.forward[1] = cy * cp;
    camera.forward[2] = sp;
    for (int i = 0; i < 3; ++i) {
        camera.right[i] = level_right[i] * cr - level_up[i] * sr;
        camera.up[i] = level_up[i] * cr + level_right[i] * sr;
    }
    camera.tan_y = std::tan(std::clamp(fov, 0.02f, 2.6f) * 0.5f);
    camera.near_plane = near_plane;
    camera.outdoors = g_inside ? 0.0f : 1.0f;
    camera.shelter = g_roofed ? 7.0f : 0.0f;
    snowfx_render::set_camera(camera);
}

void shutdown() {
    g_enabled.store(false, std::memory_order_release);
    snowfx_render::remove();
}

} // namespace snowfx
