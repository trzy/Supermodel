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
 * C352.cpp
 *
 * Namco C352 PCM sound chip. See C352.h.
 *
 * Based on original work by R. Belmont and superctr in MAME. Portions
 * Copyright (c) R. Belmont and superctr, used under the BSD 3-Clause License:
 * see Docs/README.txt.
 */

#include "Sound/C352.h"
#include <cstring>

CC352::CC352()
{
  // the mu-law table (output similar to Namco's VC emulator)
  int j = 0;
  for (int i = 0; i < 128; i++)
  {
    m_mulawtab[i] = int16_t(j << 5);
    if (i < 16)
      j += 1;
    else if (i < 24)
      j += 2;
    else if (i < 48)
      j += 4;
    else if (i < 100)
      j += 8;
    else
      j += 16;
  }
  for (int i = 0; i < 128; i++)
    m_mulawtab[i + 128] = int16_t((~m_mulawtab[i]) & 0xFFE0);
  Reset();
}

void CC352::Reset()
{
  memset(m_voice, 0, sizeof(m_voice));
  m_random = 0x1234;
  m_control = 0;
}

void CC352::FetchSample(Voice &v)
{
  v.last_sample = v.sample;
  uint16_t &flags = v.reg[FLAGS];

  if (flags & FLG_NOISE)
  {
    m_random = uint16_t((m_random >> 1) ^ ((-(m_random & 1)) & 0xFFF6));
    v.sample = int16_t(m_random);
    return;
  }

  const uint8_t s = ReadByte(v.pos);
  if (flags & FLG_MULAW)
    v.sample = m_mulawtab[s];
  else
    v.sample = int16_t(int8_t(s) * 256);

  const uint16_t pos = uint16_t(v.pos & 0xFFFF);
  if ((flags & FLG_LOOP) && (flags & FLG_REVERSE))
  {
    if ((flags & FLG_LDIR) && pos == v.reg[WAVE_LOOP])
      flags &= ~FLG_LDIR;   // backwards > forwards
    else if (!(flags & FLG_LDIR) && pos == v.reg[WAVE_END])
      flags |= FLG_LDIR;    // forwards > backwards
    v.pos += (flags & FLG_LDIR) ? uint32_t(-1) : 1;
  }
  else if (pos == v.reg[WAVE_END])
  {
    if ((flags & FLG_LINK) && (flags & FLG_LOOP))
    {
      v.pos = (uint32_t(v.reg[WAVE_START]) << 16) | v.reg[WAVE_LOOP];
      flags |= FLG_LOOPHIST;
    }
    else if (flags & FLG_LOOP)
    {
      v.pos = (v.pos & 0xFF0000) | v.reg[WAVE_LOOP];
      flags |= FLG_LOOPHIST;
    }
    else
    {
      flags |= FLG_KEYOFF;
      flags &= ~FLG_BUSY;
      v.sample = 0;
    }
  }
  else
    v.pos += (flags & FLG_REVERSE) ? uint32_t(-1) : 1;
}

void CC352::RampVolume(Voice &v, int ch, uint8_t val)
{
  const int16_t delta = int16_t(v.curr_vol[ch] - val);
  if (delta != 0)
    v.curr_vol[ch] = uint8_t(v.curr_vol[ch] + ((delta > 0) ? -1 : 1));
}

