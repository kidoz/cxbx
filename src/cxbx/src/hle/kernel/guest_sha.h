// Shared Xbox XcSHA operations extracted from kernel_emulation.cpp.
#pragma once

#include <cstdint>
#include <cstring>

namespace cxbx::kernel::sha
{
struct EmuSha1Context
{
    std::uint32_t State[5];
    std::uint64_t Count;
    std::uint8_t Buffer[64];
};

inline std::uint32_t EmuSha1RotateLeft(std::uint32_t Value, std::uint32_t Bits)
{
    return (Value << Bits) | (Value >> (32 - Bits));
}

inline void EmuSha1Transform(std::uint32_t State[5], const std::uint8_t Block[64])
{
    std::uint32_t W[80];

    for(int i = 0; i < 16; i++)
    {
        W[i] = ((std::uint32_t)Block[i * 4] << 24) |
               ((std::uint32_t)Block[i * 4 + 1] << 16) |
               ((std::uint32_t)Block[i * 4 + 2] << 8) |
               (std::uint32_t)Block[i * 4 + 3];
    }

    for(int i = 16; i < 80; i++)
    {
        W[i] = EmuSha1RotateLeft(W[i - 3] ^ W[i - 8] ^ W[i - 14] ^ W[i - 16], 1);
    }

    std::uint32_t A = State[0];
    std::uint32_t B = State[1];
    std::uint32_t C = State[2];
    std::uint32_t D = State[3];
    std::uint32_t E = State[4];

    for(int i = 0; i < 80; i++)
    {
        std::uint32_t F;
        std::uint32_t K;

        if(i < 20)
        {
            F = (B & C) | ((~B) & D);
            K = 0x5A827999;
        }
        else if(i < 40)
        {
            F = B ^ C ^ D;
            K = 0x6ED9EBA1;
        }
        else if(i < 60)
        {
            F = (B & C) | (B & D) | (C & D);
            K = 0x8F1BBCDC;
        }
        else
        {
            F = B ^ C ^ D;
            K = 0xCA62C1D6;
        }

        std::uint32_t Temp = EmuSha1RotateLeft(A, 5) + F + E + K + W[i];
        E = D;
        D = C;
        C = EmuSha1RotateLeft(B, 30);
        B = A;
        A = Temp;
    }

    State[0] += A;
    State[1] += B;
    State[2] += C;
    State[3] += D;
    State[4] += E;
}

inline void Initialize(EmuSha1Context* Context)
{
    Context->State[0] = 0x67452301;
    Context->State[1] = 0xEFCDAB89;
    Context->State[2] = 0x98BADCFE;
    Context->State[3] = 0x10325476;
    Context->State[4] = 0xC3D2E1F0;
    Context->Count = 0;
    std::memset(Context->Buffer, 0, sizeof(Context->Buffer));
}

inline void Update(EmuSha1Context* Context, const std::uint8_t* Input, std::uint32_t InputLength)
{
    std::uint32_t BufferIndex = (std::uint32_t)(Context->Count & 63);

    Context->Count += InputLength;

    for(std::uint32_t i = 0; i < InputLength; i++)
    {
        Context->Buffer[BufferIndex++] = Input[i];

        if(BufferIndex == sizeof(Context->Buffer))
        {
            EmuSha1Transform(Context->State, Context->Buffer);
            BufferIndex = 0;
        }
    }
}

inline void Final(EmuSha1Context* Context, std::uint8_t* Digest)
{
    std::uint64_t BitCount = Context->Count * 8;
    std::uint8_t Padding = 0x80;
    std::uint8_t Zero = 0;

    Update(Context, &Padding, 1);

    while((Context->Count & 63) != 56)
    {
        Update(Context, &Zero, 1);
    }

    std::uint8_t LengthBytes[8];
    for(int i = 0; i < 8; i++)
    {
        LengthBytes[7 - i] = (std::uint8_t)(BitCount >> (i * 8));
    }

    Update(Context, LengthBytes, sizeof(LengthBytes));

    for(int i = 0; i < 5; i++)
    {
        Digest[i * 4] = (std::uint8_t)(Context->State[i] >> 24);
        Digest[i * 4 + 1] = (std::uint8_t)(Context->State[i] >> 16);
        Digest[i * 4 + 2] = (std::uint8_t)(Context->State[i] >> 8);
        Digest[i * 4 + 3] = (std::uint8_t)Context->State[i];
    }
}

} // namespace cxbx::kernel::sha
