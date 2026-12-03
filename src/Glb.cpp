#include "Glb.h"

#include "Util.h"

#include "nlohmann/json.hpp"
#include "stb/stb_image.h"

#include <cmath>
#include <cstring>

using json = nlohmann::json;

namespace
{
  constexpr uint32_t kGlbMagic = 0x46546C67, kChunkJson = 0x4E4F534A, kChunkBin = 0x004E4942;

  void Pad4(std::vector<uint8_t>& B, uint8_t With)
  {
    while (B.size() % 4)
      B.push_back(With);
  }

  void Put32(std::vector<uint8_t>& B, uint32_t V)
  {
    const uint8_t* P = (const uint8_t*)&V;
    B.insert(B.end(), P, P + 4);
  }
}

bool WriteGlb(const FGlbModel& M, std::vector<uint8_t>& Out, std::string& Error)
{
  const size_t N = M.Positions.size() / 3;
  if (N == 0 || M.Normals.size() != N * 3 || M.Tangents.size() != N * 4 || M.UVs.size() != N * 2 || M.Indices.empty()) {
    Error = "internal: inconsistent vertex arrays";
    return false;
  }

  std::vector<uint8_t> Bin;
  json Views = json::array(), Accessors = json::array();
  auto AddView = [&](const void* Data, size_t Bytes, int Target) {
    Pad4(Bin, 0);
    json V = { { "buffer", 0 }, { "byteOffset", Bin.size() }, { "byteLength", Bytes } };
    if (Target)
      V["target"] = Target;
    Bin.insert(Bin.end(), (const uint8_t*)Data, (const uint8_t*)Data + Bytes);
    Views.push_back(V);
    return (int)Views.size() - 1;
  };

  // Vertex attributes: one view and accessor each
  float Min[3] = { 1e30f, 1e30f, 1e30f }, Max[3] = { -1e30f, -1e30f, -1e30f };
  for (size_t i = 0; i < N; ++i)
    for (int k = 0; k < 3; ++k) {
      Min[k] = (std::min)(Min[k], M.Positions[i * 3 + k]);
      Max[k] = (std::max)(Max[k], M.Positions[i * 3 + k]);
    }
  const int PosView = AddView(M.Positions.data(), M.Positions.size() * 4, 34962);
  Accessors.push_back({ { "bufferView", PosView }, { "componentType", 5126 }, { "count", N }, { "type", "VEC3" },
                        { "min", { Min[0], Min[1], Min[2] } }, { "max", { Max[0], Max[1], Max[2] } } });
  const int NrmView = AddView(M.Normals.data(), M.Normals.size() * 4, 34962);
  Accessors.push_back({ { "bufferView", NrmView }, { "componentType", 5126 }, { "count", N }, { "type", "VEC3" } });
  const int TanView = AddView(M.Tangents.data(), M.Tangents.size() * 4, 34962);
  Accessors.push_back({ { "bufferView", TanView }, { "componentType", 5126 }, { "count", N }, { "type", "VEC4" } });
  const int UvView = AddView(M.UVs.data(), M.UVs.size() * 4, 34962);
  Accessors.push_back({ { "bufferView", UvView }, { "componentType", 5126 }, { "count", N }, { "type", "VEC2" } });

  // Indices: one view, an accessor per primitive
  const int IndexView = AddView(M.Indices.data(), M.Indices.size() * 4, 34963);
  json Primitives = json::array();
  for (const FGlbPrimitive& P : M.Primitives) {
    Accessors.push_back({ { "bufferView", IndexView }, { "byteOffset", (size_t)P.FirstIndex * 4 }, { "componentType", 5125 },
                          { "count", P.IndexCount }, { "type", "SCALAR" } });
    Primitives.push_back({ { "attributes", { { "POSITION", 0 }, { "NORMAL", 1 }, { "TANGENT", 2 }, { "TEXCOORD_0", 3 } } },
                           { "indices", (int)Accessors.size() - 1 },
                           { "material", P.Material },
                           { "mode", 4 } });
  }

  // Images, textures (texture i = image i), materials
  json Images = json::array(), Textures = json::array();
  for (size_t i = 0; i < M.Images.size(); ++i) {
    const int View = AddView(M.Images[i].Png.data(), M.Images[i].Png.size(), 0);
    Images.push_back({ { "bufferView", View }, { "mimeType", "image/png" }, { "name", M.Images[i].Name } });
    Textures.push_back({ { "source", (int)i } });
  }
  json Materials = json::array();
  for (const FGlbMaterial& Mat : M.Materials) {
    json J = { { "name", Mat.Name } };
    json Pbr = json::object();
    if (Mat.BaseColor >= 0)
      Pbr["baseColorTexture"] = { { "index", Mat.BaseColor } };
    if (Mat.MetalRough >= 0)
      Pbr["metallicRoughnessTexture"] = { { "index", Mat.MetalRough } };
    else
      Pbr["metallicFactor"] = 0.0;
    J["pbrMetallicRoughness"] = Pbr;
    if (Mat.Normal >= 0)
      J["normalTexture"] = { { "index", Mat.Normal } };
    Materials.push_back(J);
  }

  json Asset = { { "version", "2.0" }, { "generator", M.Generator } };
  if (!M.Extras.empty()) {
    json E = json::parse(M.Extras, nullptr, false);
    if (!E.is_discarded())
      Asset["extras"] = E;
  }
  json Doc = { { "asset", Asset },
               { "scene", 0 },
               { "scenes", json::array({ { { "nodes", { 0 } } } }) },
               { "nodes", json::array({ { { "mesh", 0 }, { "name", M.Name } } }) },
               { "meshes", json::array({ { { "name", M.Name }, { "primitives", Primitives } } }) },
               { "materials", Materials },
               { "accessors", Accessors },
               { "bufferViews", Views } };
  if (!Images.empty()) {
    Doc["images"] = Images;
    Doc["textures"] = Textures;
  }
  Pad4(Bin, 0);
  Doc["buffers"] = json::array({ { { "byteLength", Bin.size() } } });

  std::string Text = Doc.dump();
  std::vector<uint8_t> Js(Text.begin(), Text.end());
  Pad4(Js, ' ');

  Out.clear();
  Out.reserve(12 + 8 + Js.size() + 8 + Bin.size());
  Put32(Out, kGlbMagic);
  Put32(Out, 2);
  Put32(Out, (uint32_t)(12 + 8 + Js.size() + 8 + Bin.size()));
  Put32(Out, (uint32_t)Js.size());
  Put32(Out, kChunkJson);
  Out.insert(Out.end(), Js.begin(), Js.end());
  Put32(Out, (uint32_t)Bin.size());
  Put32(Out, kChunkBin);
  Out.insert(Out.end(), Bin.begin(), Bin.end());
  return true;
}

