#include "Converter.h"

#include "Asset.h"
#include "Pak.h"
#include "Reader.h"
#include "TextureDecode.h"
#include "Util.h"

#include "nlohmann/json.hpp"
#include "stb/stb_image_write.h"

#include <windows.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <future>

namespace
{
  enum class ERole { BaseColor, Normal, MetalRough, Other };

  const char* RoleName(ERole R)
  {
    switch (R) {
      case ERole::BaseColor: return "diffuse";
      case ERole::Normal: return "normal";
      case ERole::MetalRough: return "mr";
      default: return "other";
    }
  }

  // An asset in the pak, opened
  struct FAsset
  {
    std::string Path, Name, LowerName;  // Pak path, "wpn_x_di", lower-case name
    std::string Class;
    FPackage Package;
    size_t Export = 0;
  };

  struct FTextureJob
  {
    const FAsset* Asset = nullptr;
    ERole Role = ERole::Other;
    // Results
    bool Ok = false;
    std::string Error, Info;
    FGlbImage Image;
  };

  void SetStep(FJob& Job, const std::string& Step, float Progress)
  {
    std::lock_guard<std::mutex> L(Job.Lock);
    Job.Step = Step;
    Job.Progress = Progress;
  }

  void Note(FJob& Job, const std::string& Text)
  {
    std::lock_guard<std::mutex> L(Job.Lock);
    Job.Notes.push_back(Text);
  }

  std::string NameOfPath(const std::string& Path)
  {
    std::string N = Path;
    const size_t S = N.find_last_of('/');
    if (S != std::string::npos)
      N = N.substr(S + 1);
    const size_t D = N.find_last_of('.');
    if (D != std::string::npos)
      N = N.substr(0, D);
    return N;
  }

  ERole RoleOf(const FAsset& A, const FTextureData* T)
  {
    const std::string& N = A.LowerName;
    const size_t U = N.find_last_of('_');
    const std::string Suffix = U == std::string::npos ? std::string() : N.substr(U + 1);
    static const char* Base[] = { "di", "d", "diff", "diffuse", "albedo", "alb", "bc", "basecolor", "basecolour", "col", "color", "colour" };
    static const char* Normal[] = { "no", "n", "nrm", "nor", "normal", "nm" };
    static const char* Mask[] = { "mr", "orm", "rma", "mro", "ma", "mrao", "mreo" };
    for (const char* S : Base)
      if (Suffix == S)
        return ERole::BaseColor;
    for (const char* S : Normal)
      if (Suffix == S)
        return ERole::Normal;
    for (const char* S : Mask)
      if (Suffix == S)
        return ERole::MetalRough;
    if (T && (T->PixelFormat == "PF_BC5" || T->Compression == "TC_Normalmap"))
      return ERole::Normal;
    return ERole::Other;
  }

  void PngWrite(void* Context, void* Data, int Size)
  {
    auto* V = (std::vector<uint8_t>*)Context;
    V->insert(V->end(), (uint8_t*)Data, (uint8_t*)Data + Size);
  }

