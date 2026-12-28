/*
 * PROJECT:     LinOS NT Kernel
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Boot animation: the LinOS mark in a ring of light that fills with the progress of the start
 * COPYRIGHT:   Copyright 2026 LinOS contributors
 *
 * Integer arithmetic only. Angles have 1024 steps, clockwise from the top; distances are in 1/8 pixels.
 */

#pragma once

#define FX_WIDTH        560     /* at 96 DPI */
#define FX_HEIGHT       300
#define FX_RADIUS       80
#define FX_MARK         78
#define FX_PROGRESS_MAX 10000
#define FX_RIPPLES      4
#define FX_SPARKS       72
#define FX_RIBBONS      3

typedef struct _FX_RIPPLE
{
    ULONG Born;
    ULONG Power;
} FX_RIPPLE;

typedef struct _FX_STATE
{
    ULONG Width, Height;
    LONG CenterX, CenterY;
    ULONG Scale;                /* 256 at 96 DPI */
    ULONG Steps;                /* eighths of the progress that sent out their ripple */
    ULONG RippleNext;
    BOOLEAN Complete;
    ULONG LastLoop;
    FX_RIPPLE Ripples[FX_RIPPLES];
    SHORT Sine[1024];           /* -256 to 256 */
    UCHAR Bell[257];            /* a soft bump: 255 at 0, 0 at 256 */
    UCHAR Palette[1024][3];     /* red, green, blue */
    ULONG MarkSize;
    PUCHAR Mark;                /* MarkSize squared: red, green, blue, cover */
    PUSHORT Angle;
    PUSHORT Distance;
    PUCHAR FadeX, FadeY;
    PSHORT Ribbon;              /* FX_RIBBONS rows of Width, in 1/8 pixels */
} FX_STATE, *PFX_STATE;

static LONG
FxScale(const FX_STATE *Fx, LONG Value)
{
    return Value * (LONG)Fx->Scale / 256;
}

static ULONG
FxRoot(ULONG Value)
{
    ULONG Root = 0, Bit = 1UL << 30;

    while (Bit > Value)
        Bit >>= 2;
    for (; Bit != 0; Bit >>= 2)
    {
        if (Value >= Root + Bit)
        {
            Value -= Root + Bit;
            Root = (Root >> 1) + Bit;
        }
        else
        {
            Root >>= 1;
        }
    }
    return Root;
}

static LONG
FxSine(const FX_STATE *Fx, LONG Angle)
{
    return Fx->Sine[Angle & 1023];
}

static ULONG
FxAngle(LONG x, LONG y)
{
    ULONG ax = (ULONG)(x < 0 ? -x : x), ay = (ULONG)(y < 0 ? -y : y), t, a;

    if (ax == 0 && ay == 0)
        return 0;
    /* From the nearest axis, within a quarter of a degree */
    t = min(ax, ay) * 1024 / max(ax, ay);
    a = (128 * t + 44 * t * (1024 - t) / 1024) / 1024;
    if (ax > ay)
        a = 256 - a;            /* from the top towards the right */
    if (y > 0)
        a = 512 - a;
    if (x < 0)
        a = 1024 - a;
    return a & 1023;
}

/* Memory that FxInit wants for a picture of this size */
static SIZE_T
FxMemory(ULONG Width, ULONG Height, ULONG Scale)
{
    SIZE_T Mark = FX_MARK * Scale / 256;

    return (SIZE_T)Width * Height * 2 * sizeof(USHORT) + (SIZE_T)Width * FX_RIBBONS * sizeof(SHORT) +
           Mark * Mark * 4 + Width + Height;
}

/* Cover of a rounded box, 0 to 16 samples; everything in 1/4 pixels */
static BOOLEAN
FxInBox(LONG x, LONG y, LONG Left, LONG Top, LONG Right, LONG Bottom, LONG Radius)
{
    LONG dx = max(max(Left + Radius - x, x - (Right - Radius)), 0);
    LONG dy = max(max(Top + Radius - y, y - (Bottom - Radius)), 0);

    return dx * dx + dy * dy <= Radius * Radius;
}

