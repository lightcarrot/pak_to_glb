// Pak to GLB: drop Sea of Thieves mod .pak files on the window; the weapon model in each becomes a .glb for cmh's
// Custom Models, and the app shows which in-game weapon it replaces.
//
//   pak_to_glb.exe [paks...]                 the window; paks given here are converted at start
//     --shot <file.png>                      when every conversion is done, save the window to a PNG and exit
//     --no-copy                              don't copy to Custom Models this run (not saved)
//     --out <folder>                         write the .glb files there this run (not saved)
//     --max-tex <0|1024|2048|4096>           texture size limit this run (not saved)
//     --size <w>x<h>                         window client size
//     --preview <file.glb>                   open the 3D preview of a .glb (with --shot: a still picture of it)
//   pak_to_glb.exe --cli [same options] <paks...>   convert without a window, print a report, exit code 0 = all ok
//   pak_to_glb.exe --verify <file.glb>...            parse .glb files back and print what they hold
//   --log <file>                             also append the printed text to a file
#include "Converter.h"
#include "Preview.h"
#include "Settings.h"
#include "Style.h"
#include "Util.h"
#include "Version.h"

#include "imgui/imgui.h"
#include "imgui/imgui_impl_dx11.h"
#include "imgui/imgui_impl_win32.h"
#include "stb/stb_image_write.h"

#include <windows.h>
#include <d3d11.h>
#include <dwmapi.h>
#include <shellapi.h>
#include <shobjidl.h>
#include <commdlg.h>

#include <algorithm>
#include <cmath>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <future>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#pragma comment(lib, "d3d11.lib")
#pragma comment(lib, "dwmapi.lib")
#pragma comment(lib, "shell32.lib")
#pragma comment(lib, "comdlg32.lib")
#pragma comment(lib, "ole32.lib")

// --- Output for the command-line modes --------------------------------------------------------------------------------------
static std::wstring GLogPath;

static void Print(const std::string& Text)
{
  const std::string Line = Text + "\n";
  HANDLE Out = GetStdHandle(STD_OUTPUT_HANDLE);
  if (Out && Out != INVALID_HANDLE_VALUE) {
    DWORD W = 0;
    WriteFile(Out, Line.data(), (DWORD)Line.size(), &W, nullptr);
  }
  if (!GLogPath.empty()) {
    HANDLE F = CreateFileW(GLogPath.c_str(), FILE_APPEND_DATA, FILE_SHARE_READ, nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (F != INVALID_HANDLE_VALUE) {
      DWORD W = 0;
      WriteFile(F, Line.data(), (DWORD)Line.size(), &W, nullptr);
      CloseHandle(F);
    }
  }
  OutputDebugStringA(Line.c_str());
}

// --- Conversion queue: one worker thread, jobs in drop order ------------------------------------------------------------------
struct FQueue
{
  std::mutex Lock;
  std::condition_variable Wake;
  std::deque<std::pair<std::shared_ptr<FJob>, FConvertOptions>> Pending;
  std::vector<std::shared_ptr<FJob>> All;  // For the UI, newest last
  bool Quit = false;
  std::thread Worker;

  void Start()
  {
    Worker = std::thread([this] {
      for (;;) {
        std::pair<std::shared_ptr<FJob>, FConvertOptions> Next;
        {
          std::unique_lock<std::mutex> L(Lock);
          Wake.wait(L, [this] { return Quit || !Pending.empty(); });
          if (Quit)
            return;
          Next = Pending.front();
          Pending.pop_front();
        }
        try {
          ConvertPak(*Next.first, Next.second);
        }
        catch (const std::exception& Ex) {
          std::lock_guard<std::mutex> L(Next.first->Lock);
          Next.first->Failed = true;
          Next.first->Error = std::string("unexpected error: ") + Ex.what();
          Next.first->Step = "Failed";
          Next.first->Done = true;
        }
      }
    });
  }

  std::shared_ptr<FJob> Add(const std::wstring& Pak, const FConvertOptions& Options)
  {
    auto Job = std::make_shared<FJob>();
    Job->PakPath = Pak;
    std::lock_guard<std::mutex> L(Lock);
    All.push_back(Job);
    Pending.push_back({ Job, Options });
    Wake.notify_one();
    return Job;
  }

  bool Busy()
  {
    std::lock_guard<std::mutex> L(Lock);
    if (!Pending.empty())
      return true;
    for (auto& J : All)
      if (!J->Done)
        return true;
    return false;
  }

  void Stop()
  {
    {
      std::lock_guard<std::mutex> L(Lock);
      Quit = true;
      Pending.clear();
      Wake.notify_all();
    }
    if (Worker.joinable()) {
      // A conversion in progress finishes in seconds, but the window should close at once
      bool Idle = true;
      for (auto& J : All)
        if (!J->Done && J->Progress > 0.f)
          Idle = false;
      if (Idle)
        Worker.join();
      else
        Worker.detach();
    }
  }
};

// --- App state ------------------------------------------------------------------------------------------------------------------
static FSettings GSettings;
static bool GPersist = true;              // Session overrides from the command line are not saved
static FQueue GQueue;
static std::string GToast;                // A one-line message under the drop zone (e.g. "not a .pak")
static double GToastUntil = 0.0;

static FConvertOptions OptionsNow()
{
  FConvertOptions O;
  O.CopyToCustomModels = GSettings.CopyToCustomModels;
  O.OutputDir = GSettings.UseOutputFolder ? GSettings.OutputFolder : std::wstring();
  O.MaxTextureSize = GSettings.MaxTextureSize;
  return O;
}

static void Toast(const std::string& Text)
{
  GToast = Text;
  GToastUntil = ImGui::GetCurrentContext() ? ImGui::GetTime() + 6.0 : 1e9;
}

static void AddPaths(const std::vector<std::wstring>& Paths)
{
  std::string Skipped;
  for (const std::wstring& P : Paths) {
    if (util::Lower(util::Narrow(P)).size() < 4 || !util::EndsWith(util::Lower(util::Narrow(P)), ".pak")) {
      Skipped += (Skipped.empty() ? "" : ", ") + util::Narrow(util::FileOf(P));
      continue;
    }
    GQueue.Add(P, OptionsNow());
  }
  if (!Skipped.empty())
    Toast("Not a .pak, skipped: " + Skipped);
}

static void SaveSettings()
{
  if (GPersist)
    GSettings.Save();
}

// --- Shell helpers -----------------------------------------------------------------------------------------------------------
static void ShowInExplorer(const std::wstring& Path)
{
  std::wstring Cmd = L"explorer.exe /select,\"" + Path + L"\"";
  STARTUPINFOW Si{ sizeof(Si) };
  PROCESS_INFORMATION Pi{};
  if (CreateProcessW(nullptr, Cmd.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &Si, &Pi)) {
    CloseHandle(Pi.hThread);
    CloseHandle(Pi.hProcess);
  }
}

static void OpenFolder(const std::wstring& Path) { ShellExecuteW(nullptr, L"open", Path.c_str(), nullptr, nullptr, SW_SHOWNORMAL); }

static std::vector<std::wstring> PickPaks(HWND Owner)
{
  std::vector<wchar_t> Buf(64 * 1024, 0);
  OPENFILENAMEW Ofn{ sizeof(Ofn) };
  Ofn.hwndOwner = Owner;
  Ofn.lpstrFilter = L"Unreal pak files (*.pak)\0*.pak\0All files\0*.*\0";
  Ofn.lpstrFile = Buf.data();
  Ofn.nMaxFile = (DWORD)Buf.size();
  Ofn.lpstrTitle = L"Choose .pak files to convert";
  Ofn.Flags = OFN_ALLOWMULTISELECT | OFN_EXPLORER | OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST;
  std::vector<std::wstring> Out;
  if (!GetOpenFileNameW(&Ofn))
    return Out;
  const std::wstring First = Buf.data();
  const wchar_t* Next = Buf.data() + First.size() + 1;
  if (!*Next)
    Out.push_back(First);  // One file: the full path
  else
    for (; *Next; Next += wcslen(Next) + 1)
      Out.push_back(util::Join(First, Next));
  return Out;
}

static bool PickFolder(HWND Owner, std::wstring& Folder)
{
  IFileOpenDialog* Dlg = nullptr;
  if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&Dlg))))
    return false;
  DWORD Opts = 0;
  Dlg->GetOptions(&Opts);
  Dlg->SetOptions(Opts | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM);
  Dlg->SetTitle(L"Folder for the .glb files");
  bool Ok = false;
  if (SUCCEEDED(Dlg->Show(Owner))) {
    IShellItem* Item = nullptr;
    if (SUCCEEDED(Dlg->GetResult(&Item))) {
      PWSTR Path = nullptr;
      if (SUCCEEDED(Item->GetDisplayName(SIGDN_FILESYSPATH, &Path))) {
        Folder = Path;
        CoTaskMemFree(Path);
        Ok = true;
      }
      Item->Release();
    }
  }
  Dlg->Release();
  return Ok;
}

