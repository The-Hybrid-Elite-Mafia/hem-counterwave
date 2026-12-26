// © 2026 Steven Reliford / Hybrid Elite Mafia (HEM). All rights reserved.
#include "apps/studio/LayoutPages.h"

#include "apps/studio/Media.h"
#include "core/audio/WavFile.h"

#include "imgui.h"
#include "imgui_impl_opengl3.h"

#include <GLFW/glfw3.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <fstream>
#include <random>
#include <sstream>

namespace cw::studio::layout {

std::vector<Window> windows(int smallestW, int smallestH) {
    std::vector<Window> out;
    for (const auto& [mw, mh] : {std::pair{1920.0f, 1080.0f}, std::pair{2560.0f, 1600.0f}})
        for (const float z : {1.0f, 1.25f, 1.5f, 1.75f, 2.0f}) {
            char b[80];
            const float bar = std::round(48.0f * z), title = std::round(32.0f * z), areaH = mh - bar; // Windows 11
            std::snprintf(b, sizeof b, "%.0fx%.0f at %.0f%%", static_cast<double>(mw), static_cast<double>(mh), static_cast<double>(z) * 100.0);
            out.push_back({b, mw, areaH - title, z, true});
            const bool fits = 1600.0f * z + 16.0f <= mw && 940.0f * z + title <= areaH;
            const float w = fits ? 1600.0f * z : std::min(1600.0f * z, std::floor(mw * 0.85f)), h = fits ? 940.0f * z : std::min(940.0f * z, std::floor(areaH * 0.85f));
            out.push_back({std::string(b) + ", window", std::max(w, static_cast<float>(smallestW)), std::max(h, static_cast<float>(smallestH)), z, false});
        }
    out.push_back({"smallest window", static_cast<float>(smallestW), static_cast<float>(smallestH), 1.0f, false});
    out.push_back({"half of 2560x1600", 1280.0f, 1520.0f, 1.0f, false});
    // the same size of letters next to each other: the font is built again less often
    std::stable_sort(out.begin(), out.end(), [](const Window& a, const Window& b) { return a.zoom < b.zoom; });
    return out;
}

bool writeSong(const std::string& pathUtf8, double seconds, unsigned seed) {
    constexpr double sr = 48000.0, twoPi = 6.283185307179586;
    const auto n = static_cast<std::size_t>(seconds * sr);
    AudioBuffer x(2, n, sr);
    std::minstd_rand rng(seed);
    std::normal_distribution<double> hiss(0.0, 0.002);
    const double root = 110.0 * std::pow(2.0, static_cast<double>(seed % 7) / 12.0);
    for (std::size_t i = 0; i < n; ++i) {
        const double t = static_cast<double>(i) / sr, beat = std::fmod(t, 0.5), note = root * std::array{1.0, 1.1892, 1.3348, 1.4983}[static_cast<std::size_t>(t) % 4];
        double v = 0.3 * std::exp(-28.0 * beat) * std::sin(twoPi * 55.0 * beat);
        for (int k = 1; k <= 6; ++k) v += 0.1 / k * std::sin(twoPi * note * k * t + 0.7 * k) * (0.6 + 0.4 * std::sin(twoPi * 0.3 * t));
        x.channel(0)[i] = v + hiss(rng);
        x.channel(1)[i] = 0.9 * v + hiss(rng);
    }
    for (double at = 0.83; at + 0.1 < seconds; at += 0.97) // clicks to find
        for (int c = 0; c < 2; ++c)
            for (std::size_t k = 0; k < 5; ++k) x.channel(c)[static_cast<std::size_t>(at * sr) + k] += k % 2 ? -0.5 : 0.6;
    return static_cast<bool>(writeWavUtf8(pathUtf8, x, EncodeOptions{})); // as the app saves: also a name with letters Windows keeps outside its old code page
}

namespace {

// ---- PNG without compression: small code, and any program opens it
std::uint32_t crc(const std::vector<unsigned char>& d, std::size_t from) {
    static const auto table = [] {
        std::array<std::uint32_t, 256> t{};
        for (std::uint32_t i = 0; i < 256; ++i) {
            std::uint32_t c = i;
            for (int k = 0; k < 8; ++k) c = c & 1 ? 0xEDB88320u ^ (c >> 1) : c >> 1;
            t[i] = c;
        }
        return t;
    }();
    std::uint32_t c = 0xFFFFFFFFu;
    for (std::size_t i = from; i < d.size(); ++i) c = table[(c ^ d[i]) & 0xFF] ^ (c >> 8);
    return c ^ 0xFFFFFFFFu;
}

void be32(std::vector<unsigned char>& o, std::uint32_t v) {
    for (int s = 24; s >= 0; s -= 8) o.push_back(static_cast<unsigned char>(v >> s));
}

void chunk(std::vector<unsigned char>& o, const char* type, const std::vector<unsigned char>& data) {
    be32(o, static_cast<std::uint32_t>(data.size()));
    const std::size_t from = o.size();
    o.insert(o.end(), type, type + 4);
    o.insert(o.end(), data.begin(), data.end());
    be32(o, crc(o, from));
}

bool writePng(const std::string& pathUtf8, int w, int h, const std::vector<unsigned char>& bottomUp) {
    std::vector<unsigned char> raw, z{0x78, 0x01}, o{0x89, 'P', 'N', 'G', 13, 10, 26, 10}, head;
    const std::size_t row = static_cast<std::size_t>(w) * 3;
    for (int y = h - 1; y >= 0; --y) {
        raw.push_back(0);
        const auto from = bottomUp.begin() + static_cast<std::ptrdiff_t>(static_cast<std::size_t>(y) * row);
        raw.insert(raw.end(), from, from + static_cast<std::ptrdiff_t>(row));
    }
    std::uint32_t a = 1, b = 0;
    for (const unsigned char c : raw) { a = (a + c) % 65521; b = (b + a) % 65521; }
    for (std::size_t i = 0; i < raw.size(); i += 65535) {
        const std::size_t n = std::min<std::size_t>(65535, raw.size() - i);
        z.push_back(i + n == raw.size());
        for (const std::size_t v : {n, ~n}) { z.push_back(static_cast<unsigned char>(v)); z.push_back(static_cast<unsigned char>(v >> 8)); }
        z.insert(z.end(), raw.begin() + static_cast<std::ptrdiff_t>(i), raw.begin() + static_cast<std::ptrdiff_t>(i + n));
    }
    be32(z, (b << 16) | a);
    be32(head, static_cast<std::uint32_t>(w));
    be32(head, static_cast<std::uint32_t>(h));
    head.insert(head.end(), {8, 2, 0, 0, 0});
    chunk(o, "IHDR", head);
    chunk(o, "IDAT", z);
    chunk(o, "IEND", {});
    std::ofstream f(pathFromUtf8(pathUtf8), std::ios::binary);
    f.write(reinterpret_cast<const char*>(o.data()), static_cast<std::streamsize>(o.size()));
    return static_cast<bool>(f);
}

#ifndef APIENTRY
#define APIENTRY
#endif
constexpr GLenum kFramebuffer = 0x8D40, kRenderbuffer = 0x8D41, kColour = 0x8CE0, kComplete = 0x8CD5, kRgba8 = 0x8058;

} // namespace

bool writePicture(const std::string& pathUtf8, int w, int h) {
    using Gen = void(APIENTRY*)(GLsizei, GLuint*);
    using Bind = void(APIENTRY*)(GLenum, GLuint);
    using Store = void(APIENTRY*)(GLenum, GLenum, GLsizei, GLsizei);
    using Attach = void(APIENTRY*)(GLenum, GLenum, GLenum, GLuint);
    using Check = GLenum(APIENTRY*)(GLenum);
    using Del = void(APIENTRY*)(GLsizei, const GLuint*);
    const auto get = [](const char* n) { return glfwGetProcAddress(n); };
    const auto genF = reinterpret_cast<Gen>(get("glGenFramebuffers")), genR = reinterpret_cast<Gen>(get("glGenRenderbuffers"));
    const auto bindF = reinterpret_cast<Bind>(get("glBindFramebuffer")), bindR = reinterpret_cast<Bind>(get("glBindRenderbuffer"));
    const auto store = reinterpret_cast<Store>(get("glRenderbufferStorage"));
    const auto attach = reinterpret_cast<Attach>(get("glFramebufferRenderbuffer"));
    const auto check = reinterpret_cast<Check>(get("glCheckFramebufferStatus"));
    const auto delF = reinterpret_cast<Del>(get("glDeleteFramebuffers")), delR = reinterpret_cast<Del>(get("glDeleteRenderbuffers"));
    if (!genF || !genR || !bindF || !bindR || !store || !attach || !check || !delF || !delR) return false;
    GLuint fb = 0, rb = 0;
    genF(1, &fb);
    genR(1, &rb);
    bindF(kFramebuffer, fb);
    bindR(kRenderbuffer, rb);
    store(kRenderbuffer, kRgba8, w, h);
    attach(kFramebuffer, kColour, kRenderbuffer, rb);
    bool ok = check(kFramebuffer) == kComplete;
    if (ok) {
        glViewport(0, 0, w, h);
        glClearColor(0.043f, 0.051f, 0.063f, 1.0f);
        glClear(GL_COLOR_BUFFER_BIT);
        ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());
        std::vector<unsigned char> px(static_cast<std::size_t>(w) * static_cast<std::size_t>(h) * 3);
        glPixelStorei(GL_PACK_ALIGNMENT, 1);
        glReadPixels(0, 0, w, h, GL_RGB, GL_UNSIGNED_BYTE, px.data());
        ok = writePng(pathUtf8, w, h, px);
    }
    bindF(kFramebuffer, 0);
    delF(1, &fb);
    delR(1, &rb);
    return ok;
}

