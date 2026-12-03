#pragma once
// Bounds-checked little-endian reader over a byte buffer. Every read past the end throws FParseError, so a damaged or
// unexpected file fails with a message instead of reading garbage.
#include <cstdint>
#include <cstring>
#include <stdexcept>
#include <string>

struct FParseError : std::runtime_error
{
  using std::runtime_error::runtime_error;
};

class FReader
{
public:
  FReader(const uint8_t* Data, size_t Size, size_t Pos = 0) : m_Data(Data), m_Size(Size), m_Pos(Pos)
  {
    if (Pos > Size)
      throw FParseError("start offset past the end of the data");
  }

  size_t Pos() const { return m_Pos; }
  size_t Size() const { return m_Size; }
  size_t Left() const { return m_Size - m_Pos; }
  const uint8_t* Data() const { return m_Data; }

  void Seek(size_t Pos)
  {
    if (Pos > m_Size)
      throw FParseError("seek to " + std::to_string(Pos) + " past the end (" + std::to_string(m_Size) + ")");
    m_Pos = Pos;
  }

  void Need(size_t N) const
  {
    if (N > m_Size - m_Pos)
      throw FParseError("read of " + std::to_string(N) + " bytes at offset " + std::to_string(m_Pos) + " runs past the end (" +
                        std::to_string(m_Size) + ")");
  }

  template <class T> T Get()
  {
    Need(sizeof(T));
    T V;
    memcpy(&V, m_Data + m_Pos, sizeof(T));
    m_Pos += sizeof(T);
    return V;
  }

  uint8_t  U8() { return Get<uint8_t>(); }
  uint16_t U16() { return Get<uint16_t>(); }
  int16_t  I16() { return Get<int16_t>(); }
  uint32_t U32() { return Get<uint32_t>(); }
  int32_t  I32() { return Get<int32_t>(); }
  int64_t  I64() { return Get<int64_t>(); }
  uint64_t U64() { return Get<uint64_t>(); }
  float    F32() { return Get<float>(); }
  bool     Bool32() { return U32() != 0; }  // UE's bool / UBOOL: 4 bytes

  const uint8_t* Bytes(size_t N)
  {
    Need(N);
    const uint8_t* P = m_Data + m_Pos;
    m_Pos += N;
    return P;
  }

  void Skip(size_t N)
  {
    Need(N);
    m_Pos += N;
  }

  // A TArray count. MinElementSize guards against a garbage count asking for more data than there is
  int32_t Count(size_t MinElementSize = 1)
  {
    const int32_t N = I32();
    if (N < 0 || (MinElementSize && (size_t)N > Left() / MinElementSize))
      throw FParseError("bad array count " + std::to_string(N) + " at offset " + std::to_string(m_Pos - 4));
    return N;
  }

  // FString: positive length = ANSI bytes, negative = UTF-16 code units; both include the terminator. Returned as UTF-8
  std::string FString()
  {
    const int32_t N = I32();
    if (N == 0)
      return std::string();
    if (N > 0) {
      if (N > (1 << 20))
        throw FParseError("string too long at offset " + std::to_string(m_Pos - 4));
      const uint8_t* P = Bytes((size_t)N);
      std::string S((const char*)P, (size_t)N);
      while (!S.empty() && S.back() == '\0')
        S.pop_back();
      return S;
    }
    if (N < -(1 << 20))
      throw FParseError("string too long at offset " + std::to_string(m_Pos - 4));
    const size_t Units = (size_t)(-(int64_t)N);
    const uint8_t* P = Bytes(Units * 2);
    std::string S;
    for (size_t i = 0; i < Units; ++i) {
      uint32_t C = (uint32_t)P[i * 2] | ((uint32_t)P[i * 2 + 1] << 8);
      if (C == 0)
        break;
      if (C >= 0xD800 && C <= 0xDBFF && i + 1 < Units) {  // Surrogate pair
        const uint32_t Lo = (uint32_t)P[(i + 1) * 2] | ((uint32_t)P[(i + 1) * 2 + 1] << 8);
        if (Lo >= 0xDC00 && Lo <= 0xDFFF) {
          C = 0x10000 + ((C - 0xD800) << 10) + (Lo - 0xDC00);
          ++i;
        }
      }
      if (C < 0x80)
        S += (char)C;
      else if (C < 0x800) {
        S += (char)(0xC0 | (C >> 6));
        S += (char)(0x80 | (C & 0x3F));
      }
      else if (C < 0x10000) {
        S += (char)(0xE0 | (C >> 12));
        S += (char)(0x80 | ((C >> 6) & 0x3F));
        S += (char)(0x80 | (C & 0x3F));
      }
      else {
        S += (char)(0xF0 | (C >> 18));
        S += (char)(0x80 | ((C >> 12) & 0x3F));
        S += (char)(0x80 | ((C >> 6) & 0x3F));
        S += (char)(0x80 | (C & 0x3F));
      }
    }
    return S;
  }

private:
  const uint8_t* m_Data;
  size_t m_Size;
  size_t m_Pos;
};