static VOID
FxDrawMark(FX_STATE *Fx)
{
    const LONG Size = (LONG)Fx->MarkSize, U = Size * 4;
    LONG x, y, Sample, sx, sy, dx, dy, t;
    PUCHAR Pixel = Fx->Mark;

    for (y = 0; y < Size; y++)
    {
        for (x = 0; x < Size; x++, Pixel += 4)
        {
            ULONG Tile = 0, Glyph = 0;

            for (Sample = 0; Sample < 16; Sample++)
            {
                sx = x * 4 + Sample % 4;
                sy = y * 4 + Sample / 4;
                if (!FxInBox(sx, sy, 0, 0, U - 1, U - 1, U * 26 / 100))
                    continue;
                Tile++;
                dx = sx - U * 71 / 100;
                dy = sy - U * 29 / 100;
                if (FxInBox(sx, sy, U * 28 / 100, U * 21 / 100, U * 41 / 100, U * 79 / 100, U * 4 / 100) ||
                    FxInBox(sx, sy, U * 28 / 100, U * 66 / 100, U * 74 / 100, U * 79 / 100, U * 4 / 100) ||
                    dx * dx + dy * dy <= (U * 8 / 100) * (U * 8 / 100))
                {
                    Glyph++;
                }
            }
            t = (x + y) * 256 / (2 * Size);
            Pixel[0] = (UCHAR)(((0x7C * (256 - t) + 0x48 * t) / 256 * (16 - Glyph) + 0xFA * Glyph) / 16);
            Pixel[1] = (UCHAR)(((0x5C * (256 - t) + 0xBE * t) / 256 * (16 - Glyph) + 0xFA * Glyph) / 16);
            Pixel[2] = (UCHAR)((0xFF * (16 - Glyph) + 0xFF * Glyph) / 16);
            Pixel[3] = (UCHAR)(Tile * 255 / 16);
        }
    }
}

static VOID
FxInit(
    _Out_ PFX_STATE Fx,
    _In_ ULONG Width,
    _In_ ULONG Height,
    _In_ ULONG Scale,
    _In_ PUCHAR Memory)
{
    static const UCHAR Stops[8][3] =
    {
        { 0x7C, 0x5C, 0xFF }, { 0x4B, 0x8B, 0xFF }, { 0x35, 0xD0, 0xFF }, { 0x3F, 0xF2, 0xC0 },
        { 0xFF, 0xC6, 0x5C }, { 0xFF, 0x6F, 0xA5 }, { 0xC6, 0x5C, 0xFF }, { 0x7C, 0x5C, 0xFF }
    };
    ULONG i, c, x, y, Stop, Part, Edge;
    LONG dx, dy, p;

    RtlZeroMemory(Fx, sizeof(*Fx));
    Fx->Width = Width;
    Fx->Height = Height;
    Fx->Scale = Scale;
    Fx->CenterX = (LONG)Width / 2;
    Fx->CenterY = (LONG)Height / 2;
    Fx->MarkSize = FX_MARK * Scale / 256;
    Fx->Angle = (PUSHORT)Memory;
    Fx->Distance = Fx->Angle + (SIZE_T)Width * Height;
    Fx->Ribbon = (PSHORT)(Fx->Distance + (SIZE_T)Width * Height);
    Fx->Mark = (PUCHAR)(Fx->Ribbon + (SIZE_T)Width * FX_RIBBONS);
    Fx->FadeX = Fx->Mark + (SIZE_T)Fx->MarkSize * Fx->MarkSize * 4;
    Fx->FadeY = Fx->FadeX + Width;

    for (i = 0; i < 1024; i++)
    {
        /* Bhaskara's sine */
        p = (LONG)(i & 511);
        p = p * (512 - p);
        p = (16 * p) * 16 / ((5 * 512 * 512 - 4 * p) / 16);
        Fx->Sine[i] = (SHORT)(i < 512 ? p : -p);

        Stop = i * 7 / 1024;
        Part = i * 7 - Stop * 1024;
        for (c = 0; c < 3; c++)
            Fx->Palette[i][c] = (UCHAR)((Stops[Stop][c] * (1024 - Part) + Stops[Stop + 1][c] * Part) / 1024);
    }
    for (i = 0; i <= 256; i++)
    {
        p = (LONG)(65536 - i * i) / 256;
        Fx->Bell[i] = (UCHAR)(p * p * 255 / 65536);
    }

    Edge = max(Width / 5, 1);
    for (x = 0; x < Width; x++)
        Fx->FadeX[x] = (UCHAR)(255 - Fx->Bell[min(min(x, Width - 1 - x) * 256 / Edge, 256)]);
    Edge = max(Height / 6, 1);
    for (y = 0; y < Height; y++)
        Fx->FadeY[y] = (UCHAR)(255 - Fx->Bell[min(min(y, Height - 1 - y) * 256 / Edge, 256)]);

    for (y = 0; y < Height; y++)
    {
        for (x = 0; x < Width; x++)
        {
            dx = ((LONG)x - Fx->CenterX) * 8 + 4;
            dy = ((LONG)y - Fx->CenterY) * 8 + 4;
            Fx->Angle[(SIZE_T)y * Width + x] = (USHORT)FxAngle(dx, dy);
            Fx->Distance[(SIZE_T)y * Width + x] = (USHORT)min(FxRoot((ULONG)(dx * dx + dy * dy)), 0xFFFFUL);
        }
    }
    FxDrawMark(Fx);
}