// --- D3D11 ---------------------------------------------------------------------------------------------------------------------
static ID3D11Device* GDevice = nullptr;
static ID3D11DeviceContext* GContext = nullptr;
static IDXGISwapChain* GSwapChain = nullptr;
static ID3D11RenderTargetView* GTarget = nullptr;
static UINT GResizeW = 0, GResizeH = 0;
static HWND GWnd = nullptr;
static float GDpi = 1.f;                  // The window's DPI scale, for its minimum and remembered size

static void CreateTarget()
{
  ID3D11Texture2D* Back = nullptr;
  GSwapChain->GetBuffer(0, IID_PPV_ARGS(&Back));
  if (Back) {
    GDevice->CreateRenderTargetView(Back, nullptr, &GTarget);
    Back->Release();
  }
}

static void ReleaseTarget()
{
  if (GTarget) {
    GTarget->Release();
    GTarget = nullptr;
  }
}

static bool CreateDevice(HWND Wnd)
{
  DXGI_SWAP_CHAIN_DESC Sd{};
  Sd.BufferCount = 2;
  Sd.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
  Sd.BufferDesc.RefreshRate.Numerator = 60;
  Sd.BufferDesc.RefreshRate.Denominator = 1;
  Sd.Flags = DXGI_SWAP_CHAIN_FLAG_ALLOW_MODE_SWITCH;
  Sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
  Sd.OutputWindow = Wnd;
  Sd.SampleDesc.Count = 1;
  Sd.Windowed = TRUE;
  Sd.SwapEffect = DXGI_SWAP_EFFECT_DISCARD;
  const D3D_FEATURE_LEVEL Levels[2] = { D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_0 };
  D3D_FEATURE_LEVEL Got;
  HRESULT R = D3D11CreateDeviceAndSwapChain(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, Levels, 2, D3D11_SDK_VERSION, &Sd, &GSwapChain,
                                            &GDevice, &Got, &GContext);
  if (R == DXGI_ERROR_UNSUPPORTED)
    R = D3D11CreateDeviceAndSwapChain(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, Levels, 2, D3D11_SDK_VERSION, &Sd, &GSwapChain, &GDevice,
                                      &Got, &GContext);
  if (R != S_OK)
    return false;
  CreateTarget();
  return true;
}

static void ReleaseDevice()
{
  ReleaseTarget();
  if (GSwapChain) GSwapChain->Release();
  if (GContext) GContext->Release();
  if (GDevice) GDevice->Release();
  GSwapChain = nullptr;
  GContext = nullptr;
  GDevice = nullptr;
}

// The back buffer as a PNG (RGBA8 UNORM, as created above)
static bool SaveBackBuffer(const std::wstring& Path)
{
  ID3D11Texture2D* Back = nullptr;
  if (FAILED(GSwapChain->GetBuffer(0, IID_PPV_ARGS(&Back))) || !Back)
    return false;
  D3D11_TEXTURE2D_DESC Desc{};
  Back->GetDesc(&Desc);
  Desc.Usage = D3D11_USAGE_STAGING;
  Desc.BindFlags = 0;
  Desc.MiscFlags = 0;
  Desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
  ID3D11Texture2D* Staging = nullptr;
  bool Ok = false;
  if (SUCCEEDED(GDevice->CreateTexture2D(&Desc, nullptr, &Staging)) && Staging) {
    GContext->CopyResource(Staging, Back);
    D3D11_MAPPED_SUBRESOURCE Map{};
    if (SUCCEEDED(GContext->Map(Staging, 0, D3D11_MAP_READ, 0, &Map))) {
      std::vector<unsigned char> Rgb((size_t)Desc.Width * Desc.Height * 3);
      for (UINT y = 0; y < Desc.Height; y++) {
        const unsigned char* Row = (const unsigned char*)Map.pData + (size_t)y * Map.RowPitch;
        for (UINT x = 0; x < Desc.Width; x++)
          memcpy(&Rgb[((size_t)y * Desc.Width + x) * 3], Row + x * 4, 3);
      }
      GContext->Unmap(Staging, 0);
      std::vector<uint8_t> Png;
      Ok = stbi_write_png_to_func([](void* C, void* D, int S) { auto* V = (std::vector<uint8_t>*)C; V->insert(V->end(), (uint8_t*)D, (uint8_t*)D + S); },
                                  &Png, (int)Desc.Width, (int)Desc.Height, 3, Rgb.data(), (int)Desc.Width * 3) != 0;
      std::string E;
      Ok = Ok && util::WriteFile(Path, Png.data(), Png.size(), E);
    }
    Staging->Release();
  }
  Back->Release();
  return Ok;
}

// --- Preview state: one model at a time, filling the box -------------------------------------------------------------------
struct FPreviewState
{
  bool Open = false;
  std::wstring GlbPath;
  std::string Title;
  FWeaponMatch Weapon;
  FJob* Job = nullptr;  // The row it was opened from; null for --preview
  std::future<std::shared_ptr<FPreviewMesh>> Loading;
  std::shared_ptr<FPreviewMesh> Mesh;
  std::string Error;
  FPreview Gpu;
  FOrbit Cam;
  double ShownAt = -1.0;  // When the model appeared, for the slow turn
};
static FPreviewState GPv;
static bool GStill = false;  // --shot: no automatic turning

// GPU buffers go at once; a load still running finishes on its thread and is dropped
static void ClosePreview()
{
  GPv.Gpu.Release();
  GPv.Mesh.reset();
  GPv.Open = false;
  GPv.Job = nullptr;
  GPv.Error.clear();
}

static void OpenPreview(const std::wstring& Glb, const std::string& Title, const FWeaponMatch& Weapon, FJob* Job)
{
  ClosePreview();
  GPv.Open = true;
  GPv.GlbPath = Glb;
  GPv.Title = Title;
  GPv.Weapon = Weapon;
  GPv.Job = Job;
  GPv.Cam = FOrbit();
  GPv.ShownAt = -1.0;
  GPv.Loading = std::async(std::launch::async, LoadPreviewMesh, Glb);
}

static bool PreviewLoading() { return GPv.Open && !GPv.Mesh && GPv.Error.empty() && GPv.Loading.valid(); }

extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam);

// The drawn title bar, in client pixels (DrawUI sets them; WM_NCHITTEST reads them)
static float GCaptionH = 0.f, GCaptionButtonsX = 1e9f;

static LRESULT WINAPI WndProc(HWND Wnd, UINT Msg, WPARAM W, LPARAM L)
{
  if (ImGui_ImplWin32_WndProcHandler(Wnd, Msg, W, L))
    return true;
  switch (Msg) {
    case WM_NCCALCSIZE:
      if (W)
        return 0;  // No system frame or title bar: the client area is the whole window (DrawUI draws its own bar)
      break;
    case WM_NCHITTEST: {
      // Edges resize, the title bar (but its buttons) drags; the rest is ImGui's
      POINT Pt = { (short)LOWORD(L), (short)HIWORD(L) };
      ScreenToClient(Wnd, &Pt);
      RECT Rc;
      GetClientRect(Wnd, &Rc);
      const int B = (int)std::lround(6.f * GDpi);
      const bool Lf = Pt.x < B, Rt = Pt.x >= Rc.right - B, Tp = Pt.y < B, Bt = Pt.y >= Rc.bottom - B;
      if (Tp && Lf) return HTTOPLEFT;
      if (Tp && Rt) return HTTOPRIGHT;
      if (Bt && Lf) return HTBOTTOMLEFT;
      if (Bt && Rt) return HTBOTTOMRIGHT;
      if (Lf) return HTLEFT;
      if (Rt) return HTRIGHT;
      if (Tp) return HTTOP;
      if (Bt) return HTBOTTOM;
      if (Pt.y < GCaptionH && Pt.x < GCaptionButtonsX)
        return HTCAPTION;
      return HTCLIENT;
    }
    case WM_SIZE:
      if (W == SIZE_MINIMIZED)
        return 0;
      GResizeW = (UINT)LOWORD(L);
      GResizeH = (UINT)HIWORD(L);
      return 0;
    case WM_DROPFILES: {
      HDROP Drop = (HDROP)W;
      const UINT Count = DragQueryFileW(Drop, 0xFFFFFFFF, nullptr, 0);
      std::vector<std::wstring> Paths;
      for (UINT i = 0; i < Count; ++i) {
        const UINT Len = DragQueryFileW(Drop, i, nullptr, 0);
        std::wstring P(Len, L'\0');
        DragQueryFileW(Drop, i, P.data(), Len + 1);
        Paths.push_back(P);
      }
      DragFinish(Drop);
      if (GPv.Open)
        ClosePreview();  // Back to the list, where the new paks show up
      AddPaths(Paths);
      SetForegroundWindow(Wnd);
      return 0;
    }
    case WM_GETMINMAXINFO: {
      auto* Mm = (MINMAXINFO*)L;
      Mm->ptMinTrackSize.x = (LONG)(560 * GDpi);
      Mm->ptMinTrackSize.y = (LONG)(320 * GDpi);
      return 0;
    }
    case WM_EXITSIZEMOVE: {
      // Remember the size the user left the window at
      RECT Rc;
      if (GPersist && !IsIconic(Wnd) && !IsZoomed(Wnd) && GetClientRect(Wnd, &Rc) && Rc.right > 0) {
        GSettings.WindowW = (int)std::lround(Rc.right / GDpi);
        GSettings.WindowH = (int)std::lround(Rc.bottom / GDpi);
        GSettings.Save();
      }
      return 0;
    }
    case WM_SYSCOMMAND:
      if ((W & 0xfff0) == SC_KEYMENU)
        return 0;
      break;
    case WM_DESTROY:
      PostQuitMessage(0);
      return 0;
  }
  return DefWindowProcW(Wnd, Msg, W, L);
}

