#pragma once
#include <string>

enum class LatencyMode { Ultra = 0, Balanced = 1, Quality = 2 };
enum class InputMode { Touch = 0, Mouse = 1, None = 2 };

struct Settings {
    int transport = 0;           // 0 = ADB (USB-C), 1 = AOA (Raw USB)
    bool extend = true;          // extend (virtual monitor) vs mirror
    int orientation = 0;         // 0 = landscape, 1 = portrait, 2 = portrait 180°
    int mirrorDisplay = -1;      // index in listMonitors(), -1 = primary
    int resHeight = 1080;        // 0 = native, -1 = custom (customW x customH), else target height (width follows phone aspect)
    int customW = 1920, customH = 1080; // custom resolution, landscape basis
    int fps = 60;
    int bitrateMbps = 30;
    LatencyMode latency = LatencyMode::Ultra;
    bool hevc = false;
    InputMode input = InputMode::Touch;
    bool constantFps = true;     // keep sending at a fixed rate even when the screen is static
    // app
    bool autostart = false;
    bool minimizeToTray = true;
    bool startMinimized = false;

    bool operator==(const Settings&) const = default;
};

Settings loadSettings();
void saveSettings(const Settings& s);
bool setAutostart(bool on); // HKCU Run key

// Final virtual-display / stream size for a phone panel of phoneW x phoneH (landscape), incl. orientation.
inline void resolveResolution(const Settings& s, int phoneW, int phoneH, int& w, int& h) {
    if (s.resHeight < 0) {
        w = s.customW < 640 ? 640 : s.customW > 4096 ? 4096 : s.customW;
        h = s.customH < 360 ? 360 : s.customH > 4096 ? 4096 : s.customH;
        w &= ~7;
        h &= ~1;
    } else if (s.resHeight == 0 || s.resHeight >= phoneH) {
        w = phoneW; h = phoneH;
    } else {
        h = s.resHeight & ~1;
        w = ((int)((double)phoneW * h / phoneH + 0.5) + 7) & ~7;
    }
    if (s.orientation != 0) { int t = w; w = h; h = t; }
}
