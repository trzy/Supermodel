/**
 ** Supermodel
 ** A Sega Model Series Arcade Emulator.
 **
 ** This file is part of Supermodel.
 **
 ** Supermodel is free software: you can redistribute it and/or modify it under
 ** the terms of the GNU General Public License as published by the Free
 ** Software Foundation, either version 3 of the License, or (at your option)
 ** any later version.
 **
 ** Supermodel is distributed in the hope that it will be useful, but WITHOUT
 ** ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or
 ** FITNESS FOR A PARTICULAR PURPOSE.  See the GNU General Public License for
 ** more details.
 **
 ** You should have received a copy of the GNU General Public License along
 ** with Supermodel.  If not, see <http://www.gnu.org/licenses/>.
 **/

/*
 * C352.h
 *
 * Namco C352: 32 voices of 8-bit linear or mu-law PCM, four 16-bit outputs
 * (front left, front right, rear left, rear right).
 *
 * Based on original work by R. Belmont and superctr in MAME. Portions
 * Copyright (c) R. Belmont and superctr, used under the BSD 3-Clause License:
 * see Docs/README.txt.
 *
 * Ported to Supermodel from MAME (src/devices/sound/c352.h, c352.cpp).
 *
 * Framework replacements:
 *  - device_rom_interface<24> -> a pointer to the sample ROM (16 MB address
 *    space; past the end of the ROM reads as 0).
 *  - sound_stream -> Generate(out, numSamples), called by the owner at the
 *    chip's rate (clock / divider; 24.576 MHz / 288 on System 22). The owner
 *    generates the samples up to the current time before Read() and Write(),
 *    as MAME does with m_stream->update().
 *  - save_item -> SaveState/LoadState. Not ported: log_pcm (a debugging aid).
 */

#ifndef INCLUDED_C352_H
#define INCLUDED_C352_H

#include "BlockFile.h"
#include <cstddef>
#include <cstdint>

class CC352
{
public:
  CC352();

  void SetROM(const uint8_t *rom, size_t size) { m_rom = rom; m_romSize = size; }
  void Reset();

  // For an owner that adds the front and rear outputs together: the rear left
  // takes the front left's polarity. The rear right always has the front
  // right's, but the left ones have a flag each. Between speakers of their own a
  // difference is only that; added together, the two cancel out
  void SetRearFollowsFront(bool follow) { m_rearFollowsFront = follow; }

  // 16-bit registers at word offsets (MAME's read/write; mask = mem_mask)
  uint16_t Read(unsigned offset) const;
  void Write(unsigned offset, uint16_t data, uint16_t mask);

  // numSamples of each output, as MAME's put_int(n, i, s, 32768): -1 to 1
  void Generate(float *const out[4], int numSamples);

  void SaveState(CBlockFile *file, const char *name);
  void LoadState(CBlockFile *file, const char *name);

private:
  enum
  {
    FLG_BUSY     = 0x8000,  // channel is busy
    FLG_KEYON    = 0x4000,  // key on
    FLG_KEYOFF   = 0x2000,  // key off
    FLG_LOOPTRG  = 0x1000,  // loop trigger
    FLG_LOOPHIST = 0x0800,  // loop history
    FLG_FM       = 0x0400,  // frequency modulation
    FLG_PHASERL  = 0x0200,  // rear left: phase inverted
    FLG_PHASEFL  = 0x0100,  // front left: phase inverted
    FLG_PHASEFR  = 0x0080,  // front and rear right: phase inverted
    FLG_LDIR     = 0x0040,  // loop direction
    FLG_LINK     = 0x0020,  // "long format" sample
    FLG_NOISE    = 0x0010,  // noise instead of the sample
    FLG_MULAW    = 0x0008,  // mu-law sample instead of linear 8-bit
    FLG_FILTER   = 0x0004,  // no interpolation
    FLG_REVLOOP  = 0x0003,  // loop backwards
    FLG_LOOP     = 0x0002,  // loop forward
    FLG_REVERSE  = 0x0001   // play backwards
  };

  struct Voice
  {
    uint32_t pos;
    uint32_t counter;
    int16_t  sample;
    int16_t  last_sample;
    // the registers, in MAME's reg_map order (vol_f, vol_r, freq, flags,
    // wave_bank, wave_start, wave_end, wave_loop)
    uint16_t reg[8];
    uint8_t  curr_vol[4];
  };
  enum { VOL_F, VOL_R, FREQ, FLAGS, WAVE_BANK, WAVE_START, WAVE_END, WAVE_LOOP };

  uint8_t ReadByte(uint32_t addr) const { addr &= 0xFFFFFF; return (m_rom && addr < m_romSize) ? m_rom[addr] : 0; }
  void FetchSample(Voice &v);
  static void RampVolume(Voice &v, int ch, uint8_t val);

  const uint8_t *m_rom = nullptr;
  size_t m_romSize = 0;
  bool m_rearFollowsFront = false;
  Voice m_voice[32];
  int16_t m_mulawtab[256];
  uint16_t m_random = 0x1234;
  uint16_t m_control = 0;   // control flags, purpose unknown
};

#endif  // INCLUDED_C352_H
