#pragma once
// © 2026 Steven Reliford / Hybrid Elite Mafia (HEM). All rights reserved.
// HEM CounterWave Studio - the start screen: OPEN SONG, FIX MY SONG, BEFORE / AFTER, OPEN FOLDER, and ADVANCED for everything else.
//
// Plain data in, one action out. It keeps nothing itself, so what it shows is exactly what the app knows.
#include "core/validation/RealSong.h"

#include "imgui.h"

#include <string>
#include <vector>

namespace cw::studio {

enum class SimpleAction { None, OpenSong, Fix, Stop, Before, After, PlayPause, Seek, Listen, OpenFolder, Advanced };

struct SimpleState {
    bool loaded = false;                // something is open
    bool canFix = false;                // FIX MY SONG can be pressed
    std::string song, info;             // the file's own name; length and format
    std::vector<float> peaks;           // the waveform, 0..1, one per column
    double seconds = 0.0, position = 0.0;
    bool playing = false;
    bool fixing = false;
    double progress = 0.0;              // 0..1, counted work
    std::string step, timeLeft;
    bool stopping = false;              // STOP was pressed; the step that is running finishes first
    bool done = false;
    std::string headline, detail, file; // what came out, in words, and the name of the new file (or that there is none)
    std::string reason;                 // what the app's own check found, in words
    std::vector<validation::Spot> spots; // where to listen
    bool canAfter = false, hearingAfter = false, canFolder = false, nothingToHear = false;
    std::string bottom, version;        // the bottom line; the version number
    bool trouble = false;               // the bottom line is about something that went wrong
};

struct SimpleFonts { ImFont *small, *body, *big, *title, *huge; };

inline constexpr float kSimpleLayoutW = 1180.0f, kSimpleLayoutH = 800.0f; // the size it is laid out for; the scale does the rest
inline constexpr int kSimpleColumns = 260;                                  // columns of the waveform

// Seek: *seekTo is where to go on. Listen: *seekTo is just before a spot, and it should play.
SimpleAction drawSimple(const SimpleState& st, const SimpleFonts& f, float s, float W, float H, double* seekTo);

} // namespace cw::studio
