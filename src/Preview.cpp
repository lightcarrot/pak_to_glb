#include "Preview.h"

#include "Util.h"
#include "nlohmann/json.hpp"
#include "stb/stb_image.h"

#include <d3dcompiler.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <map>

#pragma comment(lib, "d3dcompiler.lib")

using json = nlohmann::json;

// --- Reading the glb -----------------------------------------------------------------------------------------------------
namespace
{
  struct FGlbFile
  {
    json J;
    const uint8_t* Bin = nullptr;
    size_t BinSize = 0;
  };

  // Accessor as floats (Comps per element); false when it is missing or out of range
  bool ReadFloats(const FGlbFile& F, int Index, int Comps, std::vector<float>& Out, size_t& Count)
  {
    if (Index < 0 || !F.J.contains("accessors") || Index >= (int)F.J["accessors"].size())
      return false;
    const json& A = F.J["accessors"][Index];
    if (A.value("componentType", 0) != 5126)
      return false;
    const json& V = F.J["bufferViews"][A.value("bufferView", 0)];
    const size_t Off = V.value("byteOffset", (size_t)0) + A.value("byteOffset", (size_t)0);
    Count = A.value("count", (size_t)0);
    const size_t Stride = V.value("byteStride", (size_t)0) ? V.value("byteStride", (size_t)0) : Comps * 4;
    if (Count == 0 || Off + (Count - 1) * Stride + Comps * 4 > F.BinSize)
      return false;
    Out.resize(Count * Comps);
    for (size_t i = 0; i < Count; ++i)
      memcpy(&Out[i * Comps], F.Bin + Off + i * Stride, Comps * 4);
    return true;
  }

  bool ReadIndices(const FGlbFile& F, int Index, std::vector<uint32_t>& Out)
  {
    if (Index < 0 || Index >= (int)F.J["accessors"].size())
      return false;
    const json& A = F.J["accessors"][Index];
    const int Type = A.value("componentType", 0);
    const size_t Size = Type == 5125 ? 4 : Type == 5123 ? 2 : Type == 5121 ? 1 : 0;
    if (!Size)
      return false;
    const json& V = F.J["bufferViews"][A.value("bufferView", 0)];
    const size_t Off = V.value("byteOffset", (size_t)0) + A.value("byteOffset", (size_t)0);
    const size_t Count = A.value("count", (size_t)0);
    if (Off + Count * Size > F.BinSize)
      return false;
    Out.resize(Count);
    for (size_t i = 0; i < Count; ++i) {
      const uint8_t* P = F.Bin + Off + i * Size;
      Out[i] = Size == 4 ? *(const uint32_t*)P : Size == 2 ? *(const uint16_t*)P : *P;
    }
    return true;
  }

  // A material texture slot ("baseColorTexture" in pbrMetallicRoughness, or "normalTexture") decoded to RGBA8
  bool ReadImage(const FGlbFile& F, const json& TexRef, std::vector<uint8_t>& Rgba, int& W, int& H)
  {
    if (!TexRef.is_object() || !TexRef.contains("index"))
      return false;
    const int T = TexRef["index"].get<int>();
    if (!F.J.contains("textures") || T < 0 || T >= (int)F.J["textures"].size())
      return false;
    const int S = F.J["textures"][T].value("source", -1);
    if (S < 0 || S >= (int)F.J["images"].size())
      return false;
    const json& Img = F.J["images"][S];
    if (!Img.contains("bufferView"))
      return false;
    const json& V = F.J["bufferViews"][Img["bufferView"].get<int>()];
    const size_t Off = V.value("byteOffset", (size_t)0), Len = V.value("byteLength", (size_t)0);
    if (Off + Len > F.BinSize)
      return false;
    int C = 0;
    stbi_uc* Px = stbi_load_from_memory(F.Bin + Off, (int)Len, &W, &H, &C, 4);
    if (!Px)
      return false;
    Rgba.assign(Px, Px + (size_t)W * H * 4);
    stbi_image_free(Px);
    return true;
  }
}

