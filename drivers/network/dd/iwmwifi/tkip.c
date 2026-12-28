/*
 * PROJECT:     LinOS NT Intel wireless driver
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Receiving TKIP group frames, IEEE 802.11 clause 12.5.2
 *
 * Access points in WPA/WPA2 mixed mode protect broadcasts with TKIP although
 * the station itself uses CCMP. Only that direction is needed, so there is no
 * sending here and no use of TKIP for unicast frames.
 */

#include "tkip.h"
#include <string.h>

/* The AES S-box times 2 (high byte) and times 3 (low byte) */
static const unsigned short TkipSbox[256] =
{
    0xc6a5, 0xf884, 0xee99, 0xf68d, 0xff0d, 0xd6bd, 0xdeb1, 0x9154,
    0x6050, 0x0203, 0xcea9, 0x567d, 0xe719, 0xb562, 0x4de6, 0xec9a,
    0x8f45, 0x1f9d, 0x8940, 0xfa87, 0xef15, 0xb2eb, 0x8ec9, 0xfb0b,
    0x41ec, 0xb367, 0x5ffd, 0x45ea, 0x23bf, 0x53f7, 0xe496, 0x9b5b,
    0x75c2, 0xe11c, 0x3dae, 0x4c6a, 0x6c5a, 0x7e41, 0xf502, 0x834f,
    0x685c, 0x51f4, 0xd134, 0xf908, 0xe293, 0xab73, 0x6253, 0x2a3f,
    0x080c, 0x9552, 0x4665, 0x9d5e, 0x3028, 0x37a1, 0x0a0f, 0x2fb5,
    0x0e09, 0x2436, 0x1b9b, 0xdf3d, 0xcd26, 0x4e69, 0x7fcd, 0xea9f,
    0x121b, 0x1d9e, 0x5874, 0x342e, 0x362d, 0xdcb2, 0xb4ee, 0x5bfb,
    0xa4f6, 0x764d, 0xb761, 0x7dce, 0x527b, 0xdd3e, 0x5e71, 0x1397,
    0xa6f5, 0xb968, 0x0000, 0xc12c, 0x4060, 0xe31f, 0x79c8, 0xb6ed,
    0xd4be, 0x8d46, 0x67d9, 0x724b, 0x94de, 0x98d4, 0xb0e8, 0x854a,
    0xbb6b, 0xc52a, 0x4fe5, 0xed16, 0x86c5, 0x9ad7, 0x6655, 0x1194,
    0x8acf, 0xe910, 0x0406, 0xfe81, 0xa0f0, 0x7844, 0x25ba, 0x4be3,
    0xa2f3, 0x5dfe, 0x80c0, 0x058a, 0x3fad, 0x21bc, 0x7048, 0xf104,
    0x63df, 0x77c1, 0xaf75, 0x4263, 0x2030, 0xe51a, 0xfd0e, 0xbf6d,
    0x814c, 0x1814, 0x2635, 0xc32f, 0xbee1, 0x35a2, 0x88cc, 0x2e39,
    0x9357, 0x55f2, 0xfc82, 0x7a47, 0xc8ac, 0xbae7, 0x322b, 0xe695,
    0xc0a0, 0x1998, 0x9ed1, 0xa37f, 0x4466, 0x547e, 0x3bab, 0x0b83,
    0x8cca, 0xc729, 0x6bd3, 0x283c, 0xa779, 0xbce2, 0x161d, 0xad76,
    0xdb3b, 0x6456, 0x744e, 0x141e, 0x92db, 0x0c0a, 0x486c, 0xb8e4,
    0x9f5d, 0xbd6e, 0x43ef, 0xc4a6, 0x39a8, 0x31a4, 0xd337, 0xf28b,
    0xd532, 0x8b43, 0x6e59, 0xdab7, 0x018c, 0xb164, 0x9cd2, 0x49e0,
    0xd8b4, 0xacfa, 0xf307, 0xcf25, 0xcaaf, 0xf48e, 0x47e9, 0x1018,
    0x6fd5, 0xf088, 0x4a6f, 0x5c72, 0x3824, 0x57f1, 0x73c7, 0x9751,
    0xcb23, 0xa17c, 0xe89c, 0x3e21, 0x96dd, 0x61dc, 0x0d86, 0x0f85,
    0xe090, 0x7c42, 0x71c4, 0xccaa, 0x90d8, 0x0605, 0xf701, 0x1c12,
    0xc2a3, 0x6a5f, 0xaef9, 0x69d0, 0x1791, 0x9958, 0x3a27, 0x27b9,
    0xd938, 0xeb13, 0x2bb3, 0x2233, 0xd2bb, 0xa970, 0x0789, 0x33a7,
    0x2db6, 0x3c22, 0x1592, 0xc920, 0x8749, 0xaaff, 0x5078, 0xa57a,
    0x038f, 0x59f8, 0x0980, 0x1a17, 0x65da, 0xd731, 0x84c6, 0xd0b8,
    0x82c3, 0x29b0, 0x5a77, 0x1e11, 0x7bcb, 0xa8fc, 0x6dd6, 0x2c3a,
};

