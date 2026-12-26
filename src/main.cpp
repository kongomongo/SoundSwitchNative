#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <windowsx.h>
#include <mmreg.h>
#include <shellapi.h>
#include <shlobj.h>
#include <mmdeviceapi.h>
#include <functiondiscoverykeys_devpkey.h>
#include <propvarutil.h>
#include <commctrl.h>
#include <shlwapi.h>
#include <string>
#include <vector>
#include <algorithm>
#include <fstream>
#include <sstream>
#include "toast.h"

#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "uuid.lib")
#pragma comment(lib, "shell32.lib")
#pragma comment(lib, "comctl32.lib")
#pragma comment(lib, "shlwapi.lib")
#pragma comment(lib, "advapi32.lib")

// Resource ID from app.rc (embedded application icon)
#ifndef IDI_APPICON
#define IDI_APPICON 101
#endif

static const CLSID CLSID_CPolicyConfigClient =
{
    0x870AF99C, 0x171D, 0x4F9E,
    { 0xAF, 0x0D, 0xE6, 0x3D, 0xF4, 0x0C, 0x2B, 0xC9 }
};

static const IID IID_IPolicyConfig =
{
    0xF8679F50, 0x850A, 0x41CF,
    { 0x9C, 0x72, 0x43, 0x0F, 0x29, 0x02, 0x90, 0xC8 }
};

namespace {

// ---------------------------------------------------------------------------
// Constants / IDs
// ---------------------------------------------------------------------------
constexpr UINT WM_TRAY          = WM_APP + 1;
constexpr UINT ID_TRAY          = 1;
constexpr int  HOTKEY_PLAYBACK  = 1;
constexpr int  HOTKEY_CAPTURE   = 2;

constexpr UINT ID_EXIT          = 9000;
constexpr UINT ID_REFRESH       = 9001;
constexpr UINT ID_SETTINGS      = 9002;
constexpr UINT ID_PLAYBACK_BASE = 1000;
constexpr UINT ID_CAPTURE_BASE  = 2000;

// Settings dialog controls
constexpr int IDC_HK_PLAYBACK_EDIT   = 101;
constexpr int IDC_HK_CAPTURE_EDIT    = 102;
constexpr int IDC_PLAYBACK_LIST      = 110;
constexpr int IDC_CAPTURE_LIST       = 111;
constexpr int IDC_PB_UP              = 120;
constexpr int IDC_PB_DOWN            = 121;
constexpr int IDC_CAP_UP             = 122;
constexpr int IDC_CAP_DOWN           = 123;
constexpr int IDC_SAVE               = 130;
constexpr int IDC_CANCEL             = 131;
constexpr int IDC_STATIC_HK_PB       = 140;
constexpr int IDC_STATIC_HK_CAP      = 141;
constexpr int IDC_STATIC_PB          = 142;
constexpr int IDC_STATIC_CAP         = 143;

// ---------------------------------------------------------------------------
// Data structures
// ---------------------------------------------------------------------------
struct Device {
    std::wstring id;
    std::wstring name;
};

struct ConfigDevice {
    std::wstring id;
    std::wstring name;   // last known friendly name (for display when offline)
    bool         enabled = true;
};

struct Hotkey {
    UINT modifiers = 0;  // MOD_CONTROL | MOD_ALT | ...
    UINT vk        = 0;
};

struct Config {
    Hotkey playbackHotkey{ MOD_CONTROL | MOD_ALT, VK_F11 };
    Hotkey captureHotkey { MOD_CONTROL | MOD_ALT, VK_F7  };
    std::vector<ConfigDevice> playbackDevices;
    std::vector<ConfigDevice> captureDevices;
    ToastSettings toast;
};

// ---------------------------------------------------------------------------
// IPolicyConfig (undocumented, same as original)
// ---------------------------------------------------------------------------
struct __declspec(uuid("568b9108-44bf-40b4-9006-86afe5b5a620")) IPolicyConfig;
MIDL_INTERFACE("568b9108-44bf-40b4-9006-86afe5b5a620")
IPolicyConfig : public IUnknown {
    virtual HRESULT STDMETHODCALLTYPE GetMixFormat(PCWSTR, WAVEFORMATEX**) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetDeviceFormat(PCWSTR, INT, WAVEFORMATEX**) = 0;
    virtual HRESULT STDMETHODCALLTYPE ResetDeviceFormat(PCWSTR) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetDeviceFormat(PCWSTR, WAVEFORMATEX*, WAVEFORMATEX*) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetProcessingPeriod(PCWSTR, INT64*, INT64*) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetProcessingPeriod(PCWSTR, PINT64) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetShareMode(PCWSTR, void*) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetShareMode(PCWSTR, void*) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetPropertyValue(PCWSTR, const PROPERTYKEY&, PROPVARIANT*) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetPropertyValue(PCWSTR, const PROPERTYKEY&, PROPVARIANT*) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetDefaultEndpoint(PCWSTR, ERole) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetEndpointVisibility(PCWSTR, INT) = 0;
};

// ---------------------------------------------------------------------------
// Audio helper
// ---------------------------------------------------------------------------
class Audio {
public:
    Audio() {
        CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL,
                         IID_PPV_ARGS(&enumerator_));
    }
    ~Audio() {
        if (enumerator_) enumerator_->Release();
    }