// --- UI --------------------------------------------------------------------------------------------------------------------------
// One small box: the drop zone. At rest it only says "Drop .pak files here"; once paks are dropped it lists them as compact rows
// (details in each row's tooltip). Under it: the Custom Models checkbox, a "clear" link and a gear that opens the other options.
using namespace ui;

static void DashedRect(ImDrawList* Dl, ImVec2 P, ImVec2 Q, ImU32 Line)
{
  const float Dash = U(6.f), Gap = U(4.f);
  for (float x = P.x; x < Q.x; x += Dash + Gap) {
    Dl->AddRectFilled(ImVec2(x, P.y), ImVec2((std::min)(x + Dash, Q.x), P.y + 1.f), Line);
    Dl->AddRectFilled(ImVec2(x, Q.y - 1.f), ImVec2((std::min)(x + Dash, Q.x), Q.y), Line);
  }
  for (float y = P.y; y < Q.y; y += Dash + Gap) {
    Dl->AddRectFilled(ImVec2(P.x, y), ImVec2(P.x + 1.f, (std::min)(y + Dash, Q.y)), Line);
    Dl->AddRectFilled(ImVec2(Q.x - 1.f, y), ImVec2(Q.x, (std::min)(y + Dash, Q.y)), Line);
  }
}

// An arrow into a tray, centred on (Ix, Iy)
static void DrawTrayIcon(ImDrawList* Dl, float Ix, float Iy, float A, ImU32 Ink)
{
  const float Th = U(1.5f);
  Dl->AddLine(ImVec2(Ix, Iy - A), ImVec2(Ix, Iy + A * 0.6f), Ink, Th);
  Dl->AddTriangleFilled(ImVec2(Ix - A * 0.6f, Iy + A * 0.2f), ImVec2(Ix + A * 0.6f, Iy + A * 0.2f), ImVec2(Ix, Iy + A), Ink);
  Dl->AddLine(ImVec2(Ix - A * 1.3f, Iy + A * 0.6f), ImVec2(Ix - A * 1.3f, Iy + A * 1.3f), Ink, Th);
  Dl->AddLine(ImVec2(Ix - A * 1.3f, Iy + A * 1.3f), ImVec2(Ix + A * 1.3f, Iy + A * 1.3f), Ink, Th);
  Dl->AddLine(ImVec2(Ix + A * 1.3f, Iy + A * 0.6f), ImVec2(Ix + A * 1.3f, Iy + A * 1.3f), Ink, Th);
}

static void DrawFolderIcon(ImDrawList* Dl, ImVec2 C, float S, ImU32 Col)
{
  const float W = std::round(S), H = std::round(S * 0.72f);
  const ImVec2 Min = Snap(ImVec2(C.x - W, C.y - H + U(1.f))), Max = Snap(ImVec2(C.x + W, C.y + H + U(1.f)));
  Dl->AddRectFilled(ImVec2(Min.x, Min.y - std::round(U(2.f))), ImVec2(Min.x + std::round(W * 0.85f), Min.y + 1.f), Col);
  Dl->AddRect(Min, Max, Col, 0.f, 0, (std::max)(1.f, std::round(U(1.3f))));
}

static bool CheckBox(const char* Id, const char* Label, bool* On)
{
  // cmh Motion's toggle (MotionStyle::Toggle: a square track, a square knob that slides), with its label beside it;
  // the label clicks too
  const float Fs = 12.5f;
  const ImVec2 Tg(std::round(U(30.f)), std::round(U(18.f)));
  const ImVec2 Ls = TextSize(g.body, Fs, Label);
  const float Gap = std::round(U(8.f));
  const float H = (std::max)(Tg.y, Ls.y);
  const ImVec2 P = Snap(ImGui::GetCursorScreenPos());
  const bool Clicked = ImGui::InvisibleButton(Id, ImVec2(Tg.x + Gap + Ls.x, H));
  if (Clicked)
    *On = !*On;
  const bool Hover = ImGui::IsItemHovered();
  const float T = OutCubic(Anim(ImGui::GetItemID(), *On, 0.28f));
  ImDrawList* Dl = ImGui::GetWindowDrawList();
  const ImVec2 B0(P.x, std::round(P.y + (H - Tg.y) * 0.5f)), B1(B0.x + Tg.x, B0.y + Tg.y);
  Dl->AddRectFilled(B0, B1, Mix(Hover ? Mix(c.track, c.t1, 0.08f) : c.track, c.accent, T));
  const float Inset = (std::max)(2.f, std::round(U(2.5f)));
  const float Knob = Tg.y - Inset * 2.f;
  const float X = std::round(B0.x + Inset + (Tg.x - Inset * 2.f - Knob) * T);
  Dl->AddRectFilled(ImVec2(X, B0.y + Inset), ImVec2(X + Knob, B1.y - Inset), c.t1);
  Text(Dl, g.body, Fs, ImVec2(B1.x + Gap, P.y + (H - Ls.y) * 0.5f), Hover || *On ? c.t1 : c.t2, Label);
  return Clicked;
}

// A small mono chip, right-aligned at RightTop. Kind: 0 accent fill, 1 outline, 2 red outline
static ImVec2 Chip(ImDrawList* Dl, ImVec2 RightTop, const char* T, int Kind)
{
  const float Fs = 9.5f;
  const ImVec2 Ts = MonoSize(T, Fs);
  const ImVec2 Box(std::round(Ts.x + U(6.f) * 2.f), std::round(Ts.y + U(3.f) * 2.f));
  const ImVec2 Min = Snap(ImVec2(RightTop.x - Box.x, RightTop.y)), Max(Min.x + Box.x, Min.y + Box.y);
  if (Kind == 0)
    Dl->AddRectFilled(Min, Max, c.accent);
  else
    Dl->AddRect(Min, Max, Kind == 2 ? c.red : c.line3);
  DrawMono(Dl, ImVec2(Min.x + U(6.f), Min.y + (Box.y - Ts.y) * 0.5f), Kind == 0 ? c.accent_ink : (Kind == 2 ? c.red : c.t2), T, Fs);
  return Box;
}

static std::string Seconds(double S)
{
  char B[32];
  snprintf(B, sizeof(B), "%.1f s", S);
  return B;
}

// A tooltip with a sane wrap width. TextWrapped with no wrap position wraps at the tooltip's own width, which collapses
// to a letter per line when it sits by the window's edge. As wide as the window allows, at most 420.
static bool BeginTip()
{
  if (!ImGui::BeginTooltip())
    return false;
  const float Max = ImGui::GetMainViewport()->Size.x - ImGui::GetStyle().WindowPadding.x * 2.f - 8.f;
  ImGui::PushTextWrapPos((std::max)(120.f, (std::min)(std::round(U(420.f)), Max)));
  return true;
}

static void EndTip()
{
  ImGui::PopTextWrapPos();
  ImGui::EndTooltip();
}

static void TipLine(ImU32 Col, const std::string& S, ImFont* Font = nullptr, float Size = 0.f)
{
  if (Font)
    ImGui::PushFont(Font, Px(Size));
  ImGui::PushStyleColor(ImGuiCol_Text, Col);
  ImGui::TextWrapped("%s", S.c_str());
  ImGui::PopStyleColor();
  if (Font)
    ImGui::PopFont();
}

