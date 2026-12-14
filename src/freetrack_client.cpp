// FreeTrack client DLL that X4 loads through HKCU\Software\FreeTrack\FreeTrackClient\Path.
// Feeds the OpenVR seated head pose into X4's own head-tracker camera path, so culling,
// object transforms and lighting all follow (unlike patching downstream camera copies).
#include <x4vr/code_scan.hpp>
#include <x4vr/runtime_bootstrap.hpp>
#include <windows.h>
#include <MinHook.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>

namespace {
struct FreeTrackData {
    uint32_t data_id;
    int32_t cam_width, cam_height;
    float yaw, pitch, roll, x, y, z;          // radians, millimetres
    float raw_yaw, raw_pitch, raw_roll, raw_x, raw_y, raw_z;
    float x1, y1, x2, y2, x3, y3, x4, y4;
};
static_assert(sizeof(FreeTrackData) == 92);

std::mutex mutex;
std::shared_ptr<x4vr::RuntimeBootstrap> runtime;
std::atomic_uint32_t id{};
bool failed{}, logged{};
// Recentre: X4 clamps normalized head position to +-1 (= 0.25 m), so the seated
// origin must sit at the user's actual head, with yaw facing the cockpit forward.
x4vr::Matrix origin_inverse = x4vr::Matrix::identity();
int recentered = -1;
uint64_t reported{};

// OpenVR convention: +X right, +Y up, -Z forward; yaw about +Y (positive = left),
// pitch about +X (positive = up), roll about -Z... composed as T * Ry * Rx * Rz.
x4vr::Matrix synthetic_pose(const float v[6]) {
    const double d = 3.14159265358979323846/180, y = v[3]*d, p = v[4]*d, r = v[5]*d;
    auto ry = x4vr::Matrix::identity(), rx = ry, rz = ry;
    ry.m[0][0] = float(std::cos(y)); ry.m[0][2] = float(std::sin(y)); ry.m[2][0] = float(-std::sin(y)); ry.m[2][2] = float(std::cos(y));
    rx.m[1][1] = float(std::cos(p)); rx.m[1][2] = float(-std::sin(p)); rx.m[2][1] = float(std::sin(p)); rx.m[2][2] = float(std::cos(p));
    rz.m[0][0] = float(std::cos(r)); rz.m[0][1] = float(-std::sin(r)); rz.m[1][0] = float(std::sin(r)); rz.m[1][1] = float(std::cos(r));
    auto pose = x4vr::multiply(x4vr::multiply(ry, rx), rz);
    pose.m[0][3] = v[0]; pose.m[1][3] = v[1]; pose.m[2][3] = v[2];
    return pose;
}
// Writes `patch` at +at into the one spot of X4's code that matches `signature`; the spot, or
// nullptr if the signature matches nowhere or more than once (other X4 code): left unchanged.
const unsigned char* patch_code(const char* what, std::string_view signature, size_t at, const std::vector<unsigned char>& patch) {
    const auto game = GetModuleHandleW(nullptr);
    const auto expected = x4vr::code::parse(signature);
    auto patched = expected;
    std::copy(patch.begin(), patch.end(), patched.begin()+at);
    if (const auto done = x4vr::code::find_unique(game, patched)) return done; // patched earlier
    auto* site = const_cast<unsigned char*>(x4vr::code::find_unique(game, expected));
    DWORD previous{};
    if (!site || !VirtualProtect(site+at, patch.size(), PAGE_EXECUTE_READWRITE, &previous)) return nullptr;
    std::memcpy(site+at, patch.data(), patch.size());
    VirtualProtect(site+at, patch.size(), previous, &previous);
    FlushInstructionCache(GetCurrentProcess(), site+at, patch.size());
    OutputDebugStringA(("X4VR freetrack: "+std::string(what)+" patched\n").c_str());
    return site;
}
void log_mismatch(const char* what) {
    OutputDebugStringA(("X4VR freetrack: "+std::string(what)+" signature mismatch; left unchanged\n").c_str());
}
// X4's head-tracker camera bridge zeroes backward head position (z > 0) (9.00: 0x9fdb4f), so
// leaning back or the rear eye while looking sideways got pinned, distorting parallax. Turn its
// guarding `jae` into `jmp`.
void unclamp_backward_position() {
    if (!patch_code("backward head-position clamp", x4vr::code::x4::backward_clamp, 15, {0xeb})) log_mismatch("backward head-position clamp");
}
// X4 takes the head pose from the last tracker in its pick with data (9.00: 0xfa3489), and TrackIR
// and Tobii come after FreeTrack. A foreign NPClient64.dll (vorpX's, loaded via the registry even
// with vorpX closed) or an eye tracker then replaced the headset pose, and since eye at use the
// missing FreeTrack reads also left the theater screen on (issue #2). Turn the `je` that skips
// each disabled one into `jmp`, so neither updates or wins. A later row may share the TrackIR
// code: its patch then counts as done.
void disable_rival_trackers() {
    for (const auto& version : x4vr::code::x4::rival_trackers) {
        if (patch_code("TrackIR tracker skip", version.trackir, 11, {0xeb}) && patch_code("Tobii tracker skip", version.tobii, 18, {0xeb})) {
            OutputDebugStringA(("X4VR freetrack: TrackIR and Tobii trackers off, X4 "+std::string(version.version)+" code\n").c_str());
            return;
        }
    }
    log_mismatch("TrackIR or Tobii tracker pick");
}
// X4's camera manager; [manager+0x3d0] is the rendered camera.
const unsigned char* const* camera_manager{};
size_t camera_mode{}; // Camera field: 0 while walking (9.00: +0x868)
// Head tracking on foot. X4 blocks it twice: the tracker bridge (9.00: 0x9fd870) sends a zero pose
// while the player has no ship ([player+0x6ab8] invalid) unless the tracker is an eye tracker,
// and Camera::GetOffset (0x97a300) composes the head offset (Camera+0x590) only through a
// camera movement controller (Camera+0x20), which on foot is null. Jump past the zeroing, and
// let a controller-less camera still apply its offset (0x97a5a8 instead of the exit 0x97a694;
// each version's signature pins the exit's distance, so the function layout is the known one).
bool enable_on_foot_tracking() {
    for (const auto& version : x4vr::code::x4::on_foot) {
        const auto bridge = patch_code("on-foot head-pose zeroing", version.zeroing, 101, {0xeb});
        if (!bridge) continue;
        const auto offset = patch_code("on-foot camera offset", version.offset, 7, {0x8a,0x01,0x00,0x00});
        if (!offset) break;
        const auto manager = x4vr::code::rip_target(bridge, 3, 7);
        if (manager != x4vr::code::rip_target(offset+11, 3, 7)) return false; // both must read the same camera
        camera_manager = reinterpret_cast<const unsigned char* const*>(manager);
        camera_mode = version.camera_mode;
        OutputDebugStringA(("X4VR freetrack: on-foot tracking uses X4 "+std::string(version.version)+" code\n").c_str());
        return true;
    }
    log_mismatch("on-foot head-pose zeroing or camera offset");
    return false;
}
// Cockpit HUD fixed to the ship (issue #19, measured 2026-10-24). X4 draws the head-synchronized
// HUD presentations, the crosshair and the monitors (target panel, radar, message panel), with an
// Anark camera that turns with the head but keeps its 90-degree projection, and stretches the
// result over the scene, which in VR has X4's widest field of view (tan 1.54 vs 1.0). A 20-degree
// head turn moved them 9 degrees against the head. Before X4 updates such a camera and copies it
// into its render queue, give it the scene's projection; with hud_fixed off, its own comes back.
// Measured with it on: 0.00 degrees of HUD motion at +-20 degrees yaw and 15 pitch; at rest the
// crosshair's side bars sit about 20% closer to the centre.
std::atomic_bool menu_shown{}; // a fullscreen menu (main menu, map): set on the game thread in FTGetData
using HudCameraUpdate = void (*)(void* engine, void* update);
HudCameraUpdate hud_camera_original{};
const x4vr::code::x4::HudCamera* hud_camera{};
void hud_camera_update(void* engine, void* update) {
    auto* view = *reinterpret_cast<unsigned char**>(*reinterpret_cast<unsigned char**>(update)+8);
    const auto* queue = *reinterpret_cast<const unsigned char* const*>(view+hud_camera->queue);
    std::string_view label = queue ? std::string_view(reinterpret_cast<const char*>(queue+hud_camera->label),
                                                      strnlen(reinterpret_cast<const char*>(queue+hud_camera->label), 64)) : "";
    if (!label.starts_with(hud_camera->prefix)) label = "";
    label.remove_prefix(label.empty() ? 0 : hud_camera->prefix.size());
    if (label.starts_with("loading")) x4vr::note_loading_screen(); // the layer shows our picture meanwhile
    // Every presentation name once in the debug log, to find which one draws a UI element.
    static std::map<std::string, int, std::less<>> seen;
    if (!label.empty() && seen.try_emplace(std::string(label), 0).second)
        OutputDebugStringA(("X4VR freetrack: Anark camera "+std::string(label)+"\n").c_str());
    // dialogmenu and widget*: the interaction menu moved against the head in native stereo (2026-12-13).
    // Fullscreen menus are drawn by widget_fullscreen too; their layout needs X4's own projection
    // (infobar kept the same way, untested in menus).
    // The others are candidates to switch on with hud_layers while measuring.
    static constexpr std::string_view hud_layer_names[]{"cockpit_crosshair", "monitors", "dialogmenu", "widget", "debugline",
        "infobar", "loading", "promo", "targetsystem", "compass", "overlay", "subchannel", "firstperson_crosshair", "gameover"};
    int layer = -1;
    for (int i = 0; i < int(std::size(hud_layer_names)); ++i)
        if (label.starts_with(hud_layer_names[i])) { layer = i; break; }
    if (layer >= 0) {
        // The pose update rebuilds the projection from the camera's field of view (9.00:
        // 0xf414c0: scale y = 1/tan(fov/2)/aspect term), so set that: tan(fov/2) grows by
        // own scale y * game_tan_y, which makes scale y 1/game_tan_y like the scene's.
        // X4's own values per presentation, from its first camera (views are rebuilt with a save
        // load, with the same values); both update on X4's UI thread only.
        struct Own { bool known; float fov, scale_y; };
        static std::map<std::string, Own, std::less<>> own;
        auto& mine = own[std::string(label)];
        auto* camera = view+hud_camera->camera;
        auto& fov = *reinterpret_cast<float*>(camera+hud_camera->fov);
        if (!mine.known) {
            const auto* projection = reinterpret_cast<const float*>(camera+hud_camera->projection);
            mine = {true, fov, projection[5]};
            char line[160];
            std::snprintf(line, sizeof(line), "X4VR freetrack: Anark camera %.*s fov %.5f P00 %.5f P11 %.5f\n", int(label.size()), label.data(), fov, projection[0], projection[5]);
            OutputDebugStringA(line);
        }
        const auto settings = x4vr::stereo_settings();
        const bool fix = settings.hud_fixed && (settings.hud_layers >> layer & 1) && !((label.starts_with("widget") || label.starts_with("infobar")) && menu_shown);
        fov = fix ? 2*std::atan(std::tan(mine.fov/2)*mine.scale_y*settings.game_tan_y) : mine.fov;
    }
    hud_camera_original(engine, update);
}
void fix_hud_camera() {
    const auto game = GetModuleHandleW(nullptr);
    for (const auto& version : x4vr::code::x4::hud_cameras) {
        const auto update = x4vr::code::find_unique(game, x4vr::code::parse(version.update));
        if (!update) continue;
        // A detour, not the vtable slot: the cockpit HUD reaches this function by another pointer
        // (2026-10-24: 0 reads of the slot while it copied the monitors camera).
        hud_camera = &version;
        void* original{};
        const auto status = MH_Initialize();
        if ((status != MH_OK && status != MH_ERROR_ALREADY_INITIALIZED) ||
            MH_CreateHook(const_cast<unsigned char*>(update), reinterpret_cast<void*>(&hud_camera_update), &original) != MH_OK) break;
        hud_camera_original = reinterpret_cast<HudCameraUpdate>(original); // before the first call can arrive
        if (MH_EnableHook(const_cast<unsigned char*>(update)) != MH_OK) break;
        OutputDebugStringA(("X4VR freetrack: HUD camera hook installed (X4 "+std::string(version.version)+" code)\n").c_str());
        return;
    }
    log_mismatch("HUD camera update");
}
// Vertical mouse look on foot (walk_pitch_lock): X4 reads the mouse through raw input. While the player
// walks and the mouse steers the view (cursor hidden), its vertical movement is dropped, so only the
// headset tilts the view. Menus and the interaction cursor keep it.
std::atomic_bool pitch_locked{};
using RawInputData = UINT (WINAPI*)(HRAWINPUT, UINT, LPVOID, PUINT, UINT);
RawInputData raw_input_original{};
UINT WINAPI raw_input_data(HRAWINPUT input, UINT command, LPVOID data, PUINT size, UINT header) {
    const auto result = raw_input_original(input, command, data, size, header);
    if (command != RID_INPUT || !data || result == UINT(-1) || result < sizeof(RAWINPUTHEADER) || !pitch_locked) return result;
    auto& raw = *static_cast<RAWINPUT*>(data);
    CURSORINFO cursor{sizeof(cursor)};
    if (raw.header.dwType == RIM_TYPEMOUSE && !(raw.data.mouse.usFlags & MOUSE_MOVE_ABSOLUTE) &&
        GetCursorInfo(&cursor) && !(cursor.flags & CURSOR_SHOWING)) {
        static bool told{};
        if (raw.data.mouse.lLastY && !told) { told = true; OutputDebugStringA("X4VR freetrack: vertical mouse look dropped on foot\n"); }
        raw.data.mouse.lLastY = 0;
    }
    return result;
}
void lock_walking_pitch() {
    void* original{};
    const auto status = MH_Initialize();
    if ((status != MH_OK && status != MH_ERROR_ALREADY_INITIALIZED) ||
        MH_CreateHookApi(L"user32", "GetRawInputData", reinterpret_cast<void*>(&raw_input_data), &original) != MH_OK) return;
    raw_input_original = reinterpret_cast<RawInputData>(original);
    if (MH_EnableHook(MH_ALL_HOOKS) == MH_OK) OutputDebugStringA("X4VR freetrack: raw mouse input hooked\n");
}
// The rendered camera in mode 0 without a movement controller (+0x20): the player walking.
bool camera_on_foot() {
    const auto manager = *camera_manager;
    const auto camera = manager ? *reinterpret_cast<const unsigned char* const*>(manager+0x3d0) : nullptr;
    return camera && !*reinterpret_cast<const void* const*>(camera+0x20) && !*reinterpret_cast<const int32_t*>(camera+camera_mode);
}
bool on_foot_tracking = false;
// Eye at use (2026-09-28). X4 builds a frame's camera from whichever tracker read came last, and a
// read that lands unusually early or late in X4's frame is used one frame sooner or later: with
// the eye chosen here, ~2% of frames at 90 fps (up to 38% unpaced) carried the other eye's offset
// and jumped sideways in the headset. So FTGetData sends the head centre, and the camera bridge's
// read of the tracker position (vtable slot 0x108) adds the offset of the eye
// X4 builds at that moment, from the frame half then.
struct EyeOffsets {
    bool valid = false; // the last read sent the centre; add these
    bool walking = false; // on foot the camera applies the pose one frame later
    std::array<std::array<float, 3>, 2> delta{}; // per eye, FreeTrack position units
    std::array<x4vr::Matrix, 2> head{}; // reprojection pose per eye (tracking space)
};
EyeOffsets eye_offsets; // written by FTGetData (X4's main thread), read on X4's camera thread
std::mutex offsets_mutex;
using TrackerPosition = void (*)(void* tracker, float* x, float* y, float* z);
TrackerPosition tracker_position{};
const float* tracker_gain{}; // 0.2 in X4 8.00 and 9.00
const x4vr::code::x4::Tracker* tracker_layout{};
void position_at_use(void* tracker, float* x, float* y, float* z) {
    EyeOffsets offsets;
    { std::lock_guard lock(offsets_mutex); offsets = eye_offsets; }
    if (!offsets.valid) return tracker_position(tracker, x, y, z);
    const auto settings = x4vr::stereo_settings();
    const auto eye = x4vr::render_eye()^uint32_t(offsets.walking ? settings.half_xor_walk : settings.half_xor_use); // the frame X4 builds now
    // Position = FreeTrack xyz * tracker[scale] * gain, smoothed into [position] (strength 1: the
    // last read); the accessor scales and clamps it. Offset it for this call only.
    auto* position = reinterpret_cast<float*>(static_cast<char*>(tracker)+tracker_layout->position_field);
    const float scale = *reinterpret_cast<const float*>(static_cast<char*>(tracker)+tracker_layout->scale_field) * *tracker_gain;
    const std::array<float, 3> centre{position[0], position[1], position[2]};
    for (int i = 0; i < 3; ++i) position[i] += offsets.delta[eye][i]*scale;
    tracker_position(tracker, x, y, z);
    for (int i = 0; i < 3; ++i) position[i] = centre[i];
    x4vr::record_render_pose(offsets.head[eye], eye, false, offsets.walking);
    x4vr::trace_event(eye ? 'r' : 'l', x4vr::frame_tag());
}
// X4 stops reading the pose (the bridge skips both accessors) once 30 reads in a row barely
// changed (vtable slot 0x28 in 8.00 and 9.00). The alternating eye offsets used to prevent that; the
// centre alone can be that still, so the tracker never counts as still while offsets are added.
using TrackerStill = bool (*)(void* tracker);
TrackerStill tracker_still{};
bool still_at_use(void* tracker) {
    { std::lock_guard lock(offsets_mutex); if (eye_offsets.valid) return false; }
    return tracker_still(tracker);
}
// Replaces vtable[offset] if its code matches `signature`.
bool swap_slot(void** vtable, size_t offset, std::string_view signature, void* replacement, void** original) {
    auto** slot = vtable+offset/sizeof(void*);
    DWORD previous{};
    if (!x4vr::code::matches(*slot, x4vr::code::parse(signature)) || !VirtualProtect(slot, sizeof(void*), PAGE_READWRITE, &previous)) return false;
    *original = *slot;
    *slot = replacement;
    VirtualProtect(slot, sizeof(void*), previous, &previous);
    return true;
}
// Installs position_at_use and still_at_use once, if the tracker around `data` is X4's FreeTrack
// tracker as in one of the known versions (X4 passes tracker+data to FTGetData; 9.00: 0xf37485).
bool eye_hook_ready(FreeTrackData* data) {
    static int state = 0; // 0 untried, 1 installed, -1 refused
    if (state) return state > 0;
    state = -1;
    HMODULE self{};
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                       reinterpret_cast<LPCWSTR>(&eye_offsets), &self);
    for (const auto& layout : x4vr::code::x4::trackers) {
        // The update code identifies the version first: the FTGetData check alone passes for
        // both known layouts, and only the right one may read the vtable pointer.
        const auto update = x4vr::code::find_unique(GetModuleHandleW(nullptr), x4vr::code::parse(layout.update));
        auto* tracker = reinterpret_cast<unsigned char*>(data)-layout.data;
        if (!update || *reinterpret_cast<FARPROC*>(tracker+layout.get_data) != GetProcAddress(self, "FTGetData")) continue;
        auto** vtable = *reinterpret_cast<void***>(tracker);
        void* original_still{};
        if (!x4vr::code::matches(vtable[layout.position_slot/sizeof(void*)], x4vr::code::parse(layout.position)) ||
            !swap_slot(vtable, layout.still_slot, layout.still, reinterpret_cast<void*>(&still_at_use), &original_still)) continue;
        tracker_still = reinterpret_cast<TrackerStill>(original_still);
        tracker_gain = reinterpret_cast<const float*>(x4vr::code::rip_target(update, 4, 8));
        tracker_layout = &layout;
        void* original_position{};
        if (!swap_slot(vtable, layout.position_slot, layout.position, reinterpret_cast<void*>(&position_at_use), &original_position)) {
            OutputDebugStringA("X4VR freetrack: eye-at-use position hook failed; eyes chosen at the tracker read\n");
            return false; // still_at_use passes through while no offsets are added
        }
        tracker_position = reinterpret_cast<TrackerPosition>(original_position);
        OutputDebugStringA(("X4VR freetrack: eye-at-use hook installed (X4 "+std::string(layout.version)+" code)\n").c_str());
        state = 1;
        return true;
    }
    OutputDebugStringA("X4VR freetrack: eye-at-use hook signature mismatch; eyes chosen at the tracker read\n");
    return false;
}
// Tunables via environment (sign/scale calibration without rebuilding).
float setting(const char* name, float fallback) {
    char text[64]{};
    return GetEnvironmentVariableA(name, text, sizeof(text)) ? static_cast<float>(std::atof(text)) : fallback;
}
// X4's exported UI queries (its Lua API). FTGetData runs on the game thread, so they are
// safe to call here. Each returns false if the export is missing.
template<class F> F game_export(const char* name) { return reinterpret_cast<F>(GetProcAddress(GetModuleHandleW(nullptr), name)); }
bool fullscreen_menu() { // X4 9.00: first argument true = any fullscreen menu, name ignored
    static const auto query = game_export<bool (*)(bool, const char*)>("IsFullscreenMenuDisplayed");
    return query && query(true, nullptr);
}
bool game_flag(const char* name) {
    const auto query = game_export<bool (*)()>(name);
    return query && query();
}
// Ctrl+`key` went down since the last call. X4 binds F11/F12 only without Ctrl (debug keys).
bool ctrl_pressed(int key, bool& was_down) {
    const bool down = (GetAsyncKeyState(VK_CONTROL) & 0x8000) && (GetAsyncKeyState(key) & 0x8000);
    const bool pressed = down && !was_down;
    was_down = down;
    return pressed;
}
bool at_ship_controls() {
    static const auto query = game_export<bool (*)()>("IsPlayerControllingShip");
    return !query || query();
}
bool external_view() { // the F2/F3 camera, not a cutscene
    static const auto external = game_export<bool (*)()>("IsExternalViewActive"), cutscene = game_export<bool (*)()>("IsFullscreenCutsceneActive");
    return external && external() && !(cutscene && cutscene());
}
}