void Report::add(const std::string& page, const Window& win, const std::vector<Fault>& faults, const Count& seen) {
    ++looks_;
    if (!pages_.count(page)) order_.push_back(page);
    int& here = pages_[page];
    auto all = faults;
    if (seen.texts < 5 || seen.controls < 3) all.push_back({"EMPTY PAGE", page, std::to_string(seen.texts) + " texts, " + std::to_string(seen.controls) + " controls"});
    for (const auto& f : all) {
        const std::string key = page + "|" + f.kind + "|" + f.text;
        auto [it, fresh] = all_.try_emplace(key, Entry{f, page, win.name, 0});
        ++it->second.windows;
        if (fresh) { ++here; ++total_; }
    }
}

std::string Report::page(const std::string& p) const {
    std::ostringstream o;
    const auto it = pages_.find(p);
    if (it == pages_.end()) return {};
    o << (it->second == 0 ? "PASS  " : "FAIL  ") << p << (it->second ? ": " + std::to_string(it->second) + " fault(s)" : "") << "\n";
    for (const auto& [key, e] : all_) {
        if (e.page != p) continue;
        char at[96];
        std::snprintf(at, sizeof at, "%.0f,%.0f - %.0f,%.0f", static_cast<double>(e.fault.x0), static_cast<double>(e.fault.y0), static_cast<double>(e.fault.x1), static_cast<double>(e.fault.y1));
        o << "        " << e.fault.kind << "  \"" << e.fault.text << "\"  " << e.fault.detail << "  [" << e.windows << " window(s), first: " << e.first << ", at " << at << "]\n";
    }
    return o.str();
}

std::string Report::text() const {
    std::string s;
    for (const auto& p : order_) s += page(p);
    return s + "\n" + total();
}

std::string Report::total() const {
    return "LAYOUT TEST: " + std::to_string(order_.size()) + " pages, " + std::to_string(looks_) + " looks, " + std::to_string(total_) + " fault(s): " + (total_ == 0 ? "PASS" : "FAIL") + "\n";
}

} // namespace cw::studio::layout