static unsigned short
TkipS(unsigned short v)
{
    unsigned short h = TkipSbox[v >> 8];

    return (unsigned short)(TkipSbox[v & 0xff] ^ (unsigned short)((h << 8) | (h >> 8)));
}

static unsigned short
TkipGet16(const unsigned char *p)
{
    return (unsigned short)(p[0] | (p[1] << 8));
}

static unsigned short
TkipRor1(unsigned short v)
{
    return (unsigned short)((v >> 1) | (v << 15));
}

void
TkipMix(const unsigned char Tk[16], const unsigned char Ta[6], unsigned int Iv32, unsigned short Iv16,
        unsigned char Seed[16])
{
    unsigned short P[6];
    unsigned int i;

    /* Phase 1 */
    P[0] = (unsigned short)Iv32;
    P[1] = (unsigned short)(Iv32 >> 16);
    P[2] = TkipGet16(Ta);
    P[3] = TkipGet16(Ta + 2);
    P[4] = TkipGet16(Ta + 4);
    for (i = 0; i < 8; i++)
    {
        unsigned int j = 2 * (i & 1);

        P[0] = (unsigned short)(P[0] + TkipS(P[4] ^ TkipGet16(Tk + j)));
        P[1] = (unsigned short)(P[1] + TkipS(P[0] ^ TkipGet16(Tk + 4 + j)));
        P[2] = (unsigned short)(P[2] + TkipS(P[1] ^ TkipGet16(Tk + 8 + j)));
        P[3] = (unsigned short)(P[3] + TkipS(P[2] ^ TkipGet16(Tk + 12 + j)));
        P[4] = (unsigned short)(P[4] + TkipS(P[3] ^ TkipGet16(Tk + j)) + i);
    }

    /* Phase 2 */
    P[5] = (unsigned short)(P[4] + Iv16);
    P[0] = (unsigned short)(P[0] + TkipS(P[5] ^ TkipGet16(Tk)));
    P[1] = (unsigned short)(P[1] + TkipS(P[0] ^ TkipGet16(Tk + 2)));
    P[2] = (unsigned short)(P[2] + TkipS(P[1] ^ TkipGet16(Tk + 4)));
    P[3] = (unsigned short)(P[3] + TkipS(P[2] ^ TkipGet16(Tk + 6)));
    P[4] = (unsigned short)(P[4] + TkipS(P[3] ^ TkipGet16(Tk + 8)));
    P[5] = (unsigned short)(P[5] + TkipS(P[4] ^ TkipGet16(Tk + 10)));
    P[0] = (unsigned short)(P[0] + TkipRor1(P[5] ^ TkipGet16(Tk + 12)));
    P[1] = (unsigned short)(P[1] + TkipRor1(P[0] ^ TkipGet16(Tk + 14)));
    P[2] = (unsigned short)(P[2] + TkipRor1(P[1]));
    P[3] = (unsigned short)(P[3] + TkipRor1(P[2]));
    P[4] = (unsigned short)(P[4] + TkipRor1(P[3]));
    P[5] = (unsigned short)(P[5] + TkipRor1(P[4]));

    Seed[0] = (unsigned char)(Iv16 >> 8);
    Seed[1] = (unsigned char)(((Iv16 >> 8) | 0x20) & 0x7f);
    Seed[2] = (unsigned char)Iv16;
    Seed[3] = (unsigned char)((P[5] ^ TkipGet16(Tk)) >> 1);
    for (i = 0; i < 6; i++)
    {
        Seed[4 + 2 * i] = (unsigned char)P[i];
        Seed[5 + 2 * i] = (unsigned char)(P[i] >> 8);
    }
}

