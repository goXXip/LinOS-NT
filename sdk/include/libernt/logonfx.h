/*
 * PROJECT:     LinOS NT
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Moving background of the sign-in screen, the desktop and Setup: the northern lights and the ring of light of the boot screen
 * COPYRIGHT:   Copyright 2026 LinOS contributors
 *
 * The soft part of the picture is computed for one pixel in sixteen and enlarged; stars, sparks and the ring around
 * the account picture are drawn in full. Nothing here depends on the system, so the file also builds on a host.
 */

#pragma once

#include <math.h>
#include <stdlib.h>
#include <string.h>

#define LFX_CELL        4
#define LFX_RIBBONS     3
#define LFX_SPARKS      56
#define LFX_STARS       110
#define LFX_RIPPLES     6
#define LFX_TRAIL       20
#define LFX_RIPPLE_MS   1900
#define LFX_TRAIL_MS    900

struct LogonFxView
{
    unsigned Time;              /* milliseconds, the same clock for every call */
    int CenterX, CenterY;       /* of the account picture */
    int Radius;                 /* of the ring in pixels, 0 for no ring */
    float Power;                /* 0 calm, 1 while the account signs in */
    const unsigned *Base;       /* a picture to draw on, or NULL for the night sky */
};

class LogonFx
{
    typedef unsigned Pixel;
    typedef unsigned char Byte;

    struct Point
    {
        int X, Y;
        unsigned Born;
        bool Used;
    };

    int Width = 0, Height = 0, CellsX = 0, CellsY = 0;
    float Scale = 1.0f;
    Byte *Memory = NULL;
    Pixel *Sky = NULL;          /* one per row */
    Pixel *Cells = NULL;
    Pixel *RowA = NULL, *RowB = NULL;
    float *Ribbon = NULL;
    int RingSize = 0, RingRadius = 0;
    int MarkSize = 0;
    Byte *Mark = NULL;          /* red, green, blue, cover */
    unsigned short *RingAngle = NULL, *RingDistance = NULL;
    short Sine[1024];
    Byte Bell[257];
    Byte Palette[1024][3];
    Point Ripples[LFX_RIPPLES];
    Point Trail[LFX_TRAIL];
    int NextRipple = 0, NextTrail = 0;

    static int Low(int a, int b) { return a < b ? a : b; }
    static int High(int a, int b) { return a > b ? a : b; }

    float Wave(float Turns) const
    {
        return Sine[(int)floorf(Turns * 1024.0f) & 1023] / 16384.0f;
    }

    int Bump(int Distance, int Reach) const
    {
        return Distance < Reach ? Bell[Distance * 256 / Reach] : 0;
    }

    static Pixel Add(Pixel a, Pixel b)
    {
        Pixel Even = (a & 0x00FF00FF) + (b & 0x00FF00FF), Odd = ((a >> 8) & 0xFF) + ((b >> 8) & 0xFF);

        if (Even & 0x0000FF00)
            Even |= 0x000000FF;
        if (Even & 0xFF000000)
            Even |= 0x00FF0000;
        if (Odd > 255)
            Odd = 255;
        return (Even & 0x00FF00FF) | (Odd << 8);
    }

    static Pixel Shade(const Byte *Color, int Amount)
    {
        return ((Pixel)(Color[0] * Amount / 255) << 16) | ((Pixel)(Color[1] * Amount / 255) << 8) |
               (Pixel)(Color[2] * Amount / 255);
    }

    void Spark(Pixel *Frame, float X, float Y, float Reach, const Byte *Color, int Power) const
    {
        int Left = High((int)(X - Reach), 0), Right = Low((int)(X + Reach) + 1, Width - 1);
        int Top = High((int)(Y - Reach), 0), Bottom = Low((int)(Y + Reach) + 1, Height - 1);
        float Unit = 256.0f / (Reach * Reach);
        int x, y;

        for (y = Top; y <= Bottom; y++)
        {
            for (x = Left; x <= Right; x++)
            {
                float dx = x + 0.5f - X, dy = y + 0.5f - Y;
                int Far = (int)((dx * dx + dy * dy) * Unit), Amount;
                Byte Light[3];

                if (Far >= 256)
                    continue;
                /* Bell over the squared distance; the heart is white */
                Amount = (256 - Far) * (256 - Far) / 257 * Power / 255;
                Light[0] = (Byte)(Color[0] + (255 - Color[0]) * Amount / 255);
                Light[1] = (Byte)(Color[1] + (255 - Color[1]) * Amount / 255);
                Light[2] = (Byte)(Color[2] + (255 - Color[2]) * Amount / 255);
                Frame[(size_t)y * Width + x] = Add(Frame[(size_t)y * Width + x], Shade(Light, Amount));
            }
        }
    }