static void DrawRow(FJob& Job, int Index, float Width, bool Last)
{
  // Snapshot under the lock
  std::string Step, Error;
  std::vector<std::string> Notes;
  std::vector<FConvertedMesh> Results;
  FWeaponMatch Weapon;
  bool Failed, Done;
  double Secs;
  {
    std::lock_guard<std::mutex> L(Job.Lock);
    Step = Job.Step;
    Error = Job.Error;
    Notes = Job.Notes;
    Results = Job.Results;
    Weapon = Job.Weapon;
    Failed = Job.Failed;
    Done = Job.Done;
    Secs = Job.Seconds;
  }
  const float Frac = Job.Progress;

  ImGui::PushID(Index);
  ImDrawList* Dl = ImGui::GetWindowDrawList();
  const float RowH = std::round(U(42.f)), PadX = std::round(U(10.f));
  const ImVec2 P = Snap(ImGui::GetCursorScreenPos()), Q(P.x + Width, P.y + RowH);
  const bool Hover = ImGui::IsWindowHovered() && ImGui::IsMouseHoveringRect(P, Q);
  const float T = OutExpo(Anim(ImGui::GetID("row"), Hover, 0.3f));
  Dl->AddRectFilled(P, Q, Fade(c.panel_on, T));
  if (!Done)
    Dl->AddRectFilled(P, ImVec2(P.x + std::round(U(2.f)), Q.y), c.accent);
  else if (Failed)
    Dl->AddRectFilled(P, ImVec2(P.x + std::round(U(2.f)), Q.y), c.red);
  if (!Last)
    Dl->AddRectFilled(ImVec2(P.x + PadX, Q.y - 1.f), ImVec2(Q.x - PadX, Q.y), c.line);

  // A finished row opens the preview (everywhere but its folder button)
  float Right = Q.x - PadX;
  const bool CanPreview = Done && !Failed && !Results.empty();
  if (CanPreview) {
    ImGui::SetCursorScreenPos(P);
    if (ImGui::InvisibleButton("##preview", ImVec2((std::max)(1.f, Width - PadX - std::round(U(24.f)) - U(4.f)), RowH)))
      OpenPreview(Results[0].GlbPath, util::Narrow(util::FileOf(Job.PakPath)), Results[0].Weapon.Found() ? Results[0].Weapon : Weapon, &Job);
    if (ImGui::IsItemHovered())
      ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
  }

  // Folder button: Explorer with the glb selected
  if (!Results.empty()) {
    const float B = std::round(U(24.f));
    const ImVec2 B0 = Snap(ImVec2(Right - B, P.y + (RowH - B) * 0.5f)), B1(B0.x + B, B0.y + B);
    ImGui::SetCursorScreenPos(B0);
    if (ImGui::InvisibleButton("##show", ImVec2(B, B)))
      ShowInExplorer(Results[0].GlbPath);
    const float Tb = OutExpo(Anim(ImGui::GetItemID(), ImGui::IsItemHovered(), 0.25f));
    Dl->AddRectFilled(B0, B1, Mix(c.track, c.accent, Tb));
    DrawFolderIcon(Dl, ImVec2((B0.x + B1.x) * 0.5f, (B0.y + B1.y) * 0.5f), U(6.f), Mix(c.t1, c.accent_ink, Tb));
    Right = B0.x - std::round(U(8.f));
  }

  // Line 1: pak name, weapon chip
  const float Y1 = P.y + std::round(U(6.f)), Y2 = P.y + std::round(U(24.f));
  std::string ChipText = "...";
  int Kind = 1;
  if (Weapon.Found()) {
    ChipText = Weapon.Name;
    Kind = Weapon.CmhSupported ? 0 : 1;
  }
  else if (Done)
    ChipText = Failed ? "Failed" : "Unknown";
  if (Done && Failed && !Weapon.Found())
    Kind = 2;
  // The chip in the middle of the row's height; both lines stop short of it
  const float ChipH = std::round(MonoSize("A", 9.5f).y + U(3.f) * 2.f);
  const ImVec2 Cs = Chip(Dl, ImVec2(Right, std::round(P.y + (RowH - ChipH) * 0.5f)), ChipText.c_str(), Kind);
  const std::string Name = util::Narrow(util::FileOf(Job.PakPath));
  TextClipped(Dl, g.body, 13.f, ImVec2(P.x + PadX, Y1), c.t1, Name.c_str(), Right - Cs.x - U(8.f));
  const float TextRight = Right - Cs.x - U(8.f);

  // Line 2: progress while working, then the outcome
  if (!Done) {
    const std::string S = Step + "  " + std::to_string((int)std::round(Frac * 100.f)) + "%";
    DrawMonoClipped(Dl, ImVec2(P.x + PadX, Y2), c.t2, S.c_str(), TextRight, 9.5f);
    const float By = Q.y - std::round(U(7.f));
    Progress(ImVec2(P.x + PadX, By), ImVec2(Right, By + (std::max)(2.f, std::round(U(2.f)))), Frac, c.accent);
  }
  else if (Failed)
    TextClipped(Dl, g.body, 12.f, ImVec2(P.x + PadX, Y2), c.red, Error.c_str(), TextRight);
  else {
    std::string S = "Done " + Seconds(Secs);
    const ImVec2 Ds = MonoSize(S.c_str(), 9.5f);
    DrawMono(Dl, ImVec2(P.x + PadX, Y2), c.green, S.c_str(), 9.5f);
    bool Copied = false, CopyFailed = false;
    for (const FConvertedMesh& R : Results) {
      Copied |= !R.CopyPath.empty();
      CopyFailed |= !R.CopyError.empty();
    }
    const char* Extra = CopyFailed ? "\xC2\xB7 copy failed" : (Copied ? "\xC2\xB7 copied" : "");
    if (Results.size() > 1)
      Extra = Copied ? "\xC2\xB7 several meshes, copied" : "\xC2\xB7 several meshes";
    DrawMonoClipped(Dl, ImVec2(P.x + PadX + Ds.x + U(6.f), Y2), CopyFailed ? c.red : c.t3, Extra, TextRight, 9.5f);
  }

  // Everything else in the tooltip
  if (Hover && BeginTip()) {
    TipLine(c.t3, util::Narrow(Job.PakPath));
    if (Failed)
      TipLine(c.red, Error);
    if (!Done)
      TipLine(c.t2, Step + "  " + std::to_string((int)std::round(Frac * 100.f)) + "%");
    for (const FConvertedMesh& R : Results) {
      ImGui::Spacing();
      std::string Rep = "Replaces " + R.MeshName + " (" + R.Kind;
      if (!R.Weapon.Variant.empty())
        Rep += ", skin set " + R.Weapon.Variant;
      TipLine(c.t1, Rep + ")");
      if (R.Weapon.Found() && R.Weapon.CmhSupported)
        TipLine(c.t2, "cmh slot: " + R.Weapon.Name + " (" + R.Weapon.Id + ")");
      else if (R.Weapon.Found())
        TipLine(c.amber, R.Weapon.Name + ": cmh Custom Models has no slot for it");
      else
        TipLine(c.amber, "Unknown weapon: the mesh name matches none");
      char B[256];
      snprintf(B, sizeof(B), "%s vertices \xC2\xB7 %s triangles \xC2\xB7 %d texture%s \xC2\xB7 %.0f x %.0f x %.0f cm",
               util::WithCommas(R.Vertices).c_str(), util::WithCommas(R.Triangles).c_str(), (int)R.Textures.size(),
               R.Textures.size() == 1 ? "" : "s", R.SizeCm[0], R.SizeCm[1], R.SizeCm[2]);
      TipLine(c.t2, B);
      for (const std::string& Tx : R.Textures)
        TipLine(c.t3, Tx, g.mono, 11.f);
      TipLine(c.t1, util::Narrow(R.GlbPath));
      if (!R.CopyPath.empty())
        TipLine(c.green, "Copied to " + util::Narrow(R.CopyPath));
      else if (!R.CopyError.empty())
        TipLine(c.red, R.CopyError);
      else
        TipLine(c.t3, "Not copied to Custom Models");
    }
    if (Done && !Notes.empty()) {
      ImGui::Spacing();
      for (const std::string& N : Notes)
        TipLine(c.t3, "\xC2\xB7 " + N);
    }
    if (!Results.empty()) {
      ImGui::Spacing();
      TipLine(c.t3, CanPreview ? "Click the row to preview the model. The folder button shows the .glb in Explorer." : "The folder button shows the .glb in Explorer.");
    }
    EndTip();
  }

  ImGui::SetCursorScreenPos(P);
  ImGui::Dummy(ImVec2(Width, RowH));
  ImGui::PopID();
}

static void SettingsLabel(const char* T)
{
  ImGui::Dummy(ImVec2(1.f, std::round(U(4.f))));
  DrawMono(ImGui::GetWindowDrawList(), ImGui::GetCursorScreenPos(), c.t3, T, 9.5f);
  ImGui::Dummy(ImVec2(1.f, std::round(U(16.f))));
}

