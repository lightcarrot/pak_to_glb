#include "Asset.h"

#include "Reader.h"
#include "Util.h"

#include <algorithm>
#include <cmath>

namespace
{
  constexpr uint32_t kPackageTag = 0x9E2A83C1;

  // UE4 object versions the readers below depend on (EUnrealEngineObjectUE4Version, UE 4.10)
  constexpr int32_t VER_STATIC_MESH_STORE_NAV_COLLISION       = 216;
  constexpr int32_t VER_APEX_CLOTH                            = 254;
  constexpr int32_t VER_STATIC_SKELETAL_MESH_SERIALIZATION_FIX = 269;
  constexpr int32_t VER_SUPPORT_32BIT_STATIC_MESH_INDICES     = 277;
  constexpr int32_t VER_APEX_CLOTH_LOD                        = 280;
  constexpr int32_t VAR_ARRAY_PROPERTY_INNER_TAGS             = 282;
  constexpr int32_t VER_KEEP_SKEL_MESH_INDEX_DATA             = 283;
  constexpr int32_t VER_MOVE_SKELETALMESH_SHADOWCASTING       = 302;
  constexpr int32_t VER_REFERENCE_SKELETON_REFACTOR           = 310;
  constexpr int32_t VER_SUPPORT_GPUSKINNING_8_BONE_INFLUENCES = 334;
  constexpr int32_t VER_STRUCT_GUID_IN_PROPERTY_TAG           = 441;
  constexpr int32_t VER_SERIALIZE_TEXT_IN_PACKAGES            = 459;
  constexpr int32_t kOldestSupported = 459, kNewestSupported = 490;

  // FStripDataFlags
  struct FStrip
  {
    uint8_t Global = 0, Class = 0;
    bool EditorStripped() const { return Global & 1; }
    bool ServerStripped() const { return Global & 2; }
  };
  FStrip ReadStrip(FReader& R) { FStrip S; S.Global = R.U8(); S.Class = R.U8(); return S; }

  // TArray::BulkSerialize: element size, count, raw elements
  struct FBulkArray { int32_t ElementSize = 0, Count = 0; const uint8_t* Data = nullptr; };
  FBulkArray ReadBulkArray(FReader& R)
  {
    FBulkArray B;
    B.ElementSize = R.I32();
    B.Count = R.I32();
    if (B.ElementSize < 0 || B.Count < 0 || (B.ElementSize && (uint64_t)B.Count > R.Left() / (uint64_t)B.ElementSize))
      throw FParseError("bad bulk array (" + std::to_string(B.ElementSize) + " x " + std::to_string(B.Count) + ") at offset " +
                        std::to_string(R.Pos() - 8));
    B.Data = R.Bytes((size_t)B.ElementSize * (size_t)B.Count);
    return B;
  }

  void SkipArray(FReader& R, size_t ElementSize)
  {
    const int32_t N = R.Count(ElementSize);
    R.Skip((size_t)N * ElementSize);
  }

  float Half(uint16_t H)
  {
    const uint32_t Sign = (H >> 15) & 1, Exp = (H >> 10) & 31, Man = H & 1023;
    float V;
    if (Exp == 0)
      V = std::ldexp((float)Man, -24);
    else if (Exp == 31)
      V = Man ? NAN : INFINITY;
    else
      V = std::ldexp((float)(Man | 1024), (int)Exp - 25);
    return Sign ? -V : V;
  }

  // FPackedNormal (UE 4.10: uint8 with a 127.5 bias)
  void Unpack(const uint8_t* B, float* Out, int Count)
  {
    for (int i = 0; i < Count; ++i)
      Out[i] = B[i] / 127.5f - 1.f;
  }

  void ComputeBounds(FMeshData& M)
  {
    for (int k = 0; k < 3; ++k) {
      M.BoundsMin[k] = 1e30f;
      M.BoundsMax[k] = -1e30f;
    }
    for (const FMeshVertex& V : M.Vertices)
      for (int k = 0; k < 3; ++k) {
        M.BoundsMin[k] = (std::min)(M.BoundsMin[k], V.P[k]);
        M.BoundsMax[k] = (std::max)(M.BoundsMax[k], V.P[k]);
      }
  }

