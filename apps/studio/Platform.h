#pragma once
// Small OS helpers for the studio window. All local, nothing goes online.
#include <string>

namespace cw::studio::platform {

// Native "Open song" dialog (Windows: system file picker). Returns a UTF-8 path, or empty if cancelled
// or no dialog is available (Linux without zenity: the window's drag-and-drop still works).
std::string openSongDialog(void* nativeWindow);
// Native "choose a folder" dialog for stem mode. Returns a UTF-8 path, or empty if cancelled / unavailable.
std::string openFolderDialog(void* nativeWindow);
// Shows the file in Explorer (Windows) / opens its folder (elsewhere). Best effort.
void revealInFolder(const std::string& utf8Path);

// Measured resource use of this program, for the status bar. cpuPercent is the share of the whole machine
// (all cores) this process used since the previous sample(); 0 on the first call.
struct ResourceUsage {
    bool valid = false;
    double cpuPercent = 0.0;
    double ramGb = 0.0;      // resident memory of this process
    double totalRamGb = 0.0; // installed physical memory
};
class ResourceSampler {
public:
    ResourceUsage sample();
private:
    double lastCpuSec_ = -1.0, lastWallSec_ = 0.0;
};

} // namespace cw::studio::platform