    std::vector<Device> List(EDataFlow flow) const {
        std::vector<Device> result;
        if (!enumerator_) return result;
        IMMDeviceCollection* collection = nullptr;
        if (FAILED(enumerator_->EnumAudioEndpoints(flow, DEVICE_STATE_ACTIVE, &collection)))
            return result;
        UINT count = 0;
        collection->GetCount(&count);
        for (UINT i = 0; i < count; ++i) {
            IMMDevice* device = nullptr;
            if (FAILED(collection->Item(i, &device))) continue;
            LPWSTR id = nullptr;
            IPropertyStore* props = nullptr;
            std::wstring name = L"(unnamed audio device)";
            if (SUCCEEDED(device->GetId(&id))) {
                if (SUCCEEDED(device->OpenPropertyStore(STGM_READ, &props))) {
                    PROPVARIANT value;
                    PropVariantInit(&value);
                    if (SUCCEEDED(props->GetValue(PKEY_Device_FriendlyName, &value)) &&
                        value.vt == VT_LPWSTR && value.pwszVal)
                        name = value.pwszVal;
                    PropVariantClear(&value);
                    props->Release();
                }
                result.push_back({id, name});
                CoTaskMemFree(id);
            }
            device->Release();
        }
        collection->Release();
        return result;
    }

    std::wstring DefaultId(EDataFlow flow) const {
        IMMDevice* device = nullptr;
        LPWSTR id = nullptr;
        std::wstring result;
        if (enumerator_ &&
            SUCCEEDED(enumerator_->GetDefaultAudioEndpoint(flow, eMultimedia, &device))) {
            if (SUCCEEDED(device->GetId(&id))) {
                result = id;
                CoTaskMemFree(id);
            }
            device->Release();
        }
        return result;
    }

    HRESULT SetDefault(const std::wstring& id) const {
        IPolicyConfig* policy = nullptr;
        HRESULT hr = CoCreateInstance(CLSID_CPolicyConfigClient, nullptr, CLSCTX_ALL,
                                      IID_IPolicyConfig, reinterpret_cast<void**>(&policy));
        if (FAILED(hr)) return hr;
        hr = policy->SetDefaultEndpoint(id.c_str(), eConsole);
        if (SUCCEEDED(hr)) hr = policy->SetDefaultEndpoint(id.c_str(), eMultimedia);
        if (SUCCEEDED(hr)) hr = policy->SetDefaultEndpoint(id.c_str(), eCommunications);
        policy->Release();
        return hr;
    }

private:
    IMMDeviceEnumerator* enumerator_ = nullptr;
};

// ---------------------------------------------------------------------------
// Globals
// ---------------------------------------------------------------------------
Audio*  g_audio   = nullptr;
HWND    g_hwnd    = nullptr;
HINSTANCE g_inst  = nullptr;
Config  g_config;
HWND    g_settingsHwnd = nullptr;

void ShowError(HRESULT hr) {
    // A toast instead of a message box, which could pull focus from a game
    wchar_t text[64];
    swprintf_s(text, L"Error 0x%08X", static_cast<unsigned>(hr));
    ShowToast(g_inst, g_config.toast, ToastKind::Error, text);
}

// Makes the device the default and shows the result
void SwitchTo(EDataFlow flow, const Device& device) {
    const HRESULT hr = g_audio->SetDefault(device.id);
    if (FAILED(hr)) {
        ShowError(hr);
        return;
    }
    if (!g_config.toast.enabled) return;
    ShowToast(g_inst, g_config.toast,
              flow == eRender ? ToastKind::Playback : ToastKind::Capture,
              device.name);
}

// ---------------------------------------------------------------------------
// Path helpers
// ---------------------------------------------------------------------------
std::wstring GetConfigDir() {
    wchar_t path[MAX_PATH] = {};
    if (FAILED(SHGetFolderPathW(nullptr, CSIDL_APPDATA, nullptr, 0, path)))
        return L"";
    std::wstring dir = path;
    dir += L"\\SoundSwitchNative";
    CreateDirectoryW(dir.c_str(), nullptr);  // ignore error if exists
    return dir;
}

std::wstring GetConfigPath() {
    return GetConfigDir() + L"\\config.ini";
}

// ---------------------------------------------------------------------------
// String helpers
// ---------------------------------------------------------------------------
std::string Narrow(const std::wstring& ws) {
    if (ws.empty()) return {};
    int len = WideCharToMultiByte(CP_UTF8, 0, ws.c_str(), static_cast<int>(ws.size()),
                                  nullptr, 0, nullptr, nullptr);
    std::string s(len, 0);
    WideCharToMultiByte(CP_UTF8, 0, ws.c_str(), static_cast<int>(ws.size()),
                        s.data(), len, nullptr, nullptr);
    return s;
}

std::wstring Widen(const std::string& s) {
    if (s.empty()) return {};
    int len = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), static_cast<int>(s.size()),
                                  nullptr, 0);
    std::wstring ws(len, 0);
    MultiByteToWideChar(CP_UTF8, 0, s.c_str(), static_cast<int>(s.size()),
                        ws.data(), len);
    return ws;
}

std::wstring Trim(const std::wstring& s) {
    size_t start = s.find_first_not_of(L" \t\r\n");
    if (start == std::wstring::npos) return L"";
    size_t end = s.find_last_not_of(L" \t\r\n");
    return s.substr(start, end - start + 1);
}