  void CheckIndices(const FMeshData& M)
  {
    for (const FMeshSection& S : M.Sections)
      if ((uint64_t)S.FirstIndex + (uint64_t)S.NumTriangles * 3 > M.Indices.size())
        throw FParseError("a mesh section runs past the index buffer");
    for (uint32_t I : M.Indices)
      if (I >= M.Vertices.size())
        throw FParseError("an index (" + std::to_string(I) + ") points past the vertex buffer (" +
                          std::to_string(M.Vertices.size()) + " vertices)");
  }

  void ReadIndexData(const FBulkArray& B, int ElementSize, std::vector<uint32_t>& Out)
  {
    const size_t Bytes = (size_t)B.ElementSize * (size_t)B.Count;
    if (ElementSize != 2 && ElementSize != 4)
      throw FParseError("bad index size " + std::to_string(ElementSize));
    Out.resize(Bytes / (size_t)ElementSize);
    for (size_t i = 0; i < Out.size(); ++i) {
      if (ElementSize == 2) {
        uint16_t V;
        memcpy(&V, B.Data + i * 2, 2);
        Out[i] = V;
      }
      else
        memcpy(&Out[i], B.Data + i * 4, 4);
    }
  }

  // Positions the reader after the export's tagged properties and the object GUID flag; returns the tags
  std::vector<FPropertyTag> BeginExport(const FPackage& Pkg, const FObjectExport& E, FReader& R)
  {
    if (E.SerialOffset < 0 || E.SerialSize < 0 || (uint64_t)(E.SerialOffset + E.SerialSize) > Pkg.Data->size())
      throw FParseError("the export's data lies outside the file");
    R.Seek((size_t)E.SerialOffset);
    std::vector<FPropertyTag> Tags = Pkg.ReadTags(R);
    if (R.Bool32())  // UObject::Serialize: FLazyObjectPtr GUID, when the object has one
      R.Skip(16);
    return Tags;
  }

  const FPropertyTag* FindTag(const std::vector<FPropertyTag>& Tags, const char* Name)
  {
    for (const FPropertyTag& T : Tags)
      if (T.Name == Name)
        return &T;
    return nullptr;
  }
}

// --- Package --------------------------------------------------------------------------------------------------------------
void FPackage::Load(std::shared_ptr<const std::vector<uint8_t>> InData)
{
  Data = std::move(InData);
  FReader R(Data->data(), Data->size());
  if (R.U32() != kPackageTag)
    throw FParseError("not an Unreal package (bad tag)");
  const int32_t Legacy = R.I32();
  if (Legacy >= 0 || Legacy < -7)
    throw FParseError("unsupported package format (legacy version " + std::to_string(Legacy) + ")");
  if (Legacy != -4)
    R.I32();  // UE3 version
  UE4Version = R.I32();
  Licensee = R.I32();
  if (UE4Version == 0)
    throw FParseError("unversioned package (not supported)");
  if (UE4Version < kOldestSupported || UE4Version > kNewestSupported)
    throw FParseError("package version " + std::to_string(UE4Version) + " is not UE 4.10's (459..490 supported)");
  if (Legacy <= -2) {  // Custom versions
    const int32_t N = R.Count(8);
    for (int32_t i = 0; i < N; ++i) {
      if (Legacy == -2)
        R.Skip(8);              // Enum tag + version
      else if (Legacy >= -5) {
        R.Skip(20);             // GUID + version
        R.FString();            // Friendly name
      }
      else
        R.Skip(20);             // GUID + version
    }
  }
  R.I32();      // TotalHeaderSize
  R.FString();  // FolderName
  R.U32();      // PackageFlags
  const int32_t NameCount = R.I32(), NameOffset = R.I32();
  if (UE4Version >= VER_SERIALIZE_TEXT_IN_PACKAGES)
    R.Skip(8);  // Gatherable text data
  const int32_t ExportCount = R.I32(), ExportOffset = R.I32();
  const int32_t ImportCount = R.I32(), ImportOffset = R.I32();
  const int32_t DependsOffset = R.I32();
  // The rest of the summary differs between UE 4.10 and Sea of Thieves' engine and is not needed

  if (NameCount < 0 || NameCount > 1000000 || ExportCount < 0 || ExportCount > 100000 || ImportCount < 0 || ImportCount > 100000)
    throw FParseError("bad package summary");

  R.Seek((size_t)NameOffset);
  Names.clear();
  for (int32_t i = 0; i < NameCount; ++i)
    Names.push_back(R.FString());

  R.Seek((size_t)ImportOffset);
  Imports.clear();
  for (int32_t i = 0; i < ImportCount; ++i) {
    FObjectImport I;
    I.ClassPackage = ReadName(R);
    I.ClassName = ReadName(R);
    I.Outer = R.I32();
    I.ObjectName = ReadName(R);
    Imports.push_back(I);
  }

  // UE 4.10's FObjectExport is 68 bytes; the stride between the tables confirms it (and covers small variations)
  size_t Stride = 68;
  if (ExportCount > 0 && DependsOffset > ExportOffset && (DependsOffset - ExportOffset) % ExportCount == 0) {
    const size_t S = (size_t)(DependsOffset - ExportOffset) / (size_t)ExportCount;
    if (S >= 40 && S <= 128)
      Stride = S;
  }
  Exports.clear();
  BulkDataStart = 0;
  for (int32_t i = 0; i < ExportCount; ++i) {
    R.Seek((size_t)ExportOffset + Stride * (size_t)i);
    FObjectExport E;
    E.Class = R.I32();
    E.Super = R.I32();
    E.Outer = R.I32();
    E.ObjectName = ReadName(R);
    E.Flags = R.U32();
    E.SerialSize = R.I32();
    E.SerialOffset = R.I32();
    Exports.push_back(E);
    BulkDataStart = (std::max)(BulkDataStart, (size_t)(E.SerialOffset + E.SerialSize));
  }
}