static void ClearFinished()
{
  if (GPv.Job)
    ClosePreview();  // Its row goes away
  std::lock_guard<std::mutex> L(GQueue.Lock);
  GQueue.All.erase(std::remove_if(GQueue.All.begin(), GQueue.All.end(), [](const std::shared_ptr<FJob>& J) { return J->Done.load(); }),
                   GQueue.All.end());
}

// The settings column right of the box: Custom Models, output, textures; "clear" at its foot
static void DrawSettingsPanel(ImVec2 A, ImVec2 B, int Finished)
{
  ImGui::SetCursorScreenPos(A);
  ImGui::PushStyleColor(ImGuiCol_ChildBg, IM_COL32(0, 0, 0, 0));
  ImGui::BeginChild("##side", ImVec2(B.x - A.x, B.y - A.y), ImGuiChildFlags_None, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
  ImDrawList* Dl = ImGui::GetWindowDrawList();

  const float W = ImGui::GetContentRegionAvail().x;
  const float SegH = std::round(U(30.f));
  auto Segment = [&](const char* Id, const std::vector<std::string>& Opt, int* Mode) {
    const ImVec2 P = ImGui::GetCursorScreenPos();
    const bool Changed = Segmented(Id, Opt, Mode, W);
    ImGui::SetCursorScreenPos(P);
    ImGui::Dummy(ImVec2(W, SegH));
    return Changed;
  };
  auto Line = [&](ImU32 Col, const std::string& S, float RightPad) {
    ImGui::Dummy(ImVec2(1.f, std::round(U(3.f))));
    const ImVec2 P = ImGui::GetCursorScreenPos();
    TextClipped(Dl, g.body, 12.5f, ImVec2(P.x, P.y + U(5.f)), Col, S.c_str(), P.x + W - RightPad);
  };

  SettingsLabel("Custom Models");
  if (CheckBox("##copy", "Copy each .glb there", &GSettings.CopyToCustomModels))
    SaveSettings();
  if (ImGui::IsItemHovered() && BeginTip()) {
    TipLine(c.t2, "Also copy each .glb into the folder cmh's Custom Assets page lists");
    EndTip();
  }
  {
    // Its folder, dim; a click opens it
    const FConvertOptions O;
    const std::string Dir = util::Narrow(O.CustomModelsDir);
    ImGui::Dummy(ImVec2(1.f, std::round(U(4.f))));
    const ImVec2 P = ImGui::GetCursorScreenPos();
    const float H = std::round(U(20.f));
    const bool Open = ImGui::InvisibleButton("##cmdir", ImVec2(W, H));
    const bool Hov = ImGui::IsItemHovered();
    TextClipped(Dl, g.body, 11.5f, ImVec2(P.x, P.y + (H - TextSize(g.body, 11.5f, "C").y) * 0.5f), Hov ? c.accent : c.t3, Dir.c_str(), P.x + W);
    if (Hov) {
      ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
      if (BeginTip()) {
        TipLine(c.t2, util::DirExists(O.CustomModelsDir) ? "Open the folder" : "Not made yet: the first copy makes it");
        EndTip();
      }
    }
    if (Open && util::DirExists(O.CustomModelsDir))
      OpenFolder(O.CustomModelsDir);
    ImGui::Dummy(ImVec2(1.f, std::round(U(4.f))));
  }

  SettingsLabel("Output");
  int Mode = GSettings.UseOutputFolder ? 1 : 0;
  if (Segment("##out", { "Beside pak", "Folder" }, &Mode)) {
    GSettings.UseOutputFolder = Mode == 1;
    if (GSettings.UseOutputFolder && GSettings.OutputFolder.empty() && !PickFolder(GWnd, GSettings.OutputFolder))
      GSettings.UseOutputFolder = false;
    SaveSettings();
  }
  {
    const float BtnW = std::round(U(70.f));
    if (GSettings.UseOutputFolder) {
      Line(c.t2, util::Narrow(GSettings.OutputFolder), BtnW + U(8.f));
      const ImVec2 P = ImGui::GetCursorScreenPos();
      ImGui::SetCursorScreenPos(ImVec2(P.x + W - BtnW, P.y));
      if (Button("Browse##out", ImVec2(BtnW, 0.f), Btn::Ghost) && PickFolder(GWnd, GSettings.OutputFolder))
        SaveSettings();
      ImGui::SetCursorScreenPos(P);
    }
    else
      Line(c.t3, "<pak folder>\\<pak name>.glb", 0.f);
    ImGui::Dummy(ImVec2(W, std::round(U(28.f))));
  }

  SettingsLabel("Textures");
  static const int Sizes[] = { 1024, 2048, 4096, 0 };
  int Tex = 1;
  for (int i = 0; i < 4; ++i)
    if (GSettings.MaxTextureSize == Sizes[i])
      Tex = i;
  if (Segment("##tex", { "1024", "2048", "4096", "Full" }, &Tex)) {
    GSettings.MaxTextureSize = Sizes[Tex];
    SaveSettings();
  }
  if (ImGui::IsItemHovered() && BeginTip()) {
    TipLine(c.t2, "The largest mip not above this goes into the .glb, as PNG");
    EndTip();
  }

  // Clear finished rows, at the foot
  if (Finished > 0) {
    const float H = std::round(U(26.f));
    ImGui::SetCursorScreenPos(ImVec2(A.x, B.y - H));
    if (Button("Clear finished##clear", ImVec2(W, H), Btn::Ghost))
      ClearFinished();
  }
  (void)Dl;
  ImGui::EndChild();
  ImGui::PopStyleColor();
}

// The preview in place of the list: a thin top line (back, name, weapon), the view, a dim bottom line (counts)
static void DrawPreview(ImDrawList* Dl, ImVec2 P, ImVec2 Q)
{
  const float TopH = std::round(U(32.f)), BotH = std::round(U(22.f)), Pad = std::round(U(8.f));

  // Loading finished: upload once, then the CPU copy is not needed any more
  if (!GPv.Mesh && GPv.Error.empty() && GPv.Loading.valid() && GPv.Loading.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
    GPv.Mesh = GPv.Loading.get();
    if (!GPv.Mesh->Error.empty())
      GPv.Error = GPv.Mesh->Error;
    else if (!GPv.Gpu.Upload(GDevice, *GPv.Mesh, GPv.Error))
      GPv.Error = "preview: " + GPv.Error;
    else {
      if (!GPv.Weapon.Found())
        GPv.Weapon = MatchWeapon(GPv.Mesh->Name);
      GPv.Mesh->Vertices = {};
      GPv.Mesh->Indices = {};
      GPv.Mesh->Diffuse = {};
      GPv.Mesh->Normal = {};
      GPv.ShownAt = ImGui::GetTime();
    }
  }

  // Top line
  bool Back = ImGui::IsKeyPressed(ImGuiKey_Escape, false);
  {
    const float B = std::round(U(22.f));
    const ImVec2 B0 = Snap(ImVec2(P.x + Pad - U(3.f), P.y + (TopH - B) * 0.5f));
    ImGui::SetCursorScreenPos(B0);
    Back |= ImGui::InvisibleButton("##back", ImVec2(B, B));
    const bool Hover = ImGui::IsItemHovered();
    const float Tb = OutExpo(Anim(ImGui::GetItemID(), Hover, 0.25f));
    const ImU32 Ink = Mix(c.t2, c.accent, Tb);
    const float Cx = B0.x + B * 0.5f, Cy = B0.y + B * 0.5f, A = U(5.f), Th = (std::max)(1.f, U(1.5f));
    Dl->AddLine(ImVec2(Cx - A, Cy), ImVec2(Cx + A, Cy), Ink, Th);
    Dl->AddLine(ImVec2(Cx - A, Cy), ImVec2(Cx - A + U(4.f), Cy - U(4.f)), Ink, Th);
    Dl->AddLine(ImVec2(Cx - A, Cy), ImVec2(Cx - A + U(4.f), Cy + U(4.f)), Ink, Th);
    if (Hover && BeginTip()) {
      TipLine(c.t2, "Back to the list (Esc)");
      EndTip();
    }
    const char* ChipText = GPv.Weapon.Found() ? GPv.Weapon.Name.c_str() : (GPv.Mesh ? "Unknown" : "...");
    const int Kind = GPv.Weapon.Found() && GPv.Weapon.CmhSupported ? 0 : 1;
    const float ChipH = std::round(MonoSize("A", 9.5f).y + U(3.f) * 2.f);
    const ImVec2 Cs = Chip(Dl, ImVec2(Q.x - Pad, std::round(P.y + (TopH - ChipH) * 0.5f)), ChipText, Kind);
    const float Th2 = TextSize(g.body, 13.f, "C").y;
    TextClipped(Dl, g.body, 13.f, ImVec2(B0.x + B + U(4.f), std::round(P.y + (TopH - Th2) * 0.5f)), c.t1, GPv.Title.c_str(), Q.x - Pad - Cs.x - U(8.f));
  }

  // The view
  const ImVec2 V0(P.x + 1.f, P.y + TopH), V1(Q.x - 1.f, Q.y - BotH);
  const int W = (int)(V1.x - V0.x), H = (int)(V1.y - V0.y);
  if (W > 8 && H > 8) {
    ImGui::SetCursorScreenPos(V0);
    ImGui::InvisibleButton("##view", ImVec2((float)W, (float)H), ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight | ImGuiButtonFlags_MouseButtonMiddle);
    const bool Hovered = ImGui::IsItemHovered(), Active = ImGui::IsItemActive();
    ImGuiIO& Io = ImGui::GetIO();
    FOrbit& Cam = GPv.Cam;
    if (GPv.Gpu.Ready()) {
      if (Active && (Io.MouseDelta.x != 0.f || Io.MouseDelta.y != 0.f)) {
        if (ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
          Cam.Yaw -= Io.MouseDelta.x * 0.008f;
          Cam.Pitch = std::clamp(Cam.Pitch + Io.MouseDelta.y * 0.008f, -1.5f, 1.5f);
        }
        else
          GPv.Gpu.Pan(Cam, Io.MouseDelta.x, Io.MouseDelta.y, W, H);
        Cam.Touched = true;
      }
      if (Hovered && Io.MouseWheel != 0.f) {
        Cam.Zoom = std::clamp(Cam.Zoom * std::pow(0.88f, Io.MouseWheel), 0.05f, 20.f);
        Cam.Touched = true;
      }
      if (Hovered && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
        Cam = FOrbit();
        Cam.Touched = true;
      }
      if (Active)
        ImGui::SetMouseCursor(ImGui::IsMouseDown(ImGuiMouseButton_Left) ? ImGuiMouseCursor_Arrow : ImGuiMouseCursor_ResizeAll);
      // A slow sway from the side view until the first touch
      if (!Cam.Touched && !GStill && GPv.ShownAt >= 0.0)
        Cam.Yaw = 0.5f * (float)std::sin((ImGui::GetTime() - GPv.ShownAt) * 0.5);

      const float Bg[3] = { ((c.panel >> IM_COL32_R_SHIFT) & 0xFF) / 255.f, ((c.panel >> IM_COL32_G_SHIFT) & 0xFF) / 255.f,
                            ((c.panel >> IM_COL32_B_SHIFT) & 0xFF) / 255.f };
      if (ID3D11ShaderResourceView* Srv = GPv.Gpu.Render(GContext, W, H, Cam, Bg))
        Dl->AddImage((ImTextureID)(intptr_t)Srv, V0, ImVec2(V0.x + W, V0.y + H));
    }
    else {
      const bool Failed = !GPv.Error.empty();
      const std::string S = Failed ? GPv.Error : "Loading";
      if (Failed) {
        ImGui::SetCursorScreenPos(ImVec2(V0.x + Pad * 2.f, V0.y + H * 0.4f));
        ImGui::PushTextWrapPos(V1.x - Pad * 2.f - ImGui::GetWindowPos().x);
        ImGui::PushStyleColor(ImGuiCol_Text, c.red);
        ImGui::TextWrapped("%s", S.c_str());
        ImGui::PopStyleColor();
        ImGui::PopTextWrapPos();
      }
      else {
        const ImVec2 Ls = MonoSize(S.c_str(), 10.f);
        DrawMono(Dl, ImVec2(std::round((V0.x + V1.x - Ls.x) * 0.5f), std::round((V0.y + V1.y - Ls.y) * 0.5f)), c.t3, S.c_str(), 10.f);
      }
    }
    Dl->AddRectFilled(ImVec2(V0.x, V0.y), ImVec2(V1.x, V0.y + 1.f), c.line);
    Dl->AddRectFilled(ImVec2(V0.x, V1.y - 1.f), ImVec2(V1.x, V1.y), c.line);
  }

  // Bottom line: counts, and the controls when there is room
  {
    const float Fs = 9.5f;
    const float Y = std::round(Q.y - BotH + (BotH - MonoSize("A", Fs).y) * 0.5f);
    std::string Counts;
    if (GPv.Mesh && GPv.Error.empty())
      Counts = util::WithCommas(GPv.Mesh->VertexCount) + " vertices \xC2\xB7 " + util::WithCommas(GPv.Mesh->TriangleCount) + " triangles \xC2\xB7 " +
               std::to_string(GPv.Mesh->Images) + " textures";
    const float Cw = MonoSize(Counts.c_str(), Fs).x;
    DrawMonoClipped(Dl, ImVec2(P.x + Pad, Y), c.t3, Counts.c_str(), Q.x - Pad, Fs);
    const char* Hint = "drag turn \xC2\xB7 right-drag pan \xC2\xB7 wheel zoom";
    const float Hw = MonoSize(Hint, Fs).x;
    if (GPv.Gpu.Ready() && P.x + Pad + Cw + U(24.f) + Hw < Q.x - Pad)
      DrawMono(Dl, ImVec2(Q.x - Pad - Hw, Y), Fade(c.t3, 0.7f), Hint, Fs);
  }

  if (Back)
    ClosePreview();
}

static void DrawUI()
{
  const ImGuiViewport* Vp = ImGui::GetMainViewport();
  ImGui::SetNextWindowPos(Vp->Pos);
  ImGui::SetNextWindowSize(Vp->Size);
  ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.f, 0.f));
  ImGui::Begin("##main", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings |
                                    ImGuiWindowFlags_NoBringToFrontOnFocus | ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
  ImGui::PopStyleVar();
  ImDrawList* Dl = ImGui::GetWindowDrawList();

  std::vector<std::shared_ptr<FJob>> Jobs;
  {
    std::lock_guard<std::mutex> L(GQueue.Lock);
    Jobs = GQueue.All;
  }
  int Finished = 0;
  for (auto& J : Jobs)
    Finished += J->Done ? 1 : 0;

  // A conversion that just finished opens its preview (the newest wins when several finish)
  for (auto& J : Jobs) {
    if (!J->Done || J->AutoPreviewed)
      continue;
    J->AutoPreviewed = true;
    std::lock_guard<std::mutex> L(J->Lock);
    if (J->Failed || J->Results.empty())
      continue;
    const FConvertedMesh& R = J->Results[0];
    OpenPreview(R.GlbPath, util::Narrow(util::FileOf(J->PakPath)), R.Weapon.Found() ? R.Weapon : J->Weapon, J.get());
  }

  // The title bar (the window has none of its own): the name, minimise and close. The rest of it drags the window
  // (WM_NCHITTEST, from GCaptionH / GCaptionButtonsX)
  const float TopH = std::round(U(30.f));
  {
    const float Bw = std::round(U(42.f));
    const float Left = Vp->Pos.x + std::round(U(12.f)), Right = Vp->Pos.x + Vp->Size.x, Cy = Vp->Pos.y + TopH * 0.5f;
    const float Sq = std::round(U(6.f));
    const ImVec2 S0(Left, std::round(Cy - Sq * 0.5f));
    Dl->AddRectFilled(S0, ImVec2(S0.x + Sq, S0.y + Sq), c.accent);
    const ImVec2 Ts = MonoSize("Pak to GLB", 10.f);
    DrawMono(Dl, ImVec2(S0.x + Sq + std::round(U(8.f)), std::round(Cy - Ts.y * 0.5f)), c.t2, "Pak to GLB", 10.f);

    for (int i = 0; i < 2; ++i) {
      const bool Close = i == 1;
      const ImVec2 B0(Right - Bw * (2 - i), Vp->Pos.y), B1(B0.x + Bw, Vp->Pos.y + TopH);
      ImGui::SetCursorScreenPos(B0);
      const bool Clicked = ImGui::InvisibleButton(Close ? "##close" : "##minimise", ImVec2(Bw, TopH));
      const bool Hov = ImGui::IsItemHovered(), Held = ImGui::IsItemActive();
      const float Th = OutCubic(Anim(ImGui::GetItemID(), Hov, 0.15f));
      if (Th > 0.01f)
        Dl->AddRectFilled(B0, B1, Close ? Fade(IM_COL32(196, 43, 28, 255), Th * (Held ? 0.75f : 1.f)) : Fade(c.panel_on, Th));
      const ImU32 Ic = Close ? Mix(c.t2, IM_COL32_WHITE, Th) : Mix(c.t2, c.t1, Th);
      const float X = std::round((B0.x + B1.x) * 0.5f), Y = std::round(Cy), R = std::round(U(5.f));
      const float Lw = (std::max)(1.f, std::round(U(1.f)));
      if (Close) {  // Two strokes through the pixel centres, so they stay sharp
        Dl->AddLine(ImVec2(X - R + 0.5f, Y - R + 0.5f), ImVec2(X + R + 0.5f, Y + R + 0.5f), Ic, Lw * 1.2f);
        Dl->AddLine(ImVec2(X + R + 0.5f, Y - R + 0.5f), ImVec2(X - R + 0.5f, Y + R + 0.5f), Ic, Lw * 1.2f);
      }
      else
        Dl->AddRectFilled(ImVec2(X - R, Y), ImVec2(X + R + 1.f, Y + Lw), Ic);
      if (Clicked) {
        if (Close)
          PostMessageW(GWnd, WM_CLOSE, 0, 0);
        else
          ShowWindow(GWnd, SW_MINIMIZE);
      }
    }
    GCaptionH = TopH;
    GCaptionButtonsX = Right - Bw * 2.f - Vp->Pos.x;
  }

  // The box on the left, the settings column on the right
  const float M = std::round(U(12.f)), SideW = std::round(U(210.f));
  const ImVec2 P = Snap(ImVec2(Vp->Pos.x + M, Vp->Pos.y + TopH));
  const ImVec2 Q = Snap(ImVec2(Vp->Pos.x + Vp->Size.x - M * 2.f - SideW, Vp->Pos.y + Vp->Size.y - M));
  const ImVec2 S0 = Snap(ImVec2(Q.x + M, P.y)), S1 = Snap(ImVec2(Vp->Pos.x + Vp->Size.x - M, Q.y));
  const bool Toasting = !GToast.empty() && ImGui::GetTime() < GToastUntil;

  // The box
  const bool BoxHover = ImGui::IsWindowHovered(ImGuiHoveredFlags_ChildWindows) && ImGui::IsMouseHoveringRect(P, Q);
  const float T = OutExpo(Anim(ImGui::GetID("box"), BoxHover, 0.35f));
  Dl->AddRectFilled(P, Q, Mix(c.panel, c.panel_on, GPv.Open ? 0.f : (Jobs.empty() ? T : T * 0.3f)));
  DashedRect(Dl, P, Q, Mix(c.line2, c.accent, T * 0.8f));

  if (GPv.Open)
    DrawPreview(Dl, P, Q);
  else if (Jobs.empty()) {
    ImGui::SetCursorScreenPos(P);
    if (ImGui::InvisibleButton("##drop", ImVec2(Q.x - P.x, Q.y - P.y)))
      AddPaths(PickPaks(GWnd));
    const float Cx = (P.x + Q.x) * 0.5f, Cy = (P.y + Q.y) * 0.5f;
    DrawTrayIcon(Dl, Cx, Cy - U(22.f), U(6.f), Mix(c.t2, c.accent, T));
    const char* Title = "Drop .pak files here";
    const ImVec2 Ts = MonoSize(Title, 12.f);
    DrawMono(Dl, ImVec2(std::round(Cx - Ts.x * 0.5f), Cy + U(2.f)), c.t1, Title, 12.f);
    const std::string Sub = Toasting ? GToast : "or click to choose";
    TextClipped(Dl, g.body, 12.f, ImVec2(std::round(Cx - (std::min)(TextSize(g.body, 12.f, Sub.c_str()).x, Q.x - P.x - M * 2.f) * 0.5f), Cy + U(20.f)),
                Toasting ? c.amber : c.t3, Sub.c_str(), Q.x - M);
  }
  else {
    // Rows (newest first), then a strip that takes clicks for more files
    const float StripH = std::round(U(24.f));
    const ImVec2 In0(P.x + 1.f, P.y + 1.f), In1(Q.x - 1.f, Q.y - StripH);
    ImGui::SetCursorScreenPos(In0);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.f, 0.f));
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(0.f, 0.f));
    ImGui::PushStyleColor(ImGuiCol_ChildBg, IM_COL32(0, 0, 0, 0));
    ImGui::BeginChild("##rows", ImVec2(In1.x - In0.x, In1.y - In0.y), ImGuiChildFlags_None, ImGuiWindowFlags_None);
    const float RowW = ImGui::GetContentRegionAvail().x;
    for (int i = (int)Jobs.size() - 1; i >= 0; --i)
      DrawRow(*Jobs[(size_t)i], i, RowW, i == 0);
    ImGui::EndChild();
    ImGui::PopStyleColor();
    ImGui::PopStyleVar(2);

    const ImVec2 S0(P.x + 1.f, Q.y - StripH), S1(Q.x - 1.f, Q.y - 1.f);
    Dl->AddRectFilled(ImVec2(S0.x + M, S0.y), ImVec2(S1.x - M, S0.y + 1.f), c.line);
    ImGui::SetCursorScreenPos(S0);
    const bool Pick = ImGui::InvisibleButton("##more", ImVec2(S1.x - S0.x, S1.y - S0.y));
    const bool StripHover = ImGui::IsItemHovered();
    const std::string Hint = Toasting ? GToast : "+ drop more .pak files or click";
    if (Toasting)
      TextClipped(Dl, g.body, 11.5f, ImVec2(S0.x + M, S0.y + (StripH - TextSize(g.body, 11.5f, "C").y) * 0.5f), c.amber, Hint.c_str(), S1.x - M);
    else {
      const ImVec2 Hs = MonoSize(Hint.c_str(), 9.5f);
      DrawMono(Dl, ImVec2(std::round((S0.x + S1.x - Hs.x) * 0.5f), std::round(S0.y + (StripH - Hs.y) * 0.5f)), StripHover ? c.accent : c.t3,
               Hint.c_str(), 9.5f);
    }
    if (Pick)
      AddPaths(PickPaks(GWnd));
  }

  DrawSettingsPanel(S0, S1, Finished);
  ImGui::End();
}

