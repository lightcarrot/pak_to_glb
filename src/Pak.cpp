#include "Pak.h"

#include "Reader.h"
#include "Util.h"

#include "stb/stb_image.h"  // Its zlib decoder (stbi_zlib_decode_buffer) inflates compressed blocks

#include <algorithm>
#include <cstdlib>

namespace
{
  constexpr uint32_t kPakMagic = 0x5A6F12E1;
  constexpr size_t   kInfoSize = 4 + 4 + 8 + 8 + 20;  // FPakInfo up to version 3
}

bool FPakFile::Open(const std::wstring& Path, std::string& Error)
{
  Entries.clear();
  if (!util::ReadFile(Path, m_Data, Error))
    return false;
  if (m_Data.size() < kInfoSize) {
    Error = "too small to be a .pak file";
    return false;
  }
  try {
    FReader Info(m_Data.data(), m_Data.size(), m_Data.size() - kInfoSize);
    const uint32_t Magic = Info.U32();
    if (Magic != kPakMagic) {
      // Newer layouts put more after the magic; none of them are Sea of Thieves'
      for (size_t Back : { (size_t)61, (size_t)189, (size_t)204, (size_t)205, (size_t)221, (size_t)222 })
        if (m_Data.size() >= Back && FReader(m_Data.data(), m_Data.size(), m_Data.size() - Back).U32() == kPakMagic) {
          Error = "a .pak from a newer Unreal Engine (not Sea of Thieves' version 3 format)";
          return false;
        }
      Error = "not a .pak file (no pak footer)";
      return false;
    }
    Version = (int)Info.I32();
    const int64_t IndexOffset = Info.I64();
    const int64_t IndexSize = Info.I64();
    if (Version < 1 || Version > 3) {
      Error = "unsupported .pak version " + std::to_string(Version) + " (Sea of Thieves uses version 3)";
      return false;
    }
    if (IndexOffset < 0 || IndexSize <= 0 || (uint64_t)(IndexOffset + IndexSize) > m_Data.size()) {
      Error = "the .pak index lies outside the file (damaged or encrypted .pak)";
      return false;
    }

    FReader R(m_Data.data(), (size_t)(IndexOffset + IndexSize), (size_t)IndexOffset);
    MountPoint = R.FString();
    const int32_t Count = R.Count(30);
    for (int32_t i = 0; i < Count; ++i) {
      FPakEntry E;
      E.Path = R.FString();
      E.Offset = R.U64();
      E.Size = R.U64();
      E.UncompressedSize = R.U64();
      E.Compression = R.U32();
      if (Version == 1)
        R.Skip(8);  // Timestamp
      R.Skip(20);   // SHA1
      if (Version >= 3) {
        if (E.Compression != 0) {
          const int32_t Blocks = R.Count(16);
          for (int32_t b = 0; b < Blocks; ++b) {
            const uint64_t Start = R.U64();
            const uint64_t End = R.U64();
            E.Blocks.push_back({ Start, End });
          }
        }
        E.Encrypted = R.U8() != 0;
        E.BlockSize = R.U32();
      }
      // The mount point is usually "../../../": paths are relative to the game root
      std::string Mount = MountPoint;
      while (Mount.rfind("../", 0) == 0)
        Mount = Mount.substr(3);
      E.Path = Mount + E.Path;
      Entries.push_back(std::move(E));
    }
  }
  catch (const FParseError& Ex) {
    Error = std::string("cannot read the .pak index: ") + Ex.what();
    return false;
  }
  return true;
}

uint64_t FPakFile::HeaderSize(const FPakEntry& E) const
{
  uint64_t Size = 8 + 8 + 8 + 4 + 20;  // Offset, size, uncompressed size, method, SHA1
  if (Version == 1)
    Size += 8;
  if (Version >= 3) {
    Size += 1 + 4;
    if (E.Compression != 0)
      Size += 4 + 16 * E.Blocks.size();
  }
  return Size;
}

bool FPakFile::Extract(const FPakEntry& E, std::vector<uint8_t>& Out, std::string& Error) const
{
  if (E.Encrypted) {
    Error = E.Path + " is encrypted (needs the game's AES key; not supported)";
    return false;
  }
  const uint64_t Data = E.Offset + HeaderSize(E);
  if (E.Compression == 0) {
    if (Data + E.Size > m_Data.size() || E.Size != E.UncompressedSize) {
      Error = E.Path + ": its data lies outside the .pak";
      return false;
    }
    Out.assign(m_Data.begin() + (ptrdiff_t)Data, m_Data.begin() + (ptrdiff_t)(Data + E.Size));
    return true;
  }
  if (E.Compression != 1) {
    Error = E.Path + ": unsupported compression method " + std::to_string(E.Compression) + " (only zlib is supported)";
    return false;
  }
  if (E.UncompressedSize > (1ull << 31)) {
    Error = E.Path + ": too large";
    return false;
  }
  Out.assign((size_t)E.UncompressedSize, 0);
  uint64_t Done = 0;
  for (const auto& [Start, End] : E.Blocks) {
    if (End < Start || End > m_Data.size()) {
      Error = E.Path + ": a compressed block lies outside the .pak";
      return false;
    }
    const uint64_t Want = (std::min)((uint64_t)(E.BlockSize ? E.BlockSize : E.UncompressedSize), E.UncompressedSize - Done);
    const int Got = stbi_zlib_decode_buffer((char*)Out.data() + Done, (int)Want, (const char*)m_Data.data() + Start, (int)(End - Start));
    if (Got < 0 || (uint64_t)Got != Want) {
      Error = E.Path + ": a zlib block failed to inflate";
      return false;
    }
    Done += (uint64_t)Got;
  }
  if (Done != E.UncompressedSize) {
    Error = E.Path + ": decompressed size does not match";
    return false;
  }
  return true;
}