std::string FPackage::ReadName(FReader& R) const
{
  const int32_t Index = R.I32(), Number = R.I32();
  if (Index < 0 || Index >= (int32_t)Names.size())
    throw FParseError("bad name index " + std::to_string(Index) + " at offset " + std::to_string(R.Pos() - 8));
  return Number ? Names[(size_t)Index] + "_" + std::to_string(Number - 1) : Names[(size_t)Index];
}

std::string FPackage::ObjectName(int32_t Index) const
{
  if (Index < 0 && -Index - 1 < (int32_t)Imports.size())
    return Imports[(size_t)(-Index - 1)].ObjectName;
  if (Index > 0 && Index - 1 < (int32_t)Exports.size())
    return Exports[(size_t)(Index - 1)].ObjectName;
  return "None";
}

std::string FPackage::ClassOf(const FObjectExport& E) const { return ObjectName(E.Class); }

std::vector<FPropertyTag> FPackage::ReadTags(FReader& R) const
{
  std::vector<FPropertyTag> Tags;
  for (int Guard = 0; Guard < 10000; ++Guard) {
    FPropertyTag T;
    T.Name = ReadName(R);
    if (T.Name == "None")
      return Tags;
    T.Type = ReadName(R);
    T.Size = R.I32();
    T.ArrayIndex = R.I32();
    if (T.Type == "StructProperty") {
      T.StructName = ReadName(R);
      if (UE4Version >= VER_STRUCT_GUID_IN_PROPERTY_TAG)
        R.Skip(16);
    }
    else if (T.Type == "BoolProperty")
      T.BoolVal = R.U8();
    else if (T.Type == "ByteProperty")
      T.EnumName = ReadName(R);
    else if (T.Type == "ArrayProperty" && UE4Version >= VAR_ARRAY_PROPERTY_INNER_TAGS)
      T.InnerType = ReadName(R);
    if (T.Size < 0)
      throw FParseError("bad property size for " + T.Name);
    T.ValueOffset = R.Pos();
    R.Skip((size_t)T.Size);
    Tags.push_back(T);
  }
  throw FParseError("too many properties");
}

