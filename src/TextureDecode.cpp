#include "TextureDecode.h"

#include <cstring>

namespace texdecode
{
  namespace
  {
    void Color565(uint16_t C, uint8_t* Out)
    {
      const int R = (C >> 11) & 31, G = (C >> 5) & 63, B = C & 31;
      Out[0] = (uint8_t)((R << 3) | (R >> 2));
      Out[1] = (uint8_t)((G << 2) | (G >> 4));
      Out[2] = (uint8_t)((B << 3) | (B >> 2));
      Out[3] = 255;
    }

    // The colour part of a BC1/2/3 block into 16 RGBA texels. Bc1 selects the 3-colour + transparent mode when c0 <= c1
    void ColorBlock(const uint8_t* B, uint8_t Out[16][4], bool Bc1)
    {
      uint16_t C0, C1;
      uint32_t Bits;
      memcpy(&C0, B, 2);
      memcpy(&C1, B + 2, 2);
      memcpy(&Bits, B + 4, 4);
      uint8_t P[4][4];
      Color565(C0, P[0]);
      Color565(C1, P[1]);
      if (!Bc1 || C0 > C1) {
        for (int k = 0; k < 3; ++k) {
          P[2][k] = (uint8_t)((2 * P[0][k] + P[1][k] + 1) / 3);
          P[3][k] = (uint8_t)((P[0][k] + 2 * P[1][k] + 1) / 3);
        }
        P[2][3] = P[3][3] = 255;
      }
      else {
        for (int k = 0; k < 3; ++k) {
          P[2][k] = (uint8_t)((P[0][k] + P[1][k]) / 2);
          P[3][k] = 0;
        }
        P[2][3] = 255;
        P[3][3] = 0;
      }
      for (int i = 0; i < 16; ++i)
        memcpy(Out[i], P[(Bits >> (2 * i)) & 3], 4);
    }

    // A BC4 / BC3-alpha block: two endpoints and 16 3-bit selectors
    void AlphaBlock(const uint8_t* B, uint8_t Out[16])
    {
      const int A0 = B[0], A1 = B[1];
      int P[8];
      P[0] = A0;
      P[1] = A1;
      if (A0 > A1)
        for (int k = 1; k < 7; ++k)
          P[k + 1] = ((7 - k) * A0 + k * A1 + 3) / 7;
      else {
        for (int k = 1; k < 5; ++k)
          P[k + 1] = ((5 - k) * A0 + k * A1 + 2) / 5;
        P[6] = 0;
        P[7] = 255;
      }
      uint64_t Bits = 0;
      for (int k = 0; k < 6; ++k)
        Bits |= (uint64_t)B[2 + k] << (8 * k);
      for (int i = 0; i < 16; ++i)
        Out[i] = (uint8_t)P[(Bits >> (3 * i)) & 7];
    }

    int BlockBytes(const std::string& F)
    {
      if (F == "PF_DXT1" || F == "PF_BC4")
        return 8;
      if (F == "PF_DXT3" || F == "PF_DXT5" || F == "PF_BC5")
        return 16;
      return 0;
    }
  }

  bool Supported(const std::string& F)
  {
    return BlockBytes(F) || F == "PF_B8G8R8A8" || F == "PF_R8G8B8A8" || F == "PF_G8";
  }

  bool Decode(const std::string& F, const uint8_t* Data, size_t Size, int W, int H, std::vector<uint8_t>& Rgba, std::string& Error)
  {
    if (W <= 0 || H <= 0 || W > 16384 || H > 16384) {
      Error = "bad texture size";
      return false;
    }
    Rgba.assign((size_t)W * H * 4, 255);
    if (const int Bytes = BlockBytes(F)) {
      const int Bw = (W + 3) / 4, Bh = (H + 3) / 4;
      if ((size_t)Bw * Bh * Bytes > Size) {
        Error = F + " data is smaller than " + std::to_string(W) + "x" + std::to_string(H) + " needs";
        return false;
      }
      uint8_t Texels[16][4];
      for (int by = 0; by < Bh; ++by)
        for (int bx = 0; bx < Bw; ++bx) {
          const uint8_t* B = Data + ((size_t)by * Bw + bx) * Bytes;
          if (F == "PF_DXT1")
            ColorBlock(B, Texels, true);
          else if (F == "PF_DXT3") {
            ColorBlock(B + 8, Texels, false);
            for (int i = 0; i < 16; ++i) {
              const int A = (B[i / 2] >> ((i & 1) * 4)) & 15;
              Texels[i][3] = (uint8_t)(A * 17);
            }
          }
          else if (F == "PF_DXT5") {
            ColorBlock(B + 8, Texels, false);
            uint8_t A[16];
            AlphaBlock(B, A);
            for (int i = 0; i < 16; ++i)
              Texels[i][3] = A[i];
          }
          else if (F == "PF_BC4") {
            uint8_t R[16];
            AlphaBlock(B, R);
            for (int i = 0; i < 16; ++i) {
              Texels[i][0] = Texels[i][1] = Texels[i][2] = R[i];
              Texels[i][3] = 255;
            }
          }
          else {  // PF_BC5: red, green
            uint8_t R[16], G[16];
            AlphaBlock(B, R);
            AlphaBlock(B + 8, G);
            for (int i = 0; i < 16; ++i) {
              Texels[i][0] = R[i];
              Texels[i][1] = G[i];
              Texels[i][2] = 0;
              Texels[i][3] = 255;
            }
          }
          for (int i = 0; i < 16; ++i) {
            const int x = bx * 4 + (i & 3), y = by * 4 + (i >> 2);
            if (x < W && y < H)
              memcpy(&Rgba[((size_t)y * W + x) * 4], Texels[i], 4);
          }
        }
      return true;
    }
    const size_t Pixels = (size_t)W * H;
    if (F == "PF_B8G8R8A8" || F == "PF_R8G8B8A8") {
      if (Size < Pixels * 4) {
        Error = F + " data is too small";
        return false;
      }
      const bool Swap = F == "PF_B8G8R8A8";
      for (size_t i = 0; i < Pixels; ++i) {
        const uint8_t* S = Data + i * 4;
        uint8_t* D = &Rgba[i * 4];
        D[0] = Swap ? S[2] : S[0];
        D[1] = S[1];
        D[2] = Swap ? S[0] : S[2];
        D[3] = S[3];
      }
      return true;
    }
    if (F == "PF_G8") {
      if (Size < Pixels) {
        Error = F + " data is too small";
        return false;
      }
      for (size_t i = 0; i < Pixels; ++i) {
        Rgba[i * 4] = Rgba[i * 4 + 1] = Rgba[i * 4 + 2] = Data[i];
        Rgba[i * 4 + 3] = 255;
      }
      return true;
    }
    Error = "unsupported pixel format " + F;
    return false;
  }
}
