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
 * RF5C68.h
 *
 * Ricoh RF5C68 8-channel PCM (Sega System 32's 315-5476A/RF5C105), with its
 * 64 KB of waveform RAM.
 *
 * Based on original work by Olivier Galibert and Aaron Giles in MAME.
 * Portions Copyright (c) Olivier Galibert and Aaron Giles, used under the BSD
 * 3-Clause License: see Docs/README.txt.
 *
 * Ported to Supermodel from MAME (src/devices/sound/rf5c68.cpp, rf5c68.h).
 * The host interface is MAME's rf5c68_device::map: registers at 000-008
 * (mirrored in 000-FFF), waveform RAM at 1000-1FFF through the bank.
 */

#ifndef INCLUDED_RF5C68_H
#define INCLUDED_RF5C68_H

#include "BlockFile.h"
#include <cstdint>
#include <vector>

class CRF5C68
{
public:
  CRF5C68();

  void Reset();

  // The chip's 8 KB window as the CPU sees it (MAME's map)
  uint8_t Read(uint32_t offset);
  void Write(uint32_t offset, uint8_t data);

  // Sample rate is clock / 384; samples as MAME's put_int_clamp(.., 32768)
  void Generate(float *left, float *right, int numSamples);

  void SaveState(CBlockFile *StateFile, const char *name);
  void LoadState(CBlockFile *StateFile, const char *name);

private:
  void WriteRegister(unsigned offset, uint8_t data);

  struct Channel
  {
    uint8_t  enable = 0;
    uint8_t  env = 0;
    uint8_t  pan = 0;
    uint8_t  start = 0;
    uint32_t addr = 0;
    uint16_t step = 0;
    uint16_t loopst = 0;
  };

  static constexpr unsigned NUM_CHANNELS = 8;
  static constexpr int OUTPUT_BITS = 10;   // RF5C68 (RF5C164: 16)

  Channel  m_chan[NUM_CHANNELS];
  uint8_t  m_cbank = 0;
  uint16_t m_wbank = 0;
  uint8_t  m_enable = 0;
  std::vector<uint8_t> m_ram;              // 64 KB
  std::vector<int32_t> m_mixLeft, m_mixRight;
};

#endif  // INCLUDED_RF5C68_H
