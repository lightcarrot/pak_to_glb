#pragma once
// Decodes one texture mip to RGBA8. Formats: PF_DXT1 (BC1), PF_DXT3 (BC2), PF_DXT5 (BC3), PF_BC4, PF_BC5,
// PF_B8G8R8A8, PF_R8G8B8A8, PF_G8. BC5 gives X in red and Y in green (blue 0): the caller rebuilds Z for normal maps.
#include <cstdint>
#include <string>
#include <vector>

namespace texdecode
{
  bool Supported(const std::string& PixelFormat);
  bool Decode(const std::string& PixelFormat, const uint8_t* Data, size_t Size, int Width, int Height,
              std::vector<uint8_t>& Rgba, std::string& Error);
}