// ---------------------------------------------------------------------------
// Hotkey string conversion
// ---------------------------------------------------------------------------
std::wstring HotkeyToString(const Hotkey& hk) {
    if (hk.vk == 0) return L"(none)";
    std::wstring s;
    if (hk.modifiers & MOD_CONTROL) s += L"Ctrl+";
    if (hk.modifiers & MOD_ALT)     s += L"Alt+";
    if (hk.modifiers & MOD_SHIFT)   s += L"Shift+";
    if (hk.modifiers & MOD_WIN)     s += L"Win+";

    if (hk.vk >= VK_F1 && hk.vk <= VK_F24) {
        s += L"F" + std::to_wstring(hk.vk - VK_F1 + 1);
    } else if (hk.vk >= 'A' && hk.vk <= 'Z') {
        s += static_cast<wchar_t>(hk.vk);
    } else if (hk.vk >= '0' && hk.vk <= '9') {
        s += static_cast<wchar_t>(hk.vk);
    } else {
        switch (hk.vk) {
        case VK_SPACE:     s += L"Space"; break;
        case VK_TAB:       s += L"Tab"; break;
        case VK_ESCAPE:    s += L"Esc"; break;
        case VK_RETURN:    s += L"Enter"; break;
        case VK_BACK:      s += L"Backspace"; break;
        case VK_INSERT:    s += L"Insert"; break;
        case VK_DELETE:    s += L"Delete"; break;
        case VK_HOME:      s += L"Home"; break;
        case VK_END:       s += L"End"; break;
        case VK_PRIOR:     s += L"PageUp"; break;
        case VK_NEXT:      s += L"PageDown"; break;
        case VK_LEFT:      s += L"Left"; break;
        case VK_RIGHT:     s += L"Right"; break;
        case VK_UP:        s += L"Up"; break;
        case VK_DOWN:      s += L"Down"; break;
        case VK_OEM_PLUS:  s += L"+"; break;
        case VK_OEM_MINUS: s += L"-"; break;
        case VK_OEM_COMMA: s += L","; break;
        case VK_OEM_PERIOD:s += L"."; break;
        default:           s += L"Key" + std::to_wstring(hk.vk); break;
        }
    }
    return s;
}

Hotkey StringToHotkey(const std::wstring& str) {
    Hotkey hk{};
    std::wstring s = Trim(str);
    if (s.empty() || s == L"(none)") return hk;

    // Upper-case for easier matching
    std::wstring upper = s;
    for (auto& c : upper) c = static_cast<wchar_t>(towupper(c));

    size_t pos = 0;
    auto starts_with = [&](const wchar_t* tok) {
        size_t len = wcslen(tok);
        if (upper.compare(pos, len, tok) == 0) {
            pos += len;
            return true;
        }
        return false;
    };

    while (pos < upper.size()) {
        if (starts_with(L"CTRL+") || starts_with(L"CONTROL+")) {
            hk.modifiers |= MOD_CONTROL;
        } else if (starts_with(L"ALT+")) {
            hk.modifiers |= MOD_ALT;
        } else if (starts_with(L"SHIFT+")) {
            hk.modifiers |= MOD_SHIFT;
        } else if (starts_with(L"WIN+") || starts_with(L"WINDOWS+")) {
            hk.modifiers |= MOD_WIN;
        } else {
            break;
        }
    }

    std::wstring key = upper.substr(pos);
    if (key.empty()) return {};

    if (key[0] == L'F' && key.size() > 1) {
        int n = _wtoi(key.c_str() + 1);
        if (n >= 1 && n <= 24) {
            hk.vk = VK_F1 + (n - 1);
            return hk;
        }
    }
    if (key.size() == 1) {
        wchar_t c = key[0];
        if ((c >= L'A' && c <= L'Z') || (c >= L'0' && c <= L'9')) {
            hk.vk = static_cast<UINT>(c);
            return hk;
        }
    }

    static const struct { const wchar_t* name; UINT vk; } table[] = {
        { L"SPACE",     VK_SPACE },
        { L"TAB",       VK_TAB },
        { L"ESC",       VK_ESCAPE },
        { L"ESCAPE",    VK_ESCAPE },
        { L"ENTER",     VK_RETURN },
        { L"RETURN",    VK_RETURN },
        { L"BACKSPACE", VK_BACK },
        { L"INSERT",    VK_INSERT },
        { L"DELETE",    VK_DELETE },
        { L"HOME",      VK_HOME },
        { L"END",       VK_END },
        { L"PAGEUP",    VK_PRIOR },
        { L"PAGEDOWN",  VK_NEXT },
        { L"LEFT",      VK_LEFT },
        { L"RIGHT",     VK_RIGHT },
        { L"UP",        VK_UP },
        { L"DOWN",      VK_DOWN },
        { L"+",         VK_OEM_PLUS },
        { L"-",         VK_OEM_MINUS },
        { L",",         VK_OEM_COMMA },
        { L".",         VK_OEM_PERIOD },
    };
    for (const auto& e : table) {
        if (key == e.name) {
            hk.vk = e.vk;
            return hk;
        }
    }
    return {};  // invalid
}

// ---------------------------------------------------------------------------
// Toast option conversion
// ---------------------------------------------------------------------------
// Same order as the ToastPosition enum
const wchar_t* const kPositionNames[] = {
    L"TopLeft", L"TopCenter", L"TopRight",
    L"BottomLeft", L"BottomCenter", L"BottomRight"
};

// Keeps the current value if the text is not a number
void ReadInt(const std::wstring& text, int& value, int low, int high) {
    wchar_t* end = nullptr;
    const long n = wcstol(text.c_str(), &end, 10);
    if (end != text.c_str())
        value = static_cast<int>(std::clamp(n, static_cast<long>(low), static_cast<long>(high)));
}

// "#RRGGBB"
void ReadColor(const std::wstring& text, COLORREF& color) {
    if (text.size() != 7 || text[0] != L'#' ||
        text.find_first_not_of(L"0123456789abcdefABCDEF", 1) != std::wstring::npos)
        return;
    const unsigned long n = wcstoul(text.c_str() + 1, nullptr, 16);
    color = RGB((n >> 16) & 0xFF, (n >> 8) & 0xFF, n & 0xFF);
}