extern "C" __declspec(dllexport) BOOL __cdecl FTGetData(FreeTrackData* data) {
    if (!data) return FALSE;
    std::lock_guard lock(mutex);
    if (failed) return FALSE;
    try {
        // X4 smooths tracker input with alpha = 1/strength; its menu minimum is 5,
        // which lags rotation and averages alternating eye offsets away. The
        // exported setter accepts 1 (= no smoothing) and persists it.
        // All three act on X4's active tracker and do nothing (return 0) while there is none.
        static const auto set_strength = game_export<void (*)(int64_t)>("SetActiveHeadTrackerHeadFilterStrength");
        static const auto get_strength = game_export<int64_t (*)()>("GetActiveHeadTrackerHeadFilterStrength");
        static const auto tracker_name = game_export<const char* (*)()>("GetActiveHeadTrackerName");
        const auto active = [] { const char* name = tracker_name ? tracker_name() : nullptr; return std::string(name && *name ? name : "none"); };
        if (!runtime) {
            runtime = x4vr::acquire_runtime_bootstrap();
            unclamp_backward_position();
            disable_rival_trackers();
            on_foot_tracking = enable_on_foot_tracking();
            fix_hud_camera();
            lock_walking_pitch();
            if (set_strength && get_strength) {
                set_strength(1);
                OutputDebugStringA(((get_strength() == 1 ? "X4VR freetrack: head smoothing disabled (strength 1, tracker "
                                                         : "X4VR freetrack: head smoothing change rejected (tracker ")+active()+")\n").c_str());
            }
        }
        // Checked on every read: at the first one the active tracker can still be another one (2026-10-21
        // report: Tobii got strength 1, FreeTrack kept X4's default), and X4's Head Motion Smoothing
        // slider sets the strength again whenever it moves.
        if (set_strength && get_strength && get_strength() != 1) {
            set_strength(1);
            if (get_strength() == 1) OutputDebugStringA(("X4VR freetrack: head smoothing reset to strength 1 (tracker "+active()+")\n").c_str());
        }
        const auto settings = x4vr::stereo_settings();
        // On foot the camera takes the head pose one game frame later than in the cockpit
        // (measured: every alternating synthetic axis arrived in the other eye), so this pose
        // is for the next frame's eye, one frame further ahead.
        // ponytail: one frame = 1/90 s (Aero), read the headset refresh if other rates matter.
        const bool walking = on_foot_tracking && camera_on_foot();
        menu_shown = fullscreen_menu();
        pitch_locked = walking && settings.walk_pitch_lock && !menu_shown;
        auto head = x4vr::Matrix::identity();
        const bool tracked = runtime->predicted_tracking(head, settings.predict+(walking ? 1.f/90 : 0.f)) == x4vr::FrameStatus::ready;
        if (!tracked && !settings.synth) return FALSE;
        if (!tracked) head = x4vr::Matrix::identity();
        const auto eye = x4vr::render_eye()^uint32_t(walking); // one game frame renders one eye
        x4vr::trace_event(eye ? 'R' : 'L', x4vr::frame_tag());
        // Shared pose: a right-eye frame gets the head pose of the left-eye frame before it, so both
        // images of a pair come from one pose. The eye offset is still added per eye below.
        static auto pair_head = x4vr::Matrix::identity();
        if (settings.shared_pose && settings.stereo && !settings.synth && eye == 1) head = pair_head;
        else pair_head = head;
        static bool caller_logged = false;
        if (!caller_logged) { // diagnostics: where X4 reads the tracker (RVAs in X4.exe) and into what buffer
            caller_logged = true;
            void* frames[16]{};
            const auto count = CaptureStackBackTrace(0, 16, frames, nullptr);
            const auto base = reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr));
            char line[512];
            int used = std::snprintf(line, sizeof(line), "X4VR freetrack: FTGetData thread %lu data %p exe %p callers", GetCurrentThreadId(),
                                     static_cast<void*>(data), reinterpret_cast<void*>(base));
            for (USHORT i = 0; i < count && used > 0 && used < int(sizeof(line))-24; ++i) {
                const auto at = reinterpret_cast<uintptr_t>(frames[i]);
                if (at >= base && at-base < 0x10000000) used += std::snprintf(line+used, sizeof(line)-size_t(used), " %#llx", static_cast<unsigned long long>(at-base));
            }
            OutputDebugStringA((std::string(line)+"\n").c_str());
            char root[1024]{};
            if (GetEnvironmentVariableA("X4VR_CAPTURE_DIR", root, sizeof(root)))
                x4vr::write_file_later(std::string(root)+"/ftgetdata_caller.txt", std::string(line)+"\n", false);
        }
        // Ctrl+F10 toggles holding the mouse cursor in the middle of X4's window, every frame (community
        // request 2026-12-13). Fullscreen menus keep a free cursor.
        static bool centre_keys = false, centred = false;
        if (ctrl_pressed(VK_F10, centre_keys)) {
            centred = !centred;
            OutputDebugStringA(centred ? "X4VR freetrack: mouse held at the centre (Ctrl+F10)\n" : "X4VR freetrack: mouse free (Ctrl+F10)\n");
        }
        if (centred && !fullscreen_menu()) {
            const HWND window = GetForegroundWindow();
            DWORD pid{};
            RECT r{};
            if (window && GetWindowThreadProcessId(window, &pid) && pid == GetCurrentProcessId() && GetClientRect(window, &r)) {
                POINT middle{r.right/2, r.bottom/2};
                ClientToScreen(window, &middle);
                SetCursorPos(middle.x, middle.y);
            }
        }
        // Ctrl+F11 toggles the theater screen by hand: the way out of anything VR gets wrong.
        static bool theater_keys = false, forced_theater = false;
        if (ctrl_pressed(VK_F11, theater_keys)) {
            forced_theater = !forced_theater;
            OutputDebugStringA(forced_theater ? "X4VR freetrack: theater forced on (Ctrl+F11)\n" : "X4VR freetrack: theater forced off (Ctrl+F11)\n");
        }
        // A fullscreen menu (map, inventory, ...) goes to the theater screen, and so does any other
        // view without ship controls or head tracking (cutscenes, walking if the patches failed).
        // The external camera goes there as well: X4 reads no tracker position for it, so the layer gets
        // no pose. With external_vr the layer makes the screen fill the view.
        const bool flat = forced_theater || settings.theater == 2 ||
                          (settings.theater == 1 && (fullscreen_menu() || !(walking || at_ship_controls())));
        x4vr::publish_external_view(settings.external_vr && !fullscreen_menu() && external_view());
        const auto tracking_head = head; // reprojection pose (tracking space)
        // Recentre on Ctrl+F12 or when stereo.txt's counter changes.
        static bool recenter_keys = false;
        if (recentered != settings.recenter || ctrl_pressed(VK_F12, recenter_keys)) {
            recentered = settings.recenter;
            const auto origin = x4vr::seated_origin(head);
            origin_inverse = x4vr::inverse_rigid(origin);
            x4vr::publish_view_origin(origin); // the theater screen is placed in front of it
            OutputDebugStringA("X4VR freetrack: head position/yaw recentred\n");
        }
        head = x4vr::multiply(origin_inverse, head);
        // head: the pose sent to X4; eye_head: each eye's; recorded: each eye's reprojection pose.
        std::array<x4vr::Matrix, 2> eye_head{head, head}, recorded{tracking_head, tracking_head};
        bool alternate = false; // the eyes differ in position only, so the offset can be added at use
        if (flat) head = eye_head[0] = eye_head[1] = x4vr::Matrix::identity(); // steady, centred view for the virtual screen
        else if (settings.synth) { // calibration: dumps carry the synthetic pose
            // ramp keyed to the frame tag: every call within one game frame agrees
            static float ramp_rate = 0; static uint64_t ramp_start = 0;
            if (settings.synth_rate != ramp_rate) { ramp_rate = settings.synth_rate; ramp_start = x4vr::frame_tag(); }
            const auto ramp = static_cast<float>(ramp_rate*double(x4vr::frame_tag()-ramp_start));
            float v[6];
            for (int side = -1; side <= 1; ++side) { // -1 left, 0 centre, 1 right
                for (int i = 0; i < 6; ++i) v[i] = settings.synth_base[i] + float(side)*settings.synth_alt[i];
                v[3] += ramp;
                (side ? eye_head[side > 0] : head) = synthetic_pose(v);
            }
            recorded = eye_head;
            alternate = !settings.synth_alt[3] && !settings.synth_alt[4] && !settings.synth_alt[5];
        } else if (settings.stereo) {
            // Alternate-eye rendering: this game frame renders one eye; the Vulkan
            // layer submits the presented image to the same eye (shared counter).
            // Read on first use: a tracked pose here means the runtime's session runs (OpenXR has
            // no eye setup before that).
            static const auto eyes = runtime->eye_setup();
            for (uint32_t e = 0; e < 2; ++e) {
                auto head_from_eye = eyes.head_from_eye[e];
                for (int r = 0; r < 3; ++r) head_from_eye.m[r][3] *= settings.ipd_scale;
                eye_head[e] = x4vr::multiply(head, head_from_eye);
            }
            alternate = true;
        } else if (settings.multiview) {
            // The layer's shaders move the right eye along camera x. X4 gets the left eye, still added at
            // use: that is where the reprojection pose is recorded. Its picture is the plain one (theater, menus).
            static const auto eyes = runtime->eye_setup().head_from_eye;
            auto left = x4vr::Matrix::identity();
            for (int r = 0; r < 3; ++r) left.m[r][3] = settings.ipd_scale*eyes[0].m[r][3];
            eye_head[0] = eye_head[1] = x4vr::multiply(head, left);
            alternate = true;
        }
        // On foot Camera::GetOffset applies what the bridge read one frame later (walk_at_use, half_xor_walk).
        const bool at_use = alternate && (!walking || settings.walk_at_use) && settings.eye_at_use && eye_hook_ready(data);
        if (!at_use) {
            head = eye_head[eye];
            if (!settings.synth || flat) x4vr::record_render_pose(tracking_head, eye, flat, walking);
            else x4vr::record_render_pose(recorded[eye], eye, false, walking);
        }
        const auto& m = head.m; // row-major, OpenVR seated: +X right, +Y up, -Z forward, metres
        // Y(yaw)-X(pitch)-Z(roll) intrinsic decomposition of R = Ry*Rx*Rz.
        const float yaw = std::atan2(m[0][2], m[2][2]);
        const float pitch = std::asin(std::fmax(-1.f, std::fmin(1.f, -m[1][2])));
        const float roll = std::atan2(m[1][0], m[1][1]);
        static const float sy = setting("X4VR_FT_YAW", 1), sp = setting("X4VR_FT_PITCH", -1), sr = setting("X4VR_FT_ROLL", 1);
        static const float sx = setting("X4VR_FT_X", -1000), sh = setting("X4VR_FT_Y", 1000), sz = setting("X4VR_FT_Z", 1000);
        *data = {};
        data->data_id = ++id;
        // X4 maps angle/pi to +-1 and then multiplies by 85 deg, not 180: undo that gain.
        data->yaw = data->raw_yaw = settings.yaw_gain*sy*yaw;
        data->pitch = data->raw_pitch = settings.pitch_gain*sp*pitch;
        data->roll = data->raw_roll = settings.roll_gain*sr*roll;
        // Calibrated: X4 applies tracker translation in the ship frame (not head-rotated).
        const float local[3]{m[0][3], m[1][3], m[2][3]};
        data->x = data->raw_x = settings.pos_scale*sx*local[0];
        data->y = data->raw_y = settings.pos_scale*sh*local[1];
        data->z = data->raw_z = settings.pos_scale*sz*local[2];
        {
            std::lock_guard offsets_lock(offsets_mutex);
            eye_offsets.valid = at_use;
            eye_offsets.walking = walking;
            if (at_use) {
                const float axis[3]{sx, sh, sz};
                for (uint32_t e = 0; e < 2; ++e)
                    for (int k = 0; k < 3; ++k) eye_offsets.delta[e][k] = settings.pos_scale*axis[k]*(eye_head[e].m[k][3]-m[k][3]);
                eye_offsets.head = recorded;
            }
        }
        if (GetTickCount64()-reported > 200) { // calibration trace: pose actually sent (pre-gain)
            reported = GetTickCount64();
            char root[1024]{};
            if (GetEnvironmentVariableA("X4VR_CAPTURE_DIR", root, sizeof(root))) { // written off X4's game thread
                char line[256];
                std::snprintf(line, sizeof(line), "%llu %f %f %f %f %f %f\n", reported, yaw, pitch, roll, m[0][3], m[1][3], m[2][3]);
                x4vr::write_file_later(std::string(root)+"/head.txt", line, false);
                // Game state trace, one line per change. Only exports that null-check their game
                // objects (IsHUDActive crashes at the main menu).
                char state[128];
                std::snprintf(state, sizeof(state), "flat=%d menu=%d headtracking=%d ship=%d cutscene=%d walking=%d external=%d", flat, fullscreen_menu(),
                              game_flag("IsHeadTrackingActive"), game_flag("IsPlayerControllingShip"), game_flag("IsFullscreenCutsceneActive"), walking,
                              game_flag("IsExternalViewActive"));
                static std::string last;
                if (last != state) {
                    last = state;
                    x4vr::write_file_later(std::string(root)+"/state.txt", std::to_string(reported)+' '+state+'\n', true);
                }
            }
        }
        if (!logged) { logged = true; OutputDebugStringA("X4VR freetrack: first headset pose delivered to X4\n"); }
        return TRUE;
    } catch (const std::exception& error) {
        failed = true;
        OutputDebugStringA("X4VR freetrack: runtime failure; tracking disabled\n");
        OutputDebugStringA(error.what());
        return FALSE;
    }
}
extern "C" __declspec(dllexport) const char* __cdecl FTGetDllVersion() { return "2.0.0.0"; }
extern "C" __declspec(dllexport) const char* __cdecl FTProvider() { return "X4VR OpenVR"; }
extern "C" __declspec(dllexport) void __cdecl FTReportName(int) {}
