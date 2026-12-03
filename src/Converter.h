#pragma once
// One .pak in, one .glb per weapon mesh out.
//
//   1. Reading the pak: the index; every .uasset is opened and its first export's class read.
//   2. Finding the mesh: SkeletalMesh / StaticMesh exports; the weapon is told from the overridden mesh's asset path
//      (Weapons.h). Textures are matched to a mesh by name (they start with the mesh's name) and sorted into roles by
//      their suffix: _di base colour, _no normal, _mr the game's metallic / roughness / emissive-occlusion mask.
//   3. Decoding: LOD 0 of the mesh; one mip per texture (the largest not above the size limit), decoded in parallel and
//      stored as PNG. BC5 normal maps get Z rebuilt from X and Y.
//   4. Writing the glb: Unreal cm, Z up, left-handed -> glTF metres, Y up: (x, z, y) / 100, tangent W negated, triangle
//      order kept. The generator string starts with "arena": cmh's model loader reads that as "the mask texture is the
//      game's own packing" and applies it as such. Keep it. The file is parsed back and checked.
//   5. Copying into the Custom Models folder, when asked.
#include "Glb.h"
#include "Weapons.h"

#include <atomic>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

struct FConvertOptions
{
  std::wstring OutputDir;                // Empty: next to the .pak
  int  MaxTextureSize = 2048;            // 0: full size
  bool CopyToCustomModels = true;
  std::wstring CustomModelsDir = L"C:\\CarrotHack\\CustomModels\\Weapons";
};

struct FConvertedMesh
{
  std::string MeshName, MeshPath, Kind;  // "wpn_sniper_rifle_par_01_a", its pak path, "SkeletalMesh"
  FWeaponMatch Weapon;
  std::wstring GlbPath, CopyPath;        // CopyPath empty when not copied
  std::string CopyError;
  size_t Vertices = 0, Triangles = 0;
  int Bones = 0, Materials = 0;
  std::vector<std::string> Textures;     // "diffuse wpn_..._v02_di PF_DXT1 2048x2048"
  FGlbReport Check;
  float SizeCm[3] = {};
};

// Shared between the worker and the UI. Strings and vectors under Lock; Progress may be read without it
struct FJob
{
  std::wstring PakPath;
  std::mutex Lock;
  std::atomic<float> Progress{ 0.f };
  std::atomic<bool> Done{ false };
  std::string Step = "Waiting";
  bool Failed = false;
  std::string Error;
  std::vector<std::string> Notes;        // Things worth knowing that are not errors
  FWeaponMatch Weapon;                   // Of the first mesh (or of the textures when there is no mesh)
  std::vector<FConvertedMesh> Results;
  double Seconds = 0.0;
  bool AutoPreviewed = false;            // UI thread: its preview was opened when it finished
};

void ConvertPak(FJob& Job, const FConvertOptions& Options);
