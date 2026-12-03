#include "Util.h"

#include <windows.h>
#include <shlobj.h>

#include <algorithm>
#include <cctype>

namespace util
{
  std::wstring Widen(const std::string& Utf8)
  {
    if (Utf8.empty())
      return std::wstring();
    const int N = MultiByteToWideChar(CP_UTF8, 0, Utf8.data(), (int)Utf8.size(), nullptr, 0);
    std::wstring W((size_t)N, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, Utf8.data(), (int)Utf8.size(), W.data(), N);
    return W;
  }

  std::string Narrow(const std::wstring& Wide)
  {
    if (Wide.empty())
      return std::string();
    const int N = WideCharToMultiByte(CP_UTF8, 0, Wide.data(), (int)Wide.size(), nullptr, 0, nullptr, nullptr);
    std::string S((size_t)N, '\0');
    WideCharToMultiByte(CP_UTF8, 0, Wide.data(), (int)Wide.size(), S.data(), N, nullptr, nullptr);
    return S;
  }

  static std::string LastError()
  {
    const DWORD E = GetLastError();
    wchar_t* Msg = nullptr;
    FormatMessageW(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS, nullptr, E, 0,
                   (LPWSTR)&Msg, 0, nullptr);
    std::string S = Msg ? Narrow(Msg) : ("error " + std::to_string(E));
    if (Msg)
      LocalFree(Msg);
    while (!S.empty() && (S.back() == '\n' || S.back() == '\r' || S.back() == '.'))
      S.pop_back();
    return S;
  }

  bool ReadFile(const std::wstring& Path, std::vector<uint8_t>& Out, std::string& Error)
  {
    HANDLE F = CreateFileW(Path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
    if (F == INVALID_HANDLE_VALUE) {
      Error = "cannot open " + Narrow(Path) + ": " + LastError();
      return false;
    }
    LARGE_INTEGER Size{};
    if (!GetFileSizeEx(F, &Size) || Size.QuadPart < 0 || Size.QuadPart > (2ll << 30)) {
      CloseHandle(F);
      Error = "cannot read " + Narrow(Path) + " (bad size or larger than 2 GB)";
      return false;
    }
    Out.resize((size_t)Size.QuadPart);
    size_t Done = 0;
    while (Done < Out.size()) {
      DWORD Chunk = (DWORD)(std::min)(Out.size() - Done, (size_t)(64u << 20));
      DWORD Read = 0;
      if (!::ReadFile(F, Out.data() + Done, Chunk, &Read, nullptr) || Read == 0) {
        Error = "cannot read " + Narrow(Path) + ": " + LastError();
        CloseHandle(F);
        return false;
      }
      Done += Read;
    }
    CloseHandle(F);
    return true;
  }

  bool WriteFile(const std::wstring& Path, const void* Data, size_t Size, std::string& Error)
  {
    // Written to a temporary name first, so a failed write never leaves half a file under the real name
    const std::wstring Tmp = Path + L".partial";
    HANDLE F = CreateFileW(Tmp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (F == INVALID_HANDLE_VALUE) {
      Error = "cannot create " + Narrow(Path) + ": " + LastError();
      return false;
    }
    size_t Done = 0;
    while (Done < Size) {
      DWORD Chunk = (DWORD)(std::min)(Size - Done, (size_t)(64u << 20));
      DWORD Wrote = 0;
      if (!::WriteFile(F, (const uint8_t*)Data + Done, Chunk, &Wrote, nullptr) || Wrote == 0) {
        Error = "cannot write " + Narrow(Path) + ": " + LastError();
        CloseHandle(F);
        DeleteFileW(Tmp.c_str());
        return false;
      }
      Done += Wrote;
    }
    CloseHandle(F);
    if (!MoveFileExW(Tmp.c_str(), Path.c_str(), MOVEFILE_REPLACE_EXISTING)) {
      Error = "cannot replace " + Narrow(Path) + ": " + LastError();
      DeleteFileW(Tmp.c_str());
      return false;
    }
    return true;
  }

  bool FileExists(const std::wstring& Path)
  {
    const DWORD A = GetFileAttributesW(Path.c_str());
    return A != INVALID_FILE_ATTRIBUTES && !(A & FILE_ATTRIBUTE_DIRECTORY);
  }

  bool DirExists(const std::wstring& Path)
  {
    const DWORD A = GetFileAttributesW(Path.c_str());
    return A != INVALID_FILE_ATTRIBUTES && (A & FILE_ATTRIBUTE_DIRECTORY);
  }

  bool MakeDirs(const std::wstring& Path)
  {
    if (DirExists(Path))
      return true;
    const int R = SHCreateDirectoryExW(nullptr, Path.c_str(), nullptr);
    return R == ERROR_SUCCESS || R == ERROR_ALREADY_EXISTS || R == ERROR_FILE_EXISTS;
  }

  std::wstring DirOf(const std::wstring& Path)
  {
    const size_t S = Path.find_last_of(L"\\/");
    return S == std::wstring::npos ? std::wstring(L".") : Path.substr(0, S);
  }

  std::wstring FileOf(const std::wstring& Path)
  {
    const size_t S = Path.find_last_of(L"\\/");
    return S == std::wstring::npos ? Path : Path.substr(S + 1);
  }

  std::wstring StemOf(const std::wstring& Path)
  {
    std::wstring F = FileOf(Path);
    const size_t D = F.find_last_of(L'.');
    return D == std::wstring::npos ? F : F.substr(0, D);
  }

  std::wstring Join(const std::wstring& Dir, const std::wstring& Name)
  {
    if (Dir.empty())
      return Name;
    if (Dir.back() == L'\\' || Dir.back() == L'/')
      return Dir + Name;
    return Dir + L"\\" + Name;
  }

  std::wstring ExeDir()
  {
    wchar_t Buf[MAX_PATH * 2] = {};
    GetModuleFileNameW(nullptr, Buf, (DWORD)(sizeof(Buf) / sizeof(Buf[0])));
    return DirOf(Buf);
  }

  std::string Lower(std::string S)
  {
    std::transform(S.begin(), S.end(), S.begin(), [](unsigned char C) { return (char)std::tolower(C); });
    return S;
  }

  bool EndsWith(const std::string& S, const std::string& Tail)
  {
    return S.size() >= Tail.size() && S.compare(S.size() - Tail.size(), Tail.size(), Tail) == 0;
  }

  std::string WithCommas(uint64_t N)
  {
    std::string S = std::to_string(N);
    for (int i = (int)S.size() - 3; i > 0; i -= 3)
      S.insert((size_t)i, ",");
    return S;
  }
}
