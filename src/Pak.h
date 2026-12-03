#pragma once
// Unreal Engine 4 .pak reader for the versions UE 4.10 writes (Sea of Thieves: version 3).
//
// Layout (UE 4.10 IPlatformFilePak.h): the file ends with a 44-byte FPakInfo (magic 0x5A6F12E1, version, index offset,
// index size, SHA1). The index is the mount point (FString), the entry count, then per entry its path (FString) and an
// FPakEntry: offset, size, uncompressed size, compression method, [timestamp: version 1], SHA1, [version 3: compression
// blocks, encrypted flag, block size]. Each file's data is preceded by a copy of its FPakEntry. Compressed blocks (zlib)
// hold absolute file offsets in version 3. Encrypted entries and an encrypted index are not supported (they need the
// game's AES key).
#include <cstdint>
#include <string>
#include <vector>

struct FPakEntry
{
  std::string Path;              // Mount point + file name, e.g. "Athena/Content/Models/Props/Weapons/x.uasset"
  uint64_t Offset = 0;           // Where the entry's own header copy starts
  uint64_t Size = 0;             // Bytes on disk (compressed size)
  uint64_t UncompressedSize = 0;
  uint32_t Compression = 0;      // 0 none, 1 zlib
  bool     Encrypted = false;
  uint32_t BlockSize = 0;
  std::vector<std::pair<uint64_t, uint64_t>> Blocks;  // Compressed [start, end) per block
};

class FPakFile
{
public:
  bool Open(const std::wstring& Path, std::string& Error);
  bool Extract(const FPakEntry& Entry, std::vector<uint8_t>& Out, std::string& Error) const;

  int Version = 0;
  std::string MountPoint;
  std::vector<FPakEntry> Entries;
  uint64_t FileSize() const { return m_Data.size(); }

private:
  std::vector<uint8_t> m_Data;
  uint64_t HeaderSize(const FPakEntry& Entry) const;
};
