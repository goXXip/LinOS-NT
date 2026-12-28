/*
 * PROJECT:     LinOS NT Intel wireless driver
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Receiving TKIP group frames
 */

#pragma once

void TkipMix(const unsigned char Tk[16], const unsigned char Ta[6], unsigned int Iv32, unsigned short Iv16,
             unsigned char Seed[16]);
void TkipRc4(const unsigned char Seed[16], unsigned char *Data, unsigned int Length);
unsigned int TkipCrc(const unsigned char *Data, unsigned int Length);
void TkipMichael(const unsigned char Key[8], const unsigned char *Header, const unsigned char *Data,
                 unsigned int Length, unsigned char Mic[8]);
int TkipDecryptGroup(const unsigned char Tk[16], const unsigned char MicKey[8], const unsigned char *Frame,
                     unsigned int HeaderLength, unsigned char *Body, unsigned int Length, unsigned long long *Tsc);