    void DrawCells(const LogonFxView &View)
    {
        const float Seconds = View.Time / 1000.0f, Tall = Height * (0.085f + 0.035f * View.Power);
        /* In 1/16 pixels: whole pixels would leave teeth on the edges */
        const int Above = High((int)(Height * 0.72f), 64), Below = High((int)(Height * 4.3f), 128);
        const int Strength = 96 + (int)(36 * View.Power);
        int RippleAt[LFX_RIPPLES], RipplePower[LFX_RIPPLES], TrailPower[LFX_TRAIL];
        int x, y, i, k;

        for (k = 0; k < LFX_RIBBONS; k++)
        {
            for (x = 0; x < CellsX; x++)
            {
                float u = (float)x / CellsX;

                Ribbon[k * CellsX + x] = Height * (0.56f + 0.105f * k) +
                    Tall * (Wave(u * (0.75f + 0.3f * k) + Seconds * (0.040f + 0.011f * k) + 0.33f * k) +
                            0.45f * Wave(u * 2.1f - Seconds * (0.055f + 0.013f * k) + 0.17f * k));
            }
        }
        for (i = 0; i < LFX_RIPPLES; i++)
        {
            unsigned Age = View.Time - Ripples[i].Born;

            RipplePower[i] = Ripples[i].Used && Age < LFX_RIPPLE_MS ? (int)(120 * (LFX_RIPPLE_MS - Age) / LFX_RIPPLE_MS) : 0;
            RippleAt[i] = View.Radius + (int)(Age * Scale * 0.42f);
        }
        for (i = 0; i < LFX_TRAIL; i++)
        {
            unsigned Age = View.Time - Trail[i].Born;

            TrailPower[i] = Trail[i].Used && Age < LFX_TRAIL_MS ? (int)(30 * (LFX_TRAIL_MS - Age) / LFX_TRAIL_MS) : 0;
        }

        for (y = 0; y < CellsY; y++)
        {
            const int At = y * LFX_CELL;
            Pixel *Row = Cells + (size_t)y * CellsX;

            for (x = 0; x < CellsX; x++)
            {
                int Light[3] = { 0, 0, 0 }, Amount;

                for (k = 0; k < LFX_RIBBONS; k++)
                {
                    int Offset = At * 16 - (int)(Ribbon[k * CellsX + x] * 16.0f);

                    /* Sharp above, a long veil below */
                    Amount = Offset < 0 ? Bump(-Offset, Above) : Bump(Offset, Below);
                    if (Amount)
                    {
                        const Byte *Color = Palette[(x * 620 / CellsX + k * 210 + View.Time / 24) & 1023];

                        Amount = Amount * Strength / 255;
                        Light[0] += Color[0] * Amount;
                        Light[1] += Color[1] * Amount;
                        Light[2] += Color[2] * Amount;
                    }
                }
                Row[x] = ((Pixel)Low(Light[0] / 255, 255) << 16) | ((Pixel)Low(Light[1] / 255, 255) << 8) |
                         (Pixel)Low(Light[2] / 255, 255);
            }
        }

        for (i = 0; i < LFX_RIPPLES; i++)
        {
            const int Band = High((int)(34 * Scale), 8), Outer = RippleAt[i] + Band, Inner = RippleAt[i] - Band;

            if (!RipplePower[i])
                continue;
            for (y = High((Ripples[i].Y - Outer) / LFX_CELL, 0); y <= Low((Ripples[i].Y + Outer) / LFX_CELL, CellsY - 1); y++)
            {
                for (x = High((Ripples[i].X - Outer) / LFX_CELL, 0); x <= Low((Ripples[i].X + Outer) / LFX_CELL, CellsX - 1); x++)
                {
                    int dx = x * LFX_CELL - Ripples[i].X, dy = y * LFX_CELL - Ripples[i].Y, Square = dx * dx + dy * dy;

                    if (Square >= Outer * Outer || (Inner > 0 && Square <= Inner * Inner))
                        continue;
                    Cells[(size_t)y * CellsX + x] =
                        Add(Cells[(size_t)y * CellsX + x],
                            Shade(Palette[(x * 900 / CellsX + View.Time / 6 + i * 170) & 1023],
                                  Bump(abs((int)sqrtf((float)Square) - RippleAt[i]), Band) * RipplePower[i] / 255));
                }
            }
        }

        /* A light follows the pointer */
        for (i = 0; i < LFX_TRAIL; i++)
        {
            const int Reach = High((int)(120 * Scale), 16);

            if (!TrailPower[i])
                continue;
            for (y = High((Trail[i].Y - Reach) / LFX_CELL, 0); y <= Low((Trail[i].Y + Reach) / LFX_CELL, CellsY - 1); y++)
            {
                for (x = High((Trail[i].X - Reach) / LFX_CELL, 0); x <= Low((Trail[i].X + Reach) / LFX_CELL, CellsX - 1); x++)
                {
                    int dx = x * LFX_CELL - Trail[i].X, dy = y * LFX_CELL - Trail[i].Y;
                    int Far = (dx * dx + dy * dy) / High(Reach * Reach / 256, 1);

                    if (Far < 256)
                        Cells[(size_t)y * CellsX + x] =
                            Add(Cells[(size_t)y * CellsX + x],
                                Shade(Palette[(View.Time / 5 + i * 20) & 1023], (256 - Far) * (256 - Far) / 257 * TrailPower[i] / 255));
                }
            }
        }
    }