std::shared_ptr<FPreviewMesh> LoadPreviewMesh(const std::wstring& GlbPath)
{
  auto M = std::make_shared<FPreviewMesh>();
  std::vector<uint8_t> Data;
  std::string E;
  if (!util::ReadFile(GlbPath, Data, E)) {
    M->Error = E;
    return M;
  }
  auto U32 = [&](size_t O) { uint32_t V; memcpy(&V, &Data[O], 4); return V; };
  if (Data.size() < 28 || U32(0) != 0x46546C67 || U32(16) != 0x4E4F534A) {
    M->Error = "not a .glb file";
    return M;
  }
  const size_t JsLen = U32(12);
  if (20 + JsLen + 8 > Data.size()) {
    M->Error = "truncated .glb";
    return M;
  }
  FGlbFile F;
  F.J = json::parse(Data.begin() + 20, Data.begin() + 20 + JsLen, nullptr, false);
  const size_t BinAt = 20 + JsLen;
  if (F.J.is_discarded() || U32(BinAt + 4) != 0x004E4942 || BinAt + 8 + U32(BinAt) > Data.size()) {
    M->Error = "the .glb's JSON or binary chunk is broken";
    return M;
  }
  F.Bin = &Data[BinAt + 8];
  F.BinSize = U32(BinAt);
  if (!F.J.contains("meshes") || F.J["meshes"].empty()) {
    M->Error = "the .glb holds no mesh";
    return M;
  }
  const json& Mesh = F.J["meshes"][0];
  M->Name = Mesh.value("name", "");

  // Primitives share vertex accessors (as this app writes them) or bring their own
  std::map<int, uint32_t> Base;
  int Material = -1;
  for (const json& Prim : Mesh["primitives"]) {
    const json& At = Prim["attributes"];
    const int PosA = At.value("POSITION", -1);
    if (Material < 0)
      Material = Prim.value("material", -1);
    if (!Base.count(PosA)) {
      std::vector<float> Pos, Nrm, Tan, Uv;
      size_t N = 0, N2 = 0;
      if (!ReadFloats(F, PosA, 3, Pos, N)) {
        M->Error = "the .glb's positions cannot be read";
        return M;
      }
      const bool HasN = ReadFloats(F, At.value("NORMAL", -1), 3, Nrm, N2) && N2 == N;
      const bool HasT = ReadFloats(F, At.value("TANGENT", -1), 4, Tan, N2) && N2 == N;
      const bool HasUv = ReadFloats(F, At.value("TEXCOORD_0", -1), 2, Uv, N2) && N2 == N;
      Base[PosA] = (uint32_t)(M->Vertices.size() / 12);
      for (size_t i = 0; i < N; ++i) {
        float V[12] = { Pos[i * 3], Pos[i * 3 + 1], Pos[i * 3 + 2], 0.f, 1.f, 0.f, 0.f, 0.f, 0.f, 1.f, 0.f, 0.f };
        if (HasN)
          memcpy(V + 3, &Nrm[i * 3], 12);
        if (HasT)
          memcpy(V + 6, &Tan[i * 4], 16);
        if (HasUv)
          memcpy(V + 10, &Uv[i * 2], 8);
        M->Vertices.insert(M->Vertices.end(), V, V + 12);
      }
    }
    std::vector<uint32_t> Idx;
    if (!ReadIndices(F, Prim.value("indices", -1), Idx)) {
      M->Error = "the .glb's indices cannot be read";
      return M;
    }
    const uint32_t B = Base[PosA];
    for (uint32_t I : Idx)
      M->Indices.push_back(I + B);
  }
  M->VertexCount = M->Vertices.size() / 12;
  M->TriangleCount = M->Indices.size() / 3;
  for (uint32_t I : M->Indices)
    if (I >= M->VertexCount) {
      M->Error = "the .glb has indices out of range";
      return M;
    }
  if (M->VertexCount == 0 || M->TriangleCount == 0) {
    M->Error = "the .glb's mesh is empty";
    return M;
  }
  for (int k = 0; k < 3; ++k) {
    M->Min[k] = 1e30f;
    M->Max[k] = -1e30f;
  }
  for (size_t i = 0; i < M->VertexCount; ++i)
    for (int k = 0; k < 3; ++k) {
      M->Min[k] = (std::min)(M->Min[k], M->Vertices[i * 12 + k]);
      M->Max[k] = (std::max)(M->Max[k], M->Vertices[i * 12 + k]);
    }
  M->Images = F.J.contains("images") ? (int)F.J["images"].size() : 0;

  if (Material >= 0 && F.J.contains("materials") && Material < (int)F.J["materials"].size()) {
    const json& Mat = F.J["materials"][Material];
    if (Mat.contains("pbrMetallicRoughness") && Mat["pbrMetallicRoughness"].contains("baseColorTexture"))
      ReadImage(F, Mat["pbrMetallicRoughness"]["baseColorTexture"], M->Diffuse, M->DiffuseW, M->DiffuseH);
    if (Mat.contains("normalTexture"))
      ReadImage(F, Mat["normalTexture"], M->Normal, M->NormalW, M->NormalH);
  }
  return M;
}

