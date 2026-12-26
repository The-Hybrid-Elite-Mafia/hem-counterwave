# © 2026 Steven Reliford / Hybrid Elite Mafia (HEM). All rights reserved.
# Makes our build copy of Dear ImGui's imgui_draw.cpp tell the layout test about every text it draws. One line goes in at the start of
# the one function all text passes through; the pointer it calls is null (nothing happens) unless the program was started with --check-layout.
file(READ "${IN}" src)
string(FIND "${src}" "\nvoid ImDrawList::AddText(ImFont* font, float font_size, const ImVec2& pos, ImU32 col, const char* text_begin, const char* text_end, float wrap_width, const ImVec4* cpu_fine_clip_rect)\n{\n" at)
if(at EQUAL -1)
  message(FATAL_ERROR "ImGuiTextHook: ImDrawList::AddText not found in ${IN}. A new Dear ImGui version needs a look here.")
endif()
string(REPLACE
  "\nvoid ImDrawList::AddText(ImFont* font, float font_size, const ImVec2& pos, ImU32 col, const char* text_begin, const char* text_end, float wrap_width, const ImVec4* cpu_fine_clip_rect)\n{\n"
  "\nvoid (*CwTextHook)(ImDrawList*, ImFont*, float, const ImVec2&, ImU32, const char*, const char*, float, const ImVec4*) = nullptr;\nvoid ImDrawList::AddText(ImFont* font, float font_size, const ImVec2& pos, ImU32 col, const char* text_begin, const char* text_end, float wrap_width, const ImVec4* cpu_fine_clip_rect)\n{\n    if (CwTextHook) CwTextHook(this, font, font_size, pos, col, text_begin, text_end, wrap_width, cpu_fine_clip_rect);\n"
  src "${src}")
file(WRITE "${OUT}" "${src}")
