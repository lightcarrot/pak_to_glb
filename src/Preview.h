#pragma once
// A 3D preview of a converted .glb: the file is read back (as cmh would get it), uploaded to the GPU once, and drawn
// into an offscreen texture (4x MSAA, depth) that the UI shows with ImGui::Image. Textured with the diffuse map, lit
// by a key light, a fill and ambient, with the normal map; a faint ground grid and a soft shadow under the model.
#include <d3d11.h>

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

struct FPreviewMesh
{
  std::string Name;                  // The glb's mesh name (the overridden asset's name)
  std::vector<float> Vertices;       // 12 floats each: position 3, normal 3, tangent 4, uv 2 (glTF metres, Y up)
  std::vector<uint32_t> Indices;
  float Min[3] = {}, Max[3] = {};
  int DiffuseW = 0, DiffuseH = 0, NormalW = 0, NormalH = 0;
  std::vector<uint8_t> Diffuse, Normal;  // RGBA8, empty when the material has none
  size_t VertexCount = 0, TriangleCount = 0;
  int Images = 0;
  std::string Error;                 // Set when the file could not be read
};

// Reads a .glb from disk; safe to call from any thread
std::shared_ptr<FPreviewMesh> LoadPreviewMesh(const std::wstring& GlbPath);

// The view: orbit around the model's centre (plus Pan), at the framing distance times Zoom
struct FOrbit
{
  float Yaw = 0.f, Pitch = 0.1f, Zoom = 1.f;
  float Pan[3] = {};
  bool Touched = false;  // The user moved it: no more automatic turning
};

class FPreview
{
public:
  ~FPreview() { Release(); }
  bool Upload(ID3D11Device* Device, const FPreviewMesh& Mesh, std::string& Error);
  void Release();
  bool Ready() const { return VertexBuffer != nullptr; }

  // Draws at W x H pixels; returns the texture to show (valid until the next call or Release). Background: sRGB 0..1
  ID3D11ShaderResourceView* Render(ID3D11DeviceContext* Context, int W, int H, const FOrbit& Cam, const float Background[3]);

  // Mouse drags in pixels, for a view H pixels tall
  void Pan(FOrbit& Cam, float Dx, float Dy, int ViewW, int ViewH) const;

private:
  bool CreatePipeline(std::string& Error);
  bool CreateTargets(int W, int H);
  void ReleaseTargets();
  float FrameDistance(float Aspect) const;

  ID3D11Device* Device = nullptr;
  ID3D11Buffer* VertexBuffer = nullptr, * IndexBuffer = nullptr, * GroundBuffer = nullptr, * Constants = nullptr;
  ID3D11VertexShader* Vs = nullptr;
  ID3D11PixelShader* PsMesh = nullptr, * PsGround = nullptr;
  ID3D11InputLayout* Layout = nullptr;
  ID3D11ShaderResourceView* DiffuseSrv = nullptr, * NormalSrv = nullptr;
  ID3D11SamplerState* Sampler = nullptr;
  ID3D11RasterizerState* Raster = nullptr;
  ID3D11DepthStencilState* DepthOn = nullptr, * DepthRead = nullptr;
  ID3D11BlendState* BlendOff = nullptr, * BlendAlpha = nullptr;
  ID3D11Texture2D* ColorMs = nullptr, * DepthMs = nullptr, * Resolved = nullptr;
  ID3D11RenderTargetView* ColorRtv = nullptr;
  ID3D11DepthStencilView* DepthDsv = nullptr;
  ID3D11ShaderResourceView* ResolvedSrv = nullptr;
  int TargetW = 0, TargetH = 0;
  UINT Samples = 1;
  UINT IndexCount = 0;
  float Min[3] = {}, Max[3] = {};
  float Cell = 0.1f;
};
