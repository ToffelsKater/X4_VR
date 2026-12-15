#pragma once
// Launcher logic without Win32: stereo.txt profiles and X4's config.xml checks.
#include <cstdlib>
#include <filesystem>
#include <string>
#include <utility>
#include <vector>

namespace x4vr::launcher {

// X4's config.xml in its user folder: Steam keeps one per account in <id>\, GOG one directly in
// the folder. The newest is the one in use.
inline std::filesystem::path newest_config(const std::filesystem::path& base) {
    std::vector<std::filesystem::path> folders{base};
    std::error_code error;
    for (const auto& entry : std::filesystem::directory_iterator(base, error)) folders.push_back(entry.path());
    std::filesystem::path newest;
    std::filesystem::file_time_type time{};
    for (const auto& folder : folders) {
        const auto config = folder/"config.xml";
        const auto modified = std::filesystem::last_write_time(config, error);
        if (!error && (newest.empty() || modified > time)) { newest = config; time = modified; }
    }
    return newest;
}

// Ordered key=value lines (stereo.txt and profile files share the format).
using Settings = std::vector<std::pair<std::string, std::string>>;

inline Settings parse_settings(const std::string& text) {
    Settings out;
    size_t start = 0;
    while (start < text.size()) {
        auto end = text.find('\n', start);
        if (end == std::string::npos) end = text.size();
        auto line = text.substr(start, end-start);
        start = end+1;
        if (!line.empty() && line.back() == '\r') line.pop_back();
        const auto split = line.find('=');
        if (line.empty() || line[0] == '#' || split == std::string::npos) continue;
        out.emplace_back(line.substr(0, split), line.substr(split+1));
    }
    return out;
}
inline std::string format_settings(const Settings& settings) {
    std::string out;
    for (const auto& [key, value] : settings) out += key+'='+value+'\n';
    return out;
}
inline std::string get(const Settings& settings, const std::string& key, const std::string& fallback = {}) {
    for (const auto& [k, v] : settings) if (k == key) return v;
    return fallback;
}
inline void set(Settings& settings, const std::string& key, const std::string& value) {
    for (auto& [k, v] : settings) if (k == key) { v = value; return; }
    settings.emplace_back(key, value);
}

// What a profile holds. Everything else in stereo.txt is X4 calibration from config/stereo.txt.
// x4_width/x4_height are the launcher's own (the resolution the X4 check expects). runtime (openvr
// or openxr) is read by the game at startup from X4VR_RUNTIME; stereo.txt keeps it for bug reports.
inline const std::vector<std::string>& profile_keys() {
    static const std::vector<std::string> keys{"stereo", "pair", "ipd_scale", "predict", "async_submit", "external_vr", "shared_pose", "hud_fixed",
                                               "theater_distance", "theater_width", "runtime", "x4_width", "x4_height"};
    return keys;
}
inline Settings profile_of(const Settings& settings) {
    Settings out;
    for (const auto& key : profile_keys()) {
        const auto value = get(settings, key);
        if (!value.empty()) out.emplace_back(key, value);
    }
    return out;
}
// Live stereo.txt: calibrated defaults, the profile's VR keys on top, recenter counter kept.
inline Settings compose_live(const Settings& defaults, const Settings& profile, const std::string& recenter) {
    auto out = defaults;
    for (const auto& [key, value] : profile) if (key.rfind("x4_", 0) != 0) set(out, key, value);
    if (!recenter.empty()) set(out, "recenter", recenter);
    return out;
}

// The profile with the VR keys of the live stereo.txt on top: a launcher restart keeps what the
// game last used, unsaved changes included (Save still writes them into the profile).
inline Settings with_live(Settings profile, const Settings& live) {
    for (const auto& [key, value] : profile_of(live)) set(profile, key, value);
    return profile;
}

inline bool uses_openxr(const Settings& profile) { return get(profile, "runtime") == "openxr"; }

// X4's config.xml is flat <key>value</key> lines under <root>.
inline bool xml_value(const std::string& xml, const std::string& key, std::string& value) {
    const auto open = "<"+key+">", close = "</"+key+">";
    const auto begin = xml.find(open);
    if (begin == std::string::npos) return false;
    const auto end = xml.find(close, begin);
    if (end == std::string::npos) return false;
    value = xml.substr(begin+open.size(), end-begin-open.size());
    return true;
}
inline std::string xml_set(std::string xml, const std::string& key, const std::string& value) {
    const auto open = "<"+key+">", close = "</"+key+">";
    const auto begin = xml.find(open);
    const auto end = begin == std::string::npos ? std::string::npos : xml.find(close, begin);
    if (end != std::string::npos) return xml.replace(begin+open.size(), end-begin-open.size(), value);
    const auto root = xml.rfind("</root>");
    if (root == std::string::npos) return xml;
    return xml.insert(root, "  "+open+value+close+"\n");
}

struct Check {
    std::string label;
    bool required; // false: recommended only
    bool ok;
    std::string current;
    std::vector<std::pair<std::string, std::string>> fix; // key/value pairs that make it pass
};
// VR requirements from README "In-game settings". width/height 0 = resolution not checked.
// native: stereo=2 also needs X4's screen-space and compute effects off (README "Native stereo";
// the layer draws them for one eye only).
inline std::vector<Check> check_x4(const std::string& xml, int width, int height, bool native = false) {
    std::vector<Check> checks;
    const auto value = [&](const std::string& key) { std::string v; return xml_value(xml, key, v) ? v : std::string("(missing)"); };
    // absent_ok: the setting doesn't exist in older X4 versions, so it can't be on there.
    const auto equals = [&](const char* label, const char* key, const char* want, bool required, bool absent_ok = false) {
        const auto v = value(key);
        checks.push_back({label, required, v == want || (absent_ok && v == "(missing)"), v, {{key, want}}});
    };
    equals("Display mode: Fullscreen", "fullscreen", "true", true);
    equals("Display mode: not borderless", "borderless", "false", true);
    const auto fov = value("fov");
    checks.push_back({"FOV at maximum (120\xC2\xB0)", true, std::atof(fov.c_str()) >= 1.333, fov, {{"fov", "1.3333"}}});
    const auto aa = value("antialiasing");
    checks.push_back({"Anti-aliasing not temporal", true, aa.find("taa") == std::string::npos && aa.find("temporal") == std::string::npos,
                      aa, {{"antialiasing", "none"}}});
    // DLSS upscaling is allowed: tested up to Ultra Performance (2026-09-27) without the eyes
    // mixing. Frame generation inserts frames between two different eyes, so it stays off.
    equals("DLSS frame generation off", "dlssg", "off", true, true);
    equals("AMD FSR frame generation off", "fsr3g", "off", true, true); // new in 9.00
    equals("Upscaling off", "upmode", "none", true);
    equals("VSync off", "presentmode", "immediate", true);
    // The mod paces X4 to the headset, so a cap at or above 90 does nothing in alternate mode
    // (measured 2026-09-29: cap 90 vs off, same frame times), and in pair mode any cap under
    // 180 fps defeats the mode. Off is the one value right for both.
    const auto limited = value("frameratelimit");
    checks.push_back({"Frame rate limit off", true, limited != "true",
                      limited == "true" ? value("frameratetarget")+" fps" : limited, {{"frameratelimit", "false"}}});
    equals("OpenTrack (FreeTrack) support on", "enableopentrack", "true", true);
    equals("Chromatic aberration off", "chromaticaberration", "false", native);
    equals("Distortion off", "distortion", "false", native);
    if (native) { // DLSS works in native stereo too: the layer gives each eye its own DLSS history (src/stereo_dlss.hpp)
        equals("Native stereo: SSAO off", "ssao", "0", true, true);
        equals("Native stereo: screen space reflections off", "ssr", "false", true, true);
        equals("Native stereo: volumetric fog off", "volumetric", "0", true, true);
    }
    if (width > 0 && height > 0) {
        const auto w = value("res_width"), h = value("res_height");
        checks.push_back({"Resolution "+std::to_string(width)+"x"+std::to_string(height), true,
                          std::atoi(w.c_str()) == width && std::atoi(h.c_str()) == height, w+"x"+h,
                          {{"res_width", std::to_string(width)}, {"res_height", std::to_string(height)}}});
    }
    return checks;
}
inline std::string fix_x4(std::string xml, const std::vector<Check>& checks) {
    for (const auto& check : checks)
        if (!check.ok) for (const auto& [key, value] : check.fix) xml = xml_set(xml, key, value);
    return xml;
}

// X4's graphics options as its own options menu offers them (ui/addons/ego_gameoptions/gameoptions.lua,
// X4 9.00), without the ones VR needs fixed (display mode, FOV, VSync, frame generation, FSR, TAA).
// Each choice is the config.xml values it stands for.
using Values = std::vector<std::pair<std::string, std::string>>;
struct GfxChoice { std::string text; Values values; };
struct GfxOption {
    std::string label;
    std::vector<GfxChoice> choices;
    bool native_off = false; // native stereo draws it for one eye only: the first choice (off) there
};
inline const std::vector<GfxOption>& gfx_options() {
    const auto levels = [](const char* key, std::vector<const char*> texts, bool numbered) {
        std::vector<GfxChoice> out;
        static const char* names[] = {"none", "low", "medium", "high"};
        for (size_t i = 0; i < texts.size(); ++i) out.push_back({texts[i], {{key, numbered ? std::to_string(i) : names[i]}}});
        return out;
    };
    const auto share = [](const char* key) {
        std::vector<GfxChoice> out;
        for (const auto* v : {"0.25", "0.50", "0.75", "1.00"}) out.push_back({std::to_string(int(std::atof(v)*100))+" %", {{key, v}}});
        return out;
    };
    static const std::vector<GfxOption> options{
        // DLSS does its own anti-aliasing; X4 greys out its AA option while a DLSS mode is on.
        {"DLSS", {{"Off", {{"dlss", "false"}, {"dlssmode", "off"}}}, {"Auto", {{"dlss", "true"}, {"dlssmode", "auto"}}},
                  {"Quality", {{"dlss", "true"}, {"dlssmode", "quality"}}}, {"Balanced", {{"dlss", "true"}, {"dlssmode", "balanced"}}},
                  {"Performance", {{"dlss", "true"}, {"dlssmode", "performance"}}},
                  {"Ultra Performance", {{"dlss", "true"}, {"dlssmode", "ultra_performance"}}},
                  {"DLAA (anti-aliasing only)", {{"dlss", "true"}, {"dlssmode", "dlaa"}}}}},
        {"Anti-aliasing", {{"Off", {{"antialiasing", "none"}}}, {"FXAA low", {{"antialiasing", "fxaa_low"}}},
                           {"FXAA medium", {{"antialiasing", "fxaa_medium"}}}, {"FXAA high", {{"antialiasing", "fxaa_high"}}},
                           {"MSAA 2x", {{"antialiasing", "msaa_2x"}}}, {"MSAA 4x", {{"antialiasing", "msaa_4x"}}},
                           {"MSAA 8x", {{"antialiasing", "msaa_8x"}}}, {"MSAA 16x", {{"antialiasing", "msaa_16x"}}},
                           {"SSAA 2x", {{"antialiasing", "ssaa_2x"}}}, {"SSAA 4x", {{"antialiasing", "ssaa_4x"}}}}},
        {"Shadows", levels("shadows", {"Off", "Low", "High", "Ultra"}, true)},
        {"Soft shadows", {{"Off", {{"softshadows", "false"}}}, {"On", {{"softshadows", "true"}}}}},
        {"Ambient occlusion (SSAO)", levels("ssao", {"Off", "Low", "Medium", "High", "Ultra"}, true), true},
        {"Glow", levels("glow", {"Off", "Low", "Medium", "High"}, true)},
        {"Texture quality", {{"Low", {{"texturequality", "low"}}}, {"Medium", {{"texturequality", "medium"}}}, {"High", {{"texturequality", "high"}}}}},
        {"Level of detail", share("lodfactor")},
        {"Effect distance", share("effectdistance")},
        {"Screen space reflections", {{"Off", {{"ssr", "false"}}}, {"Low", {{"ssr", "true"}, {"ssrquality", "low"}}},
                                      {"Medium", {{"ssr", "true"}, {"ssrquality", "medium"}}}}, true},
        {"Volumetric fog", levels("volumetric", {"Off", "Low", "Medium", "High"}, true), true},
        {"Parallax occlusion mapping", levels("pom", {"Off", "Low", "Medium", "High"}, false)},
        {"Environment reflections", levels("envmapprobes", {"Off", "Low", "Medium", "High"}, false)},
    };
    return options;
}
// The choice config.xml holds now, or -1 (a value X4's menu doesn't offer, such as a LOD of 83 %).
inline int gfx_current(const std::string& xml, const GfxOption& option) {
    for (size_t i = 0; i < option.choices.size(); ++i) {
        bool all = true;
        for (const auto& [key, want] : option.choices[i].values) { std::string v; all = all && xml_value(xml, key, v) && v == want; }
        if (all) return int(i);
    }
    return -1;
}
// picked: one index per gfx_options() entry, -1 = leave as is. Any change makes X4's preset "custom".
inline std::string gfx_apply(std::string xml, const std::vector<int>& picked, int width, int height) {
    const auto& options = gfx_options();
    const auto before = xml;
    for (size_t i = 0; i < options.size() && i < picked.size(); ++i)
        if (picked[i] >= 0 && picked[i] != gfx_current(xml, options[i]))
            for (const auto& [key, value] : options[i].choices.at(size_t(picked[i])).values) xml = xml_set(xml, key, value);
    if (width > 0 && height > 0) { xml = xml_set(xml, "res_width", std::to_string(width)); xml = xml_set(xml, "res_height", std::to_string(height)); }
    if (xml != before) xml = xml_set(xml, "gfxquality", "0");
    return xml;
}

// Why "Play X4 in VR" is greyed out, and what to do; empty when it can be pressed. One line under
// the button, so only the first reason. missing: missing build files, X4.exe as "..\X4.exe".
inline std::string play_blocked(bool x4_running, bool game_process, const std::vector<std::string>& missing) {
    if (x4_running) return "Close X4 first: it is already running.";
    if (game_process) return "X4 is starting or closing: wait a few seconds.";
    for (const auto& file : missing)
        if (file == "..\\X4.exe") return "X4.exe not found: put the X4 VR folder inside the X4 game folder.";
    if (!missing.empty()) return "Missing "+missing.front()+": download the mod again (source: scripts\\install.ps1).";
    return {};
}

// Last line of pair_stats.txt: "tick submits stale_L stale_R late failed fallback ...".
struct Stats { int fps, late, repeated; };
inline bool parse_stats_line(const std::string& line, Stats& stats) {
    std::vector<long> fields;
    const char* p = line.c_str();
    for (int i = 0; i < 7; ++i) {
        char* end{};
        const long v = std::strtol(p, &end, 10);
        if (end == p) return false;
        fields.push_back(v);
        p = end;
    }
    stats = {int(fields[1]/2), int(fields[4]), int(fields[6])}; // lines cover ~2 s
    return true;
}
}
