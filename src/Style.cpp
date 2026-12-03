#include "Style.h"

#include "../fonts/MotionFontData.h"
#include "imgui/imgui_internal.h"  // ImGui::CalcItemSize

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstring>

namespace ui
{
  float Px(float Logical) { return std::round(U(Logical)); }

  void LoadFonts()
  {
    ImGuiIO& io = ImGui::GetIO();
    ImFontConfig Cfg;
    Cfg.FontDataOwnedByAtlas = false;  // The arrays are static
    Cfg.OversampleH = 2;
    g.body = io.Fonts->AddFontFromMemoryTTF((void*)mo::font_data::Inter_Regular, (int)sizeof(mo::font_data::Inter_Regular), Px(14.f), &Cfg);
    g.head = io.Fonts->AddFontFromMemoryTTF((void*)mo::font_data::InterTight_ExtraBold, (int)sizeof(mo::font_data::InterTight_ExtraBold), Px(20.f), &Cfg);
    g.mono = io.Fonts->AddFontFromMemoryTTF((void*)mo::font_data::JetBrainsMono_Medium, (int)sizeof(mo::font_data::JetBrainsMono_Medium), Px(11.5f), &Cfg);
    io.FontDefault = g.body;
  }

  ImVec4 V4(ImU32 Col) { return ImGui::ColorConvertU32ToFloat4(Col); }

  void ApplyStyle()
  {
    ImGuiStyle& s = ImGui::GetStyle();
    s.WindowRounding = s.ChildRounding = s.FrameRounding = s.PopupRounding = s.ScrollbarRounding = s.GrabRounding = s.TabRounding = 0.f;
    s.WindowBorderSize = 0.f;
    s.PopupBorderSize = s.ChildBorderSize = 1.f;
    s.FrameBorderSize = 0.f;
    s.WindowPadding = ImVec2(U(24.f), U(20.f));
    s.FramePadding = ImVec2(U(8.f), U(5.f));
    s.ItemSpacing = ImVec2(U(8.f), U(8.f));
    s.ItemInnerSpacing = ImVec2(U(6.f), U(4.f));
    s.ScrollbarSize = U(6.f);
    s.GrabMinSize = U(8.f);
    s.FontSizeBase = Px(14.f);

    auto set = [&](ImGuiCol i, ImU32 col) { s.Colors[i] = V4(col); };
    set(ImGuiCol_Text, c.t1);                    set(ImGuiCol_TextDisabled, c.t3);
    set(ImGuiCol_WindowBg, c.bg);                set(ImGuiCol_ChildBg, c.clear);          set(ImGuiCol_PopupBg, c.solid);
    set(ImGuiCol_Border, c.line2);               set(ImGuiCol_BorderShadow, c.clear);
    set(ImGuiCol_FrameBg, c.input_bg);           set(ImGuiCol_FrameBgHovered, c.input_bg); set(ImGuiCol_FrameBgActive, c.input_bg);
    set(ImGuiCol_ScrollbarBg, c.clear);          set(ImGuiCol_ScrollbarGrab, c.line2);
    set(ImGuiCol_ScrollbarGrabHovered, c.line3); set(ImGuiCol_ScrollbarGrabActive, c.line3);
    set(ImGuiCol_CheckMark, c.accent);
    set(ImGuiCol_Button, c.panel);               set(ImGuiCol_ButtonHovered, c.panel_on); set(ImGuiCol_ButtonActive, c.panel_on);
    set(ImGuiCol_Separator, c.line);
    set(ImGuiCol_TextSelectedBg, IM_COL32(255, 122, 26, 89));
  }

  // --- easing and colour -----------------------------------------------------------------------------------------------
  float OutExpo(float t) { return t >= 1.f ? 1.f : 1.f - std::pow(2.f, -10.f * t); }
  float OutCubic(float t) { float u = 1.f - t; return 1.f - u * u * u; }

  float Anim(ImGuiID Id, bool On, float Seconds)
  {
    float* V = ImGui::GetStateStorage()->GetFloatRef(Id, 0.f);
    const float D = ImGui::GetIO().DeltaTime / Seconds;
    *V = std::clamp(*V + (On ? D : -D), 0.f, 1.f);
    return *V;
  }

