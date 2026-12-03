#pragma once
// glTF 2.0 binary (.glb) writer and checker.
//
// The file is what cmh's Custom Models loader (cmh/features/custom_assets/CustomModelFile.cpp) reads: one node with one
// mesh, a primitive per material section (mode 4, uint32 indices), POSITION / NORMAL / TANGENT / TEXCOORD_0 as float
// accessors, PNG images in the binary chunk, a material per slot with baseColorTexture / normalTexture /
// metallicRoughnessTexture. Space: glTF metres, Y up (the converter turns Unreal's cm, Z up into it).
#include <cstdint>
#include <string>
#include <vector>

struct FGlbImage
{
  std::string Name;
  int Width = 0, Height = 0;
  std::vector<uint8_t> Png;
};

struct FGlbMaterial
{
  std::string Name;
  int BaseColor = -1, Normal = -1, MetalRough = -1;  // Image indices (texture i uses image i)
};

struct FGlbPrimitive
{
  uint32_t FirstIndex = 0, IndexCount = 0;
  int Material = 0;
};

struct FGlbModel
{
  std::string Name, Generator;
  std::vector<float> Positions, Normals, Tangents, UVs;  // 3, 3, 4, 2 floats per vertex
  std::vector<uint32_t> Indices;
  std::vector<FGlbPrimitive> Primitives;
  std::vector<FGlbMaterial> Materials;
  std::vector<FGlbImage> Images;
  std::string Extras;  // JSON object text for asset.extras, or empty
};

bool WriteGlb(const FGlbModel& Model, std::vector<uint8_t>& Out, std::string& Error);

struct FGlbReport
{
  bool Ok = false;
  std::string Error;
  std::string Generator;
  size_t Vertices = 0, Triangles = 0, Primitives = 0, Materials = 0;
  std::vector<std::string> Images;  // "diffuse 2048x2048"
  size_t TexturedMaterials = 0;     // Materials with at least one texture that decodes
  float Min[3] = {}, Max[3] = {};   // POSITION bounds, metres
  std::vector<std::string> Warnings;
  std::string Summary() const;
};

// Parses a .glb back and checks it: chunks, JSON, accessors within the buffer, matching counts, indices in range,
// normals / tangents unit length, images decode (stb_image, as cmh does)
FGlbReport VerifyGlb(const std::vector<uint8_t>& File);