  // Decodes the chosen mip and stores it as an RGB PNG
  void RunTextureJob(FTextureJob& J, int MaxSize)
  {
    FTextureData T;
    std::string E;
    if (!ReadTexture(J.Asset->Package, J.Asset->Package.Exports[J.Asset->Export], T, E)) {
      J.Error = E;
      return;
    }
    if (!texdecode::Supported(T.PixelFormat)) {
      J.Error = J.Asset->Name + ": pixel format " + T.PixelFormat + " is not supported";
      return;
    }
    const FTextureMip* Mip = &T.Mips.back();
    for (const FTextureMip& M : T.Mips)
      if (MaxSize <= 0 || (std::max)(M.Width, M.Height) <= MaxSize) {
        Mip = &M;
        break;
      }
    std::vector<uint8_t> Rgba;
    if (!texdecode::Decode(T.PixelFormat, T.Data->data() + Mip->Offset, Mip->Size, Mip->Width, Mip->Height, Rgba, E)) {
      J.Error = J.Asset->Name + ": " + E;
      return;
    }
    const size_t Pixels = (size_t)Mip->Width * Mip->Height;
    std::vector<uint8_t> Rgb(Pixels * 3);
    const bool RebuildZ = J.Role == ERole::Normal && (T.PixelFormat == "PF_BC5" || T.PixelFormat == "PF_BC4");
    for (size_t i = 0; i < Pixels; ++i) {
      uint8_t* D = &Rgb[i * 3];
      const uint8_t* S = &Rgba[i * 4];
      D[0] = S[0];
      D[1] = S[1];
      D[2] = S[2];
      if (RebuildZ) {  // BC5 keeps X and Y; Z = sqrt(1 - x^2 - y^2), as to_glb.py does (DirectX green kept)
        const float X = S[0] / 127.5f - 1.f, Y = S[1] / 127.5f - 1.f;
        const float Z = std::sqrt((std::max)(0.f, 1.f - X * X - Y * Y));
        D[2] = (uint8_t)std::lround((Z * 0.5f + 0.5f) * 255.f);
      }
    }
    J.Image.Name = RoleName(J.Role);
    J.Image.Width = Mip->Width;
    J.Image.Height = Mip->Height;
    J.Image.Png.reserve(Pixels);
    if (!stbi_write_png_to_func(PngWrite, &J.Image.Png, Mip->Width, Mip->Height, 3, Rgb.data(), Mip->Width * 3)) {
      J.Error = J.Asset->Name + ": PNG encoding failed";
      return;
    }
    char Info[256];
    snprintf(Info, sizeof(Info), "%s %s %s %dx%d", RoleName(J.Role), J.Asset->Name.c_str(), T.PixelFormat.c_str(), Mip->Width, Mip->Height);
    J.Info = Info;
    J.Ok = true;
  }

  void Normalize(float* V, const float* Fallback)
  {
    const float L = std::sqrt(V[0] * V[0] + V[1] * V[1] + V[2] * V[2]);
    if (L > 1e-8f && std::isfinite(L)) {
      V[0] /= L;
      V[1] /= L;
      V[2] /= L;
    }
    else
      memcpy(V, Fallback, 12);
  }

  // Unreal space -> glTF space, as to_glb.py
  void BuildGeometry(const FMeshData& M, FGlbModel& G)
  {
    const size_t N = M.Vertices.size();
    G.Positions.resize(N * 3);
    G.Normals.resize(N * 3);
    G.Tangents.resize(N * 4);
    G.UVs.resize(N * 2);
    static const float Up[3] = { 0.f, 1.f, 0.f }, Side[3] = { 1.f, 0.f, 0.f }, Fwd[3] = { 0.f, 0.f, 1.f };
    for (size_t i = 0; i < N; ++i) {
      const FMeshVertex& V = M.Vertices[i];
      float* P = &G.Positions[i * 3];
      P[0] = V.P[0] / 100.f;
      P[1] = V.P[2] / 100.f;
      P[2] = V.P[1] / 100.f;
      float* Nn = &G.Normals[i * 3];
      Nn[0] = V.N[0];
      Nn[1] = V.N[2];
      Nn[2] = V.N[1];
      Normalize(Nn, Up);
      float* T = &G.Tangents[i * 4];
      T[0] = V.T[0];
      T[1] = V.T[2];
      T[2] = V.T[1];
      const float D = T[0] * Nn[0] + T[1] * Nn[1] + T[2] * Nn[2];
      T[0] -= Nn[0] * D;
      T[1] -= Nn[1] * D;
      T[2] -= Nn[2] * D;
      Normalize(T, std::fabs(Nn[0]) < 0.9f ? Side : Fwd);
      if (std::fabs(T[0] * Nn[0] + T[1] * Nn[1] + T[2] * Nn[2]) > 0.5f) {  // The fallback was along the normal
        T[0] = -Nn[1];
        T[1] = Nn[0];
        T[2] = 0.f;
        Normalize(T, Fwd);
      }
      T[3] = V.T[3] >= 0.f ? -1.f : 1.f;  // The axis swap is a mirror
      G.UVs[i * 2] = std::isfinite(V.UV[0]) ? V.UV[0] : 0.f;
      G.UVs[i * 2 + 1] = std::isfinite(V.UV[1]) ? V.UV[1] : 0.f;
    }
    // Triangles: a primitive per section, the game's order (the mirror turns its front faces into glTF's CCW ones)
    for (const FMeshSection& S : M.Sections) {
      FGlbPrimitive P;
      P.FirstIndex = (uint32_t)G.Indices.size();
      P.IndexCount = S.NumTriangles * 3;
      P.Material = S.Material;
      G.Indices.insert(G.Indices.end(), M.Indices.begin() + S.FirstIndex, M.Indices.begin() + S.FirstIndex + S.NumTriangles * 3);
      G.Primitives.push_back(P);
    }
  }

