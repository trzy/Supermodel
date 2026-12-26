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
 * C140.h
 *
 * Namco C140: 24 voices of 12-bit linear or 8-bit compressed PCM, and a timer
 * interrupt (INT1). Ported from MAME's sound/c140.cpp (R. Belmont, BSD-3).
 *
 * The chip makes one sample per clock (MAME: the sample rate is the clock).
 * The owner calls Generate() for the samples up to now before each register
 * access, as MAME's stream updates, and the timer advances with the samples.
 */

#ifndef INCLUDED_C140_H
#define INCLUDED_C140_H

#include "BlockFile.h"
#include <cstddef>
#include <cstdint>
#include <functional>
#include <vector>

class CC140
{
public:
  void Init(const uint16_t *rom, size_t words, unsigned clock);
  void Reset();
  uint8_t Read(unsigned offset);
  void Write(unsigned offset, uint8_t data);
  // n samples (at SampleRate()) into left and right (16-bit, added to nothing:
  // they're overwritten); advances the INT1 timer
  void Generate(int16_t *left, int16_t *right, int n);
  unsigned SampleRate() const { return m_baseRate; }
  void SaveState(CBlockFile *file, const char *name);
  void LoadState(CBlockFile *file, const char *name);

  std::function<void(bool)> OnINT1;     // the INT1 line (Namco System 21: the 6809's FIRQ)

private:
  static constexpr unsigned MAX_VOICE = 24;
  struct Voice
  {
    int32_t ptoffset = 0, pos = 0, key = 0, lastdt = 0, prevdt = 0, dltdt = 0;
    int32_t bank = 0, mode = 0, sampleStart = 0, sampleEnd = 0, sampleLoop = 0;
  };
  uint16_t ReadWord(uint32_t word) const;
  void SetINT1(bool on);
  void StepTimer(int samples);

  const uint16_t *m_rom = nullptr;
  size_t m_words = 0;
  unsigned m_baseRate = 21333;
  uint8_t m_reg[0x200] = {};
  Voice m_voice[MAX_VOICE];
  int16_t m_pcmtbl[256] = {};
  int32_t m_timerLeft = -1;             // samples to the INT1 timer, -1: off (MAME's int1_timer)
  bool m_int1 = false;
  std::vector<int32_t> m_mixL, m_mixR;  // (the mixing buffers)
};

#endif  // INCLUDED_C140_H
