// X4 Native VR launcher: pick a profile (VR mode, comfort), check X4's own display settings,
// start the game with the VR layer, and stay open as a live panel. The layer re-reads
// reports/captures/stereo.txt every 0.5 s, so profile changes apply while playing.
#include "launcher_settings.hpp"
#include "hud_mod.hpp"
#include <windows.h>
#include <bcrypt.h>
#include <commctrl.h>
#include <shellapi.h>
#include <shlobj.h>
#include <tlhelp32.h>
#include <wincodec.h>
#include <wrl/client.h>
#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <ctime>
#include <cwctype>
#include <filesystem>
#include <fstream>
#include <map>
#include <set>
#include <sstream>

#pragma comment(linker, "/manifestdependency:\"type='win32' name='Microsoft.Windows.Common-Controls' version='6.0.0.0' processorArchitecture='*' publicKeyToken='6595b64144ccf1df' language='*'\"")

namespace fs = std::filesystem;
using namespace x4vr::launcher;

namespace {
enum Id { ProfileBox = 100, SaveButton, DeleteButton, ModeAlternate, ModePair, ModeMono, ModeNative, ScaleBar, ScaleText,
          PredictBar, PredictText, AsyncBox, ExternalBox, SharedBox, RecenterButton, RuntimeBox, WidthEdit, HeightEdit, ChecksText, FixButton, StatusText, PlayButton, TrackerButton,
          HudEdit, HudApply, HudRemove, HudText, SeatBox, ReportButton, ScreenDistanceEdit, ScreenWidthEdit, PanelEdit, HudFixedBox, FootEdit, GraphicsButton, PlayHint };
constexpr const wchar_t* play_hint = L"In game: Ctrl+F12 recenters, Ctrl+F11 switches to the flat theater screen and back.";
constexpr const wchar_t* project_url = L"https://github.com/ToffelsKater/X4_VR";

struct App {
    fs::path root, bin, captures, profiles, x4_exe;
    Settings profile; // current profile values (saved only on Save)
    HWND window{};
    std::map<int, HWND> controls;
    HFONT font{};
    int dpi = 96;
    HANDLE game{}; // crash_watch (which runs X4) when started from here
    bool filling = false; // controls are being set from a profile: ignore change notifications
} app;

std::wstring widen(const std::string& text) {
    std::wstring out(MultiByteToWideChar(CP_UTF8, 0, text.data(), int(text.size()), nullptr, 0), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, text.data(), int(text.size()), out.data(), int(out.size()));
    return out;
}
std::string narrow(const std::wstring& text) {
    std::string out(WideCharToMultiByte(CP_UTF8, 0, text.data(), int(text.size()), nullptr, 0, nullptr, nullptr), '\0');
    WideCharToMultiByte(CP_UTF8, 0, text.data(), int(text.size()), out.data(), int(out.size()), nullptr, nullptr);
    return out;
}
std::string read_file(const fs::path& path) {
    std::ifstream in(path, std::ios::binary);
    std::ostringstream text; text << in.rdbuf();
    return text.str();
}
// Replace in one step: the layer must never read a half-written stereo.txt.
bool write_file(const fs::path& path, const std::string& text) {
    const auto temp = fs::path(path).concat(L".tmp");
    { std::ofstream out(temp, std::ios::binary); out << text; if (!out) return false; }
    for (int attempt = 0; attempt < 20; ++attempt) { // the layer may have the file open for a moment
        if (MoveFileExW(temp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) return true;
        Sleep(10);
    }
    return false;
}
std::wstring text_of(HWND window) {
    std::wstring text(size_t(GetWindowTextLengthW(window)), L'\0');
    GetWindowTextW(window, text.data(), int(text.size())+1);
    return text;
}
bool running(const wchar_t* exe) {
    const auto snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snapshot == INVALID_HANDLE_VALUE) return false;
    PROCESSENTRY32W entry{sizeof(entry)};
    bool found = false;
    for (auto ok = Process32FirstW(snapshot, &entry); ok && !found; ok = Process32NextW(snapshot, &entry))
        found = !_wcsicmp(entry.szExeFile, exe);
    CloseHandle(snapshot);
    return found;
}
// The Vulkan loader ignores VK_ADD_LAYER_PATH in an elevated process: X4 then runs flat with head tracking only (#21).
bool elevated() { static const bool yes = IsUserAnAdmin(); return yes; }
std::wstring lower(std::wstring text) {
    std::transform(text.begin(), text.end(), text.begin(), [](wchar_t c) { return wchar_t(std::towlower(c)); });
    while (!text.empty() && (text.back() == L'\\' || text.back() == L'/')) text.pop_back();
    return text;
}
bool freetrack_path_ok() {
    wchar_t value[1024]{}; DWORD size = sizeof(value);
    if (RegGetValueW(HKEY_CURRENT_USER, L"Software\\FreeTrack\\FreeTrackClient", L"Path", RRF_RT_REG_SZ, nullptr, value, &size)) return false;
    return lower(value) == lower(app.bin.wstring());
}
// Point X4's FreeTrack lookup at our DLL, as install.ps1 does: a different existing path (a
// real FreeTrack/opentrack install) is kept in config\freetrack-path.backup for uninstall.ps1.
void fix_freetrack_path() {
    wchar_t previous[1024]{}; DWORD size = sizeof(previous);
    if (!RegGetValueW(HKEY_CURRENT_USER, L"Software\\FreeTrack\\FreeTrackClient", L"Path", RRF_RT_REG_SZ, nullptr, previous, &size) &&
        lower(previous) != lower(app.bin.wstring())) {
        std::ofstream backup(app.root/L"config"/L"freetrack-path.backup", std::ios::binary);
        backup << narrow(previous);
    }
    const auto path = app.bin.wstring();
    const auto error = RegSetKeyValueW(HKEY_CURRENT_USER, L"Software\\FreeTrack\\FreeTrackClient", L"Path", REG_SZ,
                                       path.c_str(), DWORD((path.size()+1)*sizeof(wchar_t)));
    MessageBoxW(app.window, error ? L"Could not set the head-tracking path in the registry." :
                (L"Head tracking now uses:\n"+path+L"\n\nStart X4 again if it is running.").c_str(), L"X4 VR", error ? MB_ICONERROR : MB_ICONINFORMATION);
}
// First start with no head tracker configured at all: point X4's FreeTrack support here. Another
// tracker's path (opentrack, TrackIR) is left alone; the Status box offers the button for that.
void default_freetrack_path() {
    DWORD size{};
    if (RegGetValueW(HKEY_CURRENT_USER, L"Software\\FreeTrack\\FreeTrackClient", L"Path", RRF_RT_REG_SZ, nullptr, nullptr, &size) != ERROR_FILE_NOT_FOUND) return;
    const auto path = app.bin.wstring();
    RegSetKeyValueW(HKEY_CURRENT_USER, L"Software\\FreeTrack\\FreeTrackClient", L"Path", REG_SZ, path.c_str(), DWORD((path.size()+1)*sizeof(wchar_t)));
}
fs::path x4_config() { // Documents\Egosoft\X4\<Steam id>\config.xml, or Documents\Egosoft\X4\config.xml (GOG)
    PWSTR documents{};
    if (FAILED(SHGetKnownFolderPath(FOLDERID_Documents, 0, nullptr, &documents))) return {};
    const fs::path base = fs::path(documents)/L"Egosoft"/L"X4";
    CoTaskMemFree(documents);
    return newest_config(base);
}
std::vector<std::string> missing_build_files() {
    std::vector<std::string> missing;
    for (const auto* name : {L"VkLayer_x4vr_observe.json", L"x4vr_observe.dll", L"x4_openvr.dll", L"FreeTrackClient64.dll", L"crash_watch.exe", L"openvr_api.dll"})
        if (!fs::exists(app.bin/name)) missing.push_back(narrow(name));
    if (!fs::exists(app.x4_exe)) missing.push_back("..\\X4.exe");
    return missing;
}

// ---- profiles and the live stereo.txt ----
std::vector<std::wstring> profile_names() {
    std::vector<std::wstring> names;
    std::error_code error;
    for (const auto& entry : fs::directory_iterator(app.profiles, error))
        if (entry.path().extension() == L".txt") names.push_back(entry.path().stem().wstring());
    std::sort(names.begin(), names.end());
    return names;
}
void apply_live(int recenter_step = 0) {
    const auto defaults = parse_settings(read_file(app.root/L"config"/L"stereo.txt"));
    const auto live_path = app.captures/L"stereo.txt";
    const auto recenter = std::atoi(get(parse_settings(read_file(live_path)), "recenter", "0").c_str()) + recenter_step;
    std::error_code error; fs::create_directories(app.captures, error);
    write_file(live_path, format_settings(compose_live(defaults, app.profile, std::to_string(recenter))));
}
void fill_controls() {
    app.filling = true;
    const auto mode = get(app.profile, "stereo", "1");
    const bool pair = get(app.profile, "pair", "0") == "1";
    CheckRadioButton(app.window, ModeAlternate, ModeNative, mode == "0" ? ModeMono : mode == "2" ? ModeNative : pair ? ModePair : ModeAlternate);
    const auto scale = std::atof(get(app.profile, "ipd_scale", "1").c_str());
    SendMessageW(app.controls[ScaleBar], TBM_SETPOS, TRUE, LPARAM(std::lround(scale*100)));
    const auto predict = std::atof(get(app.profile, "predict", "0.035").c_str());
    SendMessageW(app.controls[PredictBar], TBM_SETPOS, TRUE, LPARAM(std::lround(predict*1000)));
    CheckDlgButton(app.window, AsyncBox, get(app.profile, "async_submit", "1") != "0" ? BST_CHECKED : BST_UNCHECKED);
    CheckDlgButton(app.window, ExternalBox, get(app.profile, "external_vr", "0") == "1" ? BST_CHECKED : BST_UNCHECKED);
    CheckDlgButton(app.window, SharedBox, get(app.profile, "shared_pose", "0") == "1" ? BST_CHECKED : BST_UNCHECKED);
    CheckDlgButton(app.window, HudFixedBox, get(app.profile, "hud_fixed", "0") == "1" ? BST_CHECKED : BST_UNCHECKED);
    SendMessageW(app.controls[RuntimeBox], CB_SETCURSEL, uses_openxr(app.profile) ? 1 : 0, 0);
    SetWindowTextW(app.controls[WidthEdit], widen(get(app.profile, "x4_width", "0")).c_str());
    SetWindowTextW(app.controls[HeightEdit], widen(get(app.profile, "x4_height", "0")).c_str());
    SetWindowTextW(app.controls[ScreenDistanceEdit], widen(get(app.profile, "theater_distance", "2")).c_str());
    SetWindowTextW(app.controls[ScreenWidthEdit], widen(get(app.profile, "theater_width", "2.2")).c_str());
    app.filling = false;
}
void update_labels() {
    wchar_t text[64];
    swprintf_s(text, L"%.2f", double(SendMessageW(app.controls[ScaleBar], TBM_GETPOS, 0, 0))/100);
    SetWindowTextW(app.controls[ScaleText], text);
    swprintf_s(text, L"%d ms", int(SendMessageW(app.controls[PredictBar], TBM_GETPOS, 0, 0)));
    SetWindowTextW(app.controls[PredictText], text);
}
// Controls -> profile -> live stereo.txt.
void controls_changed() {
    if (app.filling) return;
    const bool mono = IsDlgButtonChecked(app.window, ModeMono), pair = IsDlgButtonChecked(app.window, ModePair);
    set(app.profile, "stereo", mono ? "0" : IsDlgButtonChecked(app.window, ModeNative) ? "2" : "1");
    set(app.profile, "pair", pair ? "1" : "0");
    char value[32];
    sprintf_s(value, "%.2f", double(SendMessageW(app.controls[ScaleBar], TBM_GETPOS, 0, 0))/100);
    set(app.profile, "ipd_scale", value);
    sprintf_s(value, "%.3f", double(SendMessageW(app.controls[PredictBar], TBM_GETPOS, 0, 0))/1000);
    set(app.profile, "predict", value);
    set(app.profile, "async_submit", IsDlgButtonChecked(app.window, AsyncBox) ? "1" : "0");
    set(app.profile, "external_vr", IsDlgButtonChecked(app.window, ExternalBox) ? "1" : "0");
    set(app.profile, "shared_pose", IsDlgButtonChecked(app.window, SharedBox) ? "1" : "0");
    set(app.profile, "hud_fixed", IsDlgButtonChecked(app.window, HudFixedBox) ? "1" : "0");
    set(app.profile, "runtime", SendMessageW(app.controls[RuntimeBox], CB_GETCURSEL, 0, 0) == 1 ? "openxr" : "openvr");
    set(app.profile, "x4_width", std::to_string(_wtoi(text_of(app.controls[WidthEdit]).c_str())));
    set(app.profile, "x4_height", std::to_string(_wtoi(text_of(app.controls[HeightEdit]).c_str())));
    // Flat screen size in metres. Values outside 0.5-10 (an empty box, "0." while typing) keep the last good one.
    for (const auto& [id, key] : {std::pair{ScreenDistanceEdit, "theater_distance"}, std::pair{ScreenWidthEdit, "theater_width"}}) {
        auto text = text_of(app.controls[id]);
        std::replace(text.begin(), text.end(), L',', L'.'); // "2,5" on comma-decimal keyboards; _wtof would read 2
        const auto metres = _wtof(text.c_str());
        if (metres >= 0.5 && metres <= 10) set(app.profile, key, format_number(metres));
    }
    update_labels();
    apply_live();
}
void remember_profile(const std::wstring& name) {
    std::error_code error; fs::create_directories(app.captures, error);
    write_file(app.captures/L"launcher-profile.txt", narrow(name));
}
void load_profile(const std::wstring& name) {
    app.profile = profile_of(parse_settings(read_file(app.profiles/(name+L".txt"))));
    remember_profile(name);
    fill_controls();
    update_labels();
    apply_live();
}
void refresh_profiles(const std::wstring& select) {
    const auto box = app.controls[ProfileBox];
    SendMessageW(box, CB_RESETCONTENT, 0, 0);
    const auto names = profile_names();
    for (const auto& name : names) SendMessageW(box, CB_ADDSTRING, 0, LPARAM(name.c_str()));
    const auto found = std::find(names.begin(), names.end(), select);
    SendMessageW(box, CB_SETCURSEL, found == names.end() ? WPARAM(-1) : WPARAM(found-names.begin()), 0);
    if (found == names.end()) SetWindowTextW(box, select.c_str());
}
std::wstring chosen_profile() {
    auto name = text_of(app.controls[ProfileBox]);
    name.erase(std::remove_if(name.begin(), name.end(), [](wchar_t c) { return wcschr(L"\\/:*?\"<>|", c) != nullptr; }), name.end());
    return name;
}

// ---- X4 config.xml ----
std::vector<Check> x4_checks(std::string& xml, fs::path& path) {
    path = x4_config();
    xml = path.empty() ? std::string() : read_file(path);
    return xml.empty() ? std::vector<Check>{} : check_x4(xml, std::atoi(get(app.profile, "x4_width", "0").c_str()),
                                                          std::atoi(get(app.profile, "x4_height", "0").c_str()), get(app.profile, "stereo", "1") == "2");
}
// Backs up config.xml next to itself, then writes it. Returns the backup, or empty after an error message.
fs::path write_x4_config(HWND owner, const fs::path& path, const std::string& xml) {
    SYSTEMTIME now; GetLocalTime(&now);
    wchar_t stamp[32]; swprintf_s(stamp, L".bak-%04d%02d%02d-%02d%02d%02d", now.wYear, now.wMonth, now.wDay, now.wHour, now.wMinute, now.wSecond);
    const auto backup = fs::path(path).concat(stamp);
    std::error_code error;
    fs::copy_file(path, backup, fs::copy_options::overwrite_existing, error);
    if (error || !write_file(path, xml)) { MessageBoxW(owner, L"Could not update config.xml.", L"X4 VR", MB_ICONERROR); return {}; }
    return backup;
}
void fix_x4_settings() {
    if (running(L"X4.exe")) { MessageBoxW(app.window, L"Close X4 first: it rewrites config.xml when it exits.", L"X4 VR", MB_ICONWARNING); return; }
    std::string xml; fs::path path;
    const auto checks = x4_checks(xml, path);
    if (xml.empty()) { MessageBoxW(app.window, L"X4's config.xml was not found under Documents\\Egosoft\\X4.", L"X4 VR", MB_ICONWARNING); return; }
    if (const auto backup = write_x4_config(app.window, path, fix_x4(xml, checks)); !backup.empty())
        MessageBoxW(app.window, (L"X4 settings updated.\nBackup: "+backup.wstring()).c_str(), L"X4 VR", MB_ICONINFORMATION);
}

// ---- HUD distance mod: extensions\x4vr_hud, generated from the game's own files (hud_mod.hpp) ----
fs::path hud_extension() { return app.x4_exe.parent_path()/L"extensions"/L"x4vr_hud"; }
std::string md5_hex(const std::string& data) { // X4's catalog index lists an MD5 per file
    unsigned char digest[16]{};
    BCryptHash(BCRYPT_MD5_ALG_HANDLE, nullptr, 0, PUCHAR(data.data()), ULONG(data.size()), digest, sizeof(digest));
    std::string hex;
    for (const auto byte : digest) { char pair[3]; sprintf_s(pair, "%02x", byte); hex += pair; }
    return hex;
}
std::map<std::string, std::string> hud_originals() { return read_game_files(app.x4_exe.parent_path(), hud_sources()); }
std::string source_hash(const std::map<std::string, std::string>& originals) {
    std::string all = hud_layout;
    for (const auto& [path, blob] : originals) all += path+md5_hex(blob);
    return md5_hex(all);
}
Settings installed_hud() { return parse_settings(read_file(hud_extension()/L"x4vr_hud.txt")); } // scale=, panels=, panels_foot=, source=
double installed_panels() { return std::atof(get(installed_hud(), "panels", format_number(corner_pull)).c_str()); }
double installed_foot() { return std::atof(get(installed_hud(), "panels_foot", format_number(foot_pull)).c_str()); }
fs::path x4_content() { const auto config = x4_config(); return config.empty() ? config : config.parent_path()/L"content.xml"; }
bool hud_disabled_in_x4() { bool disabled = false; enable_extension(read_file(x4_content()), "x4vr_hud", disabled); return disabled; }
bool install_hud(double scale, double panels, double foot, std::string& error) {
    const auto originals = hud_originals();
    const auto files = hud_files(originals, scale, error, panels, foot);
    if (files.empty()) return false;
    std::error_code removed;
    fs::remove_all(hud_extension(), removed);
    fs::create_directories(hud_extension(), removed);
    std::ofstream data(hud_extension()/L"subst_01.dat", std::ios::binary);
    std::string index;
    const auto stamp = std::to_string(std::time(nullptr));
    for (const auto& [path, blob] : files) {
        data.write(blob.data(), std::streamsize(blob.size()));
        index += path+' '+std::to_string(blob.size())+' '+stamp+' '+md5_hex(blob)+'\n';
    }
    data.close();
    const auto scale_text = format_number(scale);
    const bool ok = data && write_file(hud_extension()/L"subst_01.cat", index) &&
        write_file(hud_extension()/L"content.xml", "<?xml version=\"1.0\" encoding=\"utf-8\"?>\n"
            "<content id=\"x4vr_hud\" name=\"X4 VR HUD distance\" version=\"100\" save=\"0\" enabled=\"1\"\n"
            "  description=\"Generated by X4VRLauncher: HUD "+scale_text+"x farther away at the same apparent size, for VR. "
            "Built from your own game files.\">\n</content>\n") &&
        write_file(hud_extension()/L"x4vr_hud.txt", format_settings({{"scale", scale_text}, {"panels", format_number(panels)},
                                                                     {"panels_foot", format_number(foot)}, {"source", source_hash(originals)}}));
    if (!ok) error = "could not write "+narrow(hud_extension().wstring());
    return ok;
}
// After an X4 update the mod would replace new game scripts with old copies: rebuild it first.
void refresh_hud_mod() {
    const auto installed = installed_hud();
    const auto scale = std::atof(get(installed, "scale", "0").c_str());
    std::string error;
    if (scale > 0 && get(installed, "source") != source_hash(hud_originals()) && !install_hud(scale, installed_panels(), installed_foot(), error)) {
        std::error_code removed;
        fs::remove_all(hud_extension(), removed);
        MessageBoxW(app.window, widen("The HUD distance mod no longer matches this X4 version ("+error+") and was removed.").c_str(),
                    L"X4 VR", MB_ICONWARNING);
    }
}
void apply_hud(bool remove) {
    if (running(L"X4.exe")) { MessageBoxW(app.window, L"Close X4 first: it loads extensions at startup.", L"X4 VR", MB_ICONWARNING); return; }
    std::error_code removed;
    if (remove) { fs::remove_all(hud_extension(), removed); return; }
    const auto number = [](HWND edit) {
        auto text = text_of(edit);
        std::replace(text.begin(), text.end(), L',', L'.'); // "2,5" on comma-decimal keyboards; _wtof would read 2
        return _wtof(text.c_str());
    };
    const auto scale = number(app.controls[HudEdit]), panels = number(app.controls[PanelEdit]), foot = number(app.controls[FootEdit]);
    if (scale < 1 || scale > 6) { MessageBoxW(app.window, L"HUD distance: use a factor between 1 and 6 (2.5 is a good start).", L"X4 VR", MB_ICONINFORMATION); return; }
    if (panels < 0.2 || panels > 1 || foot < 0.2 || foot > 1) {
        MessageBoxW(app.window, L"Side panels: use values between 0.2 and 1. Smaller moves the message and target panels closer to the "
                                L"centre, 1 is X4's own place (good starts: 1 in the ship, 0.6 on foot).", L"X4 VR", MB_ICONINFORMATION);
        return;
    }
    std::string error;
    if (!install_hud(scale, panels, foot, error)) { MessageBoxW(app.window, widen("Could not build the HUD mod: "+error).c_str(), L"X4 VR", MB_ICONERROR); return; }
    bool disabled = false;
    const auto content = enable_extension(read_file(x4_content()), "x4vr_hud", disabled);
    if (disabled && !write_file(x4_content(), content))
        MessageBoxW(app.window, L"X4 has the HUD distance mod turned off. Turn on \"X4 VR HUD distance\" in X4's Extensions menu.", L"X4 VR", MB_ICONWARNING);
}

// ---- Seat position mod: extensions\x4vr_seat, one XML diff per ship (hud_mod.hpp) ----
fs::path seat_extension() { return app.x4_exe.parent_path()/L"extensions"/L"x4vr_seat"; }
bool seat_installed() { return fs::exists(seat_extension()/L"x4vr_seat.txt"); }
void apply_seat(bool install) {
    if (running(L"X4.exe")) { MessageBoxW(app.window, L"Close X4 first: it loads extensions at startup.", L"X4 VR", MB_ICONWARNING); return; }
    std::error_code error;
    fs::remove_all(seat_extension(), error);
    if (!install) return;
    bool ok = true;
    for (const auto& [path, text] : seat_files()) {
        const auto target = seat_extension()/fs::path(path);
        fs::create_directories(target.parent_path(), error);
        ok = write_file(target, text) && ok;
    }
    if (!ok) { MessageBoxW(app.window, L"Could not write the seat position mod into X4's extensions folder.", L"X4 VR", MB_ICONERROR); return; }
    bool disabled = false;
    const auto content = enable_extension(read_file(x4_content()), "x4vr_seat", disabled);
    if (disabled && !write_file(x4_content(), content))
        MessageBoxW(app.window, L"X4 has the seat position mod turned off. Turn on \"X4 VR seat position\" in X4's Extensions menu.", L"X4 VR", MB_ICONWARNING);
}
// A newer launcher knows more ships: rewrite an installed mod that lists other ones.
void refresh_seat_mod() {
    if (seat_installed() && read_file(seat_extension()/L"x4vr_seat.txt") != seat_files().at("x4vr_seat.txt")) apply_seat(true);
}

// ---- bug report: logs zipped for the GitHub issue (a web link cannot attach files itself) ----
fs::path newest(const fs::path& dir, const std::wstring& prefix, const std::wstring& suffix = L"") {
    fs::path found; fs::file_time_type time{};
    std::error_code error;
    for (const auto& entry : fs::directory_iterator(dir, error)) {
        const auto name = entry.path().filename().wstring();
        if (name.rfind(prefix, 0) || (!suffix.empty() && (name.size() < suffix.size() || name.compare(name.size()-suffix.size(), suffix.size(), suffix))))
            continue;
        const auto modified = entry.last_write_time(error);
        if (!error && (found.empty() || modified > time)) { found = entry.path(); time = modified; }
    }
    return found;
}
void copy_tail(const fs::path& from, const fs::path& to, size_t limit) { // big append-only logs: the end matters
    auto text = read_file(from);
    if (text.empty()) return;
    if (text.size() > limit) { text.erase(0, text.size()-limit); text.erase(0, text.find('\n')+1); }
    std::ofstream(to, std::ios::binary) << text;
}
std::string git_commit() {
    auto release = read_file(app.root/L"version.txt"); // download package
    while (!release.empty() && (release.back() == '\n' || release.back() == '\r')) release.pop_back();
    if (!release.empty()) return release;
    auto head = read_file(app.root/L".git"/L"HEAD");
    while (!head.empty() && (head.back() == '\n' || head.back() == '\r')) head.pop_back();
    if (head.rfind("ref: ", 0)) return head.substr(0, 12);
    auto sha = read_file(app.root/L".git"/widen(head.substr(5)));
    if (sha.empty()) { // packed refs: "<sha> refs/heads/main"
        const auto packed = read_file(app.root/L".git"/L"packed-refs"), ref = head.substr(5);
        const auto at = packed.find(" "+ref);
        if (at != std::string::npos && at >= 40) sha = packed.substr(at-40, 40);
    }
    return sha.substr(0, 12);
}
std::string windows_version() {
    RTL_OSVERSIONINFOW info{sizeof(info)};
    const auto get = reinterpret_cast<LONG (WINAPI*)(RTL_OSVERSIONINFOW*)>(GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "RtlGetVersion"));
    if (!get || get(&info)) return "unknown";
    return std::to_string(info.dwMajorVersion)+"."+std::to_string(info.dwMinorVersion)+"."+std::to_string(info.dwBuildNumber);
}
std::string url_encode(const std::string& text) {
    std::string out;
    for (const unsigned char c : text) {
        if (std::isalnum(c) || strchr("-_.~", c)) out += char(c);
        else { char hex[4]; sprintf_s(hex, "%%%02X", c); out += hex; }
    }
    return out;
}
// One eye dump (BGRA or RGBA, 8 bits) as a JPEG: the raw dump is ~40 MB per eye.
bool write_jpeg(const fs::path& raw, uint32_t width, uint32_t height, bool rgba, const fs::path& out) {
    using Microsoft::WRL::ComPtr;
    const auto data = read_file(raw);
    const size_t pixels = size_t(width)*height;
    if (!pixels || data.size() < pixels*4) return false;
    std::vector<BYTE> bgr(pixels*3);
    for (size_t i = 0; i < pixels; ++i) {
        const auto* from = reinterpret_cast<const BYTE*>(data.data())+4*i;
        bgr[3*i] = from[rgba ? 2 : 0]; bgr[3*i+1] = from[1]; bgr[3*i+2] = from[rgba ? 0 : 2];
    }
    ComPtr<IWICImagingFactory> factory; ComPtr<IWICStream> stream; ComPtr<IWICBitmapEncoder> encoder;
    ComPtr<IWICBitmapFrameEncode> frame; ComPtr<IPropertyBag2> options;
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory)))
        || FAILED(factory->CreateStream(&stream)) || FAILED(stream->InitializeFromFilename(out.c_str(), GENERIC_WRITE))
        || FAILED(factory->CreateEncoder(GUID_ContainerFormatJpeg, nullptr, &encoder))
        || FAILED(encoder->Initialize(stream.Get(), WICBitmapEncoderNoCache)) || FAILED(encoder->CreateNewFrame(&frame, &options)))
        return false;
    PROPBAG2 quality{}; quality.pstrName = const_cast<LPOLESTR>(L"ImageQuality");
    VARIANT value; VariantInit(&value); value.vt = VT_R4; value.fltVal = 0.92f;
    options->Write(1, &quality, &value);
    WICPixelFormatGUID format = GUID_WICPixelFormat24bppBGR;
    return SUCCEEDED(frame->Initialize(options.Get())) && SUCCEEDED(frame->SetSize(width, height)) && SUCCEEDED(frame->SetPixelFormat(&format))
        && format == GUID_WICPixelFormat24bppBGR && SUCCEEDED(frame->WritePixels(height, width*3, UINT(bgr.size()), bgr.data()))
        && SUCCEEDED(frame->Commit()) && SUCCEEDED(encoder->Commit());
}
HWND x4_window() { // X4's visible top-level window, or null
    const auto snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snapshot == INVALID_HANDLE_VALUE) return nullptr;
    PROCESSENTRY32W entry{sizeof(entry)};
    DWORD id = 0;
    for (auto ok = Process32FirstW(snapshot, &entry); ok && !id; ok = Process32NextW(snapshot, &entry))
        if (!_wcsicmp(entry.szExeFile, L"X4.exe")) id = entry.th32ProcessID;
    CloseHandle(snapshot);
    struct Search { DWORD id; HWND found; } search{id, nullptr};
    if (id) EnumWindows([](HWND window, LPARAM data) {
        auto& s = *reinterpret_cast<Search*>(data);
        DWORD owner = 0; GetWindowThreadProcessId(window, &owner);
        if (owner != s.id || !IsWindowVisible(window) || GetWindow(window, GW_OWNER)) return TRUE;
        s.found = window; return FALSE;
    }, LPARAM(&search));
    return search.found;
}
// Asks the running VR layer for a picture of each eye (dump.txt, see observe_layer.cpp) and adds them as JPEGs.
// X4 draws no new frames while it is in the background, and the layer dumps on a new frame: X4 comes to
// the front until the pictures are written.
void add_eye_pictures(const fs::path& staging) {
    std::error_code error;
    const auto x4 = x4_window();
    if (x4) SetForegroundWindow(x4);
    const auto info = app.captures/L"eye-dump.txt", request = app.captures/L"dump.txt";
    const auto before = fs::last_write_time(info, error);
    std::ofstream(request) << '\n';
    for (int i = 0; i < 40 && fs::exists(request, error); ++i) Sleep(100); // the layer polls requests twice a second
    for (int i = 0; i < 100 && fs::last_write_time(info, error) == before; ++i) Sleep(100); // X4 takes a while to draw again
    // A request left from an earlier try can make the layer dump twice: read once the files stay unchanged.
    for (auto seen = fs::last_write_time(info, error); seen != before; ) {
        Sleep(500);
        const auto now = fs::last_write_time(info, error);
        if (now == seen) break;
        seen = now;
    }
    fs::remove(request, error);
    if (x4) SetForegroundWindow(app.window);
    uint32_t width{}, height{}, format{};
    if (fs::last_write_time(info, error) == before || !(std::istringstream(read_file(info)) >> width >> height >> format)) return;
    const bool rgba = format >= 37 && format <= 43, bgra = format >= 44 && format <= 50; // VK_FORMAT_R8G8B8A8_* / B8G8R8A8_*
    for (int eye = 0; eye < 2; ++eye) {
        const auto raw = app.captures/(L"eye-"+std::to_wstring(eye)+L".raw");
        if (rgba || bgra) write_jpeg(raw, width, height, rgba, staging/(eye ? L"eye-right.jpg" : L"eye-left.jpg"));
        fs::remove(raw, error);
    }
    fs::copy_file(info, staging/L"eye-dump.txt", fs::copy_options::overwrite_existing, error);
}
// tar ships with Windows 10 and later; -a picks the zip format from the name. Archive by name: "."
// gives "./file" entries, which Windows Explorer shows as an empty zip.
bool zip_entry(const fs::path& zip, const fs::path& folder, const std::wstring& entry) {
    auto command = L"tar.exe -a -c -f \""+zip.wstring()+L"\" -C \""+folder.wstring()+L"\" \""+entry+L"\"";
    STARTUPINFOW startup{sizeof(startup)};
    PROCESS_INFORMATION process{};
    DWORD code = 1;
    if (CreateProcessW(nullptr, command.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &startup, &process)) {
        WaitForSingleObject(process.hProcess, 120000);
        GetExitCodeProcess(process.hProcess, &code);
        CloseHandle(process.hProcess); CloseHandle(process.hThread);
    }
    return !code;
}
void report_bug() {
    if (MessageBoxW(app.window, L"This packs the VR logs, crash dumps and X4's config.xml into a zip and opens a new GitHub issue. "
                    L"If X4 is running in VR, it also adds a picture of each eye.\n\n"
                    L"The files contain paths from this PC, including your Windows user name. Look through the zip before you attach it.\n\n"
                    L"Creating the issue needs a free GitHub account. Without one, post in the Reddit thread and share the zip through a file host.\n\nContinue?",
                    L"Report a bug", MB_ICONINFORMATION | MB_OKCANCEL) != IDOK) return;
    SYSTEMTIME now; GetLocalTime(&now);
    wchar_t stamp[32]; swprintf_s(stamp, L"%04d%02d%02d-%02d%02d%02d", now.wYear, now.wMonth, now.wDay, now.wHour, now.wMinute, now.wSecond);
    const auto name = std::wstring(L"bug-report-")+stamp;
    const auto staging = app.captures/name, zip = app.captures/(name+L".zip");
    std::error_code error;
    fs::create_directories(staging, error);
    const auto copy = [&](const fs::path& from, const std::wstring& as = L"") {
        if (!from.empty() && fs::exists(from, error)) fs::copy_file(from, staging/(as.empty() ? from.filename().wstring() : as), fs::copy_options::overwrite_existing, error);
    };
    for (const auto* file : {L"stereo.txt", L"launcher-profile.txt", L"head.txt", L"turn.txt"}) copy(app.captures/file);
    for (const auto* file : {L"state.txt", L"pair_stats.txt"}) copy_tail(app.captures/file, staging/file, 64*1024);
    copy(newest(app.captures, L"launcher-", L".stdout.log")); copy(newest(app.captures, L"launcher-", L".stderr.log"));
    if (const auto debug = newest(app.captures, L"debug-"); !debug.empty()) {
        copy_tail(debug/L"debug-events.log", staging/L"debug-events.log", 4*1024*1024);
        copy(newest(debug, L"crash-", L".dmp"));
    }
    if (const auto process = newest(app.captures, L"process-"); !process.empty()) copy_tail(process/L"events.jsonl", staging/L"events.jsonl", 2*1024*1024);
    copy(x4_config(), L"x4-config.xml");
    if (running(L"X4.exe")) add_eye_pictures(staging);
    // Summary for the issue text and system.txt.
    std::string gpu = "unknown";
    const auto events = read_file(staging/L"events.jsonl");
    if (const auto at = events.find("\"gpu\":\""); at != std::string::npos) gpu = events.substr(at+7, events.find('"', at+7)-at-7);
    else { // the VR layer reports the GPU; without the layer (#21), ask Windows for the desktop's adapters
        std::set<std::wstring> adapters;
        DISPLAY_DEVICEW device{sizeof(device)};
        for (DWORD i = 0; EnumDisplayDevicesW(nullptr, i, &device, 0); ++i)
            if (device.StateFlags & DISPLAY_DEVICE_ATTACHED_TO_DESKTOP) adapters.insert(device.DeviceString);
        std::wstring names;
        for (const auto& adapter : adapters) names += (names.empty() ? L"" : L", ")+adapter;
        if (!names.empty()) gpu = narrow(names)+" (VR layer did not report)";
    }
    WIN32_FILE_ATTRIBUTE_DATA x4_file{};
    SYSTEMTIME x4_time{};
    if (GetFileAttributesExW(app.x4_exe.c_str(), GetFileExInfoStandard, &x4_file)) FileTimeToSystemTime(&x4_file.ftLastWriteTime, &x4_time);
    char x4_date[16]; sprintf_s(x4_date, "%04d-%02d-%02d", x4_time.wYear, x4_time.wMonth, x4_time.wDay);
    const auto hud = installed_hud();
    std::string extensions;
    for (const auto& entry : fs::directory_iterator(app.x4_exe.parent_path()/L"extensions", error)) extensions += narrow(entry.path().filename().wstring())+", ";
    const std::string summary = "- X4 VR build: "+git_commit()+"\n- Windows: "+windows_version()+"\n- GPU: "+gpu+
        "\n- X4.exe: "+std::to_string(fs::file_size(app.x4_exe, error))+" bytes, "+x4_date+
        "\n- SteamVR running: "+(running(L"vrserver.exe") ? "yes" : "no")+"\n- HUD distance mod: "+get(hud, "scale", "off")+
        ", side panels "+get(hud, "panels", "default")+" / on foot "+get(hud, "panels_foot", "default")+"\n";
    std::ofstream(staging/L"system.txt", std::ios::binary) << summary << "\nStatus panel:\n" << narrow(text_of(app.controls[StatusText]))
        << "\n\nX4 settings check:\n" << narrow(text_of(app.controls[ChecksText])) << "\n\nExtensions: " << extensions << '\n';
    const bool packed = zip_entry(zip, app.captures, name);
    fs::remove_all(staging, error);
    if (!packed) { MessageBoxW(app.window, (L"Could not create "+zip.wstring()).c_str(), L"Report a bug", MB_ICONERROR); return; }
    // The newest save, as a second zip: saves are ~30 MB, more than GitHub takes per file (25 MB).
    std::string save_note;
    const auto config = x4_config();
    const auto save = config.empty() ? fs::path() : newest(config.parent_path()/L"save", L"", L".xml.gz");
    const auto save_zip = app.captures/(name+L"-save.zip");
    if (!save.empty() && MessageBoxW(app.window, (L"Also pack your newest save game ("+save.filename().wstring()+L", "
            +std::to_wstring(fs::file_size(save, error) >> 20)+L" MB) into a second zip?\n\nIt is too big for GitHub: "
            L"upload it to a file host such as Google Drive and paste the link into the issue.").c_str(),
            L"Report a bug", MB_ICONQUESTION | MB_YESNO) == IDYES) {
        if (zip_entry(save_zip, save.parent_path(), save.filename().wstring()))
            save_note = "**Save game:** upload `"+narrow(save_zip.filename().wstring())+"` to a file host and paste the link here.\n";
        else MessageBoxW(app.window, (L"Could not create "+save_zip.wstring()).c_str(), L"Report a bug", MB_ICONERROR);
    }
    const auto select = L"/select,\""+zip.wstring()+L'"';
    ShellExecuteW(nullptr, L"open", L"explorer.exe", select.c_str(), nullptr, SW_SHOWNORMAL);
    const std::string body = "**What happened?**\n\n\n**Steps to reproduce**\n1. \n\n**What did you expect?**\n\n\n**System** (from X4VRLauncher)\n"+
        summary+"\n**Logs:** drag `"+narrow(zip.filename().wstring())+"` from the Explorer window that just opened into this box.\n"+save_note;
    const auto url = std::wstring(project_url)+L"/issues/new?title="+widen(url_encode("[Bug] "))+L"&body="+widen(url_encode(body));
    ShellExecuteW(nullptr, L"open", url.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
}

// ---- launch: same child environment as scripts/observe.ps1 -Target Game -OpenVRBootstrap -CrashWatch ----
struct CaseInsensitive { bool operator()(const std::wstring& a, const std::wstring& b) const { return _wcsicmp(a.c_str(), b.c_str()) < 0; } };
std::wstring environment_block() {
    std::map<std::wstring, std::wstring, CaseInsensitive> variables;
    const auto strings = GetEnvironmentStringsW();
    for (auto p = strings; *p; p += wcslen(p)+1) {
        const std::wstring entry(p);
        const auto split = entry.find(L'=', 1); // entries like "=C:=C:\" start with '='
        if (split != std::wstring::npos) variables[entry.substr(0, split)] = entry.substr(split+1);
    }
    FreeEnvironmentStringsW(strings);
    const auto prepend = [&](const wchar_t* name, const std::wstring& value) {
        auto& current = variables[name];
        current = current.empty() ? value : value+L';'+current;
    };
    const auto bin = app.bin.wstring();
    prepend(L"PATH", bin); // the layer's dependencies live beside it, not in the game folder
    prepend(L"VK_ADD_LAYER_PATH", bin);
    prepend(L"VK_INSTANCE_LAYERS", L"VK_LAYER_X4VR_observe");
    variables[L"SteamAppId"] = variables[L"SteamGameId"] = L"392160"; // launch directly under Steam's app context
    // Their Vulkan layers load even with the programs closed and break ours (#21). Overwolf's
    // capture layer (VK_LAYER_OW_OBS_HOOK) was seen loaded into X4 in #28.
    for (const auto* off : {L"DISABLE_VULKAN_OBS_CAPTURE", L"DISABLE_RTSS_LAYER", L"DISABLE_VULKAN_OW_OBS_CAPTURE"}) variables[off] = L"1";
    variables[L"X4VR_CAPTURE_DIR"] = app.captures.wstring();
    variables[L"X4VR_OPENVR_BOOTSTRAP"] = L"1"; // the runtime bootstrap, whichever backend
    variables[L"X4VR_RUNTIME"] = uses_openxr(app.profile) ? L"openxr" : L"openvr";
    for (const auto* off : {L"X4VR_CAPTURE_MEMORY", L"X4VR_CAPTURE_NATIVE_CAMERA", L"X4VR_CAPTURE_STACK", L"X4VR_CAPTURE_SHADERS", L"X4VR_HEAD_LOOK", L"X4VR_SCENE_COPY"})
        variables[off] = L"0";
    // A user value replaces the defaults (#34), as on Linux; it should keep -nocputhrottle.
    if (variables[L"X4VR_GAME_ARGS"].empty()) variables[L"X4VR_GAME_ARGS"] = L"-skipintro -nocputhrottle";
    std::wstring block;
    for (const auto& [name, value] : variables) block += name+L'='+value+L'\0';
    return block+L'\0';
}
void play() {
    if (const auto missing = missing_build_files(); !missing.empty()) {
        std::string list; for (const auto& m : missing) list += "\n  "+m;
        MessageBoxW(app.window, widen("Build files missing (run scripts\\install.ps1):"+list).c_str(), L"X4 VR", MB_ICONERROR);
        return;
    }
    if (running(L"X4.exe")) return;
    if (elevated() && MessageBoxW(app.window, L"The launcher runs as administrator. X4 then starts without the VR layer: head tracking works, but no image reaches the headset.\n\n"
                                              L"Close the launcher and start it without administrator rights.\n\nLaunch anyway?",
                                  L"X4 VR", MB_ICONWARNING | MB_YESNO | MB_DEFBUTTON2) != IDYES) return;
    if (!uses_openxr(app.profile) && !running(L"vrserver.exe") && MessageBoxW(app.window, L"SteamVR does not seem to be running. Start it (and your headset software) first.\n\nLaunch anyway?",
                                                 L"X4 VR", MB_ICONWARNING | MB_YESNO) != IDYES) return;
    refresh_hud_mod();
    refresh_seat_mod();
    apply_live();
    const auto stamp = std::to_wstring(GetTickCount64());
    const auto debug = app.captures/(L"debug-launcher-"+stamp);
    SECURITY_ATTRIBUTES inherit{sizeof(inherit), nullptr, TRUE};
    const auto log = [&](const wchar_t* suffix) {
        return CreateFileW((app.captures/(L"launcher-"+stamp+suffix)).c_str(), GENERIC_WRITE, FILE_SHARE_READ, &inherit, CREATE_ALWAYS, 0, nullptr);
    };
    STARTUPINFOW startup{sizeof(startup)};
    startup.dwFlags = STARTF_USESTDHANDLES;
    startup.hStdOutput = log(L".stdout.log"); startup.hStdError = log(L".stderr.log");
    // A source build also has crash_watch_dev.exe (watchpoints, traces); the download only the plain recorder.
    const auto dev_watcher = app.bin/L"crash_watch_dev.exe";
    const auto watcher = (fs::exists(dev_watcher) ? dev_watcher : app.bin/L"crash_watch.exe").wstring();
    auto command = L'"'+watcher+L"\" \""+app.x4_exe.wstring()+L"\" \""+debug.wstring()+L'"';
    auto environment = environment_block();
    PROCESS_INFORMATION process{};
    const bool started = CreateProcessW(watcher.c_str(), command.data(), nullptr, nullptr, TRUE, CREATE_UNICODE_ENVIRONMENT | CREATE_NO_WINDOW,
                                        environment.data(), app.x4_exe.parent_path().c_str(), &startup, &process);
    CloseHandle(startup.hStdOutput); CloseHandle(startup.hStdError);
    if (!started) { MessageBoxW(app.window, L"Could not start the game (crash_watch.exe).", L"X4 VR", MB_ICONERROR); return; }
    CloseHandle(process.hThread);
    app.game = process.hProcess;
}

// ---- status panel (every second) ----
void refresh_status() {
    if (app.game && WaitForSingleObject(app.game, 0) == WAIT_OBJECT_0) { CloseHandle(app.game); app.game = nullptr; }
    const bool x4 = running(L"X4.exe"), steamvr = running(L"vrserver.exe");
    const auto missing = missing_build_files();
    std::string status = uses_openxr(app.profile) ? "VR runtime: OpenXR (Windows' active OpenXR runtime)\r\n"
                         : std::string("SteamVR: ")+(steamvr ? "running" : "not running (start it before Play)")+"\r\n";
    const bool tracker = freetrack_path_ok();
    status += std::string("Head tracking DLL path: ")+(tracker ? "ok" : "not set (press Fix head-tracking path)")+"\r\n";
    status += "Build: "+(missing.empty() ? std::string("ok") : "missing "+missing.front())+"\r\n";
    if (elevated()) status += "Run as administrator: on (no image in the headset)\r\n"; // also lands in the bug report's system.txt
    float now{}, baked{}; // native stereo: the headset's eye distance and the one the shaders use (metres)
    if (x4 && (std::istringstream(read_file(app.captures/L"headset_ipd.txt")) >> now >> baked) && std::fabs(now-baked) > 0.0005f)
        status += "X4: restart it, eye distance is now "+std::to_string(std::lround(now*1000))+" mm (game uses "
                  +std::to_string(std::lround(baked*1000))+" mm)\r\n";
    else status += std::string("X4: ")+(x4 ? "running (changes above apply live)" : "not running")+"\r\n";
    std::error_code error;
    const auto stats_path = app.captures/L"pair_stats.txt";
    const auto age = fs::file_time_type::clock::now()-fs::last_write_time(stats_path, error);
    if (x4 && !error && age < std::chrono::seconds(5)) {
        const auto text = read_file(stats_path);
        const auto end = text.find_last_not_of("\r\n");
        const auto start = end == std::string::npos ? std::string::npos : text.rfind('\n', end);
        Stats stats{};
        if (end != std::string::npos && parse_stats_line(text.substr(start == std::string::npos ? 0 : start+1), stats))
            status += "Headset: "+std::to_string(stats.fps)+" frames/s, late "+std::to_string(stats.late)+", repeated eye images "+std::to_string(stats.repeated);
    }
    SetWindowTextW(app.controls[StatusText], widen(status).c_str());

    std::string xml; fs::path path;
    const auto checks = x4_checks(xml, path);
    std::string lines; int failing = 0;
    for (const auto& check : checks) {
        if (check.ok) continue;
        if (++failing <= 5) lines += std::string(check.required ? "\xE2\x9C\x97 " : "\xE2\x80\xA2 ")+check.label+" (now: "+check.current+")"
                                     +(check.required ? "" : ", recommended")+"\r\n";
    }
    if (failing > 5) lines += "+ "+std::to_string(failing-5)+" more\r\n";
    if (xml.empty()) lines = "X4 config.xml not found (start X4 once).";
    else if (!failing) lines = "\xE2\x9C\x93 All X4 settings match VR requirements.";
    SetWindowTextW(app.controls[ChecksText], widen(lines).c_str());
    EnableWindow(app.controls[FixButton], failing && !x4);
    EnableWindow(app.controls[GraphicsButton], !x4 && !xml.empty());
    // The line under Play says why it is greyed out; with nothing blocking, the in-game keys.
    const auto blocked = play_blocked(x4, app.game != nullptr, missing);
    EnableWindow(app.controls[PlayButton], blocked.empty());
    SetWindowTextW(app.controls[PlayHint], blocked.empty() ? play_hint : widen("\xE2\x9C\x97 "+blocked).c_str());
    EnableWindow(app.controls[TrackerButton], !tracker);

    const auto hud = get(installed_hud(), "scale");
    SetWindowTextW(app.controls[HudText], hud.empty() ? L"Off: X4's HUD sits about 15 cm from your eyes in VR."
                                        : hud_disabled_in_x4() ? L"Off in X4's Extensions menu: press Apply to turn it back on."
                                                               : widen("On: "+hud+"x farther away, same apparent size; side panels "+
                                                                       format_number(installed_panels())+", on foot "+format_number(installed_foot())+".").c_str());
    EnableWindow(app.controls[HudApply], !x4);
    EnableWindow(app.controls[HudRemove], !x4 && !hud.empty());
    CheckDlgButton(app.window, SeatBox, seat_installed() ? BST_CHECKED : BST_UNCHECKED);
    EnableWindow(app.controls[SeatBox], !x4);
    // Native stereo draws both eyes from one pose already; shared_pose only pairs alternating eyes.
    const bool native = get(app.profile, "stereo", "1") == "2";
    EnableWindow(app.controls[SharedBox], !native);
    EnableWindow(app.controls[AsyncBox], !native); // native stereo always uses it
    if (native) CheckDlgButton(app.window, AsyncBox, BST_CHECKED);
}

// ---- window ----
HWND add(const wchar_t* type, const wchar_t* text, DWORD style, int x, int y, int w, int h, int id, HWND parent = nullptr) {
    const auto scale = [](int v) { return MulDiv(v, app.dpi, 96); };
    const auto control = CreateWindowExW(0, type, text, WS_CHILD | WS_VISIBLE | style, scale(x), scale(y), scale(w), scale(h),
                                         parent ? parent : app.window, HMENU(INT_PTR(id)), GetModuleHandleW(nullptr), nullptr);
    SendMessageW(control, WM_SETFONT, WPARAM(app.font), TRUE);
    if (id && !parent) app.controls[id] = control;
    return control;
}

// ---- X4 graphics settings window: config.xml values from X4's own options menu, before the game starts ----
struct Graphics {
    HWND window{}, resolution{};
    std::vector<HWND> boxes; // one per gfx_options() entry; item data = choice index, -1 = keep the current value
    std::vector<std::pair<int, int>> modes;
    bool done = false;
} graphics;
int picked(HWND box) { const auto i = SendMessageW(box, CB_GETCURSEL, 0, 0); return i < 0 ? -1 : int(SendMessageW(box, CB_GETITEMDATA, i, 0)); }
void graphics_dlss_changed() { EnableWindow(graphics.boxes[1], picked(graphics.boxes[0]) == 0); } // X4: AA only without DLSS
bool save_graphics() {
    if (running(L"X4.exe")) { MessageBoxW(graphics.window, L"Close X4 first: it rewrites config.xml when it exits.", L"X4 VR", MB_ICONWARNING); return false; }
    const auto path = x4_config();
    const auto xml = path.empty() ? std::string() : read_file(path);
    if (xml.empty()) { MessageBoxW(graphics.window, L"X4's config.xml was not found under Documents\\Egosoft\\X4.", L"X4 VR", MB_ICONWARNING); return false; }
    std::vector<int> choices;
    for (const auto box : graphics.boxes) choices.push_back(IsWindowEnabled(box) || box != graphics.boxes[1] ? picked(box) : -1);
    const auto mode = SendMessageW(graphics.resolution, CB_GETCURSEL, 0, 0);
    const auto [width, height] = mode < 0 ? std::pair{0, 0} : graphics.modes[size_t(mode)];
    const auto changed = gfx_apply(xml, choices, width, height);
    if (changed != xml && write_x4_config(graphics.window, path, changed).empty()) return false;
    // The resolution check follows the new resolution, unless the profile doesn't check it (0).
    if (width > 0 && std::atoi(get(app.profile, "x4_width", "0").c_str()) > 0) {
        SetWindowTextW(app.controls[WidthEdit], std::to_wstring(width).c_str());
        SetWindowTextW(app.controls[HeightEdit], std::to_wstring(height).c_str());
    }
    return true;
}
LRESULT CALLBACK graphics_proc(HWND window, UINT message, WPARAM w, LPARAM l) {
    switch (message) {
    case WM_COMMAND:
        if (LOWORD(w) == IDOK) { if (save_graphics()) DestroyWindow(window); }
        else if (LOWORD(w) == IDCANCEL) DestroyWindow(window);
        else if (!graphics.boxes.empty() && HWND(l) == graphics.boxes[0] && HIWORD(w) == CBN_SELCHANGE) graphics_dlss_changed();
        return 0;
    case WM_CLOSE: DestroyWindow(window); return 0;
    case WM_DESTROY: graphics.done = true; return 0;
    }
    return DefWindowProcW(window, message, w, l);
}
void graphics_settings() {
    const auto path = x4_config();
    const auto xml = path.empty() ? std::string() : read_file(path);
    if (xml.empty()) { MessageBoxW(app.window, L"X4's config.xml was not found under Documents\\Egosoft\\X4 (start X4 once).", L"X4 VR", MB_ICONWARNING); return; }
    static const bool registered = [] {
        WNDCLASSW type{};
        type.lpfnWndProc = graphics_proc; type.hInstance = GetModuleHandleW(nullptr); type.lpszClassName = L"X4VRGraphics";
        type.hCursor = LoadCursorW(nullptr, IDC_ARROW); type.hbrBackground = HBRUSH(COLOR_BTNFACE+1);
        return RegisterClassW(&type) != 0;
    }();
    (void)registered;
    const auto& options = gfx_options();
    const int rows = int(options.size())+1, height = 16+rows*30+96;
    const DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU;
    RECT size{0, 0, MulDiv(440, app.dpi, 96), MulDiv(height, app.dpi, 96)}, main{};
    AdjustWindowRect(&size, style, FALSE);
    GetWindowRect(app.window, &main);
    graphics = {};
    graphics.window = CreateWindowExW(0, L"X4VRGraphics", L"X4 graphics settings", style,
                                      main.left+std::max(0L, (main.right-main.left-(size.right-size.left))/2), main.top+MulDiv(60, app.dpi, 96),
                                      size.right-size.left, size.bottom-size.top, app.window, nullptr, GetModuleHandleW(nullptr), nullptr);
    const auto window = graphics.window;
    const bool native = get(app.profile, "stereo", "1") == "2";

    // Resolution: the display modes Windows lists (DSR/VSR modes included), as X4's menu does.
    std::string value;
    const int now_w = xml_value(xml, "res_width", value) ? std::atoi(value.c_str()) : 0, now_h = xml_value(xml, "res_height", value) ? std::atoi(value.c_str()) : 0;
    DEVMODEW mode{}; mode.dmSize = sizeof(mode);
    for (DWORD i = 0; EnumDisplaySettingsW(nullptr, i, &mode); ++i) graphics.modes.emplace_back(int(mode.dmPelsWidth), int(mode.dmPelsHeight));
    if (now_w > 0 && now_h > 0) graphics.modes.emplace_back(now_w, now_h);
    std::sort(graphics.modes.begin(), graphics.modes.end());
    graphics.modes.erase(std::unique(graphics.modes.begin(), graphics.modes.end()), graphics.modes.end());
    add(L"STATIC", L"Resolution", 0, 16, 20, 200, 20, 0, window);
    graphics.resolution = add(L"COMBOBOX", L"", CBS_DROPDOWNLIST | WS_VSCROLL | WS_TABSTOP, 220, 16, 204, 300, 0, window);
    for (const auto& [w, h] : graphics.modes) SendMessageW(graphics.resolution, CB_ADDSTRING, 0, LPARAM((std::to_wstring(w)+L" x "+std::to_wstring(h)).c_str()));
    const auto current_mode = std::find(graphics.modes.begin(), graphics.modes.end(), std::pair{now_w, now_h});
    SendMessageW(graphics.resolution, CB_SETCURSEL, current_mode == graphics.modes.end() ? WPARAM(-1) : WPARAM(current_mode-graphics.modes.begin()), 0);

    for (size_t i = 0; i < options.size(); ++i) {
        const auto& option = options[i];
        const int y = 16+int(i+1)*30;
        const bool forced = native && option.native_off;
        add(L"STATIC", widen(option.label+(forced ? " *" : "")).c_str(), 0, 16, y+4, 200, 20, 0, window);
        const auto box = add(L"COMBOBOX", L"", CBS_DROPDOWNLIST | WS_VSCROLL | WS_TABSTOP, 220, y, 204, 300, 0, window);
        for (size_t c = 0; c < option.choices.size(); ++c) {
            const auto item = SendMessageW(box, CB_ADDSTRING, 0, LPARAM(widen(option.choices[c].text).c_str()));
            SendMessageW(box, CB_SETITEMDATA, item, LPARAM(c));
        }
        const int current = gfx_current(xml, option);
        if (current < 0) { // a value X4's menu doesn't list: keep it unless another is picked
            std::string shown;
            for (const auto& [key, want] : option.choices[0].values) if (xml_value(xml, key, value)) shown += (shown.empty() ? "" : ", ")+value;
            const auto item = SendMessageW(box, CB_ADDSTRING, 0, LPARAM(widen("Keep current ("+shown+")").c_str()));
            SendMessageW(box, CB_SETITEMDATA, item, LPARAM(-1));
        }
        SendMessageW(box, CB_SETCURSEL, forced ? 0 : current < 0 ? WPARAM(option.choices.size()) : WPARAM(current), 0);
        if (forced) EnableWindow(box, FALSE);
        graphics.boxes.push_back(box);
    }
    graphics_dlss_changed();
    const int note = 16+rows*30+4;
    add(L"STATIC", native ? L"* Off in native stereo: X4 would draw it for one eye only. Saving backs up config.xml; X4 uses it at its next start."
                          : L"Saving backs up config.xml; X4 uses it at its next start. Display mode, FOV and VSync stay as VR needs them.",
        0, 16, note, 408, 40, 0, window);
    add(L"BUTTON", L"Save", BS_DEFPUSHBUTTON | WS_TABSTOP, 220, note+50, 98, 28, IDOK, window);
    add(L"BUTTON", L"Cancel", BS_PUSHBUTTON | WS_TABSTOP, 326, note+50, 98, 28, IDCANCEL, window);
    ShowWindow(window, SW_SHOW);

    EnableWindow(app.window, FALSE); // modal
    MSG message;
    while (!graphics.done) {
        const auto got = GetMessageW(&message, nullptr, 0, 0);
        if (got <= 0) { if (got == 0) PostQuitMessage(int(message.wParam)); break; }
        if (IsDialogMessageW(window, &message)) continue;
        TranslateMessage(&message); DispatchMessageW(&message);
    }
    EnableWindow(app.window, TRUE);
    SetForegroundWindow(app.window);
}
void create_controls() {
    add(L"STATIC", L"Profile", 0, 16, 18, 60, 20, 0);
    add(L"COMBOBOX", L"", CBS_DROPDOWN | CBS_SORT | WS_VSCROLL | WS_TABSTOP, 80, 14, 244, 200, ProfileBox);
    add(L"BUTTON", L"Save", BS_PUSHBUTTON | WS_TABSTOP, 332, 13, 80, 26, SaveButton);
    add(L"BUTTON", L"Delete", BS_PUSHBUTTON | WS_TABSTOP, 418, 13, 86, 26, DeleteButton);
    add(L"BUTTON", L"VR mode", BS_GROUPBOX, 16, 48, 488, 120, 0);
    add(L"BUTTON", L"Alternate eyes: 45 Hz per eye, needs a steady 90 fps (recommended)", BS_AUTORADIOBUTTON | WS_GROUP | WS_TABSTOP, 28, 68, 470, 22, ModeAlternate);
    add(L"BUTTON", L"Pair: 90 Hz per eye, needs 180 fps (experimental)", BS_AUTORADIOBUTTON, 28, 92, 470, 22, ModePair);
    add(L"BUTTON", L"Mono: same image in both eyes, no depth", BS_AUTORADIOBUTTON, 28, 116, 470, 22, ModeMono);
    add(L"BUTTON", L"Native stereo: both eyes from every frame (experimental, next start)", BS_AUTORADIOBUTTON, 28, 140, 470, 22, ModeNative);
    add(L"STATIC", L"World scale", 0, 16, 184, 110, 20, 0);
    add(TRACKBAR_CLASSW, L"", TBS_NOTICKS | WS_TABSTOP, 124, 178, 300, 30, ScaleBar);
    add(L"STATIC", L"", 0, 432, 184, 72, 20, ScaleText);
    add(L"STATIC", L"Prediction", 0, 16, 220, 110, 20, 0);
    add(TRACKBAR_CLASSW, L"", TBS_NOTICKS | WS_TABSTOP, 124, 214, 300, 30, PredictBar);
    add(L"STATIC", L"", 0, 432, 220, 72, 20, PredictText);
    add(L"STATIC", L"VR runtime", 0, 16, 256, 110, 20, 0);
    add(L"COMBOBOX", L"", CBS_DROPDOWNLIST | WS_TABSTOP, 124, 252, 300, 100, RuntimeBox);
    add(L"STATIC", L"next start", 0, 432, 256, 72, 20, 0);
    add(L"BUTTON", L"Stutter protection (async submission)", BS_AUTOCHECKBOX | WS_TABSTOP, 16, 288, 300, 22, AsyncBox);
    add(L"BUTTON", L"Recenter view (Ctrl+F12)", BS_PUSHBUTTON | WS_TABSTOP, 330, 286, 174, 26, RecenterButton);
    add(L"BUTTON", L"External views (F2/F3): screen fills the view", BS_AUTOCHECKBOX | WS_TABSTOP, 16, 314, 488, 22, ExternalBox);
    add(L"BUTTON", L"Steam Link / Steam Frame: fix the jittering right eye", BS_AUTOCHECKBOX | WS_TABSTOP, 16, 338, 488, 22, SharedBox);
    add(L"BUTTON", L"Cockpit HUD fixed to the ship (no swimming when you turn your head)", BS_AUTOCHECKBOX | WS_TABSTOP, 16, 362, 488, 22, HudFixedBox);
    add(L"STATIC", L"Flat screen distance", 0, 16, 392, 128, 20, 0);
    add(L"EDIT", L"", WS_BORDER | WS_TABSTOP, 148, 389, 48, 24, ScreenDistanceEdit);
    add(L"STATIC", L"m    width", 0, 202, 392, 60, 20, 0);
    add(L"EDIT", L"", WS_BORDER | WS_TABSTOP, 266, 389, 48, 24, ScreenWidthEdit);
    add(L"STATIC", L"m    (0.5 to 10, applies live)", 0, 320, 392, 184, 20, 0);
    add(L"BUTTON", L"X4 settings", BS_GROUPBOX, 16, 426, 488, 170, 0);
    add(L"STATIC", L"Resolution", 0, 28, 450, 80, 20, 0);
    add(L"EDIT", L"", ES_NUMBER | WS_BORDER | WS_TABSTOP, 112, 447, 64, 24, WidthEdit);
    add(L"STATIC", L"x", 0, 182, 450, 12, 20, 0);
    add(L"EDIT", L"", ES_NUMBER | WS_BORDER | WS_TABSTOP, 196, 447, 64, 24, HeightEdit);
    add(L"STATIC", L"(0 = don't check)", 0, 268, 450, 230, 20, 0);
    add(L"STATIC", L"", 0, 28, 478, 470, 80, ChecksText);
    add(L"BUTTON", L"Fix X4 settings", BS_PUSHBUTTON | WS_TABSTOP, 28, 562, 180, 26, FixButton);
    add(L"BUTTON", L"Graphics settings...", BS_PUSHBUTTON | WS_TABSTOP, 216, 562, 150, 26, GraphicsButton);
    add(L"STATIC", L"X4 must be closed", 0, 374, 566, 126, 20, 0);
    add(L"BUTTON", L"HUD distance (X4 extension, applies at the next start)", BS_GROUPBOX, 16, 604, 488, 76, 0);
    add(L"STATIC", L"Factor", 0, 28, 628, 44, 20, 0);
    add(L"EDIT", L"2.5", WS_BORDER | WS_TABSTOP, 74, 625, 40, 24, HudEdit);
    add(L"STATIC", L"Side panels: ship", 0, 122, 628, 104, 20, 0);
    add(L"EDIT", widen(format_number(corner_pull)).c_str(), WS_BORDER | WS_TABSTOP, 228, 625, 40, 24, PanelEdit);
    add(L"STATIC", L"on foot", 0, 276, 628, 46, 20, 0);
    add(L"EDIT", widen(format_number(foot_pull)).c_str(), WS_BORDER | WS_TABSTOP, 324, 625, 40, 24, FootEdit);
    add(L"BUTTON", L"Apply", BS_PUSHBUTTON | WS_TABSTOP, 372, 624, 64, 26, HudApply);
    add(L"BUTTON", L"Remove", BS_PUSHBUTTON | WS_TABSTOP, 440, 624, 58, 26, HudRemove);
    add(L"STATIC", L"", 0, 28, 656, 470, 20, HudText);
    add(L"BUTTON", widen("Camera further back in ships where it sits too far forward ("+seat_ships()+")").c_str(), BS_AUTOCHECKBOX | WS_TABSTOP, 16, 686, 488, 22, SeatBox);
    add(L"BUTTON", L"Status", BS_GROUPBOX, 16, 718, 488, 142, 0);
    add(L"STATIC", L"", 0, 28, 738, 470, 86, StatusText);
    add(L"BUTTON", L"Fix head-tracking path", BS_PUSHBUTTON | WS_TABSTOP, 28, 826, 180, 26, TrackerButton);
    add(L"BUTTON", L"Play X4 in VR", BS_DEFPUSHBUTTON | WS_TABSTOP, 16, 870, 376, 40, PlayButton);
    add(L"BUTTON", L"Report a bug", BS_PUSHBUTTON | WS_TABSTOP, 400, 870, 104, 40, ReportButton);
    add(L"STATIC", play_hint, 0, 16, 918, 488, 20, PlayHint);
    SendMessageW(app.controls[ScaleBar], TBM_SETRANGE, TRUE, MAKELPARAM(50, 200));
    SendMessageW(app.controls[PredictBar], TBM_SETRANGE, TRUE, MAKELPARAM(0, 60));
    SendMessageW(app.controls[RuntimeBox], CB_ADDSTRING, 0, LPARAM(L"OpenVR (SteamVR)"));
    SendMessageW(app.controls[RuntimeBox], CB_ADDSTRING, 0, LPARAM(L"OpenXR (experimental)"));
}
LRESULT CALLBACK window_proc(HWND window, UINT message, WPARAM w, LPARAM l) {
    switch (message) {
    case WM_HSCROLL: controls_changed(); return 0;
    case WM_TIMER: refresh_status(); return 0;
    case WM_CTLCOLORSTATIC: // the reason under a greyed-out Play button in red
        if (HWND(l) == app.controls[PlayHint] && !IsWindowEnabled(app.controls[PlayButton])) {
            SetTextColor(HDC(w), RGB(200, 0, 0));
            SetBkColor(HDC(w), GetSysColor(COLOR_BTNFACE));
            return LRESULT(GetSysColorBrush(COLOR_BTNFACE));
        }
        break;
    case WM_COMMAND: {
        const int id = LOWORD(w), code = HIWORD(w);
        if (id == ProfileBox && code == CBN_SELCHANGE) {
            const auto box = app.controls[ProfileBox];
            const auto index = SendMessageW(box, CB_GETCURSEL, 0, 0);
            if (index >= 0) {
                std::wstring name(size_t(SendMessageW(box, CB_GETLBTEXTLEN, index, 0)), L'\0');
                SendMessageW(box, CB_GETLBTEXT, index, LPARAM(name.data()));
                load_profile(name.c_str());
            }
        } else if (id == SaveButton) {
            const auto name = chosen_profile();
            if (name.empty()) { MessageBoxW(window, L"Type a profile name into the Profile box first.", L"X4 VR", MB_ICONINFORMATION); return 0; }
            std::error_code error; fs::create_directories(app.profiles, error);
            write_file(app.profiles/(name+L".txt"), format_settings(app.profile));
            remember_profile(name);
            refresh_profiles(name);
        } else if (id == DeleteButton) {
            const auto name = chosen_profile();
            if (!name.empty() && MessageBoxW(window, (L"Delete profile \""+name+L"\"?").c_str(), L"X4 VR", MB_ICONQUESTION | MB_YESNO) == IDYES) {
                std::error_code error; fs::remove(app.profiles/(name+L".txt"), error);
                refresh_profiles(L"");
            }
        } else if ((id >= ModeAlternate && id <= ModeNative) || (id >= AsyncBox && id <= SharedBox) || id == HudFixedBox) {
            if (code == BN_CLICKED) controls_changed();
        } else if (id == RuntimeBox && code == CBN_SELCHANGE) {
            controls_changed();
        } else if ((id == WidthEdit || id == HeightEdit || id == ScreenDistanceEdit || id == ScreenWidthEdit) && code == EN_CHANGE) {
            controls_changed();
        } else if (id == RecenterButton) {
            apply_live(1);
        } else if (id == FixButton) {
            fix_x4_settings(); refresh_status();
        } else if (id == GraphicsButton) {
            graphics_settings(); refresh_status();
        } else if (id == TrackerButton) {
            fix_freetrack_path(); refresh_status();
        } else if (id == PlayButton) {
            play(); refresh_status();
        } else if (id == HudApply || id == HudRemove) {
            apply_hud(id == HudRemove); refresh_status();
        } else if (id == SeatBox && code == BN_CLICKED) {
            apply_seat(IsDlgButtonChecked(window, SeatBox) == BST_CHECKED); refresh_status();
        } else if (id == ReportButton) {
            report_bug();
        }
        return 0;
    }
    case WM_DESTROY: PostQuitMessage(0); return 0;
    }
    return DefWindowProcW(window, message, w, l);
}
fs::path find_root() { // a source checkout (CMakeLists.txt) or a download package (version.txt)
    wchar_t module[MAX_PATH]{};
    GetModuleFileNameW(nullptr, module, MAX_PATH);
    for (auto dir = fs::path(module).parent_path(); !dir.empty() && dir != dir.parent_path(); dir = dir.parent_path())
        if (fs::exists(dir/L"config"/L"stereo.txt") && (fs::exists(dir/L"CMakeLists.txt") || fs::exists(dir/L"version.txt"))) return dir;
    return {};
}
}

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int show) {
    SetProcessDPIAware();
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED); // WIC, for the bug report's eye pictures
    app.root = find_root();
    if (app.root.empty()) { MessageBoxW(nullptr, L"Could not find the X4 VR project folder (config\\stereo.txt) next to this program.", L"X4 VR", MB_ICONERROR); return 1; }
    app.bin = app.root/L"build"/L"Release";
    app.captures = app.root/L"reports"/L"captures";
    app.profiles = app.root/L"config"/L"profiles";
    app.x4_exe = app.root.parent_path()/L"X4.exe";
    default_freetrack_path();
    INITCOMMONCONTROLSEX common{sizeof(common), ICC_BAR_CLASSES | ICC_STANDARD_CLASSES};
    InitCommonControlsEx(&common);
    const auto screen = GetDC(nullptr); const int system_dpi = GetDeviceCaps(screen, LOGPIXELSY); ReleaseDC(nullptr, screen);
    // The layout is 946 px tall at 96 dpi: at 125 % on a 1080p screen, Play sat below the screen.
    // Shrink layout and font until the window fits the work area, and place the window inside it.
    const DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX;
    RECT work{}, frame{};
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0);
    AdjustWindowRect(&frame, style, FALSE);
    app.dpi = std::min(system_dpi, int(work.bottom-work.top-(frame.bottom-frame.top))*96/946);
    NONCLIENTMETRICSW metrics{sizeof(metrics)};
    SystemParametersInfoW(SPI_GETNONCLIENTMETRICS, sizeof(metrics), &metrics, 0);
    metrics.lfMessageFont.lfHeight = MulDiv(metrics.lfMessageFont.lfHeight, app.dpi, system_dpi);
    app.font = CreateFontIndirectW(&metrics.lfMessageFont);

    WNDCLASSW type{};
    type.lpfnWndProc = window_proc; type.hInstance = instance; type.lpszClassName = L"X4VRLauncher";
    type.hCursor = LoadCursorW(nullptr, IDC_ARROW); type.hbrBackground = HBRUSH(COLOR_BTNFACE+1);
    type.hIcon = LoadIconW(nullptr, IDI_APPLICATION);
    RegisterClassW(&type);
    RECT size{0, 0, MulDiv(520, app.dpi, 96), MulDiv(946, app.dpi, 96)};
    AdjustWindowRect(&size, style, FALSE);
    const int width = size.right-size.left, height = size.bottom-size.top;
    app.window = CreateWindowExW(0, type.lpszClassName, L"X4 Native VR", style, work.left+std::max(0, int(work.right-work.left-width)/2),
                                 work.top+std::max(0, int(work.bottom-work.top-height)/2), width, height, nullptr, nullptr, instance, nullptr);
    create_controls();
    if (const auto hud = get(installed_hud(), "scale"); !hud.empty()) SetWindowTextW(app.controls[HudEdit], widen(hud).c_str());
    SetWindowTextW(app.controls[PanelEdit], widen(format_number(installed_panels())).c_str());
    SetWindowTextW(app.controls[FootEdit], widen(format_number(installed_foot())).c_str());

    auto last = widen(read_file(app.captures/L"launcher-profile.txt"));
    const auto names = profile_names();
    if (std::find(names.begin(), names.end(), last) == names.end()) last = names.empty() ? L"Default" : names.front();
    refresh_profiles(last);
    if (fs::exists(app.profiles/(last+L".txt"))) {
        const auto live = parse_settings(read_file(app.captures/L"stereo.txt")); // before load_profile rewrites it
        load_profile(last);
        app.profile = with_live(app.profile, live);
        fill_controls(); update_labels(); apply_live();
    }
    else { app.profile = profile_of(parse_settings(read_file(app.captures/L"stereo.txt"))); fill_controls(); update_labels(); }
    refresh_status();
    SetTimer(app.window, 1, 1000, nullptr);
    ShowWindow(app.window, show);

    MSG message;
    while (GetMessageW(&message, nullptr, 0, 0) > 0) {
        if (IsDialogMessageW(app.window, &message)) continue;
        TranslateMessage(&message); DispatchMessageW(&message);
    }
    return 0;
}