// --- Skeletal mesh ----------------------------------------------------------------------------------------------------------
static void ReadSkeletalMesh(const FPackage& Pkg, const FObjectExport& E, FMeshData& M)
{
  FReader R(Pkg.Data->data(), Pkg.Data->size());
  const std::vector<FPropertyTag> Tags = BeginExport(Pkg, E, R);
  const FPropertyTag* VC = FindTag(Tags, "bHasVertexColors");
  const bool HasVertexColors = VC && VC->BoolVal;
  const int32_t Ver = Pkg.UE4Version;

  const FStrip Strip = ReadStrip(R);
  if (Strip.ServerStripped())
    throw FParseError("cooked for a dedicated server: the mesh has no render data");
  R.Skip(28);  // FBoxSphereBounds

  // Materials: TArray<FSkeletalMaterial> (object reference + shadow casting flag)
  M.NumMaterials = R.Count(4);
  for (int32_t i = 0; i < M.NumMaterials; ++i) {
    R.I32();
    if (Ver >= VER_MOVE_SKELETALMESH_SHADOWCASTING)
      R.Bool32();
  }

  // FReferenceSkeleton
  const int32_t NumBones = R.Count(12);
  for (int32_t i = 0; i < NumBones; ++i) {
    M.Bones.push_back(Pkg.ReadName(R));
    R.I32();  // Parent
    if (Ver < VER_REFERENCE_SKELETON_REFACTOR)
      R.Skip(4);
  }
  SkipArray(R, 40);  // Reference pose: FTransform (quat, translation, scale)
  if (Ver >= VER_REFERENCE_SKELETON_REFACTOR)
    SkipArray(R, 12);  // Name -> index map

  // FSkeletalMeshResource: TIndirectArray<FStaticLODModel>. LOD 0 only
  M.NumLODs = R.Count(8);
  if (M.NumLODs < 1)
    throw FParseError("the skeletal mesh has no LODs");
  const FStrip LodStrip = ReadStrip(R);
  if (LodStrip.ServerStripped())
    throw FParseError("LOD 0 has no render data (server cook)");

  struct FSkelSection { uint16_t Material, Chunk; uint32_t BaseIndex, NumTriangles; bool Disabled; };
  std::vector<FSkelSection> Sections;
  const int32_t NumSections = R.Count(8);
  for (int32_t i = 0; i < NumSections; ++i) {
    FSkelSection S{};
    const FStrip SS = ReadStrip(R);
    S.Material = R.U16();
    S.Chunk = R.U16();
    if (!SS.ServerStripped()) {
      S.BaseIndex = R.U32();
      S.NumTriangles = R.U32();
    }
    R.U8();  // TriangleSorting
    if (Ver >= VER_APEX_CLOTH) {
      S.Disabled = R.Bool32();
      R.I16();  // CorrespondClothSectionIndex
    }
    if (Ver >= VER_APEX_CLOTH_LOD)
      R.U8();  // bEnableClothLOD_DEPRECATED
    Sections.push_back(S);
  }

  // FMultiSizeIndexContainer
  if (Ver < VER_KEEP_SKEL_MESH_INDEX_DATA)
    R.Bool32();
  const uint8_t IndexSize = R.U8();
  const FBulkArray IndexData = ReadBulkArray(R);
  if (IndexData.ElementSize != IndexSize)
    throw FParseError("index element size " + std::to_string(IndexData.ElementSize) + " does not match the container's " +
                      std::to_string(IndexSize));
  ReadIndexData(IndexData, IndexSize, M.Indices);

  SkipArray(R, 2);  // ActiveBoneIndices

  // Chunks (the GPU vertex buffer below holds every chunk's vertices; only their layout is checked here)
  const int32_t NumChunks = R.Count(8);
  for (int32_t i = 0; i < NumChunks; ++i) {
    const FStrip CS = ReadStrip(R);
    if (!CS.ServerStripped())
      R.U32();  // BaseVertexIndex
    if (!CS.EditorStripped())
      throw FParseError("the package is not cooked (editor vertex data present)");
    SkipArray(R, 2);  // BoneMap
    R.I32();          // NumRigidVertices
    R.I32();          // NumSoftVertices
    R.I32();          // MaxBoneInfluences
    if (Ver >= VER_APEX_CLOTH) {
      SkipArray(R, 64);  // ApexClothMappingData
      SkipArray(R, 12);  // PhysicalMeshVertices
      SkipArray(R, 12);  // PhysicalMeshNormals
      R.I16();
      R.I16();
    }
  }
  R.U32();  // Size
  uint32_t NumVertices = 0;
  if (!LodStrip.ServerStripped())
    NumVertices = R.U32();
  SkipArray(R, 2);  // RequiredBones
  if (!LodStrip.EditorStripped())
    throw FParseError("the package is not cooked (raw point indices present)");
  SkipArray(R, 4);  // MeshToImportVertexMap
  R.I32();          // MaxImportVertex

  const uint32_t NumTexCoords = R.U32();
  // FSkeletalMeshVertexBuffer
  if (Ver >= VER_STATIC_SKELETAL_MESH_SERIALIZATION_FIX)
    ReadStrip(R);
  const uint32_t VbTexCoords = R.U32();
  const bool FullUVs = R.Bool32();
  bool ExtraInfluences = false;
  if (Ver >= VER_SUPPORT_GPUSKINNING_8_BONE_INFLUENCES)
    ExtraInfluences = R.Bool32();
  R.Skip(24);  // MeshExtension, MeshOrigin
  const FBulkArray VB = ReadBulkArray(R);
  (void)HasVertexColors;  // The colour buffer follows; not needed

  if (VbTexCoords < 1 || VbTexCoords > 8 || VbTexCoords != NumTexCoords)
    throw FParseError("bad texture coordinate count " + std::to_string(VbTexCoords));
  const size_t UvSize = FullUVs ? 8 : 4;
  const size_t Influences = ExtraInfluences ? 8 : 4;
  const size_t Expected = 8 + Influences * 2 + 12 + UvSize * VbTexCoords;
  if ((size_t)VB.ElementSize != Expected)
    throw FParseError("vertex stride " + std::to_string(VB.ElementSize) + " is not the expected " + std::to_string(Expected));
  if (NumVertices && (uint32_t)VB.Count != NumVertices)
    throw FParseError("vertex count mismatch");

  // TGPUSkinVertexFloat16Uvs / Float32Uvs: TangentX, TangentZ, bones, weights, position, UVs
  M.NumUVs = (int32_t)VbTexCoords;
  M.Vertices.resize((size_t)VB.Count);
  const size_t PosAt = 8 + Influences * 2;
  for (int32_t i = 0; i < VB.Count; ++i) {
    const uint8_t* S = VB.Data + (size_t)i * Expected;
    FMeshVertex& V = M.Vertices[(size_t)i];
    Unpack(S, V.T, 3);
    Unpack(S + 4, V.N, 3);
    V.T[3] = S[7] >= 128 ? 1.f : -1.f;
    memcpy(V.P, S + PosAt, 12);
    if (FullUVs)
      memcpy(V.UV, S + PosAt + 12, 8);
    else {
      uint16_t H[2];
      memcpy(H, S + PosAt + 12, 4);
      V.UV[0] = Half(H[0]);
      V.UV[1] = Half(H[1]);
    }
  }

  for (const FSkelSection& S : Sections)
    if (!S.Disabled && S.NumTriangles)
      M.Sections.push_back({ (int32_t)S.Material, S.BaseIndex, S.NumTriangles });
  M.NumMaterials = (std::max)(M.NumMaterials, 1);
  for (const FMeshSection& S : M.Sections)
    M.NumMaterials = (std::max)(M.NumMaterials, S.Material + 1);
}

