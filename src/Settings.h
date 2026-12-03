#pragma once
// The app's choices, kept in pak_to_glb.ini next to the exe (key=value lines, UTF-8).
#include <string>

struct FSettings
{
  bool CopyToCustomModels = true;
  bool UseOutputFolder = false;     // false: the .glb goes next to the .pak
  std::wstring OutputFolder;        // Used when UseOutputFolder
  int MaxTextureSize = 2048;        // 1024, 2048, 4096, or 0 = full size
  int WindowW = 720, WindowH = 480; // Client size in logical pixels (times the DPI scale on screen)

  void Load();
  void Save() const;
  static std::wstring Path();
};
