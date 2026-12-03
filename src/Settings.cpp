#include "Settings.h"

#include "Util.h"

#include <cstdlib>
#include <sstream>
#include <vector>

std::wstring FSettings::Path() { return util::Join(util::ExeDir(), L"pak_to_glb.ini"); }

void FSettings::Load()
{
  std::vector<uint8_t> Data;
  std::string E;
  if (!util::ReadFile(Path(), Data, E))
    return;
  std::istringstream In(std::string(Data.begin(), Data.end()));
  std::string Line;
  while (std::getline(In, Line)) {
    while (!Line.empty() && (Line.back() == '\r' || Line.back() == ' '))
      Line.pop_back();
    const size_t Eq = Line.find('=');
    if (Line.empty() || Line[0] == ';' || Line[0] == '#' || Eq == std::string::npos)
      continue;
    const std::string Key = Line.substr(0, Eq), Value = Line.substr(Eq + 1);
    if (Key == "copy_to_custom_models")
      CopyToCustomModels = Value == "1";
    else if (Key == "use_output_folder")
      UseOutputFolder = Value == "1";
    else if (Key == "output_folder")
      OutputFolder = util::Widen(Value);
    else if (Key == "max_texture_size") {
      const int V = atoi(Value.c_str());
      if (V == 0 || V == 1024 || V == 2048 || V == 4096)
        MaxTextureSize = V;
    }
    else if (Key == "window_w" || Key == "window_h") {
      const int V = atoi(Value.c_str());
      if (V >= (Key == "window_w" ? 480 : 320) && V <= 4000)  // A size saved by the older, smaller window is ignored
        (Key == "window_w" ? WindowW : WindowH) = V;
    }
  }
}

void FSettings::Save() const
{
  std::string S = "; Pak to GLB settings\n";
  S += "copy_to_custom_models=" + std::string(CopyToCustomModels ? "1" : "0") + "\n";
  S += "use_output_folder=" + std::string(UseOutputFolder ? "1" : "0") + "\n";
  S += "output_folder=" + util::Narrow(OutputFolder) + "\n";
  S += "max_texture_size=" + std::to_string(MaxTextureSize) + "\n";
  S += "window_w=" + std::to_string(WindowW) + "\n";
  S += "window_h=" + std::to_string(WindowH) + "\n";
  std::string E;
  util::WriteFile(Path(), S.data(), S.size(), E);
}