// --- Static mesh ---------------------------------------------------------------------------------------------------------------
static void ReadStaticMesh(const FPackage& Pkg, const FObjectExport& E, FMeshData& M)
{
  FReader R(Pkg.Data->data(), Pkg.Data->size());
  const std::vector<FPropertyTag> Tags = BeginExport(Pkg, E, R);
  const int32_t Ver = Pkg.UE4Version;

  const FStrip Strip = ReadStrip(R);
  if (!R.Bool32())
    throw FParseError("the static mesh is not cooked (no render data in the package)");
  R.I32();  // BodySetup
  if (Ver >= VER_STATIC_MESH_STORE_NAV_COLLISION)
    R.I32();  // NavCollision
  if (!Strip.EditorStripped())
    throw FParseError("the package is not cooked (editor data present)");
  R.Skip(16);       // LightingGuid
  SkipArray(R, 4);  // Sockets

  // FStaticMeshRenderData: TIndirectArray<FStaticMeshLODResources>. LOD 0 only
  M.NumLODs = R.Count(8);
  if (M.NumLODs < 1)
    throw FParseError("the static mesh has no LODs");
  const FStrip LodStrip = ReadStrip(R);
  const int32_t NumSections = R.Count(28);
  for (int32_t i = 0; i < NumSections; ++i) {
    FMeshSection S;
    S.Material = R.I32();
    S.FirstIndex = R.U32();
    S.NumTriangles = R.U32();
    R.U32();     // MinVertexIndex
    R.U32();     // MaxVertexIndex
    R.Bool32();  // bEnableCollision
    R.Bool32();  // bCastShadow
    if (S.NumTriangles)
      M.Sections.push_back(S);
  }
  R.F32();  // MaxDeviation
  if (LodStrip.ServerStripped())
    throw FParseError("cooked for a dedicated server: the mesh has no render data");

  // FPositionVertexBuffer
  R.U32();  // Stride
  const uint32_t NumPositions = R.U32();
  const FBulkArray Positions = ReadBulkArray(R);
  if (Positions.ElementSize != 12 || (uint32_t)Positions.Count != NumPositions)
    throw FParseError("bad position buffer");

  // FStaticMeshVertexBuffer: TangentX, TangentZ, UVs
  if (Ver >= VER_STATIC_SKELETAL_MESH_SERIALIZATION_FIX)
    ReadStrip(R);
  const uint32_t NumTexCoords = R.U32();
  R.U32();  // Stride
  const uint32_t NumVertices = R.U32();
  const bool FullUVs = R.Bool32();
  const FBulkArray VB = ReadBulkArray(R);
  if (NumTexCoords < 1 || NumTexCoords > 8)
    throw FParseError("bad texture coordinate count " + std::to_string(NumTexCoords));
  const size_t Stride = 8 + (FullUVs ? 8 : 4) * NumTexCoords;
  if ((size_t)VB.ElementSize != Stride || (uint32_t)VB.Count != NumVertices || NumVertices != NumPositions)
    throw FParseError("bad static mesh vertex buffer (stride " + std::to_string(VB.ElementSize) + ", expected " +
                      std::to_string(Stride) + ")");

  // FColorVertexBuffer
  if (Ver >= VER_STATIC_SKELETAL_MESH_SERIALIZATION_FIX)
    ReadStrip(R);
  R.U32();  // Stride
  if (R.U32() > 0)
    ReadBulkArray(R);

  // FRawStaticIndexBuffer
  bool Is32 = false;
  if (Ver >= VER_SUPPORT_32BIT_STATIC_MESH_INDICES)
    Is32 = R.Bool32();
  const FBulkArray IB = ReadBulkArray(R);
  if (Ver < VER_SUPPORT_32BIT_STATIC_MESH_INDICES)
    ReadIndexData(IB, 2, M.Indices);
  else {
    FBulkArray Bytes = IB;  // uint8 storage: element size 1, count = bytes
    if (Bytes.ElementSize != 1)
      throw FParseError("bad static mesh index storage");
    ReadIndexData(Bytes, Is32 ? 4 : 2, M.Indices);
  }

  M.NumUVs = (int32_t)NumTexCoords;
  M.Vertices.resize(NumVertices);
  for (uint32_t i = 0; i < NumVertices; ++i) {
    FMeshVertex& V = M.Vertices[i];
    memcpy(V.P, Positions.Data + (size_t)i * 12, 12);
    const uint8_t* S = VB.Data + (size_t)i * Stride;
    Unpack(S, V.T, 3);
    Unpack(S + 4, V.N, 3);
    V.T[3] = S[7] >= 128 ? 1.f : -1.f;
    if (FullUVs)
      memcpy(V.UV, S + 8, 8);
    else {
      uint16_t H[2];
      memcpy(H, S + 8, 4);
      V.UV[0] = Half(H[0]);
      V.UV[1] = Half(H[1]);
    }
  }
  const FPropertyTag* Materials = FindTag(Tags, "Materials");
  if (Materials && Materials->Size >= 4)
    memcpy(&M.NumMaterials, Pkg.Data->data() + Materials->ValueOffset, 4);
  M.NumMaterials = (std::max)(M.NumMaterials, 1);
  for (const FMeshSection& S : M.Sections)
    M.NumMaterials = (std::max)(M.NumMaterials, S.Material + 1);
}