std::wstring ColorToString(COLORREF color) {
    wchar_t text[8];
    swprintf_s(text, L"#%02X%02X%02X",
               GetRValue(color), GetGValue(color), GetBValue(color));
    return text;
}

void ReadToastOption(const std::wstring& key, const std::wstring& val) {
    ToastSettings& t = g_config.toast;
    if (key == L"Enabled") t.enabled = (val != L"0");
    else if (key == L"Width") ReadInt(val, t.width, 280, 900);
    else if (key == L"Margin") ReadInt(val, t.margin, 0, 500);
    else if (key == L"DurationMs") ReadInt(val, t.durationMs, 500, 10000);
    else if (key == L"Opacity") ReadInt(val, t.opacity, 20, 100);
    else if (key == L"AccentColor") ReadColor(val, t.accent);
    else if (key == L"Position") {
        for (int i = 0; i < 6; ++i) {
            if (_wcsicmp(val.c_str(), kPositionNames[i]) == 0)
                t.position = static_cast<ToastPosition>(i);
        }
    }
}

// ---------------------------------------------------------------------------
// Config load / save (simple INI)
// ---------------------------------------------------------------------------
void SaveConfig() {
    const std::wstring path = GetConfigPath();
    std::ofstream f(Narrow(path), std::ios::binary | std::ios::trunc);
    if (!f) return;

    auto writeW = [&](const std::wstring& line) {
        std::string u8 = Narrow(line);
        f.write(u8.data(), static_cast<std::streamsize>(u8.size()));
        f.put('\n');
    };

    writeW(L"[Hotkeys]");
    writeW(L"Playback=" + HotkeyToString(g_config.playbackHotkey));
    writeW(L"Capture="  + HotkeyToString(g_config.captureHotkey));
    writeW(L"");

    const ToastSettings& t = g_config.toast;
    writeW(L"[Toast]");
    writeW(t.enabled ? L"Enabled=1" : L"Enabled=0");
    writeW(L"Width=" + std::to_wstring(t.width));
    writeW(std::wstring(L"Position=") + kPositionNames[static_cast<int>(t.position)]);
    writeW(L"Margin=" + std::to_wstring(t.margin));
    writeW(L"DurationMs=" + std::to_wstring(t.durationMs));
    writeW(L"Opacity=" + std::to_wstring(t.opacity));
    writeW(L"AccentColor=" + ColorToString(t.accent));
    writeW(L"");

    writeW(L"[PlaybackDevices]");
    for (const auto& d : g_config.playbackDevices) {
        writeW((d.enabled ? L"1|" : L"0|") + d.id + L"|" + d.name);
    }
    writeW(L"");

    writeW(L"[CaptureDevices]");
    for (const auto& d : g_config.captureDevices) {
        writeW((d.enabled ? L"1|" : L"0|") + d.id + L"|" + d.name);
    }
}

void LoadConfig() {
    g_config = Config{};  // defaults

    const std::wstring path = GetConfigPath();
    std::ifstream f(Narrow(path), std::ios::binary);
    if (!f) return;

    std::string content((std::istreambuf_iterator<char>(f)),
                         std::istreambuf_iterator<char>());
    std::wstring wcontent = Widen(content);

    std::wstringstream ss(wcontent);
    std::wstring line;
    enum class Section { None, Hotkeys, Toast, Playback, Capture };
    Section section = Section::None;

    while (std::getline(ss, line)) {
        // strip CR if present
        if (!line.empty() && line.back() == L'\r') line.pop_back();
        line = Trim(line);
        if (line.empty() || line[0] == L';') continue;

        if (line[0] == L'[') {
            if (line == L"[Hotkeys]") section = Section::Hotkeys;
            else if (line == L"[Toast]") section = Section::Toast;
            else if (line == L"[PlaybackDevices]") section = Section::Playback;
            else if (line == L"[CaptureDevices]") section = Section::Capture;
            else section = Section::None;
            continue;
        }

        if (section == Section::Hotkeys) {
            auto eq = line.find(L'=');
            if (eq == std::wstring::npos) continue;
            std::wstring key = Trim(line.substr(0, eq));
            std::wstring val = Trim(line.substr(eq + 1));
            if (key == L"Playback") g_config.playbackHotkey = StringToHotkey(val);
            else if (key == L"Capture") g_config.captureHotkey = StringToHotkey(val);
        } else if (section == Section::Toast) {
            auto eq = line.find(L'=');
            if (eq == std::wstring::npos) continue;
            ReadToastOption(Trim(line.substr(0, eq)), Trim(line.substr(eq + 1)));
        } else if (section == Section::Playback || section == Section::Capture) {
            // format: 0|id|name   or  1|id|name
            auto p1 = line.find(L'|');
            if (p1 == std::wstring::npos) continue;
            auto p2 = line.find(L'|', p1 + 1);
            if (p2 == std::wstring::npos) continue;
            bool enabled = (line[0] == L'1');
            std::wstring id   = line.substr(p1 + 1, p2 - p1 - 1);
            std::wstring name = line.substr(p2 + 1);
            ConfigDevice cd{ id, name, enabled };
            if (section == Section::Playback)
                g_config.playbackDevices.push_back(cd);
            else
                g_config.captureDevices.push_back(cd);
        }
    }
}

// ---------------------------------------------------------------------------
// Merge live devices into config (add new ones, update names, keep order)
// ---------------------------------------------------------------------------
void MergeDevices(EDataFlow flow) {
    auto live = g_audio->List(flow);
    auto& cfgList = (flow == eRender) ? g_config.playbackDevices
                                      : g_config.captureDevices;

    // Update names for known devices that are currently present
    for (auto& cd : cfgList) {
        for (const auto& ld : live) {
            if (ld.id == cd.id) {
                cd.name = ld.name;
                break;
            }
        }
    }

    // Append any brand-new devices (enabled by default)
    for (const auto& ld : live) {
        bool found = false;
        for (const auto& cd : cfgList) {
            if (cd.id == ld.id) { found = true; break; }
        }
        if (!found) {
            cfgList.push_back({ ld.id, ld.name, true });
        }
    }
}

