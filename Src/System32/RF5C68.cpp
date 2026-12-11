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
 * RF5C68.cpp
 *
 * Ricoh RF5C68 PCM. See RF5C68.h.
 */

#include "System32/RF5C68.h"
#include "Supermodel.h"
#include <algorithm>

CRF5C68::CRF5C68()
  : m_ram(0x10000, 0xFF)   // 0xFF, as MAME's System 32 (f1en needs it)
{
}

void CRF5C68::Reset()
{
  // MAME has no device_reset: the registers keep their state
}

uint8_t CRF5C68::Read(uint32_t offset)
{
  offset &= 0x1FFF;
  if (offset & 0x1000)
    return m_ram[m_wbank | (offset & 0xFFF)];
  return 0;   // registers are write only (System 32's sound map has no unmap_value_high)
}

void CRF5C68::Write(uint32_t offset, uint8_t data)
{
  offset &= 0x1FFF;
  if (offset & 0x1000)
    m_ram[m_wbank | (offset & 0xFFF)] = data;
  else if ((offset & 0xF) <= 8)
    WriteRegister(offset & 0xF, data);
}

void CRF5C68::WriteRegister(unsigned offset, uint8_t data)
{
  Channel &chan = m_chan[m_cbank];
  switch (offset)
  {
  case 0x00:  // envelope
    chan.env = data;
    break;
  case 0x01:  // pan
    chan.pan = data;
    break;
  case 0x02:  // FDL
    chan.step = (chan.step & 0xFF00) | (data & 0x00FF);
    break;
  case 0x03:  // FDH
    chan.step = (chan.step & 0x00FF) | ((data << 8) & 0xFF00);
    break;
  case 0x04:  // LSL
    chan.loopst = (chan.loopst & 0xFF00) | (data & 0x00FF);
    break;
  case 0x05:  // LSH
    chan.loopst = (chan.loopst & 0x00FF) | ((data << 8) & 0xFF00);
    break;
  case 0x06:  // ST
    chan.start = data;
    if (!chan.enable)
      chan.addr = chan.start << (8 + 11);
    break;
  case 0x07:  // control register
    m_enable = (data >> 7) & 1;
    if (data & 0x40)
      m_cbank = data & 7;
    else
      m_wbank = (data & 0xF) << 12;
    break;
  case 0x08:  // channel on/off register
    for (unsigned i = 0; i < NUM_CHANNELS; i++)
    {
      m_chan[i].enable = (~data >> i) & 1;
      if (!m_chan[i].enable)
        m_chan[i].addr = m_chan[i].start << (8 + 11);
    }
    break;
  }
}

void CRF5C68::Generate(float *left, float *right, int numSamples)
{
  std::fill_n(left, numSamples, 0.0f);
  std::fill_n(right, numSamples, 0.0f);
  if (!m_enable)
    return;

  if ((int) m_mixLeft.size() < numSamples)
  {
    m_mixLeft.resize(numSamples);
    m_mixRight.resize(numSamples);
  }
  std::fill_n(m_mixLeft.data(), numSamples, 0);
  std::fill_n(m_mixRight.data(), numSamples, 0);

  for (Channel &chan : m_chan)
  {
    if (!chan.enable)
      continue;
    int lv = (chan.pan & 0x0F) * chan.env;
    int rv = ((chan.pan >> 4) & 0x0F) * chan.env;
    for (int j = 0; j < numSamples; j++)
    {
      // fetch the sample and handle looping
      int sample = m_ram[(chan.addr >> 11) & 0xFFFF];
      if (sample == 0xFF)
      {
        chan.addr = chan.loopst << 11;
        sample = m_ram[(chan.addr >> 11) & 0xFFFF];
        // if we loop to a loop point, we're effectively dead
        if (sample == 0xFF)
          break;
      }
      chan.addr += chan.step;

      if (sample & 0x80)
      {
        sample &= 0x7F;
        m_mixLeft[j] += (sample * lv) >> 5;
        m_mixRight[j] += (sample * rv) >> 5;
      }
      else
      {
        m_mixLeft[j] -= (sample * lv) >> 5;
        m_mixRight[j] -= (sample * rv) >> 5;
      }
    }
  }

  // clamp and shift (output is only 10 bits for the RF5C68)
  const int outputShift = 16 - OUTPUT_BITS;
  const int32_t nandMask = (1 << outputShift) - 1;
  for (int j = 0; j < numSamples; j++)
  {
    left[j] = float(std::clamp(m_mixLeft[j] & ~nandMask, -32768, 32767)) / 32768.0f;
    right[j] = float(std::clamp(m_mixRight[j] & ~nandMask, -32768, 32767)) / 32768.0f;
  }
}

void CRF5C68::SaveState(CBlockFile *StateFile, const char *name)
{
  StateFile->NewBlock(name, __FILE__);
  for (const Channel &c : m_chan)
  {
    StateFile->Write(c.enable);
    StateFile->Write(c.env);
    StateFile->Write(c.pan);
    StateFile->Write(c.start);
    StateFile->Write(c.addr);
    StateFile->Write(c.step);
    StateFile->Write(c.loopst);
  }
  StateFile->Write(m_cbank);
  StateFile->Write(m_wbank);
  StateFile->Write(m_enable);
  StateFile->Write(m_ram.data(), (uint32_t) m_ram.size());
}

void CRF5C68::LoadState(CBlockFile *StateFile, const char *name)
{
  if (Result::OKAY != StateFile->FindBlock(name))
  {
    ErrorLog("Unable to load RF5C68 state. Save state file is corrupt.");
    return;
  }
  for (Channel &c : m_chan)
  {
    StateFile->Read(c.enable);
    StateFile->Read(c.env);
    StateFile->Read(c.pan);
    StateFile->Read(c.start);
    StateFile->Read(c.addr);
    StateFile->Read(c.step);
    StateFile->Read(c.loopst);
  }
  StateFile->Read(m_cbank);
  StateFile->Read(m_wbank);
  StateFile->Read(m_enable);
  StateFile->Read(m_ram.data(), (uint32_t) m_ram.size());
}