// --- Command-line modes ---------------------------------------------------------------------------------------------------------
static int RunVerify(const std::vector<std::wstring>& Files)
{
  int Bad = 0;
  for (const std::wstring& F : Files) {
    std::vector<uint8_t> Data;
    std::string E;
    if (!util::ReadFile(F, Data, E)) {
      Print(util::Narrow(F) + ": " + E);
      ++Bad;
      continue;
    }
    const FGlbReport R = VerifyGlb(Data);
    Print(util::Narrow(F) + " (" + util::WithCommas(Data.size()) + " bytes, generator \"" + R.Generator + "\")");
    Print("  " + R.Summary());
    if (R.Ok) {
      // As cmh's loader places it: x, z, y swapped back, times 100
      char B[256];
      snprintf(B, sizeof(B), "  in Unreal space: %.1f x %.1f x %.1f cm, %zu of %zu material(s) textured", (R.Max[0] - R.Min[0]) * 100.f,
               (R.Max[2] - R.Min[2]) * 100.f, (R.Max[1] - R.Min[1]) * 100.f, R.TexturedMaterials, R.Materials);
      Print(B);
    }
    if (!R.Ok)
      ++Bad;
  }
  return Bad ? 1 : 0;
}

static int RunCli(const std::vector<std::wstring>& Paks, const FConvertOptions& Options)
{
  int Bad = 0;
  for (const std::wstring& P : Paks) {
    FJob Job;
    Job.PakPath = P;
    try {
      ConvertPak(Job, Options);
    }
    catch (const std::exception& Ex) {
      Job.Failed = true;
      Job.Error = Ex.what();
    }
    Print("== " + util::Narrow(P));
    Print("   weapon: " + (Job.Weapon.Found() ? Job.Weapon.Name + " (" + (Job.Weapon.Id.empty() ? "no cmh slot" : Job.Weapon.Id) + ")" : "unknown"));
    for (const FConvertedMesh& R : Job.Results) {
      Print("   mesh: " + R.MeshPath + " (" + R.Kind + ", " + std::to_string(R.Bones) + " bones, " + std::to_string(R.Materials) + " material slot(s))");
      Print("   glb: " + util::Narrow(R.GlbPath));
      Print("   " + R.Check.Summary());
      for (const std::string& T : R.Textures)
        Print("   texture: " + T);
      if (!R.CopyPath.empty())
        Print("   copied: " + util::Narrow(R.CopyPath));
      if (!R.CopyError.empty())
        Print("   copy failed: " + R.CopyError);
    }
    for (const std::string& N : Job.Notes)
      Print("   note: " + N);
    if (Job.Failed) {
      Print("   FAILED: " + Job.Error);
      ++Bad;
    }
    else
      Print("   ok in " + Seconds(Job.Seconds));
  }
  return Bad ? 1 : 0;
}