    void WidenRow(int y, Pixel *Row) const
    {
        const Pixel *From = Cells + (size_t)Low(y, CellsY - 1) * CellsX;
        int x, i;

        for (x = 0; x < CellsX - 1; x++)
        {
            Pixel a = From[x], b = From[x + 1];
            Pixel Even = (a & 0xFF00FF) * LFX_CELL, Odd = (a & 0x00FF00) * LFX_CELL;
            Pixel EvenStep = (b & 0xFF00FF) - (a & 0xFF00FF), OddStep = (b & 0x00FF00) - (a & 0x00FF00);

            for (i = 0; i < LFX_CELL; i++, Even += EvenStep, Odd += OddStep)
            {
                if (x * LFX_CELL + i < Width)
                    Row[x * LFX_CELL + i] = ((Even / LFX_CELL) & 0xFF00FF) | ((Odd / LFX_CELL) & 0x00FF00);
            }
        }
    }

    void Compose(const LogonFxView &View, Pixel *Frame)
    {
        int Have = -1, x, y;

        for (y = 0; y < Height; y++)
        {
            const int Cell = y / LFX_CELL, Part = y % LFX_CELL;
            /* Two dither levels hide the steps of the dark gradients */
            const Pixel RoundA = 0x00020002, RoundB = 0x00000000;
            const Pixel *Base = View.Base ? View.Base + (size_t)y * Width : NULL;
            Pixel *Out = Frame + (size_t)y * Width;

            if (Cell != Have)
            {
                if (Have >= 0 && Cell == Have + 1)
                {
                    Pixel *Swap = RowA;

                    RowA = RowB;
                    RowB = Swap;
                }
                else
                {
                    WidenRow(Cell, RowA);
                }
                WidenRow(Cell + 1, RowB);
                Have = Cell;
            }
            for (x = 0; x < Width; x++)
            {
                const Pixel a = RowA[x], b = RowB[x], Round = ((x ^ y) & 1) ? RoundA : RoundB;
                const Pixel Even = (((a & 0xFF00FF) * (LFX_CELL - Part) + (b & 0xFF00FF) * Part + Round) / LFX_CELL) & 0xFF00FF;
                const Pixel Odd = (((a & 0x00FF00) * (LFX_CELL - Part) + (b & 0x00FF00) * Part + (Round << 8)) / LFX_CELL) & 0x00FF00;

                /* A picture is dimmed to five eighths, so white text stays readable on it */
                Out[x] = Add(Base ? ((Base[x] >> 1) & 0x7F7F7F) + ((Base[x] >> 3) & 0x1F1F1F) : Sky[y], Even | Odd);
            }
        }
    }