  ImU32 Mix(ImU32 A, ImU32 B, float T)
  {
    const ImVec4 X = V4(A), Y = V4(B);
    return ImGui::ColorConvertFloat4ToU32(ImVec4(X.x + (Y.x - X.x) * T, X.y + (Y.y - X.y) * T, X.z + (Y.z - X.z) * T, X.w + (Y.w - X.w) * T));
  }

  ImU32 Fade(ImU32 Col, float Alpha)
  {
    ImVec4 V = V4(Col);
    V.w *= Alpha;
    return ImGui::ColorConvertFloat4ToU32(V);
  }

  ImVec2 Snap(const ImVec2& P) { return ImVec2(std::floor(P.x), std::floor(P.y)); }

  // --- text --------------------------------------------------------------------------------------------------------------
  ImVec2 TextSize(ImFont* Font, float Size, const char* T) { return Font->CalcTextSizeA(Px(Size), FLT_MAX, 0.f, T); }

  void Text(ImDrawList* Dl, ImFont* Font, float Size, ImVec2 P, ImU32 Col, const char* T)
  {
    Dl->AddText(Font, Px(Size), Snap(P), Col, T);
  }

  void TextClipped(ImDrawList* Dl, ImFont* Font, float Size, ImVec2 P, ImU32 Col, const char* T, float MaxX)
  {
    const ImVec2 Ts = TextSize(Font, Size, T);
    if (P.x + Ts.x <= MaxX) {
      Text(Dl, Font, Size, P, Col, T);
      return;
    }
    // Ellipsis in the middle keeps both the drive and the file name of a path visible
    std::string S = T;
    const float Avail = MaxX - P.x;
    const float Dots = TextSize(Font, Size, "...").x;
    size_t Keep = S.size();
    while (Keep > 4) {
      --Keep;
      const size_t Head = Keep / 3, Tail = Keep - Head;
      const std::string Try = S.substr(0, Head) + "..." + S.substr(S.size() - Tail);
      if (TextSize(Font, Size, Try.c_str()).x <= Avail) {
        Text(Dl, Font, Size, P, Col, Try.c_str());
        return;
      }
    }
    (void)Dots;
    Dl->PushClipRect(P, ImVec2(MaxX, P.y + Ts.y), true);
    Text(Dl, Font, Size, P, Col, T);
    Dl->PopClipRect();
  }

  static std::string Upper(const char* T)
  {
    std::string S = T;
    const size_t Hash = S.find("##");
    if (Hash != std::string::npos)
      S.resize(Hash);
    for (char& Ch : S)
      if (Ch >= 'a' && Ch <= 'z')
        Ch = (char)(Ch - 32);
    return S;
  }

  // Bytes in the UTF-8 sequence starting at S (tracked text is drawn a character at a time)
  static int Utf8Len(const char* S)
  {
    const unsigned char C = (unsigned char)*S;
    int N = C < 0x80 ? 1 : (C >> 5) == 6 ? 2 : (C >> 4) == 14 ? 3 : (C >> 3) == 30 ? 4 : 1;
    for (int i = 1; i < N; ++i)
      if (!S[i])
        return i;
    return N;
  }

  static ImVec2 Tracked(ImFont* Font, float Size, const char* T, float Tracking)
  {
    ImVec2 Out(0.f, Font->CalcTextSizeA(Size, FLT_MAX, 0.f, "A").y);
    for (bool First = true; *T; First = false) {
      const int N = Utf8Len(T);
      Out.x += Font->CalcTextSizeA(Size, FLT_MAX, 0.f, T, T + N).x + (First ? 0.f : Tracking);
      T += N;
    }
    return Out;
  }

  ImVec2 MonoSize(const char* T, float Size)
  {
    const float F = Px(Size);
    return Tracked(g.mono, F, Upper(T).c_str(), F * 0.1f);
  }