// --- Checking ---------------------------------------------------------------------------------------------------------------
std::string FGlbReport::Summary() const
{
  if (!Ok)
    return "INVALID: " + Error;
  char B[512];
  snprintf(B, sizeof(B), "%s vertices, %s triangles, %zu primitive(s), %zu material(s), %zu image(s), bounds (%.3f %.3f %.3f)..(%.3f %.3f %.3f) m",
           util::WithCommas(Vertices).c_str(), util::WithCommas(Triangles).c_str(), Primitives, Materials, Images.size(), Min[0],
           Min[1], Min[2], Max[0], Max[1], Max[2]);
  std::string S = B;
  for (const std::string& I : Images)
    S += "\n  image " + I;
  for (const std::string& W : Warnings)
    S += "\n  warning: " + W;
  return S;
}

FGlbReport VerifyGlb(const std::vector<uint8_t>& File)
{
  FGlbReport R;
  auto Fail = [&](const std::string& E) {
    R.Ok = false;
    R.Error = E;
    return R;
  };
  if (File.size() < 28)
    return Fail("too small");
  uint32_t Magic, Version, Length, JsLen, JsType;
  memcpy(&Magic, File.data(), 4);
  memcpy(&Version, File.data() + 4, 4);
  memcpy(&Length, File.data() + 8, 4);
  memcpy(&JsLen, File.data() + 12, 4);
  memcpy(&JsType, File.data() + 16, 4);
  if (Magic != kGlbMagic || Version != 2)
    return Fail("not a glTF 2.0 binary");
  if (Length != File.size())
    return Fail("header length " + std::to_string(Length) + " != file size " + std::to_string(File.size()));
  if (JsType != kChunkJson || 20 + (size_t)JsLen > File.size() || JsLen % 4)
    return Fail("bad JSON chunk");
  const size_t BinAt = 20 + JsLen;
  if (BinAt + 8 > File.size())
    return Fail("no BIN chunk");
  uint32_t BinLen, BinType;
  memcpy(&BinLen, File.data() + BinAt, 4);
  memcpy(&BinType, File.data() + BinAt + 4, 4);
  if (BinType != kChunkBin || BinAt + 8 + (size_t)BinLen != File.size())
    return Fail("bad BIN chunk");
  const uint8_t* Bin = File.data() + BinAt + 8;

  const json J = json::parse(File.begin() + 20, File.begin() + 20 + JsLen, nullptr, false);
  if (J.is_discarded() || !J.is_object())
    return Fail("the JSON chunk does not parse");
  try {
    if (J.at("asset").at("version") != "2.0")
      return Fail("asset.version is not 2.0");
    R.Generator = J["asset"].value("generator", "");
    if (J.at("buffers").size() != 1 || J["buffers"][0].at("byteLength").get<size_t>() != BinLen)
      return Fail("buffer 0 length does not match the BIN chunk");
    const json& Views = J.at("bufferViews");
    const json& Accessors = J.at("accessors");

    auto ViewRange = [&](int Index, size_t& Off, size_t& Len) {
      const json& V = Views.at((size_t)Index);
      Off = V.value("byteOffset", (size_t)0);
      Len = V.at("byteLength").get<size_t>();
      if (Off + Len > BinLen)
        throw std::runtime_error("buffer view " + std::to_string(Index) + " runs past the buffer");
    };
    auto Floats = [&](int Accessor, int Comps, std::vector<float>& Out) {
      const json& A = Accessors.at((size_t)Accessor);
      if (A.at("componentType") != 5126)
        throw std::runtime_error("accessor " + std::to_string(Accessor) + " is not float");
      static const char* Types[] = { "", "SCALAR", "VEC2", "VEC3", "VEC4" };
      if (A.at("type") != Types[Comps])
        throw std::runtime_error("accessor " + std::to_string(Accessor) + " has the wrong type");
      size_t Off, Len;
      ViewRange(A.at("bufferView").get<int>(), Off, Len);
      Off += A.value("byteOffset", (size_t)0);
      const size_t Count = A.at("count").get<size_t>();
      if (Count * Comps * 4 > Len)
        throw std::runtime_error("accessor " + std::to_string(Accessor) + " runs past its view");
      Out.resize(Count * Comps);
      memcpy(Out.data(), Bin + Off, Count * Comps * 4);
      return Count;
    };

    const json& Meshes = J.at("meshes");
    if (Meshes.size() != 1)
      R.Warnings.push_back(std::to_string(Meshes.size()) + " meshes");
    const json& Prims = Meshes.at(0).at("primitives");
    R.Primitives = Prims.size();
    R.Materials = J.value("materials", json::array()).size();
    int PosAcc = -1;
    std::vector<float> Pos, Nrm, Tan, Uv;
    for (const json& P : Prims) {
      if (P.value("mode", 4) != 4)
        return Fail("a primitive is not triangles");
      const json& At = P.at("attributes");
      const int ThisPos = At.at("POSITION").get<int>();
      if (PosAcc < 0) {
        PosAcc = ThisPos;
        R.Vertices = Floats(ThisPos, 3, Pos);
        const json& A = Accessors.at((size_t)ThisPos);
        if (!A.contains("min") || !A.contains("max"))
          return Fail("POSITION has no min / max");
        if (!At.contains("NORMAL") || Floats(At["NORMAL"].get<int>(), 3, Nrm) != R.Vertices)
          return Fail("NORMAL missing or its count differs from POSITION");
        if (!At.contains("TANGENT") || Floats(At["TANGENT"].get<int>(), 4, Tan) != R.Vertices)
          return Fail("TANGENT missing or its count differs from POSITION");
        if (!At.contains("TEXCOORD_0") || Floats(At["TEXCOORD_0"].get<int>(), 2, Uv) != R.Vertices)
          return Fail("TEXCOORD_0 missing or its count differs from POSITION");
      }
      else if (ThisPos != PosAcc)
        R.Warnings.push_back("primitives use different vertex accessors");
      const json& IA = Accessors.at(P.at("indices").get<size_t>());
      if (IA.at("componentType") != 5125 && IA.at("componentType") != 5123)
        return Fail("indices are not unsigned int / short");
      size_t Off, Len;
      ViewRange(IA.at("bufferView").get<int>(), Off, Len);
      Off += IA.value("byteOffset", (size_t)0);
      const size_t Count = IA.at("count").get<size_t>();
      const size_t Size = IA["componentType"] == 5125 ? 4 : 2;
      if (Count % 3)
        return Fail("an index count is not a multiple of 3");
      if (Off + Count * Size > BinLen)
        return Fail("indices run past the buffer");
      for (size_t i = 0; i < Count; ++i) {
        uint32_t V = 0;
        memcpy(&V, Bin + Off + i * Size, Size);
        if (V >= R.Vertices)
          return Fail("index " + std::to_string(V) + " out of range");
      }
      R.Triangles += Count / 3;
      const int Mat = P.value("material", -1);
      if (Mat < 0 || (size_t)Mat >= R.Materials)
        return Fail("a primitive refers to a missing material");
    }
    for (int k = 0; k < 3; ++k) {
      R.Min[k] = 1e30f;
      R.Max[k] = -1e30f;
    }
    size_t BadNormals = 0, BadTangents = 0, BadNumbers = 0;
    for (size_t i = 0; i < R.Vertices; ++i) {
      for (int k = 0; k < 3; ++k) {
        R.Min[k] = (std::min)(R.Min[k], Pos[i * 3 + k]);
        R.Max[k] = (std::max)(R.Max[k], Pos[i * 3 + k]);
        if (!std::isfinite(Pos[i * 3 + k]))
          ++BadNumbers;
      }
      if (!std::isfinite(Uv[i * 2]) || !std::isfinite(Uv[i * 2 + 1]))
        ++BadNumbers;
      const float Ln = std::sqrt(Nrm[i * 3] * Nrm[i * 3] + Nrm[i * 3 + 1] * Nrm[i * 3 + 1] + Nrm[i * 3 + 2] * Nrm[i * 3 + 2]);
      const float Lt = std::sqrt(Tan[i * 4] * Tan[i * 4] + Tan[i * 4 + 1] * Tan[i * 4 + 1] + Tan[i * 4 + 2] * Tan[i * 4 + 2]);
      if (std::fabs(Ln - 1.f) > 0.01f)
        ++BadNormals;
      if (std::fabs(Lt - 1.f) > 0.01f || std::fabs(std::fabs(Tan[i * 4 + 3]) - 1.f) > 1e-4f)
        ++BadTangents;
    }
    if (BadNumbers)
      return Fail(std::to_string(BadNumbers) + " non-finite positions / UVs");
    if (BadNormals)
      R.Warnings.push_back(std::to_string(BadNormals) + " normals are not unit length");
    if (BadTangents)
      R.Warnings.push_back(std::to_string(BadTangents) + " tangents are not unit length or W is not +-1");

    // Images decode as cmh decodes them (stb_image)
    const json Imgs = J.value("images", json::array());
    std::vector<bool> ImageOk(Imgs.size(), false);
    for (size_t i = 0; i < Imgs.size(); ++i) {
      size_t Off, Len;
      ViewRange(Imgs[i].at("bufferView").get<int>(), Off, Len);
      int W = 0, H = 0, C = 0;
      stbi_uc* Px = stbi_load_from_memory(Bin + Off, (int)Len, &W, &H, &C, 4);
      const std::string Name = Imgs[i].value("name", "image" + std::to_string(i));
      if (!Px) {
        R.Images.push_back(Name + ": DOES NOT DECODE");
        R.Warnings.push_back("image " + Name + " does not decode");
        continue;
      }
      stbi_image_free(Px);
      ImageOk[i] = true;
      R.Images.push_back(Name + " " + std::to_string(W) + "x" + std::to_string(H) + " (" + std::to_string(C) + " channels, " +
                         util::WithCommas(Len) + " bytes PNG)");
    }
    const json Texs = J.value("textures", json::array());
    for (const json& Mat : J.value("materials", json::array())) {
      bool Any = false;
      auto Check = [&](const json* Ref) {
        if (!Ref)
          return;
        const size_t T = Ref->at("index").get<size_t>();
        const size_t S = Texs.at(T).at("source").get<size_t>();
        if (S >= ImageOk.size())
          throw std::runtime_error("a texture refers to a missing image");
        Any = Any || ImageOk[S];
      };
      if (Mat.contains("pbrMetallicRoughness")) {
        const json& P = Mat["pbrMetallicRoughness"];
        if (P.contains("baseColorTexture"))
          Check(&P["baseColorTexture"]);
        if (P.contains("metallicRoughnessTexture"))
          Check(&P["metallicRoughnessTexture"]);
      }
      if (Mat.contains("normalTexture"))
        Check(&Mat["normalTexture"]);
      if (Any)
        ++R.TexturedMaterials;
    }
  }
  catch (const std::exception& Ex) {
    return Fail(Ex.what());
  }
  R.Ok = true;
  return R;
}