// ---------------------------------------------------------------------------
// Hotkey registration
// ---------------------------------------------------------------------------
void UnregisterHotkeys() {
    if (g_hwnd) {
        UnregisterHotKey(g_hwnd, HOTKEY_PLAYBACK);
        UnregisterHotKey(g_hwnd, HOTKEY_CAPTURE);
    }
}

void RegisterHotkeys() {
    UnregisterHotkeys();
    if (!g_hwnd) return;

    if (g_config.playbackHotkey.vk != 0) {
        RegisterHotKey(g_hwnd, HOTKEY_PLAYBACK,
                       g_config.playbackHotkey.modifiers | MOD_NOREPEAT,
                       g_config.playbackHotkey.vk);
    }
    if (g_config.captureHotkey.vk != 0) {
        RegisterHotKey(g_hwnd, HOTKEY_CAPTURE,
                       g_config.captureHotkey.modifiers | MOD_NOREPEAT,
                       g_config.captureHotkey.vk);
    }
}

// ---------------------------------------------------------------------------
// Switching logic – only enabled + currently present devices, in config order
// ---------------------------------------------------------------------------
void SwitchNext(EDataFlow flow) {
    const auto& cfgList = (flow == eRender) ? g_config.playbackDevices
                                            : g_config.captureDevices;
    auto live = g_audio->List(flow);

    // Build ordered list of candidates that are both enabled and present
    std::vector<Device> candidates;
    for (const auto& cd : cfgList) {
        if (!cd.enabled) continue;
        for (const auto& ld : live) {
            if (ld.id == cd.id) {
                candidates.push_back(ld);
                break;
            }
        }
    }

    if (candidates.size() < 2) return;  // nothing useful to cycle

    const auto current = g_audio->DefaultId(flow);
    auto it = std::find_if(candidates.begin(), candidates.end(),
                           [&](const Device& d) { return d.id == current; });
    size_t index = (it == candidates.end())
                       ? 0
                       : (static_cast<size_t>(it - candidates.begin()) + 1) % candidates.size();

    SwitchTo(flow, candidates[index]);
}

// ---------------------------------------------------------------------------
// Tray menu
// ---------------------------------------------------------------------------
void AddDeviceMenu(HMENU menu, EDataFlow flow, UINT base) {
    auto devices = g_audio->List(flow);
    const auto current = g_audio->DefaultId(flow);
    if (devices.empty()) {
        AppendMenuW(menu, MF_STRING | MF_GRAYED, 0, L"(No active devices)");
        return;
    }
    for (size_t i = 0; i < devices.size() && i < 100; ++i) {
        std::wstring label = devices[i].name;
        if (devices[i].id == current) label = L"\u2713 " + label;
        AppendMenuW(menu, MF_STRING, base + static_cast<UINT>(i), label.c_str());
    }
}

void OpenSettings();  // forward declaration

void ShowTrayMenu() {
    HMENU menu = CreatePopupMenu();
    HMENU playback = CreatePopupMenu();
    HMENU capture  = CreatePopupMenu();
    AddDeviceMenu(playback, eRender,  ID_PLAYBACK_BASE);
    AddDeviceMenu(capture,  eCapture, ID_CAPTURE_BASE);
    AppendMenuW(menu, MF_POPUP, reinterpret_cast<UINT_PTR>(playback), L"Playback device");
    AppendMenuW(menu, MF_POPUP, reinterpret_cast<UINT_PTR>(capture),  L"Recording device");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, ID_SETTINGS, L"Settings...");
    AppendMenuW(menu, MF_STRING, ID_REFRESH,  L"Refresh menu");
    AppendMenuW(menu, MF_STRING, ID_EXIT,     L"Exit");

    POINT p;
    GetCursorPos(&p);
    SetForegroundWindow(g_hwnd);
    UINT cmd = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON, p.x, p.y, 0, g_hwnd, nullptr);

    if (cmd >= ID_PLAYBACK_BASE && cmd < ID_PLAYBACK_BASE + 100) {
        auto list = g_audio->List(eRender);
        size_t i = cmd - ID_PLAYBACK_BASE;
        if (i < list.size()) SwitchTo(eRender, list[i]);
    } else if (cmd >= ID_CAPTURE_BASE && cmd < ID_CAPTURE_BASE + 100) {
        auto list = g_audio->List(eCapture);
        size_t i = cmd - ID_CAPTURE_BASE;
        if (i < list.size()) SwitchTo(eCapture, list[i]);
    } else if (cmd == ID_SETTINGS) {
        OpenSettings();
    } else if (cmd == ID_EXIT) {
        PostMessageW(g_hwnd, WM_CLOSE, 0, 0);
    }
    // ID_REFRESH does nothing special – menu is rebuilt every time

    DestroyMenu(menu);
}

// ---------------------------------------------------------------------------
// Settings dialog – pure Win32, no resource file
// ---------------------------------------------------------------------------
struct SettingsState {
    Hotkey playbackHk;
    Hotkey captureHk;
    std::vector<ConfigDevice> playback;
    std::vector<ConfigDevice> capture;
    // temporary while capturing a hotkey
    int capturingControl = 0;  // IDC_HK_PLAYBACK_EDIT or IDC_HK_CAPTURE_EDIT
};

SettingsState g_settings;
WNDPROC g_oldEditProc = nullptr;