  void DrawMono(ImDrawList* Dl, ImVec2 P, ImU32 Col, const char* T, float Size)
  {
    const float F = Px(Size);
    const std::string S = Upper(T);
    P = Snap(P);
    for (const char* C = S.c_str(); *C;) {
      const int N = Utf8Len(C);
      Dl->AddText(g.mono, F, P, Col, C, C + N);
      P.x += g.mono->CalcTextSizeA(F, FLT_MAX, 0.f, C, C + N).x + F * 0.1f;
      C += N;
    }
  }

  void DrawMonoClipped(ImDrawList* Dl, ImVec2 P, ImU32 Col, const char* T, float MaxX, float Size)
  {
    Dl->PushClipRect(ImVec2(P.x, P.y - U(4.f)), ImVec2(MaxX, P.y + U(Size) * 2.f), true);
    DrawMono(Dl, P, Col, T, Size);
    Dl->PopClipRect();
  }

  // --- shapes ------------------------------------------------------------------------------------------------------------
  void CornerMarks(ImDrawList* Dl, ImVec2 Min, ImVec2 Max, float T, ImU32 Col, float Length, float Inset)
  {
    if (T <= 0.f)
      return;
    Col = Fade(Col, T);
    const float S = 1.f + 0.05f * (1.f - T);
    const float Cx = (Min.x + Max.x) * 0.5f, Cy = (Min.y + Max.y) * 0.5f;
    const float Hx = ((Max.x - Min.x) * 0.5f - U(Inset)) * S, Hy = ((Max.y - Min.y) * 0.5f - U(Inset)) * S;
    const float L = std::floor(Cx - Hx), R = std::floor(Cx + Hx), Up = std::floor(Cy - Hy), D = std::floor(Cy + Hy);
    const float Len = std::round(U(Length)), Th = (std::max)(1.f, std::round(U(1.5f)));
    Dl->AddRectFilled(ImVec2(L, Up), ImVec2(L + Len, Up + Th), Col);       Dl->AddRectFilled(ImVec2(L, Up + Th), ImVec2(L + Th, Up + Len), Col);
    Dl->AddRectFilled(ImVec2(R - Len, Up), ImVec2(R, Up + Th), Col);       Dl->AddRectFilled(ImVec2(R - Th, Up + Th), ImVec2(R, Up + Len), Col);
    Dl->AddRectFilled(ImVec2(L, D - Th), ImVec2(L + Len, D), Col);         Dl->AddRectFilled(ImVec2(L, D - Len), ImVec2(L + Th, D - Th), Col);
    Dl->AddRectFilled(ImVec2(R - Len, D - Th), ImVec2(R, D), Col);         Dl->AddRectFilled(ImVec2(R - Th, D - Len), ImVec2(R, D - Th), Col);
  }

  void Eyebrow(const char* T, const char* Right)
  {
    ImDrawList* Dl = ImGui::GetWindowDrawList();
    const ImVec2 P = ImGui::GetCursorScreenPos();
    const float F = Px(11.5f), Tracking = U(1.8f), Square = std::round(U(6.5f)), Gap = std::round(U(8.f)), PadY = U(5.f);
    const std::string Label = Upper(T);
    const ImVec2 Ts = Tracked(g.mono, F, Label.c_str(), Tracking);
    const float TextY = P.y + PadY, SquareY = std::floor(TextY + (Ts.y - Square) * 0.5f);
    Dl->AddRectFilled(ImVec2(std::floor(P.x), SquareY), ImVec2(std::floor(P.x) + Square, SquareY + Square), c.accent);
    float X = P.x + Square + Gap;
    for (const char* C = Label.c_str(); *C;) {
      const int N = Utf8Len(C);
      Dl->AddText(g.mono, F, Snap(ImVec2(X, TextY)), c.t2, C, C + N);
      X += g.mono->CalcTextSizeA(F, FLT_MAX, 0.f, C, C + N).x + Tracking;
      C += N;
    }
    const float Avail = ImGui::GetContentRegionAvail().x;
    float LineEnd = P.x + Avail;
    if (Right) {
      const ImVec2 Rs = MonoSize(Right, 10.5f);
      DrawMono(Dl, ImVec2(P.x + Avail - Rs.x, TextY + (Ts.y - Rs.y) * 0.5f), c.t3, Right, 10.5f);
      LineEnd -= Rs.x + Gap;
    }
    const float LineX = X + Gap - Tracking, Y = std::floor(TextY + Ts.y * 0.5f);
    if (LineEnd > LineX)
      Dl->AddRectFilled(ImVec2(std::floor(LineX), Y), ImVec2(std::floor(LineEnd), Y + 1.f), c.line);
    ImGui::Dummy(ImVec2(Avail, Ts.y + PadY * 2.f));
  }