// --- Rendering ---------------------------------------------------------------------------------------------------------
namespace
{
  template <class T> void SafeRelease(T*& P)
  {
    if (P) {
      P->Release();
      P = nullptr;
    }
  }

  const float Fov = 30.f * 3.14159265f / 180.f;  // Vertical

  struct FConstants
  {
    float ViewProj[16];
    float CamPos[4];
    float LightDir[4];
    float Params[4];   // x: has diffuse, y: has normal map, z: normal strength, w: grid cell (m)
    float Ground[4];   // xyz: centre on the ground, w: fade radius
    float Shadow[4];   // xy: half extents of the shadow (x, z), z: strength
    float GridCol[4];  // Linear
  };

  const char* Shader = R"(
cbuffer C : register(b0) { row_major float4x4 ViewProj; float4 CamPos; float4 LightDir; float4 Params; float4 Ground; float4 Shadow; float4 GridCol; };
Texture2D Diff : register(t0);
Texture2D Nrm : register(t1);
SamplerState Smp : register(s0);
struct VSIn { float3 P : POSITION; float3 N : NORMAL; float4 T : TANGENT; float2 UV : TEXCOORD0; };
struct PSIn { float4 Pos : SV_Position; float3 W : TEXCOORD0; float3 N : TEXCOORD1; float4 T : TEXCOORD2; float2 UV : TEXCOORD3; };
PSIn VS(VSIn i) { PSIn o; o.Pos = mul(float4(i.P, 1), ViewProj); o.W = i.P; o.N = i.N; o.T = i.T; o.UV = i.UV; return o; }
float4 PSMesh(PSIn i) : SV_Target
{
  float3 N = normalize(i.N);
  if (Params.y > 0.5) {
    float3 T = i.T.xyz - N * dot(N, i.T.xyz);
    if (dot(T, T) > 1e-8) {
      T = normalize(T);
      float3 B = cross(N, T) * (i.T.w < 0 ? -1 : 1);
      float3 n = Nrm.Sample(Smp, i.UV).xyz * 2 - 1;
      n.xy *= Params.z;
      N = normalize(T * n.x + B * n.y + N * max(n.z, 0.05));
    }
  }
  float3 V = normalize(CamPos.xyz - i.W);
  float3 base = Params.x > 0.5 ? Diff.Sample(Smp, i.UV).rgb : float3(0.45, 0.45, 0.45);
  float3 L = normalize(LightDir.xyz);
  float key = saturate(dot(N, L));
  float fill = saturate(dot(N, normalize(float3(-L.x, 0.25, -L.z))));
  float3 amb = lerp(float3(0.05, 0.05, 0.055), float3(0.20, 0.20, 0.21), N.y * 0.5 + 0.5);
  float3 H = normalize(L + V);
  float spec = pow(saturate(dot(N, H)), 40) * 0.15 * key;
  float rim = pow(1 - saturate(dot(N, V)), 4) * 0.10;
  float3 col = base * (amb + key * float3(1.0, 0.96, 0.9) * 1.35 + fill * float3(0.55, 0.6, 0.7) * 0.3) + spec + rim * float3(1.0, 0.48, 0.1);
  return float4(col, 1);
}
float4 PSGround(PSIn i) : SV_Target
{
  float2 p = i.W.xz / Params.w;
  float2 g = abs(frac(p - 0.5) - 0.5) / fwidth(p);
  float ln = 1 - saturate(min(g.x, g.y));
  float r = length(i.W.xz - Ground.xz) / Ground.w;
  float fade = saturate(1 - r);
  fade *= fade;
  float a = ln * 0.3 * fade;
  float2 s = (i.W.xz - Ground.xz) / Shadow.xy;
  float sh = exp(-dot(s, s) * 1.6) * Shadow.z;
  float alpha = saturate(a + sh);
  return float4(GridCol.rgb * (a / max(alpha, 1e-4)), alpha);
}
)";

  bool Compile(const char* Entry, const char* Target, ID3DBlob** Out, std::string& Error)
  {
    ID3DBlob* Err = nullptr;
    const HRESULT R = D3DCompile(Shader, strlen(Shader), "preview", nullptr, nullptr, Entry, Target, D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, Out, &Err);
    if (FAILED(R)) {
      Error = std::string("shader ") + Entry + ": " + (Err ? (const char*)Err->GetBufferPointer() : "compile failed");
      SafeRelease(Err);
      return false;
    }
    SafeRelease(Err);
    return true;
  }

  ID3D11ShaderResourceView* MakeTexture(ID3D11Device* Dev, ID3D11DeviceContext* Ctx, const std::vector<uint8_t>& Rgba, int W, int H, bool Srgb)
  {
    D3D11_TEXTURE2D_DESC D{};
    D.Width = (UINT)W;
    D.Height = (UINT)H;
    D.MipLevels = 0;
    D.ArraySize = 1;
    D.Format = Srgb ? DXGI_FORMAT_R8G8B8A8_UNORM_SRGB : DXGI_FORMAT_R8G8B8A8_UNORM;
    D.SampleDesc.Count = 1;
    D.Usage = D3D11_USAGE_DEFAULT;
    D.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET;
    D.MiscFlags = D3D11_RESOURCE_MISC_GENERATE_MIPS;
    ID3D11Texture2D* Tex = nullptr;
    if (FAILED(Dev->CreateTexture2D(&D, nullptr, &Tex)))
      return nullptr;
    ID3D11ShaderResourceView* Srv = nullptr;
    Dev->CreateShaderResourceView(Tex, nullptr, &Srv);
    if (Srv) {
      Ctx->UpdateSubresource(Tex, 0, nullptr, Rgba.data(), (UINT)W * 4, 0);
      Ctx->GenerateMips(Srv);
    }
    Tex->Release();
    return Srv;
  }

  float SrgbToLinear(float C) { return C <= 0.04045f ? C / 12.92f : std::pow((C + 0.055f) / 1.055f, 2.4f); }

  void Cross(const float A[3], const float B[3], float O[3])
  {
    O[0] = A[1] * B[2] - A[2] * B[1];
    O[1] = A[2] * B[0] - A[0] * B[2];
    O[2] = A[0] * B[1] - A[1] * B[0];
  }
  void Normalize(float V[3])
  {
    const float L = std::sqrt(V[0] * V[0] + V[1] * V[1] + V[2] * V[2]);
    if (L > 0.f)
      for (int k = 0; k < 3; ++k)
        V[k] /= L;
  }
  float Dot(const float A[3], const float B[3]) { return A[0] * B[0] + A[1] * B[1] + A[2] * B[2]; }

  // Camera basis for an orbit: Z from the target to the eye, X to the right, Y up
  void Basis(const FOrbit& Cam, float X[3], float Y[3], float Z[3])
  {
    Z[0] = std::cos(Cam.Pitch) * std::sin(Cam.Yaw);
    Z[1] = std::sin(Cam.Pitch);
    Z[2] = std::cos(Cam.Pitch) * std::cos(Cam.Yaw);
    const float Up[3] = { 0.f, 1.f, 0.f };
    Cross(Up, Z, X);
    Normalize(X);
    Cross(Z, X, Y);
  }
}