    bool PrepareRing(int Radius)
    {
        int Size, x, y;

        if (Radius == RingRadius)
            return RingAngle != NULL;
        free(RingAngle);
        RingAngle = NULL;
        RingRadius = Radius;
        RingSize = Size = (Radius * 27 / 20) * 2;
        if (Size <= 0)
            return false;
        RingAngle = (unsigned short *)malloc((size_t)Size * Size * 2 * sizeof(*RingAngle));
        if (!RingAngle)
            return false;
        RingDistance = RingAngle + (size_t)Size * Size;
        for (y = 0; y < Size; y++)
        {
            for (x = 0; x < Size; x++)
            {
                float dx = x + 0.5f - Size / 2, dy = y + 0.5f - Size / 2;

                /* Clockwise from the top in 1/1024 turns; the distance in 1/8 pixels */
                RingAngle[y * Size + x] = (unsigned short)((int)(atan2f(dx, -dy) * (512.0f / 3.14159265f) + 1024.0f) & 1023);
                RingDistance[y * Size + x] = (unsigned short)(sqrtf(dx * dx + dy * dy) * 8.0f);
            }
        }
        return true;
    }

    void DrawRing(const LogonFxView &View, Pixel *Frame)
    {
        const int Radius = View.Radius * 8, Core = High((int)(20 * Scale), 9), Glow = View.Radius * 8 * 7 / 20 - 8;
        const int Head = (int)((View.Time / (View.Power > 0.5f ? 1700.0f : 5200.0f)) * 1024.0f) & 1023;
        const int Breath = 105 + (int)(28 * Wave(View.Time / 4200.0f) + 60 * View.Power);
        int x, y;

        if (!PrepareRing(View.Radius))
            return;
        for (y = High(0, RingSize / 2 - View.CenterY); y < RingSize && y - RingSize / 2 + View.CenterY < Height; y++)
        {
            Pixel *Row = Frame + (size_t)(y - RingSize / 2 + View.CenterY) * Width;

            for (x = High(0, RingSize / 2 - View.CenterX); x < RingSize && x - RingSize / 2 + View.CenterX < Width; x++)
            {
                const int Near = abs((int)RingDistance[y * RingSize + x] - Radius), Angle = RingAngle[y * RingSize + x];
                Pixel *Out = Row + x - RingSize / 2 + View.CenterX;
                int Behind, Line;

                if (Near >= Glow)
                    continue;
                /* Two comets chase each other on the ring */
                Behind = (Head + 1024 - Angle) & 511;
                Behind = Behind < 230 ? (230 - Behind) * 255 / 230 : Behind > 452 ? (Behind - 452) * 255 / 60 : 0;
                Behind = Behind * Behind / 255;
                *Out = Add(*Out, Shade(Palette[(Angle + 1024 - View.Time / 9 % 1024) & 1023],
                                       Low(Bump(Near, Glow) * (Breath + Behind / 2) / 255, 255)));
                Line = Near < Core ? 255 : Near < Core + 8 ? (Core + 8 - Near) * 32 - 1 : 0;
                if (Line)
                {
                    static const Byte White[3] = { 255, 255, 255 };

                    *Out = Add(*Out, Shade(Palette[(Angle + 1024 - View.Time / 9 % 1024) & 1023], Line * 200 / 255));
                    *Out = Add(*Out, Shade(White, Line * Behind / 255));
                }
            }
        }
    }

    void DrawLights(const LogonFxView &View, Pixel *Frame) const
    {
        const float Middle = View.Radius ? (float)View.Radius : Height * 0.10f;
        const int Count = LFX_SPARKS * 5 / 8 + (int)(LFX_SPARKS * 3 / 8 * View.Power);
        int i;

        for (i = 0; i < LFX_STARS && !View.Base; i++)
        {
            const unsigned Seed = (unsigned)i * 2654435761U ^ ((unsigned)i << 9);
            const float X = (Seed % 9973) / 9973.0f * Width, Y = ((Seed >> 7) % 7919) / 7919.0f * Height * 0.72f;
            const int Twinkle = 96 + (int)(80 * Wave(View.Time / (2600.0f + Seed % 3100) + (Seed & 255) / 256.0f));

            Spark(Frame, X, Y, (0.9f + (Seed >> 5) % 5 * 0.22f) * High((int)(Scale * 1.6f + 0.5f), 1), Palette[(Seed >> 11) & 1023], Twinkle);
        }

        /* Sparks spiral into the ring */
        for (i = 0; i < Count; i++)
        {
            const unsigned Seed = (unsigned)i * 2654435761U ^ ((unsigned)i << 7), Life = 3400 + Seed % 4200;
            const float Phase = ((View.Time + (Seed >> 9) % Life) % Life) / (float)Life, Away = (1 - Phase) * (1 - Phase);
            const float Turn = (Seed >> 13) % 1024 / 1024.0f + Phase * 0.55f;
            const float At = Middle + (70 + (Seed >> 5) % 420) * Scale * Away;
            const int Power = (int)(255 * (Phase < 0.25f ? Phase * 4 : Phase > 0.85f ? (1 - Phase) / 0.15f : 1));

            Spark(Frame, View.CenterX + At * Wave(Turn), View.CenterY - At * Wave(Turn + 0.25f),
                  (2.2f + (Seed >> 3) % 28 * 0.1f) * Scale + 0.8f, Palette[(Seed >> 11) & 1023], Power);
        }

        for (i = 0; i < LFX_TRAIL; i++)
        {
            const unsigned Age = View.Time - Trail[i].Born;
            const float Part = Age / (float)LFX_TRAIL_MS;

            if (!Trail[i].Used || Age >= LFX_TRAIL_MS)
                continue;
            Spark(Frame, Trail[i].X + 26 * Scale * Part * Wave(i * 0.37f), Trail[i].Y + Scale * Part * (14 + 26 * Wave(i * 0.61f)),
                  3.4f * Scale * (1 - Part) + 1.0f, Palette[(Trail[i].Born / 5) & 1023], (int)(230 * (1 - Part)));
        }
    }

