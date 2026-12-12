#include "apps/studio/HemTheme.h"

namespace cw::studio::hem {

ImVec4 toVec(ImU32 c) { return ImGui::ColorConvertU32ToFloat4(c); }

void applyTheme(float scale) {
    ImGuiStyle& s = ImGui::GetStyle();
    s = ImGuiStyle();
    s.WindowRounding = 0.0f;
    s.ChildRounding = 6.0f;
    s.FrameRounding = 4.0f;
    s.GrabRounding = 3.0f;
    s.PopupRounding = 4.0f;
    s.ScrollbarRounding = 4.0f;
    s.TabRounding = 4.0f;
    s.WindowBorderSize = 0.0f;
    s.ChildBorderSize = 1.0f;
    s.FrameBorderSize = 1.0f;
    s.WindowPadding = ImVec2(14, 12);
    s.FramePadding = ImVec2(10, 6);
    s.ItemSpacing = ImVec2(10, 8);
    s.ItemInnerSpacing = ImVec2(8, 6);
    s.ScrollbarSize = 12.0f;
    s.GrabMinSize = 12.0f;

    ImVec4* c = s.Colors;
    c[ImGuiCol_Text] = toVec(kText);
    c[ImGuiCol_TextDisabled] = toVec(kTextDim);
    c[ImGuiCol_WindowBg] = toVec(kObsidian);
    c[ImGuiCol_ChildBg] = toVec(kGunmetal);
    c[ImGuiCol_PopupBg] = toVec(kGunmetal);
    c[ImGuiCol_Border] = toVec(kTitanium);
    c[ImGuiCol_BorderShadow] = ImVec4(0, 0, 0, 0);
    c[ImGuiCol_FrameBg] = toVec(rgb(0x10, 0x13, 0x18));
    c[ImGuiCol_FrameBgHovered] = toVec(kGunmetalHi);
    c[ImGuiCol_FrameBgActive] = toVec(rgb(0x24, 0x2A, 0x34));
    c[ImGuiCol_TitleBg] = toVec(kGunmetal);
    c[ImGuiCol_TitleBgActive] = toVec(kGunmetal);
    c[ImGuiCol_MenuBarBg] = toVec(kGunmetal);
    c[ImGuiCol_ScrollbarBg] = toVec(kObsidian);
    c[ImGuiCol_ScrollbarGrab] = toVec(kTitanium);
    c[ImGuiCol_ScrollbarGrabHovered] = toVec(rgb(0x3A, 0x42, 0x52));
    c[ImGuiCol_ScrollbarGrabActive] = toVec(kCyanDim);
    c[ImGuiCol_CheckMark] = toVec(kCyan);
    c[ImGuiCol_SliderGrab] = toVec(kAmber);
    c[ImGuiCol_SliderGrabActive] = toVec(rgb(0xFF, 0xA8, 0x40));
    c[ImGuiCol_Button] = toVec(rgb(0x1C, 0x21, 0x29));
    c[ImGuiCol_ButtonHovered] = toVec(rgb(0x26, 0x2D, 0x38));
    c[ImGuiCol_ButtonActive] = toVec(rgb(0x00, 0x5A, 0x62));
    c[ImGuiCol_Header] = toVec(rgb(0x1C, 0x21, 0x29));
    c[ImGuiCol_HeaderHovered] = toVec(rgb(0x26, 0x2D, 0x38));
    c[ImGuiCol_HeaderActive] = toVec(rgb(0x00, 0x5A, 0x62));
    c[ImGuiCol_Separator] = toVec(kTitanium);
    c[ImGuiCol_Tab] = toVec(rgb(0x1C, 0x21, 0x29));
    c[ImGuiCol_TabHovered] = toVec(rgb(0x26, 0x2D, 0x38));
    c[ImGuiCol_TabSelected] = toVec(rgb(0x00, 0x4A, 0x52));
    c[ImGuiCol_TabSelectedOverline] = toVec(kCyan);
    c[ImGuiCol_PlotHistogram] = toVec(kCyan);
    c[ImGuiCol_TextSelectedBg] = toVec(kCyanDim);
    c[ImGuiCol_NavCursor] = toVec(kCyan);
    s.ScaleAllSizes(scale);
}

} // namespace cw::studio::hem
