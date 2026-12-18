#include "settings.h"
#include <windows.h>
#include <shlobj.h>
#include <cstdio>
#include <cstring>

static std::wstring settingsPath() {
    wchar_t* appdata = nullptr;
    std::wstring dir;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_RoamingAppData, 0, nullptr, &appdata))) {
        dir = std::wstring(appdata) + L"\\PhoneMonitor";
        CoTaskMemFree(appdata);
    } else {
        dir = L".";
    }
    CreateDirectoryW(dir.c_str(), nullptr);
    return dir + L"\\settings.ini";
}

Settings loadSettings() {
    Settings s;
    FILE* f = _wfopen(settingsPath().c_str(), L"r");
    if (!f) return s;
    char line[256];
    while (fgets(line, sizeof(line), f)) {
        char key[64];
        int v;
        if (sscanf(line, "%63[^=]=%d", key, &v) != 2) continue;
        if (!strcmp(key, "extend")) s.extend = v != 0;
        else if (!strcmp(key, "transport")) s.transport = (v == 1) ? 1 : 0;
        else if (!strcmp(key, "orientation")) s.orientation = (v >= 0 && v <= 2) ? v : 0;
        else if (!strcmp(key, "mirrorDisplay")) s.mirrorDisplay = v;
        else if (!strcmp(key, "resHeight")) s.resHeight = v;
        else if (!strcmp(key, "customW")) s.customW = v;
        else if (!strcmp(key, "customH")) s.customH = v;
        else if (!strcmp(key, "fps")) s.fps = v;
        else if (!strcmp(key, "bitrateMbps")) s.bitrateMbps = v;
        else if (!strcmp(key, "latency")) s.latency = (LatencyMode)v;
        else if (!strcmp(key, "hevc")) s.hevc = v != 0;
        else if (!strcmp(key, "input")) s.input = (InputMode)v;
        else if (!strcmp(key, "constantFps")) s.constantFps = v != 0;
        else if (!strcmp(key, "autostart")) s.autostart = v != 0;
        else if (!strcmp(key, "minimizeToTray")) s.minimizeToTray = v != 0;
        else if (!strcmp(key, "startMinimized")) s.startMinimized = v != 0;
    }
    fclose(f);
    if (s.fps < 15 || s.fps > 240) s.fps = 60;
    if (s.bitrateMbps < 2 || s.bitrateMbps > 200) s.bitrateMbps = 30;
    return s;
}

void saveSettings(const Settings& s) {
    FILE* f = _wfopen(settingsPath().c_str(), L"w");
    if (!f) return;
    fprintf(f, "extend=%d\ntransport=%d\norientation=%d\nmirrorDisplay=%d\nresHeight=%d\nfps=%d\nbitrateMbps=%d\nlatency=%d\nhevc=%d\ninput=%d\n"
               "autostart=%d\nminimizeToTray=%d\nstartMinimized=%d\nconstantFps=%d\ncustomW=%d\ncustomH=%d\n",
            s.extend, s.transport, s.orientation, s.mirrorDisplay, s.resHeight, s.fps, s.bitrateMbps, (int)s.latency, s.hevc, (int)s.input,
            s.autostart, s.minimizeToTray, s.startMinimized, s.constantFps, s.customW, s.customH);
    fclose(f);
}

bool setAutostart(bool on) {
    HKEY k;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Run", 0, KEY_SET_VALUE, &k) != ERROR_SUCCESS)
        return false;
    LONG r;
    if (on) {
        wchar_t exe[MAX_PATH];
        GetModuleFileNameW(nullptr, exe, MAX_PATH);
        std::wstring cmd = L"\"" + std::wstring(exe) + L"\" --minimized";
        r = RegSetValueExW(k, L"PhoneMonitor", 0, REG_SZ, (const BYTE*)cmd.c_str(), (DWORD)((cmd.size() + 1) * sizeof(wchar_t)));
    } else {
        r = RegDeleteValueW(k, L"PhoneMonitor");
        if (r == ERROR_FILE_NOT_FOUND) r = ERROR_SUCCESS;
    }
    RegCloseKey(k);
    return r == ERROR_SUCCESS;
}