// Subclass proc so the edit controls can capture hotkey key-downs
LRESULT CALLBACK HotkeyEditProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    if (msg == WM_KEYDOWN || msg == WM_SYSKEYDOWN) {
        UINT vk = static_cast<UINT>(wParam);
        // Ignore pure modifier keys
        if (vk != VK_CONTROL && vk != VK_SHIFT && vk != VK_MENU &&
            vk != VK_LWIN && vk != VK_RWIN) {
            Hotkey hk{};
            if (GetKeyState(VK_CONTROL) & 0x8000) hk.modifiers |= MOD_CONTROL;
            if (GetKeyState(VK_MENU)    & 0x8000) hk.modifiers |= MOD_ALT;
            if (GetKeyState(VK_SHIFT)   & 0x8000) hk.modifiers |= MOD_SHIFT;
            if ((GetKeyState(VK_LWIN) & 0x8000) || (GetKeyState(VK_RWIN) & 0x8000))
                hk.modifiers |= MOD_WIN;
            hk.vk = vk;

            int ctrlId = GetDlgCtrlID(hwnd);
            if (ctrlId == IDC_HK_PLAYBACK_EDIT) {
                g_settings.playbackHk = hk;
            } else {
                g_settings.captureHk = hk;
            }
            SetWindowTextW(hwnd, HotkeyToString(hk).c_str());
            g_settings.capturingControl = 0;
            // Move focus away
            HWND parent = GetParent(hwnd);
            if (parent) SetFocus(GetDlgItem(parent, IDC_SAVE));
            return 0;
        }
    }
    // Swallow WM_CHAR so nothing is typed into the read-only edit
    if (msg == WM_CHAR || msg == WM_SYSCHAR)
        return 0;
    return CallWindowProcW(g_oldEditProc, hwnd, msg, wParam, lParam);
}

// CreateWindow expects child control IDs in the HMENU parameter. Widen to
// pointer size first, otherwise MSVC warns (C4312) on 64-bit builds.
HMENU ControlId(int id) {
    return reinterpret_cast<HMENU>(static_cast<INT_PTR>(id));
}

void PopulateList(HWND list, const std::vector<ConfigDevice>& devices) {
    ListView_DeleteAllItems(list);
    for (size_t i = 0; i < devices.size(); ++i) {
        const auto& d = devices[i];
        LVITEMW item{};
        item.mask     = LVIF_TEXT | LVIF_PARAM;
        item.iItem    = static_cast<int>(i);
        item.pszText  = const_cast<LPWSTR>(d.name.c_str());
        item.lParam   = static_cast<LPARAM>(i);
        int idx = ListView_InsertItem(list, &item);
        ListView_SetCheckState(list, idx, d.enabled ? TRUE : FALSE);
    }
}

void SyncListToVector(HWND list, std::vector<ConfigDevice>& devices) {
    int count = ListView_GetItemCount(list);
    for (int i = 0; i < count; ++i) {
        devices[i].enabled = ListView_GetCheckState(list, i) != 0;
    }
}

