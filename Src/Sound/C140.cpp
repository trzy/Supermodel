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
 * C140.cpp
 *
 * See C140.h. Based on MAME's sound/c140.cpp (copyright R. Belmont, BSD
 * 3-Clause License: see Docs/README.txt).
 */

#include "Sound/C140.h"
#include <algorithm>
#include <cstdlib>
#include <cstring>

namespace
{
  inline bool BIT(unsigned v, unsigned n) { return ((v >> n) & 1) != 0; }
}

void CC140::Init(const uint16_t *rom, size_t words, unsigned clock)
{
  m_rom = rom;
  m_words = words;
  m_baseRate = clock;
  // the compressed PCM table (MAME: verified from the Wii Virtual Console's Starblade)
  for (int i = 0; i < 256; i++)
  {
    const int j = int8_t(i);
    const int s1 = j & 7;
    const int s2 = std::abs(j >> 3) & 31;
    int v = (0x80 << s1) & 0xFF00;
    v += s2 << (s1 ? s1 + 3 : 4);
    m_pcmtbl[i] = int16_t(j < 0 ? -v : v);
  }
  Reset();
}

void CC140::Reset()
{
  memset(m_reg, 0, sizeof(m_reg));
  for (Voice &v: m_voice)
    v = Voice();
  m_timerLeft = -1;
  SetINT1(false);
}

// (MAME's c140_map for System 21: a 16-bit ROM, word address bits 20-21 shifted down)
uint16_t CC140::ReadWord(uint32_t word) const
{
  const uint32_t w = ((word & 0x300000) >> 1) | (word & 0x7FFFF);
  return w < m_words ? m_rom[w] : 0;
}

void CC140::SetINT1(bool on)
{
  if (on != m_int1 || on)
  {
    m_int1 = on;
    if (OnINT1)
      OnINT1(on);
  }
}

void CC140::StepTimer(int samples)
{
  // (the timer counts the chip's clock, one sample each)
  if (m_timerLeft < 0)
    return;
  m_timerLeft -= samples;
  if (m_timerLeft <= 0)
  {
    m_timerLeft = -1;
    SetINT1(true);
  }
}

void CC140::Generate(int16_t *left, int16_t *right, int samples)
{
  std::fill_n(left, samples, int16_t(0));
  std::fill_n(right, samples, int16_t(0));
  m_mixL.assign(size_t(samples), 0);
  m_mixR.assign(size_t(samples), 0);
  std::vector<int32_t> &lmixBuf = m_mixL, &rmixBuf = m_mixR;
  const float pbase = 2.0f;   // (MAME: baserate * 2 / sample rate, the same rate)
  for (unsigned i = 0; i < MAX_VOICE; i++)
  {
    Voice *v = &m_voice[i];
    const uint8_t *vreg = &m_reg[i * 16];
    if (!v->key)
      continue;
    const uint16_t frequency = uint16_t(vreg[2] << 8 | vreg[3]);
    if (frequency == 0)
      continue;
    const int delta = int(float(frequency) * pbase);
    const int lvol = (vreg[1] * 32) / int(MAX_VOICE);   // (32 channels -> 24)
    const int rvol = (vreg[0] * 32) / int(MAX_VOICE);
    const int st = v->sampleStart;
    const int sz = v->sampleEnd - st;
    const int sampleData = (v->bank << 16) + st;
    int offset = v->ptoffset, pos = v->pos;
    int32_t lastdt = v->lastdt, prevdt = v->prevdt, dltdt = v->dltdt;
    for (int j = 0; j < samples; j++)
    {
      offset += delta;
      const int cnt = (offset >> 16) & 0x7FFF;
      offset &= 0xFFFF;
      pos += cnt;
      if (pos >= sz)
      {
        if (BIT(unsigned(v->mode), 4))   // looped
          pos = v->sampleLoop - st;
        else
        {
          v->key = 0;
          break;
        }
      }
      if (cnt)
      {
        const uint16_t sample = ReadWord(uint32_t(sampleData + pos)) & 0xFFF0;   // (12 bits)
        prevdt = lastdt;
        lastdt = (BIT(unsigned(v->mode), 3) ? m_pcmtbl[(sample >> 8) & 0xFF] : int16_t(sample)) >> 4;
        dltdt = lastdt - prevdt;
      }
      const int32_t dt = ((dltdt * offset) >> 16) + prevdt;
      lmixBuf[size_t(j)] += (dt * lvol) >> (5 + 4);
      rmixBuf[size_t(j)] += (dt * rvol) >> (5 + 4);
    }
    v->ptoffset = offset;
    v->pos = pos;
    v->lastdt = lastdt;
    v->prevdt = prevdt;
    v->dltdt = dltdt;
  }
  // (MAME: put_int_clamp(.., 32768 / 8): clamped to 12 bits, then full scale)
  for (int i = 0; i < samples; i++)
  {
    left[i] = int16_t(std::clamp(lmixBuf[size_t(i)], -4096, 4095) * 8);
    right[i] = int16_t(std::clamp(rmixBuf[size_t(i)], -4096, 4095) * 8);
  }
  StepTimer(samples);
}

