#pragma once
// Cooked Unreal Engine 4.10 packages (.uasset with the export data inline, as Sea of Thieves mod paks hold them).
//
// FPackage reads the summary, name, import and export tables and tagged properties. ReadMesh decodes LOD 0 of a cooked
// USkeletalMesh or UStaticMesh; ReadTexture lists a cooked UTexture2D's mips. The layouts follow the UE 4.10 source
// (SkeletalMesh.cpp, StaticMesh.cpp, Texture2D.cpp, PropertyTag.h); file versions 459..490 are accepted (4.10 writes
// 482, Sea of Thieves' own engine 483 with licensee version 20; the parts read here are the same in both).
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

class FReader;

struct FPropertyTag
{
  std::string Name, Type, StructName, EnumName, InnerType;
  int32_t Size = 0, ArrayIndex = 0;
  uint8_t BoolVal = 0;
  size_t  ValueOffset = 0;  // In the package data
};

struct FObjectImport
{
  std::string ClassPackage, ClassName, ObjectName;
  int32_t Outer = 0;
};

struct FObjectExport
{
  int32_t Class = 0, Super = 0, Outer = 0;
  std::string ObjectName;
  uint32_t Flags = 0;
  int64_t SerialSize = 0, SerialOffset = 0;
};

class FPackage
{
public:
  // Throws FParseError. The data must outlive the package (textures point into it)
  void Load(std::shared_ptr<const std::vector<uint8_t>> Data);

  int32_t UE4Version = 0, Licensee = 0;
  std::vector<std::string> Names;
  std::vector<FObjectImport> Imports;
  std::vector<FObjectExport> Exports;
  size_t BulkDataStart = 0;  // Where "payload at end of file" bulk data offsets count from
  std::shared_ptr<const std::vector<uint8_t>> Data;

  std::string ClassOf(const FObjectExport& E) const;  // "SkeletalMesh", "Texture2D", ...
  std::string ObjectName(int32_t Index) const;        // An import / export reference, for messages
  std::string ReadName(FReader& R) const;
  std::vector<FPropertyTag> ReadTags(FReader& R) const;
};

// --- Meshes ---------------------------------------------------------------------------------------------------------------
struct FMeshVertex
{
  float P[3] = {};               // Unreal space: centimetres, Z up, left-handed
  float N[3] = { 0, 0, 1 };      // Normal (TangentZ)
  float T[4] = { 1, 0, 0, 1 };   // Tangent (TangentX); W = the tangent basis' sign (TangentZ.W)
  float UV[2] = {};
};

struct FMeshSection
{
  int32_t  Material = 0;
  uint32_t FirstIndex = 0;
  uint32_t NumTriangles = 0;
};

struct FMeshData
{
  std::string Kind;              // "SkeletalMesh" / "StaticMesh"
  std::vector<FMeshVertex> Vertices;
  std::vector<uint32_t> Indices;
  std::vector<FMeshSection> Sections;
  int32_t NumMaterials = 0;
  int32_t NumLODs = 0;
  int32_t NumUVs = 0;
  std::vector<std::string> Bones;
  float BoundsMin[3] = {}, BoundsMax[3] = {};  // Of the vertices, centimetres
};

// False: Error says why
bool ReadMesh(const FPackage& Pkg, const FObjectExport& Export, FMeshData& Out, std::string& Error);

// --- Textures -------------------------------------------------------------------------------------------------------------
struct FTextureMip
{
  int32_t Width = 0, Height = 0;
  size_t  Offset = 0, Size = 0;  // In the package data
};

struct FTextureData
{
  std::string PixelFormat;       // "PF_DXT1", "PF_BC5", ...
  int32_t Width = 0, Height = 0; // Full size (the mips start at FirstMip)
  bool SRGB = true;
  std::string Compression;       // CompressionSettings, e.g. "TC_Normalmap" ("" = default)
  std::vector<FTextureMip> Mips; // Largest first, only the ones with data
  std::shared_ptr<const std::vector<uint8_t>> Data;
};

bool ReadTexture(const FPackage& Pkg, const FObjectExport& Export, FTextureData& Out, std::string& Error);