  std::wstring SafeFileName(std::wstring S)
  {
    for (wchar_t& C : S)
      if (C < 32 || wcschr(L"<>:\"/\\|?*", C))
        C = L'_';
    return S;
  }
}

void ConvertPak(FJob& Job, const FConvertOptions& Options)
{
  const auto Started = std::chrono::steady_clock::now();
  auto Fail = [&](const std::string& Error) {
    std::lock_guard<std::mutex> L(Job.Lock);
    Job.Failed = true;
    Job.Error = Error;
    Job.Step = "Failed";
    Job.Seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - Started).count();
    Job.Done = true;
  };

  // --- 1. Reading the pak ---------------------------------------------------------------------------------------------------
  SetStep(Job, "Reading the pak", 0.02f);
  FPakFile Pak;
  std::string E;
  if (!Pak.Open(Job.PakPath, E))
    return Fail(E);
  {
    std::lock_guard<std::mutex> L(Job.Lock);
    Job.Notes.push_back("pak v" + std::to_string(Pak.Version) + ", " + std::to_string(Pak.Entries.size()) + " file(s), " +
                        util::WithCommas(Pak.FileSize() / 1024) + " KB");
  }

  // --- 2. Finding the mesh ------------------------------------------------------------------------------------------------------
  SetStep(Job, "Finding the mesh", 0.08f);
  std::vector<std::unique_ptr<FAsset>> Assets;
  for (size_t i = 0; i < Pak.Entries.size(); ++i) {
    const FPakEntry& Entry = Pak.Entries[i];
    if (!util::EndsWith(util::Lower(Entry.Path), ".uasset"))
      continue;
    auto Data = std::make_shared<std::vector<uint8_t>>();
    if (!Pak.Extract(Entry, *Data, E)) {
      Note(Job, E);
      continue;
    }
    auto A = std::make_unique<FAsset>();
    A->Path = Entry.Path;
    A->Name = NameOfPath(Entry.Path);
    A->LowerName = util::Lower(A->Name);
    try {
      A->Package.Load(Data);
    }
    catch (const FParseError& Ex) {
      Note(Job, A->Name + ": cannot read (" + Ex.what() + ")");
      continue;
    }
    // The main export: the one named like the package (else the first)
    for (size_t x = 0; x < A->Package.Exports.size(); ++x)
      if (util::Lower(A->Package.Exports[x].ObjectName) == A->LowerName) {
        A->Export = x;
        break;
      }
    if (A->Package.Exports.empty())
      continue;
    A->Class = A->Package.ClassOf(A->Package.Exports[A->Export]);
    Assets.push_back(std::move(A));
    SetStep(Job, "Finding the mesh", 0.08f + 0.07f * (float)(i + 1) / (float)Pak.Entries.size());
  }

  std::vector<FAsset*> Meshes, Textures;
  for (auto& A : Assets) {
    if (A->Class == "SkeletalMesh" || A->Class == "StaticMesh")
      Meshes.push_back(A.get());
    else if (A->Class == "Texture2D")
      Textures.push_back(A.get());
  }
  std::sort(Textures.begin(), Textures.end(), [](const FAsset* A, const FAsset* B) { return A->LowerName < B->LowerName; });

  // The weapon: from the meshes, else the textures, else anything in the pak
  {
    FWeaponMatch W;
    for (FAsset* M : Meshes)
      if (!W.Found())
        W = MatchWeapon(M->Path);
    for (FAsset* T : Textures)
      if (!W.Found())
        W = MatchWeapon(T->Path);
    for (const FPakEntry& Entry : Pak.Entries)
      if (!W.Found())
        W = MatchWeapon(Entry.Path);
    std::lock_guard<std::mutex> L(Job.Lock);
    Job.Weapon = W;
  }

  if (Meshes.empty()) {
    std::string What;
    for (auto& A : Assets)
      What += (What.empty() ? "" : ", ") + A->Name + " (" + A->Class + ")";
    return Fail("no mesh in this pak" + std::string(What.empty() ? "" : ": it only holds " + What));
  }

  // --- 3, 4, 5 per mesh --------------------------------------------------------------------------------------------------------
  const float Span = 0.85f / (float)Meshes.size();
  std::vector<bool> TextureUsed(Textures.size(), false);
  for (size_t m = 0; m < Meshes.size(); ++m) {
    FAsset& MeshAsset = *Meshes[m];
    const float Base = 0.15f + Span * (float)m;
    const std::string Of = Meshes.size() > 1 ? " (" + std::to_string(m + 1) + "/" + std::to_string(Meshes.size()) + ")" : "";

    SetStep(Job, "Decoding the mesh" + Of, Base + Span * 0.02f);
    FMeshData Mesh;
    if (!ReadMesh(MeshAsset.Package, MeshAsset.Package.Exports[MeshAsset.Export], Mesh, E)) {
      if (Meshes.size() == 1)
        return Fail(E);
      Note(Job, E);
      continue;
    }

    // Textures for this mesh: named after it; with a single mesh, any texture in the pak
    std::vector<size_t> Candidates;
    for (size_t t = 0; t < Textures.size(); ++t)
      if (Textures[t]->LowerName.rfind(MeshAsset.LowerName, 0) == 0)
        Candidates.push_back(t);
    if (Candidates.empty() && Meshes.size() == 1)
      for (size_t t = 0; t < Textures.size(); ++t)
        Candidates.push_back(t);
    std::vector<FTextureJob> TexJobs;
    bool HaveRole[3] = {};
    for (size_t t : Candidates) {
      TextureUsed[t] = true;  // Considered: reported here if left out
      const ERole Role = RoleOf(*Textures[t], nullptr);
      if (Role == ERole::Other) {
        Note(Job, Textures[t]->Name + ": not a diffuse / normal / mask texture by its name, left out");
        continue;
      }
      if (HaveRole[(int)Role]) {
        Note(Job, Textures[t]->Name + ": a second " + RoleName(Role) + " texture, left out");
        continue;
      }
      HaveRole[(int)Role] = true;
      TextureUsed[t] = true;
      FTextureJob J;
      J.Asset = Textures[t];
      J.Role = Role;
      TexJobs.push_back(J);
    }
    if (TexJobs.empty())
      Note(Job, MeshAsset.Name + ": the pak has no textures for it; the glb is untextured (the game would use its own)");

    // Decoded in parallel; progress as each finishes
    std::atomic<int> Finished{ 0 };
    const float TexBase = Base + Span * 0.05f, TexSpan = Span * 0.75f;
    SetStep(Job, "Decoding textures (0/" + std::to_string(TexJobs.size()) + ")" + Of, TexBase);
    {
      std::vector<std::future<void>> Futures;
      for (FTextureJob& J : TexJobs)
        Futures.push_back(std::async(std::launch::async, [&J, &Options, &Finished, &Job, &TexJobs, TexBase, TexSpan, Of] {
          RunTextureJob(J, Options.MaxTextureSize);
          const int Count = ++Finished;
          SetStep(Job, "Decoding textures (" + std::to_string(Count) + "/" + std::to_string(TexJobs.size()) + ")" + Of,
                  TexBase + TexSpan * (float)Count / (float)TexJobs.size());
        }));
      for (auto& F : Futures)
        F.get();
    }

    // --- Writing the glb
    SetStep(Job, "Writing the glb" + Of, Base + Span * 0.82f);
    FGlbModel G;
    G.Name = MeshAsset.Name;
    G.Generator = "arena pak_to_glb 1.0";
    BuildGeometry(Mesh, G);
    FConvertedMesh Result;
    Result.MeshName = MeshAsset.Name;
    Result.MeshPath = MeshAsset.Path;
    Result.Kind = Mesh.Kind;
    Result.Weapon = MatchWeapon(MeshAsset.Path);
    Result.Vertices = Mesh.Vertices.size();
    Result.Triangles = G.Indices.size() / 3;
    Result.Bones = (int)Mesh.Bones.size();
    Result.Materials = Mesh.NumMaterials;
    for (int k = 0; k < 3; ++k)
      Result.SizeCm[k] = Mesh.BoundsMax[k] - Mesh.BoundsMin[k];
    int Slot[3] = { -1, -1, -1 };
    for (FTextureJob& J : TexJobs) {
      if (!J.Ok) {
        Note(Job, J.Error);
        continue;
      }
      Slot[(int)J.Role] = (int)G.Images.size();
      G.Images.push_back(std::move(J.Image));
      Result.Textures.push_back(J.Info);
    }
    for (int s = 0; s < Mesh.NumMaterials; ++s) {
      FGlbMaterial Mat;
      Mat.Name = MeshAsset.Name + (Mesh.NumMaterials > 1 ? "_" + std::to_string(s) : "");
      Mat.BaseColor = Slot[(int)ERole::BaseColor];
      Mat.Normal = Slot[(int)ERole::Normal];
      Mat.MetalRough = Slot[(int)ERole::MetalRough];
      G.Materials.push_back(Mat);
    }
    if (Mesh.NumMaterials > 1 && !G.Images.empty())
      Note(Job, MeshAsset.Name + ": " + std::to_string(Mesh.NumMaterials) + " material slots share the same textures");
    {
      nlohmann::json X = { { "source_pak", util::Narrow(util::FileOf(Job.PakPath)) },
                           { "replaces", MeshAsset.Path },
                           { "mesh_class", Mesh.Kind },
                           { "weapon", Result.Weapon.Name },
                           { "weapon_id", Result.Weapon.Id },
                           { "variant", Result.Weapon.Variant } };
      G.Extras = X.dump();
    }
    std::vector<uint8_t> Glb;
    if (!WriteGlb(G, Glb, E))
      return Fail(E);

    const std::wstring Dir = Options.OutputDir.empty() ? util::DirOf(Job.PakPath) : Options.OutputDir;
    if (!util::MakeDirs(Dir))
      return Fail("cannot create the output folder " + util::Narrow(Dir));
    std::wstring File = util::StemOf(Job.PakPath);
    if (Meshes.size() > 1)
      File += L"_" + util::Widen(MeshAsset.Name);
    Result.GlbPath = util::Join(Dir, SafeFileName(File) + L".glb");
    if (!util::WriteFile(Result.GlbPath, Glb.data(), Glb.size(), E))
      return Fail(E);

    // --- Checking: parsed back from disk
    SetStep(Job, "Checking the glb" + Of, Base + Span * 0.9f);
    std::vector<uint8_t> Back;
    if (!util::ReadFile(Result.GlbPath, Back, E))
      return Fail(E);
    Result.Check = VerifyGlb(Back);
    if (!Result.Check.Ok)
      return Fail("the written glb does not check out: " + Result.Check.Error);
    if (Result.Check.Vertices != Result.Vertices || Result.Check.Triangles != Result.Triangles)
      return Fail("the written glb's counts differ from the mesh's");

    // --- Copying
    if (Options.CopyToCustomModels) {
      SetStep(Job, "Copying to Custom Models" + Of, Base + Span * 0.96f);
      if (!util::MakeDirs(Options.CustomModelsDir))
        Result.CopyError = "cannot create " + util::Narrow(Options.CustomModelsDir);
      else {
        const std::wstring To = util::Join(Options.CustomModelsDir, util::FileOf(Result.GlbPath));
        if (_wcsicmp(To.c_str(), Result.GlbPath.c_str()) == 0 || CopyFileW(Result.GlbPath.c_str(), To.c_str(), FALSE))
          Result.CopyPath = To;
        else
          Result.CopyError = "copy to " + util::Narrow(To) + " failed (error " + std::to_string(GetLastError()) + ")";
      }
    }
    std::lock_guard<std::mutex> L(Job.Lock);
    Job.Results.push_back(std::move(Result));
  }

  for (size_t t = 0; t < Textures.size(); ++t)
    if (!TextureUsed[t])
      Note(Job, Textures[t]->Name + ": not matched to a mesh, left out");

  std::lock_guard<std::mutex> L(Job.Lock);
  Job.Seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - Started).count();
  if (Job.Results.empty()) {
    Job.Failed = true;
    Job.Error = "no mesh could be converted";
    Job.Step = "Failed";
  }
  else {
    Job.Step = "Done";
    Job.Progress = 1.f;
  }
  Job.Done = true;
}
