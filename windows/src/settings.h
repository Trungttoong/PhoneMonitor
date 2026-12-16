#pragma once
#include <string>

enum class LatencyMode { Ultra = 0, Balanced = 1, Quality = 2 };
enum class InputMode { Touch = 0, Mouse = 1, None = 2 };

struct Settings {
    bool extend = true;          // extend (virtual monitor) vs mirror
    int orientation = 0;         // 0 = landscape, 1 = portrait, 2 = portrait 180°
    int mirrorDisplay = -1;      // index in listMonitors(), -1 = primary
    int resHeight = 1080;        // 0 = native phone resolution, else target height (width follows phone aspect)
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