    static bool InBox(int x, int y, int Left, int Top, int Right, int Bottom, int Round)
    {
        const int dx = High(High(Left + Round - x, x - (Right - Round)), 0);
        const int dy = High(High(Top + Round - y, y - (Bottom - Round)), 0);

        return dx * dx + dy * dy <= Round * Round;
    }

    /* The LinOS mark, the same shape as in the boot animation */
    bool PrepareMark(int Size)
    {
        const int U = Size * 4;
        int x, y, i;
        Byte *Out;

        if (Size == MarkSize)
            return Mark != NULL;
        free(Mark);
        MarkSize = Size;
        Mark = Out = (Byte *)malloc((size_t)Size * Size * 4);
        if (!Mark)
            return false;
        for (y = 0; y < Size; y++)
        {
            for (x = 0; x < Size; x++, Out += 4)
            {
                const int t = (x + y) * 256 / (2 * Size);
                int Tile = 0, Glyph = 0;

                for (i = 0; i < 16; i++)
                {
                    const int sx = x * 4 + i % 4, sy = y * 4 + i / 4, dx = sx - U * 71 / 100, dy = sy - U * 29 / 100;

                    if (!InBox(sx, sy, 0, 0, U - 1, U - 1, U * 26 / 100))
                        continue;
                    Tile++;
                    if (InBox(sx, sy, U * 28 / 100, U * 21 / 100, U * 41 / 100, U * 79 / 100, U * 4 / 100) ||
                        InBox(sx, sy, U * 28 / 100, U * 66 / 100, U * 74 / 100, U * 79 / 100, U * 4 / 100) ||
                        dx * dx + dy * dy <= (U * 8 / 100) * (U * 8 / 100))
                    {
                        Glyph++;
                    }
                }
                Out[0] = (Byte)(((0x7C * (256 - t) + 0x48 * t) / 256 * (16 - Glyph) + 0xFA * Glyph) / 16);
                Out[1] = (Byte)(((0x5C * (256 - t) + 0xBE * t) / 256 * (16 - Glyph) + 0xFA * Glyph) / 16);
                Out[2] = 0xFF;
                Out[3] = (Byte)(Tile * 255 / 16);
            }
        }
        return true;
    }

public:
    LogonFx()
    {
        memset(Ripples, 0, sizeof(Ripples));
        memset(Trail, 0, sizeof(Trail));
    }

    ~LogonFx()
    {
        free(Memory);
        free(RingAngle);
        free(Mark);
    }

    LogonFx(const LogonFx &) = delete;
    LogonFx &operator=(const LogonFx &) = delete;