// --- Entry ---------------------------------------------------------------------------------------------------------------------
int WINAPI wWinMain(HINSTANCE Instance, HINSTANCE, PWSTR, int)
{
  int Argc = 0;
  wchar_t** Argv = CommandLineToArgvW(GetCommandLineW(), &Argc);
  std::vector<std::wstring> Paks, VerifyFiles;
  std::wstring ShotPath, PreviewGlb;
  bool Cli = false, Verify = false;
  GSettings.Load();
  int ClientW = GSettings.WindowW, ClientH = GSettings.WindowH;
  for (int i = 1; i < Argc; ++i) {
    const std::wstring A = Argv[i];
    auto Next = [&]() -> std::wstring { return i + 1 < Argc ? std::wstring(Argv[++i]) : std::wstring(); };
    if (A == L"--help" || A == L"-h" || A == L"/?") {
      MessageBoxW(nullptr,
                  L"pak_to_glb [options] [file.pak ...]\n\n"
                  L"Without --cli the window opens and converts the given paks.\n\n"
                  L"  --cli                 convert the paks without a window (exit code 1 if any failed)\n"
                  L"  --out <dir>           write the .glb files into <dir> (default: next to each pak)\n"
                  L"  --max-tex <n>         texture size limit: 1024, 2048, 4096 or 0 for full size\n"
                  L"  --no-copy             do not copy into the Custom Models folder\n"
                  L"  --log <file>          also write the output to <file>\n"
                  L"  --verify <glb ...>    parse .glb files back and check them\n"
                  L"  --preview <glb>       open the 3D preview of a .glb\n"
                  L"  --shot <png>          save a screenshot of the window and exit\n"
                  L"  --size <W>x<H>        window size\n"
                  L"  --version             show the version\n\n"
                  L"Options given here are not saved.",
                  L"Pak to GLB", MB_OK | MB_ICONINFORMATION);
      return 0;
    }
    else if (A == L"--version") {
      MessageBoxW(nullptr, L"Pak to GLB " PAK_TO_GLB_VERSION_WSTRING, L"Pak to GLB", MB_OK | MB_ICONINFORMATION);
      return 0;
    }
    else if (A == L"--shot")
      ShotPath = Next();
    else if (A == L"--preview")
      PreviewGlb = Next();
    else if (A == L"--cli")
      Cli = true;
    else if (A == L"--verify")
      Verify = true;
    else if (A == L"--log")
      GLogPath = Next();
    else if (A == L"--no-copy") {
      GSettings.CopyToCustomModels = false;
      GPersist = false;
    }
    else if (A == L"--out") {
      GSettings.UseOutputFolder = true;
      GSettings.OutputFolder = Next();
      GPersist = false;
    }
    else if (A == L"--max-tex") {
      GSettings.MaxTextureSize = _wtoi(Next().c_str());
      GPersist = false;
    }
    else if (A == L"--size") {
      const std::wstring S = Next();
      swscanf_s(S.c_str(), L"%dx%d", &ClientW, &ClientH);
    }
    else if (Verify)
      VerifyFiles.push_back(A);
    else
      Paks.push_back(A);
  }
  LocalFree(Argv);

  if (Verify)
    return RunVerify(VerifyFiles);
  if (Cli)
    return RunCli(Paks, OptionsNow());

  CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
  ImGui_ImplWin32_EnableDpiAwareness();

  HICON Icon = LoadIconW(Instance, MAKEINTRESOURCEW(1));  // pak_to_glb.rc
  WNDCLASSEXW Wc = { sizeof(Wc), CS_CLASSDC, WndProc, 0L, 0L, Instance, Icon ? Icon : LoadIcon(nullptr, IDI_APPLICATION),
                     LoadCursor(nullptr, IDC_ARROW), nullptr, nullptr, L"PakToGlb", Icon };
  RegisterClassExW(&Wc);
  // Sized by the client area at the monitor's DPI
  const POINT Origin = { 100, 80 };
  const float Dpi = ImGui_ImplWin32_GetDpiScaleForMonitor(MonitorFromPoint(Origin, MONITOR_DEFAULTTONEAREST));
  GDpi = ShotPath.empty() ? Dpi : 1.f;
  RECT Rc = { 0, 0, (LONG)(ClientW * (ShotPath.empty() ? Dpi : 1.f)), (LONG)(ClientH * (ShotPath.empty() ? Dpi : 1.f)) };
  // No system title bar (WM_NCCALCSIZE): the window is its client area. Thick frame kept for resizing, Snap and the shadow;
  // minimise box and system menu for the taskbar
  GWnd = CreateWindowExW(0, Wc.lpszClassName, L"Pak to GLB", WS_POPUP | WS_THICKFRAME | WS_MINIMIZEBOX | WS_SYSMENU, Origin.x, Origin.y,
                         Rc.right - Rc.left, Rc.bottom - Rc.top, nullptr, nullptr, Wc.hInstance, nullptr);
  const MARGINS Shadow = { 0, 0, 1, 0 };  // DWM keeps the drop shadow of a frameless window with a 1 px frame in the client
  DwmExtendFrameIntoClientArea(GWnd, &Shadow);
  const int Round = 2;  // DWMWCP_ROUND: Windows 11's rounded corners
  DwmSetWindowAttribute(GWnd, 33 /* DWMWA_WINDOW_CORNER_PREFERENCE */, &Round, sizeof(Round));
  SetWindowPos(GWnd, nullptr, 0, 0, 0, 0, SWP_FRAMECHANGED | SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER);
  if (!CreateDevice(GWnd)) {
    ReleaseDevice();
    UnregisterClassW(Wc.lpszClassName, Wc.hInstance);
    MessageBoxW(nullptr, L"Direct3D 11 could not start.", L"Pak to GLB", MB_ICONERROR);
    return 1;
  }
  const BOOL Dark = TRUE;
  DwmSetWindowAttribute(GWnd, 20 /* DWMWA_USE_IMMERSIVE_DARK_MODE */, &Dark, sizeof(Dark));
  DragAcceptFiles(GWnd, TRUE);
  ShowWindow(GWnd, SW_SHOWDEFAULT);
  UpdateWindow(GWnd);

  IMGUI_CHECKVERSION();
  ImGui::CreateContext();
  ImGuiIO& Io = ImGui::GetIO();
  Io.IniFilename = nullptr;
  ui::g.scale = ShotPath.empty() ? ImGui_ImplWin32_GetDpiScaleForHwnd(GWnd) : 1.f;
  ui::LoadFonts();
  ui::ApplyStyle();
  ImGui_ImplWin32_Init(GWnd);
  ImGui_ImplDX11_Init(GDevice, GContext);

  GQueue.Start();
  AddPaths(Paks);
  GStill = !ShotPath.empty();
  if (!PreviewGlb.empty())
    OpenPreview(PreviewGlb, util::Narrow(util::FileOf(PreviewGlb)), FWeaponMatch(), nullptr);

  int FramesAfterDone = -1;
  const auto ShotStarted = std::chrono::steady_clock::now();
  bool Running = true;
  while (Running) {
    MSG Msg;
    while (PeekMessageW(&Msg, nullptr, 0U, 0U, PM_REMOVE)) {
      TranslateMessage(&Msg);
      DispatchMessageW(&Msg);
      if (Msg.message == WM_QUIT)
        Running = false;
    }
    if (!Running)
      break;
    if (GResizeW != 0 && GResizeH != 0) {
      ReleaseTarget();
      GSwapChain->ResizeBuffers(0, GResizeW, GResizeH, DXGI_FORMAT_UNKNOWN, 0);
      GResizeW = GResizeH = 0;
      CreateTarget();
    }
    const bool Busy = GQueue.Busy() || PreviewLoading();
    // Idle: no need to redraw at full rate
    if (!Busy && ShotPath.empty() && !IsWindowVisible(GWnd)) {
      Sleep(50);
      continue;
    }

    ImGui_ImplDX11_NewFrame();
    ImGui_ImplWin32_NewFrame();
    ImGui::NewFrame();
    DrawUI();
    ImGui::Render();
    const float Clear[4] = { 14 / 255.f, 15 / 255.f, 15 / 255.f, 1.f };
    GContext->OMSetRenderTargets(1, &GTarget, nullptr);
    GContext->ClearRenderTargetView(GTarget, Clear);
    ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());

    if (!ShotPath.empty()) {
      const double Waited = std::chrono::duration<double>(std::chrono::steady_clock::now() - ShotStarted).count();
      if (!Busy && FramesAfterDone < 0)
        FramesAfterDone = 0;
      if (FramesAfterDone >= 0)
        ++FramesAfterDone;
      if (FramesAfterDone > 45 || Waited > 300.0) {  // Animations settled
        SaveBackBuffer(ShotPath);
        PostMessageW(GWnd, WM_CLOSE, 0, 0);
        ShotPath.clear();
      }
    }
    GSwapChain->Present(1, 0);
  }

  GQueue.Stop();
  ClosePreview();
  if (GPv.Loading.valid())
    GPv.Loading.wait();
  ImGui_ImplDX11_Shutdown();
  ImGui_ImplWin32_Shutdown();
  ImGui::DestroyContext();
  ReleaseDevice();
  DestroyWindow(GWnd);
  UnregisterClassW(Wc.lpszClassName, Wc.hInstance);
  CoUninitialize();
  return 0;
}
