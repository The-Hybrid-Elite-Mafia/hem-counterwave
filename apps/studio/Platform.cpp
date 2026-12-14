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
#include <shlobj.h>
#include <objbase.h>
#include <psapi.h>
#pragma comment(lib, "shell32.lib")
#pragma comment(lib, "ole32.lib")
#else
#include <cstdio>
#include <cstdlib>
#include <sys/resource.h>
#include <unistd.h>
#endif
#include <algorithm>
#include <chrono>
#include <thread>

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

std::string openFolderDialog(void* nativeWindow) {
    const HRESULT co = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    BROWSEINFOW bi{};
    bi.hwndOwner = static_cast<HWND>(nativeWindow);
    bi.lpszTitle = L"HEM CounterWave - choose the folder that holds one song's stems";
    bi.ulFlags = BIF_RETURNONLYFSDIRS | BIF_NEWDIALOGSTYLE;
    std::string out;
    if (PIDLIST_ABSOLUTE pidl = SHBrowseForFolderW(&bi)) {
        wchar_t path[MAX_PATH * 4] = {0};
        if (SHGetPathFromIDListEx(pidl, path, static_cast<DWORD>(sizeof(path) / sizeof(path[0])), GPFIDL_DEFAULT))
            out = pathToUtf8(std::filesystem::path(path));
        CoTaskMemFree(pidl);
    }
    if (SUCCEEDED(co)) CoUninitialize();
    return out;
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

std::string openFolderDialog(void*) {
    FILE* p = popen("zenity --file-selection --directory --title='HEM CounterWave - choose a folder of stems' 2>/dev/null", "r");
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

namespace {
double wallSeconds() {
    return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
}
} // namespace

ResourceUsage ResourceSampler::sample() {
    ResourceUsage u;
    double cpuSec = -1.0;
#ifdef _WIN32
    FILETIME c{}, e{}, k{}, us{};
    if (GetProcessTimes(GetCurrentProcess(), &c, &e, &k, &us)) {
        auto toSec = [](const FILETIME& f) {
            return static_cast<double>((static_cast<unsigned long long>(f.dwHighDateTime) << 32) | f.dwLowDateTime) * 1e-7;
        };
        cpuSec = toSec(k) + toSec(us);
    }
    PROCESS_MEMORY_COUNTERS pmc{};
    pmc.cb = sizeof(pmc);
    if (K32GetProcessMemoryInfo(GetCurrentProcess(), &pmc, sizeof(pmc))) u.ramGb = static_cast<double>(pmc.WorkingSetSize) / 1073741824.0;
    MEMORYSTATUSEX ms{};
    ms.dwLength = sizeof(ms);
    if (GlobalMemoryStatusEx(&ms)) u.totalRamGb = static_cast<double>(ms.ullTotalPhys) / 1073741824.0;
#else
    rusage ru{};
    if (getrusage(RUSAGE_SELF, &ru) == 0)
        cpuSec = static_cast<double>(ru.ru_utime.tv_sec + ru.ru_stime.tv_sec) + 1e-6 * static_cast<double>(ru.ru_utime.tv_usec + ru.ru_stime.tv_usec);
    const long page = sysconf(_SC_PAGESIZE);
    if (FILE* f = std::fopen("/proc/self/statm", "r")) {
        long size = 0, resident = 0;
        if (std::fscanf(f, "%ld %ld", &size, &resident) == 2 && page > 0)
            u.ramGb = static_cast<double>(resident) * static_cast<double>(page) / 1073741824.0;
        std::fclose(f);
    }
    const long pages = sysconf(_SC_PHYS_PAGES);
    if (pages > 0 && page > 0) u.totalRamGb = static_cast<double>(pages) * static_cast<double>(page) / 1073741824.0;
#endif
    const double wall = wallSeconds();
    if (cpuSec >= 0.0) {
        u.valid = true;
        if (lastCpuSec_ >= 0.0 && wall > lastWallSec_) {
            const unsigned cores = std::max(1u, std::thread::hardware_concurrency());
            u.cpuPercent = std::clamp(100.0 * (cpuSec - lastCpuSec_) / ((wall - lastWallSec_) * cores), 0.0, 100.0);
        }
        lastCpuSec_ = cpuSec;
        lastWallSec_ = wall;
    }
    return u;
}

} // namespace cw::studio::platform