void MoveListItem(HWND list, std::vector<ConfigDevice>& devices, int from, int to) {
    if (from < 0 || to < 0 || from >= static_cast<int>(devices.size()) ||
        to >= static_cast<int>(devices.size()) || from == to)
        return;
    // sync checks first
    SyncListToVector(list, devices);
    std::swap(devices[from], devices[to]);
    PopulateList(list, devices);
    ListView_SetItemState(list, to, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
}

LRESULT CALLBACK SettingsProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
    case WM_CREATE: {
        // Title
        CreateWindowW(L"STATIC", L"SoundSwitch Native - Settings",
                      WS_CHILD | WS_VISIBLE | SS_LEFT,
                      12, 10, 400, 20, hwnd, nullptr, g_inst, nullptr);

        // Hotkeys section
        CreateWindowW(L"STATIC", L"Hotkeys",
                      WS_CHILD | WS_VISIBLE,
                      12, 40, 100, 18, hwnd, nullptr, g_inst, nullptr);

        CreateWindowW(L"STATIC", L"Playback switch:",
                      WS_CHILD | WS_VISIBLE,
                      20, 65, 120, 18, hwnd, ControlId(IDC_STATIC_HK_PB), g_inst, nullptr);
        HWND hkPb = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", HotkeyToString(g_settings.playbackHk).c_str(),
                        WS_CHILD | WS_VISIBLE | ES_READONLY | ES_CENTER,
                        150, 62, 180, 24, hwnd, ControlId(IDC_HK_PLAYBACK_EDIT), g_inst, nullptr);
        g_oldEditProc = reinterpret_cast<WNDPROC>(SetWindowLongPtrW(hkPb, GWLP_WNDPROC,
                        reinterpret_cast<LONG_PTR>(HotkeyEditProc)));

        CreateWindowW(L"STATIC", L"Capture switch:",
                      WS_CHILD | WS_VISIBLE,
                      20, 95, 120, 18, hwnd, ControlId(IDC_STATIC_HK_CAP), g_inst, nullptr);
        HWND hkCap = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", HotkeyToString(g_settings.captureHk).c_str(),
                        WS_CHILD | WS_VISIBLE | ES_READONLY | ES_CENTER,
                        150, 92, 180, 24, hwnd, ControlId(IDC_HK_CAPTURE_EDIT), g_inst, nullptr);
        SetWindowLongPtrW(hkCap, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(HotkeyEditProc));

        CreateWindowW(L"STATIC", L"(Click field, then press the desired key combination)",
                      WS_CHILD | WS_VISIBLE,
                      20, 122, 360, 18, hwnd, nullptr, g_inst, nullptr);

        // Playback devices
        CreateWindowW(L"STATIC", L"Playback devices (order = cycle order)",
                      WS_CHILD | WS_VISIBLE,
                      12, 155, 300, 18, hwnd, ControlId(IDC_STATIC_PB), g_inst, nullptr);

        HWND pbList = CreateWindowExW(WS_EX_CLIENTEDGE, WC_LISTVIEWW, L"",
                                      WS_CHILD | WS_VISIBLE | LVS_REPORT | LVS_SINGLESEL |
                                      LVS_NOCOLUMNHEADER | LVS_SHOWSELALWAYS,
                                      12, 175, 320, 140, hwnd,
                                      ControlId(IDC_PLAYBACK_LIST), g_inst, nullptr);
        ListView_SetExtendedListViewStyle(pbList, LVS_EX_CHECKBOXES | LVS_EX_FULLROWSELECT);
        LVCOLUMNW col{};
        col.mask = LVCF_WIDTH;
        col.cx = 300;
        ListView_InsertColumn(pbList, 0, &col);
        PopulateList(pbList, g_settings.playback);

        CreateWindowW(L"BUTTON", L"Up",
                      WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                      340, 175, 50, 28, hwnd, ControlId(IDC_PB_UP), g_inst, nullptr);
        CreateWindowW(L"BUTTON", L"Down",
                      WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                      340, 210, 50, 28, hwnd, ControlId(IDC_PB_DOWN), g_inst, nullptr);

        // Capture devices
        CreateWindowW(L"STATIC", L"Recording devices (order = cycle order)",
                      WS_CHILD | WS_VISIBLE,
                      12, 330, 300, 18, hwnd, ControlId(IDC_STATIC_CAP), g_inst, nullptr);

        HWND capList = CreateWindowExW(WS_EX_CLIENTEDGE, WC_LISTVIEWW, L"",
                                       WS_CHILD | WS_VISIBLE | LVS_REPORT | LVS_SINGLESEL |
                                       LVS_NOCOLUMNHEADER | LVS_SHOWSELALWAYS,
                                       12, 350, 320, 140, hwnd,
                                       ControlId(IDC_CAPTURE_LIST), g_inst, nullptr);
        ListView_SetExtendedListViewStyle(capList, LVS_EX_CHECKBOXES | LVS_EX_FULLROWSELECT);
        ListView_InsertColumn(capList, 0, &col);
        PopulateList(capList, g_settings.capture);

        CreateWindowW(L"BUTTON", L"Up",
                      WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                      340, 350, 50, 28, hwnd, ControlId(IDC_CAP_UP), g_inst, nullptr);
        CreateWindowW(L"BUTTON", L"Down",
                      WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                      340, 385, 50, 28, hwnd, ControlId(IDC_CAP_DOWN), g_inst, nullptr);

        // Buttons
        CreateWindowW(L"BUTTON", L"Save",
                      WS_CHILD | WS_VISIBLE | BS_DEFPUSHBUTTON,
                      200, 510, 90, 30, hwnd, ControlId(IDC_SAVE), g_inst, nullptr);
        CreateWindowW(L"BUTTON", L"Cancel",
                      WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                      300, 510, 90, 30, hwnd, ControlId(IDC_CANCEL), g_inst, nullptr);

        return 0;
    }

    case WM_COMMAND: {
        int id = LOWORD(wParam);
        int code = HIWORD(wParam);

        if (id == IDC_HK_PLAYBACK_EDIT && code == EN_SETFOCUS) {
            g_settings.capturingControl = IDC_HK_PLAYBACK_EDIT;
            SetWindowTextW(GetDlgItem(hwnd, IDC_HK_PLAYBACK_EDIT), L"Press keys...");
            return 0;
        }
        if (id == IDC_HK_CAPTURE_EDIT && code == EN_SETFOCUS) {
            g_settings.capturingControl = IDC_HK_CAPTURE_EDIT;
            SetWindowTextW(GetDlgItem(hwnd, IDC_HK_CAPTURE_EDIT), L"Press keys...");
            return 0;
        }

        if (id == IDC_PB_UP || id == IDC_PB_DOWN) {
            HWND list = GetDlgItem(hwnd, IDC_PLAYBACK_LIST);
            int sel = ListView_GetNextItem(list, -1, LVNI_SELECTED);
            if (sel < 0) return 0;
            int target = (id == IDC_PB_UP) ? sel - 1 : sel + 1;
            MoveListItem(list, g_settings.playback, sel, target);
            return 0;
        }
        if (id == IDC_CAP_UP || id == IDC_CAP_DOWN) {
            HWND list = GetDlgItem(hwnd, IDC_CAPTURE_LIST);
            int sel = ListView_GetNextItem(list, -1, LVNI_SELECTED);
            if (sel < 0) return 0;
            int target = (id == IDC_CAP_UP) ? sel - 1 : sel + 1;
            MoveListItem(list, g_settings.capture, sel, target);
            return 0;
        }

        if (id == IDC_SAVE) {
            // Sync checkbox states
            SyncListToVector(GetDlgItem(hwnd, IDC_PLAYBACK_LIST), g_settings.playback);
            SyncListToVector(GetDlgItem(hwnd, IDC_CAPTURE_LIST),  g_settings.capture);

            // Apply to global config
            g_config.playbackHotkey   = g_settings.playbackHk;
            g_config.captureHotkey    = g_settings.captureHk;
            g_config.playbackDevices  = g_settings.playback;
            g_config.captureDevices   = g_settings.capture;

            SaveConfig();
            RegisterHotkeys();
            DestroyWindow(hwnd);
            return 0;
        }
        if (id == IDC_CANCEL || id == IDCANCEL) {
            DestroyWindow(hwnd);
            return 0;
        }
        return 0;
    }

    case WM_CLOSE:
        DestroyWindow(hwnd);
        return 0;

    case WM_DESTROY:
        g_settingsHwnd = nullptr;
        g_settings.capturingControl = 0;
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