    bool Create(int NewWidth, int NewHeight, float NewScale)
    {
        static const Byte Stops[8][3] =
        {
            { 0x7C, 0x5C, 0xFF }, { 0x4B, 0x8B, 0xFF }, { 0x35, 0xD0, 0xFF }, { 0x3F, 0xF2, 0xC0 },
            { 0xFF, 0xC6, 0x5C }, { 0xFF, 0x6F, 0xA5 }, { 0xC6, 0x5C, 0xFF }, { 0x7C, 0x5C, 0xFF }
        };
        static const Byte Heaven[4][3] = { { 0x07, 0x07, 0x18 }, { 0x0E, 0x0C, 0x2E }, { 0x1B, 0x13, 0x48 }, { 0x12, 0x0C, 0x30 } };
        size_t Rows, Field, Lines, Curves;
        int i, c;

        free(Memory);
        Memory = NULL;
        if (NewWidth < 16 || NewHeight < 16)
            return false;
        Width = NewWidth;
        Height = NewHeight;
        Scale = NewScale;
        CellsX = (Width + LFX_CELL - 1) / LFX_CELL + 1;
        CellsY = (Height + LFX_CELL - 1) / LFX_CELL + 1;
        Rows = (size_t)Height * sizeof(Pixel);
        Field = (size_t)CellsX * CellsY * sizeof(Pixel);
        Lines = (size_t)Width * sizeof(Pixel);
        Curves = (size_t)CellsX * LFX_RIBBONS * sizeof(float);
        Memory = (Byte *)malloc(Rows + Field + 2 * Lines + Curves);
        if (!Memory)
            return false;
        Sky = (Pixel *)Memory;
        Cells = (Pixel *)(Memory + Rows);
        RowA = (Pixel *)(Memory + Rows + Field);
        RowB = (Pixel *)(Memory + Rows + Field + Lines);
        Ribbon = (float *)(Memory + Rows + Field + 2 * Lines);

        for (i = 0; i < 1024; i++)
        {
            const int Stop = i * 7 / 1024, Part = i * 7 - Stop * 1024;

            Sine[i] = (short)(sinf(i * (3.14159265f / 512.0f)) * 16384.0f);
            for (c = 0; c < 3; c++)
                Palette[i][c] = (Byte)((Stops[Stop][c] * (1024 - Part) + Stops[Stop + 1][c] * Part) / 1024);
        }
        for (i = 0; i <= 256; i++)
        {
            const float t = 1.0f - i * i / 65536.0f;

            Bell[i] = (Byte)(t * t * 255.0f);
        }
        for (i = 0; i < Height; i++)
        {
            const int Place = i * 3 * 256 / Height, Stop = Place >> 8, Part = Place & 255;

            Sky[i] = 0;
            for (c = 0; c < 3; c++)
                Sky[i] = (Sky[i] << 8) | (Pixel)((Heaven[Stop][c] * (256 - Part) + Heaven[Stop + 1][c] * Part) >> 8);
        }
        return true;
    }

    bool Ready() const { return Memory != NULL; }

    void Ripple(int X, int Y, unsigned Time)
    {
        Point New = { X, Y, Time, true };

        Ripples[NextRipple] = New;
        NextRipple = (NextRipple + 1) % LFX_RIPPLES;
    }

    void Pointer(int X, int Y, unsigned Time)
    {
        const Point &Last = Trail[(NextTrail + LFX_TRAIL - 1) % LFX_TRAIL];
        Point New = { X, Y, Time, true };

        if (Last.Used && (Time - Last.Born < 30 || (abs(Last.X - X) < 4 && abs(Last.Y - Y) < 4)))
            return;
        Trail[NextTrail] = New;
        NextTrail = (NextTrail + 1) % LFX_TRAIL;
    }

    /* Draws a whole frame of 0x00RRGGBB pixels, top row first */
    void Render(const LogonFxView &View, unsigned *Frame)
    {
        DrawCells(View);
        Compose(View, Frame);
        DrawLights(View, Frame);
        if (View.Radius > 0)
            DrawRing(View, Frame);
    }

    /* The mark in the middle of the ring, a gleam runs over it */
    void RenderMark(const LogonFxView &View, int Size, unsigned *Frame)
    {
        const int Left = View.CenterX - Size / 2, Top = View.CenterY - Size / 2;
        const int Gleam = (int)(View.Time % 5200) * Size / 520 - 2 * Size;
        int x, y, i;

        if (Size < 8 || !PrepareMark(Size))
            return;
        for (y = High(0, -Top); y < Size && Top + y < Height; y++)
        {
            for (x = High(0, -Left); x < Size && Left + x < Width; x++)
            {
                const Byte *From = Mark + ((size_t)y * Size + x) * 4;
                Pixel *Out = Frame + (size_t)(Top + y) * Width + Left + x, Value = 0;
                const int Near = Bump(abs(x + y / 2 - Gleam), High(Size / 4, 1)) * 130 / 255;

                for (i = 0; i < 3; i++)
                {
                    const int Light = From[i] + (255 - From[i]) * Near / 255;
                    const int Under = (*Out >> (16 - 8 * i)) & 0xFF;

                    Value = (Value << 8) | (Pixel)((Under * (255 - From[3]) + Light * From[3]) / 255);
                }
                *Out = Value;
            }
        }
    }
};