bool FPreview::Upload(ID3D11Device* Dev, const FPreviewMesh& Mesh, std::string& Error)
{
  Release();
  Device = Dev;
  Device->AddRef();
  if (!CreatePipeline(Error)) {
    Release();
    return false;
  }
  D3D11_BUFFER_DESC B{};
  B.Usage = D3D11_USAGE_IMMUTABLE;
  B.BindFlags = D3D11_BIND_VERTEX_BUFFER;
  B.ByteWidth = (UINT)(Mesh.Vertices.size() * 4);
  D3D11_SUBRESOURCE_DATA S{ Mesh.Vertices.data() };
  Device->CreateBuffer(&B, &S, &VertexBuffer);
  B.BindFlags = D3D11_BIND_INDEX_BUFFER;
  B.ByteWidth = (UINT)(Mesh.Indices.size() * 4);
  S.pSysMem = Mesh.Indices.data();
  Device->CreateBuffer(&B, &S, &IndexBuffer);
  IndexCount = (UINT)Mesh.Indices.size();
  memcpy(Min, Mesh.Min, sizeof(Min));
  memcpy(Max, Mesh.Max, sizeof(Max));

  // The ground: a square under the model, big enough for the grid to fade out on
  const float Cx = (Min[0] + Max[0]) * 0.5f, Cz = (Min[2] + Max[2]) * 0.5f, Gy = Min[1] - 0.001f;
  const float Ext = (std::max)({ Max[0] - Min[0], Max[1] - Min[1], Max[2] - Min[2], 0.01f });
  const float R = Ext * 2.5f;
  const float G[4][12] = {
    { Cx - R, Gy, Cz - R, 0, 1, 0, 1, 0, 0, 1, 0, 0 }, { Cx + R, Gy, Cz - R, 0, 1, 0, 1, 0, 0, 1, 1, 0 },
    { Cx - R, Gy, Cz + R, 0, 1, 0, 1, 0, 0, 1, 0, 1 }, { Cx + R, Gy, Cz + R, 0, 1, 0, 1, 0, 0, 1, 1, 1 },
  };
  B.BindFlags = D3D11_BIND_VERTEX_BUFFER;
  B.ByteWidth = sizeof(G);
  S.pSysMem = G;
  Device->CreateBuffer(&B, &S, &GroundBuffer);
  Cell = std::pow(10.f, std::round(std::log10(Ext / 8.f)));

  ID3D11DeviceContext* Ctx = nullptr;
  Device->GetImmediateContext(&Ctx);
  if (!Mesh.Diffuse.empty())
    DiffuseSrv = MakeTexture(Device, Ctx, Mesh.Diffuse, Mesh.DiffuseW, Mesh.DiffuseH, true);
  if (!Mesh.Normal.empty())
    NormalSrv = MakeTexture(Device, Ctx, Mesh.Normal, Mesh.NormalW, Mesh.NormalH, false);
  SafeRelease(Ctx);
  if (!VertexBuffer || !IndexBuffer || !GroundBuffer) {
    Error = "could not create the GPU buffers";
    Release();
    return false;
  }
  return true;
}