void OpenSettings() {
    if (g_settingsHwnd) {
        SetForegroundWindow(g_settingsHwnd);
        return;
    }

    // Refresh device lists before showing
    MergeDevices(eRender);
    MergeDevices(eCapture);

    g_settings.playbackHk = g_config.playbackHotkey;
    g_settings.captureHk  = g_config.captureHotkey;
    g_settings.playback   = g_config.playbackDevices;
    g_settings.capture    = g_config.captureDevices;
    g_settings.capturingControl = 0;

    static bool classRegistered = false;
    if (!classRegistered) {
        WNDCLASSW wc{};
        wc.lpfnWndProc   = SettingsProc;
        wc.hInstance     = g_inst;
        wc.lpszClassName = L"SoundSwitchNativeSettings";
        wc.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_WINDOW + 1);
        wc.hCursor       = LoadCursorW(nullptr, IDC_ARROW);
        RegisterClassW(&wc);
        classRegistered = true;
    }

    g_settingsHwnd = CreateWindowExW(
        WS_EX_DLGMODALFRAME,
        L"SoundSwitchNativeSettings",
        L"SoundSwitch Native - Settings",
        WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_VISIBLE,
        CW_USEDEFAULT, CW_USEDEFAULT, 420, 580,
        g_hwnd, nullptr, g_inst, nullptr);

    if (g_settingsHwnd) {
        // Center on screen
        RECT rc;
        GetWindowRect(g_settingsHwnd, &rc);
        int w = rc.right - rc.left;
        int h = rc.bottom - rc.top;
        int x = (GetSystemMetrics(SM_CXSCREEN) - w) / 2;
        int y = (GetSystemMetrics(SM_CYSCREEN) - h) / 2;
        SetWindowPos(g_settingsHwnd, nullptr, x, y, 0, 0, SWP_NOSIZE | SWP_NOZORDER);
    }
}

// ---------------------------------------------------------------------------
// Main window procedure
// ---------------------------------------------------------------------------
LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
    case WM_HOTKEY:
        if (wParam == HOTKEY_PLAYBACK) SwitchNext(eRender);
        if (wParam == HOTKEY_CAPTURE)  SwitchNext(eCapture);
        return 0;

    case WM_TRAY:
        if (lParam == WM_RBUTTONUP || lParam == WM_CONTEXTMENU)
            ShowTrayMenu();
        else if (lParam == WM_LBUTTONDBLCLK)
            SwitchNext(eRender);
        return 0;

    case WM_DESTROY:
        UnregisterHotkeys();
        NOTIFYICONDATAW nid{ sizeof(nid) };
        nid.hWnd = hwnd;
        nid.uID  = ID_TRAY;
        Shell_NotifyIconW(NIM_DELETE, &nid);
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

}  // namespace

// ---------------------------------------------------------------------------
// Entry point
// ---------------------------------------------------------------------------
int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int) {
    g_inst = instance;

    // Common controls (for ListView checkboxes)
    INITCOMMONCONTROLSEX icc{ sizeof(icc), ICC_LISTVIEW_CLASSES };
    InitCommonControlsEx(&icc);

    if (FAILED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED)))
        return 1;

    Audio audio;
    g_audio = &audio;

    LoadConfig();
    MergeDevices(eRender);
    MergeDevices(eCapture);
    // Persist any newly discovered devices
    SaveConfig();

    // Load embedded app icon (falls back to default application icon)
    HICON hIcon = static_cast<HICON>(LoadImageW(
        instance, MAKEINTRESOURCEW(IDI_APPICON), IMAGE_ICON,
        GetSystemMetrics(SM_CXICON), GetSystemMetrics(SM_CYICON), 0));
    HICON hIconSm = static_cast<HICON>(LoadImageW(
        instance, MAKEINTRESOURCEW(IDI_APPICON), IMAGE_ICON,
        GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), 0));
    if (!hIcon)   hIcon   = LoadIconW(nullptr, IDI_APPLICATION);
    if (!hIconSm) hIconSm = hIcon;

    const wchar_t* className = L"SoundSwitchNativeWindow";
    WNDCLASSW wc{};
    wc.lpfnWndProc   = WndProc;
    wc.hInstance     = instance;
    wc.lpszClassName = className;
    wc.hIcon         = hIcon;
    RegisterClassW(&wc);

    g_hwnd = CreateWindowExW(0, className, L"SoundSwitch Native", 0,
                             0, 0, 0, 0, HWND_MESSAGE, nullptr, instance, nullptr);
    if (!g_hwnd) {
        CoUninitialize();
        return 2;
    }

    NOTIFYICONDATAW nid{ sizeof(nid) };
    nid.hWnd             = g_hwnd;
    nid.uID              = ID_TRAY;
    nid.uFlags           = NIF_MESSAGE | NIF_ICON | NIF_TIP;
    nid.uCallbackMessage = WM_TRAY;
    // Prefer small icon for tray (16x16 / SM_CXSMICON)
    nid.hIcon            = hIconSm ? hIconSm : hIcon;
    wcscpy_s(nid.szTip, L"SoundSwitch Native");
    Shell_NotifyIconW(NIM_ADD, &nid);

    RegisterHotkeys();

    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        // Let the settings window receive keyboard input for hotkey capture
        if (g_settingsHwnd && IsDialogMessageW(g_settingsHwnd, &msg))
            continue;
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    ShutdownToast();
    CoUninitialize();
    return static_cast<int>(msg.wParam);
}