  void Badge(ImDrawList* Dl, ImVec2 RightTop, const char* T, bool Accent, ImVec2* SizeOut)
  {
    const ImVec2 Ts = MonoSize(T, 10.5f);
    const ImVec2 Box(std::round(Ts.x + U(10.f) * 2.f), std::round(Ts.y + U(5.f) * 2.f));
    const ImVec2 Min = Snap(ImVec2(RightTop.x - Box.x, RightTop.y)), Max(Min.x + Box.x, Min.y + Box.y);
    if (Accent)
      Dl->AddRectFilled(Min, Max, c.accent);
    else
      Dl->AddRect(Min, Max, c.line3);
    DrawMono(Dl, ImVec2(Min.x + U(10.f), Min.y + (Box.y - Ts.y) * 0.5f), Accent ? c.accent_ink : c.t2, T, 10.5f);
    if (SizeOut)
      *SizeOut = Box;
  }

  // --- widgets -----------------------------------------------------------------------------------------------------------
  bool Button(const char* Label, const ImVec2& Size, Btn Kind)
  {
    const float H = std::round(U(28.f));
    const ImVec2 Ts = MonoSize(Label, 11.f);
    ImVec2 Box = ImGui::CalcItemSize(Size, std::round(Ts.x + U(14.f) * 2.f), H);
    ImVec2 P = ImGui::GetCursorScreenPos();
    ImGui::PushID(Label);
    const bool Clicked = ImGui::InvisibleButton("##btn", Box);
    const float T = OutExpo(Anim(ImGui::GetItemID(), ImGui::IsItemHovered(), 0.3f));
    const bool Pressed = ImGui::IsItemActive();
    ImGui::PopID();

    ImU32 Bg0 = c.panel, Bg1 = c.panel_on, Line0 = c.line2, Line1 = c.line3, Ink = c.t1;
    switch (Kind) {
      case Btn::Primary: Bg0 = Line0 = c.t1; Bg1 = Line1 = c.white; Ink = c.bg; break;
      case Btn::Accent:  Bg0 = Line0 = c.accent; Bg1 = Line1 = c.accent2; Ink = c.accent_ink; break;
      case Btn::Ghost:   Bg0 = Line0 = Line1 = c.clear; Bg1 = IM_COL32(237, 237, 237, 15); Ink = c.t2; break;
      case Btn::Danger:  Bg0 = Bg1 = IM_COL32(255, 92, 92, 20); Line0 = Line1 = IM_COL32(255, 92, 92, 102); Ink = IM_COL32(255, 179, 179, 255); break;
      default: break;
    }
    if (Pressed)
      P.y += 1.f;
    ImDrawList* Dl = ImGui::GetWindowDrawList();
    const ImVec2 Q(P.x + Box.x, P.y + Box.y);
    Dl->AddRectFilled(Snap(P), Snap(Q), Mix(Bg0, Bg1, T));
    Dl->AddRect(Snap(P), Snap(Q), Mix(Line0, Line1, T));
    DrawMono(Dl, ImVec2(P.x + (Box.x - Ts.x) * 0.5f, P.y + (Box.y - Ts.y) * 0.5f), Ink, Label, 11.f);
    return Clicked;
  }