bool FPreview::CreatePipeline(std::string& Error)
{
  ID3DBlob* VsBlob = nullptr, * PsBlob = nullptr, * GrBlob = nullptr;
  bool Ok = Compile("VS", "vs_4_0", &VsBlob, Error) && Compile("PSMesh", "ps_4_0", &PsBlob, Error) && Compile("PSGround", "ps_4_0", &GrBlob, Error);
  if (Ok) {
    Device->CreateVertexShader(VsBlob->GetBufferPointer(), VsBlob->GetBufferSize(), nullptr, &Vs);
    Device->CreatePixelShader(PsBlob->GetBufferPointer(), PsBlob->GetBufferSize(), nullptr, &PsMesh);
    Device->CreatePixelShader(GrBlob->GetBufferPointer(), GrBlob->GetBufferSize(), nullptr, &PsGround);
    const D3D11_INPUT_ELEMENT_DESC In[] = {
      { "POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0 },
      { "NORMAL", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 12, D3D11_INPUT_PER_VERTEX_DATA, 0 },
      { "TANGENT", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 24, D3D11_INPUT_PER_VERTEX_DATA, 0 },
      { "TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT, 0, 40, D3D11_INPUT_PER_VERTEX_DATA, 0 },
    };
    Device->CreateInputLayout(In, 4, VsBlob->GetBufferPointer(), VsBlob->GetBufferSize(), &Layout);
  }
  SafeRelease(VsBlob);
  SafeRelease(PsBlob);
  SafeRelease(GrBlob);
  if (!Ok)
    return false;

  D3D11_BUFFER_DESC Cb{};
  Cb.ByteWidth = sizeof(FConstants);
  Cb.Usage = D3D11_USAGE_DYNAMIC;
  Cb.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
  Cb.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
  Device->CreateBuffer(&Cb, nullptr, &Constants);

  D3D11_SAMPLER_DESC Sd{};
  Sd.Filter = D3D11_FILTER_ANISOTROPIC;
  Sd.MaxAnisotropy = 8;
  Sd.AddressU = Sd.AddressV = Sd.AddressW = D3D11_TEXTURE_ADDRESS_WRAP;
  Sd.MaxLOD = D3D11_FLOAT32_MAX;
  Device->CreateSamplerState(&Sd, &Sampler);

  D3D11_RASTERIZER_DESC Rd{};
  Rd.FillMode = D3D11_FILL_SOLID;
  Rd.CullMode = D3D11_CULL_NONE;  // Weapon meshes have open, single-sided parts
  Rd.DepthClipEnable = TRUE;
  Rd.MultisampleEnable = TRUE;
  Device->CreateRasterizerState(&Rd, &Raster);

  D3D11_DEPTH_STENCIL_DESC Dd{};
  Dd.DepthEnable = TRUE;
  Dd.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ALL;
  Dd.DepthFunc = D3D11_COMPARISON_LESS;
  Device->CreateDepthStencilState(&Dd, &DepthOn);
  Dd.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ZERO;
  Device->CreateDepthStencilState(&Dd, &DepthRead);

  D3D11_BLEND_DESC Bd{};
  Bd.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
  Device->CreateBlendState(&Bd, &BlendOff);
  Bd.RenderTarget[0].BlendEnable = TRUE;
  Bd.RenderTarget[0].SrcBlend = D3D11_BLEND_SRC_ALPHA;
  Bd.RenderTarget[0].DestBlend = D3D11_BLEND_INV_SRC_ALPHA;
  Bd.RenderTarget[0].BlendOp = D3D11_BLEND_OP_ADD;
  Bd.RenderTarget[0].SrcBlendAlpha = D3D11_BLEND_ONE;
  Bd.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_INV_SRC_ALPHA;
  Bd.RenderTarget[0].BlendOpAlpha = D3D11_BLEND_OP_ADD;
  Device->CreateBlendState(&Bd, &BlendAlpha);

  UINT Quality = 0;
  Samples = SUCCEEDED(Device->CheckMultisampleQualityLevels(DXGI_FORMAT_R8G8B8A8_UNORM_SRGB, 4, &Quality)) && Quality > 0 ? 4 : 1;
  if (!Vs || !PsMesh || !PsGround || !Layout || !Constants || !Sampler || !Raster || !DepthOn || !DepthRead || !BlendOff || !BlendAlpha) {
    Error = "could not create the preview's GPU state";
    return false;
  }
  return true;
}

bool FPreview::CreateTargets(int W, int H)
{
  ReleaseTargets();
  D3D11_TEXTURE2D_DESC D{};
  D.Width = (UINT)W;
  D.Height = (UINT)H;
  D.MipLevels = 1;
  D.ArraySize = 1;
  D.Format = DXGI_FORMAT_R8G8B8A8_UNORM_SRGB;
  D.SampleDesc.Count = Samples;
  D.Usage = D3D11_USAGE_DEFAULT;
  D.BindFlags = D3D11_BIND_RENDER_TARGET;
  if (FAILED(Device->CreateTexture2D(&D, nullptr, &ColorMs)))
    return false;
  Device->CreateRenderTargetView(ColorMs, nullptr, &ColorRtv);
  D.Format = DXGI_FORMAT_D24_UNORM_S8_UINT;
  D.BindFlags = D3D11_BIND_DEPTH_STENCIL;
  if (FAILED(Device->CreateTexture2D(&D, nullptr, &DepthMs)))
    return false;
  Device->CreateDepthStencilView(DepthMs, nullptr, &DepthDsv);
  // Resolved: written as sRGB, read by ImGui as plain UNORM so the encoded values reach the screen unchanged
  D.Format = DXGI_FORMAT_R8G8B8A8_TYPELESS;
  D.SampleDesc.Count = 1;
  D.BindFlags = D3D11_BIND_SHADER_RESOURCE;
  if (FAILED(Device->CreateTexture2D(&D, nullptr, &Resolved)))
    return false;
  D3D11_SHADER_RESOURCE_VIEW_DESC Sv{};
  Sv.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
  Sv.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
  Sv.Texture2D.MipLevels = 1;
  Device->CreateShaderResourceView(Resolved, &Sv, &ResolvedSrv);
  TargetW = W;
  TargetH = H;
  return ColorRtv && DepthDsv && ResolvedSrv;
}

void FPreview::ReleaseTargets()
{
  SafeRelease(ResolvedSrv);
  SafeRelease(Resolved);
  SafeRelease(DepthDsv);
  SafeRelease(DepthMs);
  SafeRelease(ColorRtv);
  SafeRelease(ColorMs);
  TargetW = TargetH = 0;
}

void FPreview::Release()
{
  ReleaseTargets();
  SafeRelease(VertexBuffer);
  SafeRelease(IndexBuffer);
  SafeRelease(GroundBuffer);
  SafeRelease(Constants);
  SafeRelease(Vs);
  SafeRelease(PsMesh);
  SafeRelease(PsGround);
  SafeRelease(Layout);
  SafeRelease(DiffuseSrv);
  SafeRelease(NormalSrv);
  SafeRelease(Sampler);
  SafeRelease(Raster);
  SafeRelease(DepthOn);
  SafeRelease(DepthRead);
  SafeRelease(BlendOff);
  SafeRelease(BlendAlpha);
  SafeRelease(Device);
  IndexCount = 0;
}

// Distance at which the model, seen from the side, fills the view with a margin
float FPreview::FrameDistance(float Aspect) const
{
  const float HalfW = (Max[0] - Min[0]) * 0.5f, HalfH = (Max[1] - Min[1]) * 0.5f, HalfD = (Max[2] - Min[2]) * 0.5f;
  const float TanY = std::tan(Fov * 0.5f), TanX = TanY * Aspect;
  return (std::max)({ HalfH / TanY, HalfW / TanX, 0.05f }) * 1.18f + HalfD;
}

void FPreview::Pan(FOrbit& Cam, float Dx, float Dy, int ViewW, int ViewH) const
{
  if (ViewH <= 0 || ViewW <= 0)
    return;
  float X[3], Y[3], Z[3];
  Basis(Cam, X, Y, Z);
  const float Dist = FrameDistance((float)ViewW / ViewH) * Cam.Zoom;
  const float PerPixel = 2.f * Dist * std::tan(Fov * 0.5f) / ViewH;
  for (int k = 0; k < 3; ++k)
    Cam.Pan[k] += (-X[k] * Dx + Y[k] * Dy) * PerPixel;
}

ID3D11ShaderResourceView* FPreview::Render(ID3D11DeviceContext* Ctx, int W, int H, const FOrbit& Cam, const float Background[3])
{
  if (!Ready() || W < 8 || H < 8)
    return nullptr;
  if ((W != TargetW || H != TargetH) && !CreateTargets(W, H)) {
    ReleaseTargets();
    return nullptr;
  }

  // Camera
  const float Aspect = (float)W / H;
  const float Dist = FrameDistance(Aspect) * Cam.Zoom;
  float X[3], Y[3], Z[3];
  Basis(Cam, X, Y, Z);
  float Target[3], Eye[3];
  for (int k = 0; k < 3; ++k) {
    Target[k] = (Min[k] + Max[k]) * 0.5f + Cam.Pan[k];
    Eye[k] = Target[k] + Z[k] * Dist;
  }
  const float Radius = 0.5f * std::sqrt((Max[0] - Min[0]) * (Max[0] - Min[0]) + (Max[1] - Min[1]) * (Max[1] - Min[1]) + (Max[2] - Min[2]) * (Max[2] - Min[2]));
  const float Near = (std::max)(0.001f, (Dist - Radius * 6.f) * 0.5f), Far = Dist + Radius * 8.f;
  // Row vectors: v * View * Proj (right-handed, depth 0..1)
  const float View[16] = { X[0], Y[0], Z[0], 0, X[1], Y[1], Z[1], 0, X[2], Y[2], Z[2], 0, -Dot(X, Eye), -Dot(Y, Eye), -Dot(Z, Eye), 1 };
  const float Ys = 1.f / std::tan(Fov * 0.5f), Xs = Ys / Aspect;
  const float Proj[16] = { Xs, 0, 0, 0, 0, Ys, 0, 0, 0, 0, Far / (Near - Far), -1, 0, 0, Near * Far / (Near - Far), 0 };
  FConstants C{};
  for (int r = 0; r < 4; ++r)
    for (int c = 0; c < 4; ++c) {
      float S = 0.f;
      for (int k = 0; k < 4; ++k)
        S += View[r * 4 + k] * Proj[k * 4 + c];
      C.ViewProj[r * 4 + c] = S;
    }
  memcpy(C.CamPos, Eye, 12);
  // Key light from the camera's upper left-front, so the side the viewer sees is lit
  float L[3];
  for (int k = 0; k < 3; ++k)
    L[k] = Z[k] * 0.8f - X[k] * 0.45f + Y[k] * 0.2f;
  L[1] += 0.7f;
  Normalize(L);
  memcpy(C.LightDir, L, 12);
  C.Params[0] = DiffuseSrv ? 1.f : 0.f;
  C.Params[1] = NormalSrv ? 1.f : 0.f;
  C.Params[2] = 0.8f;
  C.Params[3] = Cell;
  C.Ground[0] = (Min[0] + Max[0]) * 0.5f;
  C.Ground[1] = Min[1];
  C.Ground[2] = (Min[2] + Max[2]) * 0.5f;
  const float Ext = (std::max)({ Max[0] - Min[0], Max[1] - Min[1], Max[2] - Min[2], 0.01f });
  C.Ground[3] = Ext * 1.2f;
  C.Shadow[0] = (std::max)((Max[0] - Min[0]) * 0.55f, Ext * 0.1f);
  C.Shadow[1] = (std::max)((Max[2] - Min[2]) * 0.55f, Ext * 0.1f);
  C.Shadow[2] = 0.55f;
  const float GridSrgb = 0.42f;
  C.GridCol[0] = C.GridCol[1] = C.GridCol[2] = SrgbToLinear(GridSrgb);
  D3D11_MAPPED_SUBRESOURCE Map{};
  if (SUCCEEDED(Ctx->Map(Constants, 0, D3D11_MAP_WRITE_DISCARD, 0, &Map))) {
    memcpy(Map.pData, &C, sizeof(C));
    Ctx->Unmap(Constants, 0);
  }

  // Draw
  const float Clear[4] = { SrgbToLinear(Background[0]), SrgbToLinear(Background[1]), SrgbToLinear(Background[2]), 1.f };
  Ctx->OMSetRenderTargets(1, &ColorRtv, DepthDsv);
  Ctx->ClearRenderTargetView(ColorRtv, Clear);
  Ctx->ClearDepthStencilView(DepthDsv, D3D11_CLEAR_DEPTH | D3D11_CLEAR_STENCIL, 1.f, 0);
  D3D11_VIEWPORT Vp{ 0.f, 0.f, (float)W, (float)H, 0.f, 1.f };
  Ctx->RSSetViewports(1, &Vp);
  Ctx->RSSetState(Raster);
  Ctx->IASetInputLayout(Layout);
  Ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
  Ctx->VSSetShader(Vs, nullptr, 0);
  Ctx->VSSetConstantBuffers(0, 1, &Constants);
  Ctx->PSSetConstantBuffers(0, 1, &Constants);
  ID3D11ShaderResourceView* Srvs[2] = { DiffuseSrv, NormalSrv };
  Ctx->PSSetShaderResources(0, 2, Srvs);
  Ctx->PSSetSamplers(0, 1, &Sampler);
  Ctx->GSSetShader(nullptr, nullptr, 0);
  Ctx->HSSetShader(nullptr, nullptr, 0);
  Ctx->DSSetShader(nullptr, nullptr, 0);
  const UINT Stride = 48, Offset = 0;

  Ctx->OMSetBlendState(BlendOff, nullptr, 0xffffffff);
  Ctx->OMSetDepthStencilState(DepthOn, 0);
  Ctx->PSSetShader(PsMesh, nullptr, 0);
  Ctx->IASetVertexBuffers(0, 1, &VertexBuffer, &Stride, &Offset);
  Ctx->IASetIndexBuffer(IndexBuffer, DXGI_FORMAT_R32_UINT, 0);
  Ctx->DrawIndexed(IndexCount, 0, 0);

  Ctx->OMSetBlendState(BlendAlpha, nullptr, 0xffffffff);
  Ctx->OMSetDepthStencilState(DepthRead, 0);
  Ctx->PSSetShader(PsGround, nullptr, 0);
  Ctx->IASetVertexBuffers(0, 1, &GroundBuffer, &Stride, &Offset);
  Ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP);
  Ctx->Draw(4, 0);

  ID3D11RenderTargetView* None = nullptr;
  Ctx->OMSetRenderTargets(1, &None, nullptr);
  if (Samples > 1)
    Ctx->ResolveSubresource(Resolved, 0, ColorMs, 0, DXGI_FORMAT_R8G8B8A8_UNORM_SRGB);
  else
    Ctx->CopyResource(Resolved, ColorMs);
  return ResolvedSrv;
}
