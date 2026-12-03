#pragma once
// The cmh menu's "Motion" look (cmh_menu_motion/visuals/MotionStyle.*), reduced to what this app draws: the colour
// tokens, the three faces (Inter, Inter Tight ExtraBold, JetBrains Mono), square hairline widgets with the orange accent.
#include "imgui/imgui.h"

#include <string>
#include <vector>

namespace ui
{
  struct Tokens
  {
    ImU32 bg         = IM_COL32(14, 15, 15, 255);
    ImU32 panel      = IM_COL32(24, 25, 25, 255);
    ImU32 panel_on   = IM_COL32(32, 34, 34, 255);
    ImU32 solid      = IM_COL32(22, 23, 23, 255);
    ImU32 t1         = IM_COL32(237, 237, 237, 255);
    ImU32 t2         = IM_COL32(163, 163, 163, 255);
    ImU32 t3         = IM_COL32(110, 110, 110, 255);
    ImU32 line       = IM_COL32(237, 237, 237, 31);
    ImU32 line2      = IM_COL32(237, 237, 237, 51);
    ImU32 line3      = IM_COL32(237, 237, 237, 97);
    ImU32 input_bg   = IM_COL32(10, 11, 11, 179);
    ImU32 track      = IM_COL32(42, 43, 43, 255);
    ImU32 accent     = IM_COL32(255, 122, 26, 255);
    ImU32 accent2    = IM_COL32(255, 143, 61, 255);
    ImU32 accent_ink = IM_COL32(18, 7, 0, 255);
    ImU32 green      = IM_COL32(61, 214, 140, 255);
    ImU32 amber      = IM_COL32(255, 178, 36, 255);
    ImU32 red        = IM_COL32(255, 92, 92, 255);
    ImU32 white      = IM_COL32(255, 255, 255, 255);
    ImU32 clear      = IM_COL32(0, 0, 0, 0);
  };
  inline Tokens c;

  struct Globals
  {
    ImFont* body = nullptr;  // Inter Regular
    ImFont* head = nullptr;  // Inter Tight ExtraBold
    ImFont* mono = nullptr;  // JetBrains Mono Medium
    float scale = 1.f;       // DPI scale: logical pixels to screen pixels
  };
  inline Globals g;

  inline float U(float Logical) { return Logical * g.scale; }
  float Px(float Logical);  // Whole pixels, for font sizes

  void LoadFonts();   // Into the current ImGui atlas
  void ApplyStyle();  // ImGui style colours and sizes

  // Easing / colour
  float OutExpo(float t);
  float OutCubic(float t);
  float Anim(ImGuiID Id, bool On, float Seconds);  // 0..1 towards On, stored per id
  ImU32 Mix(ImU32 A, ImU32 B, float T);
  ImU32 Fade(ImU32 Col, float Alpha);
  ImVec2 Snap(const ImVec2& P);

  // Text
  ImVec2 TextSize(ImFont* Font, float Size, const char* Text);
  void   Text(ImDrawList* Dl, ImFont* Font, float Size, ImVec2 P, ImU32 Col, const char* Text);
  void   TextClipped(ImDrawList* Dl, ImFont* Font, float Size, ImVec2 P, ImU32 Col, const char* Text, float MaxX);
  ImVec2 MonoSize(const char* Text, float Size = 11.5f);  // Upper case, 0.1 em tracking
  void   DrawMono(ImDrawList* Dl, ImVec2 P, ImU32 Col, const char* Text, float Size = 11.5f);
  void   DrawMonoClipped(ImDrawList* Dl, ImVec2 P, ImU32 Col, const char* Text, float MaxX, float Size = 11.5f);

  // Shapes and blocks
  void CornerMarks(ImDrawList* Dl, ImVec2 Min, ImVec2 Max, float T, ImU32 Col, float Length = 18.f, float Inset = 7.f);
  void Eyebrow(const char* Text, const char* Right = nullptr);  // Orange square + mono label + hairline
  void Badge(ImDrawList* Dl, ImVec2 RightTop, const char* Text, bool Accent, ImVec2* SizeOut = nullptr);

  // Widgets
  enum class Btn { Secondary, Primary, Accent, Ghost, Danger };
  bool Button(const char* Label, const ImVec2& Size = ImVec2(0.f, 0.f), Btn Kind = Btn::Secondary);
  bool Toggle(const char* Id, bool* On);
  bool Segmented(const char* Id, const std::vector<std::string>& Options, int* Current, float Width);
  void Progress(ImVec2 Min, ImVec2 Max, float Fraction, ImU32 Fill);
}