  bool Toggle(const char* Id, bool* On)
  {
    const ImVec2 Size(std::round(U(30.f)), std::round(U(18.f)));
    const ImVec2 P = Snap(ImGui::GetCursorScreenPos());
    const bool Clicked = ImGui::InvisibleButton(Id, Size);
    if (Clicked)
      *On = !*On;
    const float T = OutCubic(Anim(ImGui::GetItemID(), *On, 0.28f));
    ImDrawList* Dl = ImGui::GetWindowDrawList();
    const ImVec2 End(P.x + Size.x, P.y + Size.y);
    Dl->AddRectFilled(P, End, Mix(c.track, c.accent, T));
    const float Inset = (std::max)(2.f, std::round(U(2.5f)));
    const float Knob = Size.y - Inset * 2.f;
    const float X = std::round(P.x + Inset + (Size.x - Inset * 2.f - Knob) * T);
    Dl->AddRectFilled(ImVec2(X, P.y + Inset), ImVec2(X + Knob, End.y - Inset), c.t1);
    return Clicked;
  }

  bool Segmented(const char* Id, const std::vector<std::string>& Options, int* Current, float Width)
  {
    const int Count = (int)Options.size();
    ImGui::PushID(Id);
    const float Track = std::round(U(3.f)), Gap = std::round(U(2.f)), CellH = std::round(U(24.f));
    const ImVec2 P = Snap(ImGui::GetCursorScreenPos());
    const float CellW = (Width - Track * 2.f - Gap * (Count - 1)) / Count;
    ImDrawList* Dl = ImGui::GetWindowDrawList();
    Dl->AddRectFilled(P, ImVec2(P.x + Width, P.y + CellH + Track * 2.f), c.track);

    // The white block slides to the selected cell
    float* BlockX = ImGui::GetStateStorage()->GetFloatRef(ImGui::GetID("x"), -1.f);
    const float Target = Track + (*Current) * (CellW + Gap);
    if (*BlockX < 0.f)
      *BlockX = Target;
    *BlockX += (Target - *BlockX) * (std::min)(1.f, ImGui::GetIO().DeltaTime * 14.f);
    if (std::fabs(*BlockX - Target) < 0.5f)
      *BlockX = Target;
    Dl->AddRectFilled(Snap(ImVec2(P.x + *BlockX, P.y + Track)), Snap(ImVec2(P.x + *BlockX + CellW, P.y + Track + CellH)), c.t1);

    bool Changed = false;
    for (int i = 0; i < Count; ++i) {
      const ImVec2 Min(P.x + Track + i * (CellW + Gap), P.y + Track);
      ImGui::SetCursorScreenPos(Min);
      ImGui::PushID(i);
      if (ImGui::InvisibleButton("##cell", ImVec2(CellW, CellH)) && *Current != i) {
        *Current = i;
        Changed = true;
      }
      const bool Hover = ImGui::IsItemHovered();
      ImGui::PopID();
      const float Over = std::clamp(1.f - std::fabs((P.x + *BlockX) - Min.x) / CellW, 0.f, 1.f);
      const ImVec2 Ts = MonoSize(Options[(size_t)i].c_str(), 10.5f);
      DrawMono(Dl, ImVec2(Min.x + (CellW - Ts.x) * 0.5f, Min.y + (CellH - Ts.y) * 0.5f),
               Mix(Hover ? c.t1 : c.t2, c.bg, Over), Options[(size_t)i].c_str(), 10.5f);
    }
    ImGui::SetCursorScreenPos(P);
    ImGui::Dummy(ImVec2(Width, CellH + Track * 2.f));
    ImGui::PopID();
    return Changed;
  }

  void Progress(ImVec2 Min, ImVec2 Max, float Fraction, ImU32 Fill)
  {
    ImDrawList* Dl = ImGui::GetWindowDrawList();
    Min = Snap(Min);
    Max = Snap(Max);
    Dl->AddRectFilled(Min, Max, c.track);
    const float W = std::round((Max.x - Min.x) * std::clamp(Fraction, 0.f, 1.f));
    if (W > 0.f)
      Dl->AddRectFilled(Min, ImVec2(Min.x + W, Max.y), Fill);
  }
}