uint8_t CC140::Read(unsigned offset)
{
  offset &= 0x1FF;
  uint8_t data = m_reg[offset];
  if ((offset & 0xF) == 0x5 && offset < 0x180)
    data = uint8_t((m_voice[offset >> 4].key ? 0x40 : 0x00) | (m_reg[offset] & 0x3F));   // (key on status)
  else if (offset == 0x1F8)
    data++;   // (the timer's reload value: written + 1)
  return data;
}

void CC140::Write(unsigned offset, uint8_t data)
{
  offset &= 0x1FF;
  m_reg[offset] = data;
  if (offset < 0x180)
  {
    Voice *v = &m_voice[offset >> 4];
    if ((offset & 0xF) == 0x5)
    {
      if ((data & 0x80) || ((data & 0x40) && v->key))
      {
        const uint8_t *vreg = &m_reg[offset & 0x1F0];
        v->key = 1;
        v->ptoffset = v->pos = v->lastdt = v->prevdt = v->dltdt = 0;
        v->bank = vreg[4];
        v->mode = data;
        v->sampleStart = vreg[6] << 8 | vreg[7];
        v->sampleEnd = vreg[8] << 8 | vreg[9];
        v->sampleLoop = vreg[10] << 8 | vreg[11];
      }
      else
        v->key = 0;
    }
    return;
  }
  switch (offset)
  {
  case 0x1FA:   // set the INT1 timer
    SetINT1(false);
    if (BIT(m_reg[0x1FE], 0))
      m_timerLeft = (m_reg[0x1F8] + 1) * 2;
    break;
  case 0x1FE:   // enable the INT1 timer
    if (BIT(data, 0))
    {
      if (m_timerLeft < 0)
        SetINT1(true);   // (MAME: the first interrupt at once)
    }
    else
    {
      SetINT1(false);
      m_timerLeft = -1;
    }
    break;
  default:
    break;
  }
}

void CC140::SaveState(CBlockFile *file, const char *name)
{
  file->NewBlock(name, __FILE__);
  file->Write(m_reg, sizeof(m_reg));
  file->Write(m_voice, sizeof(m_voice));
  file->Write(&m_timerLeft, sizeof(m_timerLeft));
  file->Write(&m_int1, sizeof(m_int1));
}

void CC140::LoadState(CBlockFile *file, const char *name)
{
  if (file->FindBlock(name) != Result::OKAY)
    return;
  file->Read(m_reg, sizeof(m_reg));
  file->Read(m_voice, sizeof(m_voice));
  file->Read(&m_timerLeft, sizeof(m_timerLeft));
  file->Read(&m_int1, sizeof(m_int1));
}