void CC352::Generate(float *const out[4], int numSamples)
{
  const uint16_t rearLeftFlag = m_rearFollowsFront ? FLG_PHASEFL : FLG_PHASERL;

  for (int i = 0; i < numSamples; i++)
  {
    int sum[4] = { 0, 0, 0, 0 };
    for (Voice &v : m_voice)
    {
      int16_t s = 0;
      const uint16_t flags = v.reg[FLAGS];
      if (flags & FLG_BUSY)
      {
        const int32_t next_counter = int32_t(v.counter + v.reg[FREQ]);
        if (next_counter & 0x10000)
          FetchSample(v);
        if ((next_counter ^ v.counter) & 0x18000)
        {
          RampVolume(v, 0, uint8_t(v.reg[VOL_F] >> 8));
          RampVolume(v, 1, uint8_t(v.reg[VOL_F] & 0xFF));
          RampVolume(v, 2, uint8_t(v.reg[VOL_R] >> 8));
          RampVolume(v, 3, uint8_t(v.reg[VOL_R] & 0xFF));
        }
        v.counter = uint32_t(next_counter & 0xFFFF);
        s = v.sample;
        // interpolate (as MAME's: an unsigned product, the result cut to 16 bits)
        if ((v.reg[FLAGS] & FLG_FILTER) == 0)
          s = int16_t(v.last_sample + int((v.counter * uint32_t(v.sample - v.last_sample)) >> 16));
      }
      const uint16_t f = v.reg[FLAGS];
      sum[0] += (((f & FLG_PHASEFL) ? -s : s) * v.curr_vol[0]) >> 8;   // left
      sum[2] += (((f & rearLeftFlag) ? -s : s) * v.curr_vol[2]) >> 8;
      sum[1] += (((f & FLG_PHASEFR) ? -s : s) * v.curr_vol[1]) >> 8;   // right
      sum[3] += (((f & FLG_PHASEFR) ? -s : s) * v.curr_vol[3]) >> 8;
    }
    for (int c = 0; c < 4; c++)
      out[c][i] = float(int16_t(sum[c] >> 3)) / 32768.0f;
  }
}

uint16_t CC352::Read(unsigned offset) const
{
  if (offset < 0x100)
    return m_voice[offset / 8].reg[offset % 8];
  if (offset == 0x200)
    return m_control;
  return 0;
}

void CC352::Write(unsigned offset, uint16_t data, uint16_t mask)
{
  if (offset < 0x100)
  {
    uint16_t &r = m_voice[offset / 8].reg[offset % 8];
    r = uint16_t((r & ~mask) | (data & mask));
  }
  else if (offset == 0x200)
    m_control = uint16_t((m_control & ~mask) | (data & mask));
  else if (offset == 0x202)   // key on / key off
  {
    if (mask != 0xFFFF)       // (16 bits only?)
      return;
    for (Voice &v : m_voice)
    {
      if (v.reg[FLAGS] & FLG_KEYON)
      {
        v.pos = (uint32_t(v.reg[WAVE_BANK]) << 16) | v.reg[WAVE_START];
        v.sample = 0;
        v.last_sample = 0;
        v.counter = 0xFFFF;
        v.reg[FLAGS] |= FLG_BUSY;
        v.reg[FLAGS] &= ~(FLG_KEYON | FLG_LOOPHIST);
        v.curr_vol[0] = v.curr_vol[1] = v.curr_vol[2] = v.curr_vol[3] = 0;
      }
      if (v.reg[FLAGS] & FLG_KEYOFF)
      {
        v.reg[FLAGS] &= ~(FLG_BUSY | FLG_KEYOFF);
        v.counter = 0xFFFF;
      }
    }
  }
}

void CC352::SaveState(CBlockFile *file, const char *name)
{
  file->NewBlock(name, __FILE__);
  for (const Voice &v : m_voice)
  {
    file->Write(v.pos);
    file->Write(v.counter);
    file->Write(v.sample);
    file->Write(v.last_sample);
    file->Write(v.reg, sizeof(v.reg));
    file->Write(v.curr_vol, sizeof(v.curr_vol));
  }
  file->Write(m_random);
  file->Write(m_control);
}

void CC352::LoadState(CBlockFile *file, const char *name)
{
  if (file->FindBlock(name) != Result::OKAY)
    return;
  for (Voice &v : m_voice)
  {
    file->Read(v.pos);
    file->Read(v.counter);
    file->Read(v.sample);
    file->Read(v.last_sample);
    file->Read(v.reg, sizeof(v.reg));
    file->Read(v.curr_vol, sizeof(v.curr_vol));
  }
  file->Read(m_random);
  file->Read(m_control);
}
