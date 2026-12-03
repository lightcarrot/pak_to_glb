#pragma once
// Small helpers: UTF-8 / UTF-16 conversion, whole-file I/O with wide paths, path pieces, lower-case.
#include <cstdint>
#include <string>
#include <vector>

namespace util
{
  std::wstring Widen(const std::string& Utf8);
  std::string  Narrow(const std::wstring& Wide);

  bool ReadFile(const std::wstring& Path, std::vector<uint8_t>& Out, std::string& Error);
  bool WriteFile(const std::wstring& Path, const void* Data, size_t Size, std::string& Error);
  bool FileExists(const std::wstring& Path);
  bool DirExists(const std::wstring& Path);
  bool MakeDirs(const std::wstring& Path);  // Creates every missing folder of Path

  std::wstring DirOf(const std::wstring& Path);       // Without the trailing separator
  std::wstring FileOf(const std::wstring& Path);      // Name with extension
  std::wstring StemOf(const std::wstring& Path);      // Name without extension
  std::wstring Join(const std::wstring& Dir, const std::wstring& Name);
  std::wstring ExeDir();

  std::string Lower(std::string S);
  bool EndsWith(const std::string& S, const std::string& Tail);
  std::string WithCommas(uint64_t N);  // 19620 -> "19,620"
}