static VOID
FxRipple(FX_STATE *Fx, ULONG Time, ULONG Power)
{
    Fx->Ripples[Fx->RippleNext].Born = Time;
    Fx->Ripples[Fx->RippleNext].Power = Power;
    Fx->RippleNext = (Fx->RippleNext + 1) % FX_RIPPLES;
}

static __inline VOID
FxAdd(PULONG Light, const UCHAR *Color, ULONG Amount)
{
    Light[0] += Color[0] * Amount;
    Light[1] += Color[1] * Amount;
    Light[2] += Color[2] * Amount;
}

static __inline ULONG
FxBell(const FX_STATE *Fx, ULONG Distance, ULONG Reach)
{
    return Distance < Reach ? Fx->Bell[Distance * 256 / Reach] : 0;
}

static VOID
FxSpark(FX_STATE *Fx, PULONG Frame, LONG X, LONG Y, LONG Reach, const UCHAR *Color, ULONG Power)
{
    LONG x, y, dx, dy, c;
    ULONG Amount, Value, Pixel;

    for (y = max((Y - Reach) / 8, 0); y <= min((Y + Reach) / 8, (LONG)Fx->Height - 1); y++)
    {
        for (x = max((X - Reach) / 8, 0); x <= min((X + Reach) / 8, (LONG)Fx->Width - 1); x++)
        {
            dx = x * 8 + 4 - X;
            dy = y * 8 + 4 - Y;
            Amount = FxBell(Fx, FxRoot((ULONG)(dx * dx + dy * dy)), (ULONG)Reach) * Power / 256;
            Amount = Amount * Fx->FadeY[y] / 255 * Fx->FadeX[x] / 255;
            if (Amount == 0)
                continue;
            Pixel = Frame[(SIZE_T)y * Fx->Width + x];
            Value = 0;
            for (c = 0; c < 3; c++)
            {
                /* The heart of a spark is white */
                ULONG Light = Color[c] + (255 - Color[c]) * Amount / 255;

                Value = (Value << 8) | min(((Pixel >> (16 - 8 * c)) & 0xFF) + Light * Amount / 255, 255UL);
            }
            Frame[(SIZE_T)y * Fx->Width + x] = Value;
        }
    }
}

