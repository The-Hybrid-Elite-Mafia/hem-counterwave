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

} // namespace cw::studio::platform