void
TkipRc4(const unsigned char Seed[16], unsigned char *Data, unsigned int Length)
{
    unsigned char s[256], t;
    unsigned int i, j, n;

    for (i = 0; i < 256; i++)
        s[i] = (unsigned char)i;
    for (i = j = 0; i < 256; i++)
    {
        j = (j + s[i] + Seed[i & 15]) & 0xff;
        t = s[i]; s[i] = s[j]; s[j] = t;
    }
    for (n = i = j = 0; n < Length; n++)
    {
        i = (i + 1) & 0xff;
        j = (j + s[i]) & 0xff;
        t = s[i]; s[i] = s[j]; s[j] = t;
        Data[n] ^= s[(s[i] + s[j]) & 0xff];
    }
}

unsigned int
TkipCrc(const unsigned char *Data, unsigned int Length)
{
    unsigned int Crc = 0xffffffff, Bit;

    while (Length--)
    {
        Crc ^= *Data++;
        for (Bit = 0; Bit < 8; Bit++)
            Crc = (Crc >> 1) ^ (Crc & 1 ? 0xedb88320 : 0);
    }
    return ~Crc;
}

static unsigned int
TkipGet32(const unsigned char *p)
{
    return p[0] | ((unsigned int)p[1] << 8) | ((unsigned int)p[2] << 16) | ((unsigned int)p[3] << 24);
}

#define ROL(v, n) (((v) << (n)) | ((v) >> (32 - (n))))

static void
TkipMichaelBlock(unsigned int *l, unsigned int *r, unsigned int Word)
{
    *l ^= Word;
    *r ^= ROL(*l, 17); *l += *r;
    *r ^= ((*l & 0xff00ff00) >> 8) | ((*l & 0x00ff00ff) << 8); *l += *r;
    *r ^= ROL(*l, 3); *l += *r;
    *r ^= ROL(*l, 30); *l += *r;
}

/* Header is null or the 16 bytes before the data; the data may have any length */
void
TkipMichael(const unsigned char Key[8], const unsigned char *Header, const unsigned char *Data, unsigned int Length,
            unsigned char Mic[8])
{
    unsigned int l = TkipGet32(Key), r = TkipGet32(Key + 4), i;
    unsigned char Last[4] = { 0, 0, 0, 0 };

    for (i = 0; Header && i < 16; i += 4)
        TkipMichaelBlock(&l, &r, TkipGet32(Header + i));
    for (; Length >= 4; Length -= 4, Data += 4)
        TkipMichaelBlock(&l, &r, TkipGet32(Data));
    for (i = 0; i < Length; i++)
        Last[i] = Data[i];
    Last[Length] = 0x5a;
    TkipMichaelBlock(&l, &r, TkipGet32(Last));
    TkipMichaelBlock(&l, &r, 0);
    for (i = 0; i < 4; i++)
    {
        Mic[i] = (unsigned char)(l >> (8 * i));
        Mic[4 + i] = (unsigned char)(r >> (8 * i));
    }
}

/*
 * Decrypts a complete group frame in place and moves the data to where the
 * TKIP header was. Returns the length of the data, or -1 if it is not genuine.
 */
int
TkipDecryptGroup(const unsigned char Tk[16], const unsigned char MicKey[8], const unsigned char *Frame,
                 unsigned int HeaderLength, unsigned char *Body, unsigned int Length, unsigned long long *Tsc)
{
    unsigned char Seed[16], Header[16], Mic[8], Difference = 0;
    unsigned int Iv32, i;
    unsigned short Iv16;

    /* 8 bytes of header, 8 of MIC, 4 of ICV; a sender never splits group frames */
    if (HeaderLength < 24 || Length < 20 || !(Body[3] & 0x20) || (Frame[1] & 0x04) || (Frame[22] & 0x0f))
        return -1;
    Iv16 = (unsigned short)((Body[0] << 8) | Body[2]);
    Iv32 = TkipGet32(Body + 4);
    *Tsc = ((unsigned long long)Iv32 << 16) | Iv16;

    TkipMix(Tk, Frame + 10, Iv32, Iv16, Seed);
    TkipRc4(Seed, Body + 8, Length - 8);
    if (TkipCrc(Body + 8, Length - 12) != TkipGet32(Body + Length - 4))
        return -1;

    memcpy(Header, Frame + 4, 6);           /* destination */
    memcpy(Header + 6, Frame + 16, 6);      /* source, from an access point */
    memset(Header + 12, 0, 4);
    if (Frame[0] & 0x80)
        Header[12] = Frame[24] & 0x0f;
    TkipMichael(MicKey, Header, Body + 8, Length - 20, Mic);
    for (i = 0; i < 8; i++)
        Difference |= Mic[i] ^ Body[Length - 12 + i];
    if (Difference)
        return -1;

    memmove(Body, Body + 8, Length - 20);
    return (int)(Length - 20);
}