/* Draws the picture for a time in milliseconds as 0x00RRGGBB */
static VOID
FxRender(
    _Inout_ PFX_STATE Fx,
    _In_ ULONG Progress,
    _In_ ULONG Time,
    _Out_writes_(Fx->Width * Fx->Height) PULONG Frame)
{
    static const UCHAR White[3] = { 255, 255, 255 }, Halo[3] = { 0x6A, 0x6C, 0xFF };
    const ULONG Radius = (ULONG)FxScale(Fx, FX_RADIUS * 8), Core = (ULONG)FxScale(Fx, 20), Glow = (ULONG)FxScale(Fx, 26 * 8);
    const ULONG Head = Progress * 1024 / FX_PROGRESS_MAX, Spin = Time / 5;
    const ULONG Breath = 200 + (ULONG)(FxSine(Fx, (LONG)(Time / 3)) + 256) * 55 / 512;
    const LONG MarkLeft = Fx->CenterX - (LONG)Fx->MarkSize / 2, MarkTop = Fx->CenterY - (LONG)Fx->MarkSize / 2;
    const LONG Sheen = (LONG)(Time % 2600) * (LONG)Fx->MarkSize / 260 - 2 * (LONG)Fx->MarkSize;
    ULONG RippleAt[FX_RIPPLES], RipplePower[FX_RIPPLES], Light[3];
    ULONG x, y, i, k, Age, Distance, Angle, Near, Amount, Behind, Shade, Hue, Sparks;
    LONG Wave, Offset;
    const UCHAR *Mark;

    /* Each eighth of the way sends out a ripple, the end a strong one */
    while (Fx->Steps < Progress * 8 / FX_PROGRESS_MAX)
    {
        Fx->Steps++;
        FxRipple(Fx, Time, Fx->Steps == 8 ? 255 : 150);
        if (Fx->Steps == 8)
        {
            Fx->Complete = TRUE;
            Fx->LastLoop = Time;
        }
    }
    if (Fx->Complete && Time - Fx->LastLoop >= 1700)
    {
        FxRipple(Fx, Time, 170);
        Fx->LastLoop = Time;
    }
    for (i = 0; i < FX_RIPPLES; i++)
    {
        Age = Time - Fx->Ripples[i].Born;
        RipplePower[i] = Age < 1400 ? Fx->Ripples[i].Power * (1400 - Age) / 1400 : 0;
        RippleAt[i] = Radius + (ULONG)FxScale(Fx, (LONG)(Age * 190 * 8 / 1400));
    }

    /* Ribbons of northern light, higher as the start goes on */
    Wave = FxScale(Fx, 26 + (LONG)(Progress * 30 / FX_PROGRESS_MAX));
    for (k = 0; k < FX_RIBBONS; k++)
    {
        for (x = 0; x < Fx->Width; x++)
        {
            LONG u = (LONG)(x * 256 / Fx->Scale);

            Offset = FxSine(Fx, u * (2 + (LONG)k) + (LONG)(Time * (3 + k) / 12) + (LONG)k * 340) * 2 +
                     FxSine(Fx, u * 5 - (LONG)(Time * (2 + k) / 9) + (LONG)k * 150);
            Fx->Ribbon[k * Fx->Width + x] = (SHORT)(Fx->CenterY * 8 + Offset * Wave / 64 + FxScale(Fx, ((LONG)k - 1) * 160));
        }
    }

    for (y = 0; y < Fx->Height; y++)
    {
        const USHORT *Angles = Fx->Angle + (SIZE_T)y * Fx->Width, *Distances = Fx->Distance + (SIZE_T)y * Fx->Width;
        PULONG Row = Frame + (SIZE_T)y * Fx->Width;

        for (x = 0; x < Fx->Width; x++)
        {
            Distance = Distances[x];
            Angle = Angles[x];
            Light[0] = Light[1] = Light[2] = 0;

            for (k = 0; k < FX_RIBBONS; k++)
            {
                /* Sharp above, a long veil below */
                Offset = (LONG)y * 8 - Fx->Ribbon[k * Fx->Width + x];
                Amount = Offset < 0 ? FxBell(Fx, (ULONG)-Offset, (ULONG)FxScale(Fx, 14 * 8))
                                    : FxBell(Fx, (ULONG)Offset, (ULONG)FxScale(Fx, 74 * 8));
                if (Amount != 0)
                {
                    Hue = (x * 512 / Fx->Width + k * 200 + Time / 9) & 1023;
                    FxAdd(Light, Fx->Palette[Hue], Amount * (28 + Progress * 44 / FX_PROGRESS_MAX) / 100);
                }
            }
            /* The light dims around the ring, so the ring stands out */
            Amount = 256 - FxBell(Fx, Distance, Radius * 7 / 4) * 215 / 255;
            Light[0] = Light[0] * Amount / 256;
            Light[1] = Light[1] * Amount / 256;
            Light[2] = Light[2] * Amount / 256;

            FxAdd(Light, Halo, FxBell(Fx, Distance, Radius * 5 / 4) * Breath / 640);

            Near = Distance > Radius ? Distance - Radius : Radius - Distance;
            if (Near < Glow)
            {
                Hue = (Angle + 1024 - (Spin & 1023)) & 1023;
                Amount = Near < Core ? 255 : Near < Core + 8 ? (Core + 8 - Near) * 32 : 0;
                Amount = min(Amount, 255UL);
                if (Angle < Head || Progress >= FX_PROGRESS_MAX)
                {
                    /* A comet leads the arc; two of them chase each other once the ring is closed */
                    if (Progress >= FX_PROGRESS_MAX)
                    {
                        Behind = (Time * 1024 / 1700 + 2048 - Angle) & 511;
                        Behind = Behind < 260 ? (260 - Behind) * 255 / 260 : Behind > 480 ? (Behind - 480) * 255 / 32 : 0;
                        Shade = 255;
                    }
                    else
                    {
                        Behind = Head - Angle;
                        /* The glow opens at the start of the arc and closes at its head, where a light sits */
                        Shade = min(min(Angle, Behind) * 255 / 36, 255UL);
                        Behind = Behind < 200 ? (200 - Behind) * 255 / 200 : 0;
                    }
                    Behind = Behind * Behind / 255;
                    FxAdd(Light, Fx->Palette[Hue], Amount);
                    FxAdd(Light, White, Amount * Behind / 255);
                    FxAdd(Light, Fx->Palette[Hue], FxBell(Fx, Near, Glow) * (90 + Behind * 150 / 255) / 255 * Shade / 255);
                }
                else
                {
                    FxAdd(Light, Halo, Amount / 6);
                }
            }

            for (i = 0; i < FX_RIPPLES; i++)
            {
                if (RipplePower[i] == 0)
                    continue;
                Near = Distance > RippleAt[i] ? Distance - RippleAt[i] : RippleAt[i] - Distance;
                Amount = FxBell(Fx, Near, (ULONG)FxScale(Fx, 11 * 8)) * RipplePower[i] / 255;
                if (Amount != 0)
                    FxAdd(Light, Fx->Palette[(Angle + Spin * 2 + i * 256) & 1023], Amount);
            }

            Amount = (ULONG)Fx->FadeX[x] * Fx->FadeY[y] / 255;
            Light[0] = min(Light[0] / 255 * Amount / 255, 255UL);
            Light[1] = min(Light[1] / 255 * Amount / 255, 255UL);
            Light[2] = min(Light[2] / 255 * Amount / 255, 255UL);

            if ((LONG)x >= MarkLeft && (LONG)y >= MarkTop && x < MarkLeft + Fx->MarkSize && y < MarkTop + Fx->MarkSize)
            {
                Mark = Fx->Mark + (((SIZE_T)y - MarkTop) * Fx->MarkSize + (x - MarkLeft)) * 4;
                /* A gleam runs over the mark */
                Offset = (LONG)(x - MarkLeft) + (LONG)(y - MarkTop) / 2 - Sheen;
                Near = FxBell(Fx, (ULONG)(Offset < 0 ? -Offset : Offset), max(Fx->MarkSize / 4, 1UL)) * 130 / 255;
                for (i = 0; i < 3; i++)
                {
                    Amount = Mark[i] + (255 - Mark[i]) * Near / 255;
                    Light[i] = (Light[i] * (255 - Mark[3]) + Amount * Mark[3]) / 255;
                }
            }
            Row[x] = (Light[0] << 16) | (Light[1] << 8) | Light[2];
        }
    }

    if (Progress != 0 && Progress < FX_PROGRESS_MAX)
    {
        Offset = Fx->CenterX * 8 + (LONG)Radius * FxSine(Fx, (LONG)Head) / 256;
        Wave = Fx->CenterY * 8 - (LONG)Radius * FxSine(Fx, (LONG)Head + 256) / 256;
        FxSpark(Fx, Frame, Offset, Wave, FxScale(Fx, 24 * 8), Fx->Palette[(Head + 1024 - (Spin & 1023)) & 1023], 150);
        FxSpark(Fx, Frame, Offset, Wave, FxScale(Fx, 9 * 8), White, 255);
    }

    /* Sparks spiral into the ring, more of them as the start goes on */
    Sparks = 20 + Progress * (FX_SPARKS - 20) / FX_PROGRESS_MAX;
    for (i = 0; i < Sparks; i++)
    {
        const ULONG Seed = i * 2654435761UL ^ (i << 7), Life = 1500 + Seed % 1900;
        const ULONG Phase = ((Time + (Seed >> 9) % Life) % Life) * 1024 / Life;
        const ULONG Away = (1024 - Phase) * (1024 - Phase) / 1024;
        const LONG Turn = (LONG)((Seed >> 13) + Phase * 5 / 8), Far = FxScale(Fx, 60 + (LONG)((Seed >> 5) % 130)) * 8;
        const LONG At = (LONG)Radius + Far * (LONG)Away / 1024;

        FxSpark(Fx, Frame, Fx->CenterX * 8 + At * FxSine(Fx, Turn) / 256, Fx->CenterY * 8 - At * FxSine(Fx, Turn + 256) / 256,
                FxScale(Fx, 14 + (LONG)((Seed >> 3) % 22)), Fx->Palette[(Seed >> 11) & 1023],
                min(Phase * 2, (1024 - Phase) * 4) > 255 ? 255 : min(Phase * 2, (1024 - Phase) * 4));
    }
}
