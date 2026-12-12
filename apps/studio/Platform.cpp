#include "apps/studio/Platform.h"

#include "apps/studio/Media.h"

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <commdlg.h>
#include <shellapi.h>
#else
#include <cstdio>
#include <cstdlib>
#endif

namespace cw::studio::platform {

#ifdef _WIN32
std::string openSongDialog(void* nativeWindow) {
    wchar_t file[32768] = {0};
    OPENFILENAMEW ofn{};
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = static_cast<HWND>(nativeWindow);
    ofn.lpstrFilter = L"Songs (WAV, FLAC, MP3)\0*.wav;*.wave;*.flac;*.mp3\0All files\0*.*\0";
    ofn.lpstrFile = file;
    ofn.nMaxFile = static_cast<DWORD>(sizeof(file) / sizeof(file[0]));
    ofn.lpstrTitle = L"HEM CounterWave - open a song";
    ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR | OFN_EXPLORER;
    if (!GetOpenFileNameW(&ofn)) return {};
    return pathToUtf8(std::filesystem::path(file));
}

void revealInFolder(const std::string& utf8Path) {
    const std::wstring args = L"/select,\"" + pathFromUtf8(utf8Path).wstring() + L"\"";
    ShellExecuteW(nullptr, L"open", L"explorer.exe", args.c_str(), nullptr, SW_SHOWNORMAL);
}
#else
std::string openSongDialog(void*) {
    FILE* p = popen("zenity --file-selection --title='HEM CounterWave - open a song' "
                    "--file-filter='Songs | *.wav *.WAV *.flac *.FLAC *.mp3 *.MP3' 2>/dev/null", "r");
    if (!p) return {};
    std::string out;
    char buf[4096];
    while (std::fgets(buf, sizeof(buf), p)) out += buf;
    pclose(p);
    while (!out.empty() && (out.back() == '\n' || out.back() == '\r')) out.pop_back();
    return out;
}

void revealInFolder(const std::string& utf8Path) {
    const std::string dir = pathToUtf8(pathFromUtf8(utf8Path).parent_path());
    std::string cmd = "xdg-open '";
    for (char ch : dir) { if (ch == '\'') cmd += "'\\''"; else cmd += ch; }
    cmd += "' >/dev/null 2>&1 &";
    [[maybe_unused]] int rc = std::system(cmd.c_str());
}
#endif

} // namespace cw::studio::platform