bool ReadMesh(const FPackage& Pkg, const FObjectExport& Export, FMeshData& Out, std::string& Error)
{
  Out = FMeshData{};
  Out.Kind = Pkg.ClassOf(Export);
  try {
    if (Out.Kind == "SkeletalMesh")
      ReadSkeletalMesh(Pkg, Export, Out);
    else if (Out.Kind == "StaticMesh")
      ReadStaticMesh(Pkg, Export, Out);
    else
      throw FParseError("not a mesh (" + Out.Kind + ")");
    if (Out.Vertices.empty() || Out.Sections.empty())
      throw FParseError("the mesh has no triangles");
    CheckIndices(Out);
    ComputeBounds(Out);
  }
  catch (const FParseError& Ex) {
    Error = Out.Kind + " " + Export.ObjectName + ": " + Ex.what();
    return false;
  }
  return true;
}

// --- Texture ----------------------------------------------------------------------------------------------------------------
bool ReadTexture(const FPackage& Pkg, const FObjectExport& Export, FTextureData& Out, std::string& Error)
{
  Out = FTextureData{};
  Out.Data = Pkg.Data;
  try {
    FReader R(Pkg.Data->data(), Pkg.Data->size());
    const std::vector<FPropertyTag> Tags = BeginExport(Pkg, Export, R);
    if (const FPropertyTag* T = FindTag(Tags, "SRGB"))
      Out.SRGB = T->BoolVal != 0;
    if (const FPropertyTag* T = FindTag(Tags, "CompressionSettings"); T && T->Size == 8) {
      FReader V(Pkg.Data->data(), Pkg.Data->size(), T->ValueOffset);
      Out.Compression = Pkg.ReadName(V);
    }

    const FStrip TextureStrip = ReadStrip(R);  // UTexture
    if (!TextureStrip.EditorStripped())
      throw FParseError("the texture is not cooked (source art present)");
    ReadStrip(R);                              // UTexture2D
    if (!R.Bool32())
      throw FParseError("the texture is not cooked");

    // SerializeCookedPlatformData: (pixel format name, skip offset, FTexturePlatformData) until None. The first is used
    const std::string FormatName = Pkg.ReadName(R);
    if (FormatName == "None")
      throw FParseError("the texture has no cooked data");
    R.I32();  // Skip offset
    Out.Width = R.I32();
    Out.Height = R.I32();
    R.I32();  // NumSlices
    Out.PixelFormat = R.FString();
    R.I32();  // FirstMip
    const int32_t NumMips = R.Count(28);
    for (int32_t m = 0; m < NumMips; ++m) {
      R.Bool32();  // bCooked
      // FUntypedBulkData (UE 4.10): flags, element count, size on disk, offset in file, then the payload when inline
      const uint32_t Flags = R.U32();
      R.I32();  // Element count
      const int32_t SizeOnDisk = R.I32();
      const int64_t OffsetInFile = R.I64();
      FTextureMip Mip;
      bool Usable = SizeOnDisk > 0 && !(Flags & 0x20);  // BULKDATA_Unused
      if (Flags & 0x02)                                    // BULKDATA_SerializeCompressedZLIB
        Usable = false;
      if (!(Flags & 0x01)) {                               // Inline payload
        Mip.Offset = R.Pos();
        if (SizeOnDisk > 0)
          R.Skip((size_t)SizeOnDisk);
      }
      else
        Mip.Offset = Pkg.BulkDataStart + (size_t)OffsetInFile;
      Mip.Size = SizeOnDisk > 0 ? (size_t)SizeOnDisk : 0;
      Mip.Width = R.I32();
      Mip.Height = R.I32();
      if (Usable && Mip.Offset + Mip.Size <= Pkg.Data->size() && Mip.Width > 0 && Mip.Height > 0)
        Out.Mips.push_back(Mip);
    }
    if (Out.Mips.empty())
      throw FParseError("no mip with data (payload stored outside this file or compressed)");
  }
  catch (const FParseError& Ex) {
    Error = "Texture2D " + Export.ObjectName + ": " + Ex.what();
    return false;
  }
  return true;
}
