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
 * H83002.cpp
 *
 * The Hitachi H8/3002. See H83002.h.
 *
 * Memory: on-chip RAM at FFFD10-FFFF0F, registers at FFFF1C-FFFFFF,
 * everything else external.
 *
 * Interrupts (vectors): NMI 7, IRQ0-5 12-17, WOVI 20, CMI 21, ADI 23, the
 * timer's channel n IMIA/IMIB/OVI 24+4n..26+4n, DMA 44-47, SCI0 ERI/RXI/TXI/
 * TEI 52-55, SCI1 56-59. ICRA/ICRB give each group priority 1 or 0. With
 * SYSCR.UE set, the CCR's I masks all of them; with it clear, I masks those
 * of priority 0 and I with UI masks all.
 */

#include "H83002.h"
#include "BlockFile.h"
#include <algorithm>
#include <cstdio>

namespace
{
  // the interrupt controller's priority groups (MAME's h8h_intc vector_to_slot)
  const int8_t kVectorSlot[64] =
  {
    -1, -1, -1, -1, -1, -1, -1, -1,
    -1, -1, -1, -1,  0,  1,  2,  2,
     3,  3,  3,  3,  4,  4,  4,  4,
     5,  5,  5,  5,  6,  6,  6,  6,
     7,  7,  7,  7,  8,  8,  8,  8,
     9,  9,  9,  9, 10, 10, 10, 10,
    11, 11, 11, 11, 12, 12, 12, 12,
    13, 13, 13, 13, 14, 14, 14, 14
  };

  const int kPortNumber[7] = { 4, 6, 7, 8, 9, 0xA, 0xB };
  const uint8_t kTimerBase[5] = { 0x64, 0x6E, 0x78, 0x82, 0x92 };
}

void CH83002::Init(IH83002Host *host)
{
  m_host = host;
  m_cpu.Init(this, true);
  m_sci[0].Init(host, 0);
  m_sci[1].Init(host, 1);
  m_adc.Init(host);
}

void CH83002::Reset()
{
  m_iscr = m_ier = m_isr = m_isrRead = 0;
  m_icra = m_icrb = 0;
  m_syscr = 0x09;
  for (auto &s : m_sci)
    s.Reset();
  for (auto &t : m_timer)
    t.Reset();
  m_tstr = 0xE0; m_tsnc = 0xE0; m_tmdr = 0x98; m_tfcr = 0xC0; m_toer = 0xFF; m_tocr = 0xFF;
  m_adc.Reset();
  for (auto &p : m_port)
    p = SH8Port();
  m_port[1].ddr = 0x80; m_port[1].mask = 0x80;    // port 6
  m_port[3].ddr = 0xF0; m_port[3].mask = 0xE0;    // port 8
  m_port[4].mask = 0xC0;                          // port 9
  m_p4pcr = 0;
  for (int i = 0; i < 7; i++)
  {
    m_lastOut[i] = 0xFFFF;
    PortChanged(i);
  }
  m_cpu.Reset();
}

int CH83002::Run(int states)
{
  int done = 0;
  while (done < states)
  {
    const int n = m_cpu.Run(std::min(states - done, 64));
    for (auto &s : m_sci)
      s.Advance(n);
    for (int i = 0; i < 5; i++)
    {
      m_timer[i].SetRunning((m_tstr >> i) & 1);
      m_timer[i].Advance(n);
    }
    m_adc.Advance(n);
    m_cpu.RequestIRQ();
    done += n;
    m_elapsed = done;
  }
  m_elapsed = 0;
  return done;
}

void CH83002::SetIRQ(int line, bool asserted)
{
  const uint8_t mask = uint8_t(1 << line);
  const bool was = (m_irqPins & mask) != 0;
  if (asserted)
    m_irqPins |= mask;
  else
    m_irqPins &= ~mask;
  if (m_iscr & mask)
  {
    if (asserted && !was)
      m_isr |= mask;     // falling edge
  }
  else if (asserted)
    m_isr |= mask;       // low level
  m_cpu.RequestIRQ();
}

bool CH83002::Requested(int v) const
{
  if (v >= 12 && v <= 17)
    return ((m_isr & m_ier) >> (v - 12)) & 1;
  if (v == 23)
    return m_adc.ADI();
  if (v >= 24 && v < 44)
  {
    const CH8Timer16 &t = m_timer[(v - 24) >> 2];
    switch (v & 3)
    {
    case 0: return t.IMIA();
    case 1: return t.IMIB();
    case 2: return t.OVI();
    default: return false;
    }
  }
  if (v >= 52 && v < 60)
  {
    const CH8SCI &s = m_sci[(v - 52) >> 2];
    switch (v & 3)
    {
    case 0: return s.ERI();
    case 1: return s.RXI();
    case 2: return s.TXI();
    default: return s.TEI();
    }
  }
  return false;
}

int CH83002::Priority(int v) const
{
  const int slot = kVectorSlot[v & 63];
  if (slot < 0)
    return 0;
  const uint16_t icr = uint16_t((m_icrb << 8) | m_icra);
  return (icr >> (slot ^ 7)) & 1;
}

int CH83002::PendingIRQ(uint8_t ccr)
{
  int minLevel;
  if (m_syscr & 0x08)
    minLevel = (ccr & CH8::F_I) ? 2 : 0;
  else if ((ccr & (CH8::F_I | CH8::F_UI)) == (CH8::F_I | CH8::F_UI))
    minLevel = 2;
  else
    minLevel = (ccr & CH8::F_I) ? 1 : 0;
  if (minLevel > 1)
    return -1;
  int best = -1, bestLevel = -1;
  for (int v = 12; v < 60; v++)
  {
    if (!Requested(v))
      continue;
    const int level = Priority(v);
    if (level >= minLevel && level > bestLevel)
    {
      best = v;
      bestLevel = level;
    }
  }
  return best;
}

void CH83002::IRQTaken(int vector)
{
  if (vector >= 12 && vector <= 17)
  {
    const uint8_t mask = uint8_t(1 << (vector - 12));
    if ((m_iscr & mask) || !(m_irqPins & mask))
      m_isr &= ~mask;
  }
}

SH8Port *CH83002::Port(uint32_t a, bool &isDDR)
{
  isDDR = false;
  switch (a & 0xFF)
  {
  case 0xC5: isDDR = true; return &m_port[0];
  case 0xC7: return &m_port[0];
  case 0xC9: isDDR = true; return &m_port[1];
  case 0xCB: return &m_port[1];
  case 0xCD: isDDR = true; return &m_port[3];
  case 0xCE: return &m_port[2];
  case 0xCF: return &m_port[3];
  case 0xD0: isDDR = true; return &m_port[4];
  case 0xD1: isDDR = true; return &m_port[5];
  case 0xD2: return &m_port[4];
  case 0xD3: return &m_port[5];
  case 0xD4: isDDR = true; return &m_port[6];
  case 0xD6: return &m_port[6];
  default: return nullptr;
  }
}

uint8_t CH83002::PortValue(int i)
{
  const SH8Port &p = m_port[i];
  uint8_t res = uint8_t(p.mask | (p.dr & p.ddr));
  if ((p.ddr & ~p.mask & 0xFF) != uint8_t(~p.mask))
    res |= uint8_t(m_host->PortRead(kPortNumber[i]) & ~p.ddr);
  return res;
}

void CH83002::PortChanged(int i)
{
  const SH8Port &p = m_port[i];
  const uint8_t data = uint8_t((p.dr | ~p.ddr) & ~p.mask);
  const uint8_t ddr = uint8_t(p.ddr & ~p.mask);
  const uint16_t out = uint16_t((ddr << 8) | data);
  if (out != m_lastOut[i])
  {
    m_lastOut[i] = out;
    m_host->PortWrite(kPortNumber[i], data, ddr);
  }
}

uint8_t CH83002::RegRead8(uint32_t a)
{
  const uint8_t r = uint8_t(a);
  uint8_t v = 0xFF;
  bool isDDR;
  if (SH8Port *p = Port(a, isDDR))
    v = isDDR ? 0xFF : PortValue(int(p - m_port));
  else if (r >= 0x60 && r < 0xA0)
  {
    if (r == 0x60) v = m_tstr;
    else if (r == 0x61) v = m_tsnc;
    else if (r == 0x62) v = m_tmdr;
    else if (r == 0x63) v = m_tfcr;
    else if (r == 0x90) v = m_toer;
    else if (r == 0x91) v = m_tocr;
    else
    {
      for (int ch = 4; ch >= 0; ch--)
      {
        if (r >= kTimerBase[ch])
        {
          const int off = r - kTimerBase[ch];
          if (off < 4)
            v = m_timer[ch].Read8(off);
          else
          {
            const uint16_t w = m_timer[ch].Read16((off - 4) >> 1);
            v = (off & 1) ? uint8_t(w) : uint8_t(w >> 8);
          }
          break;
        }
      }
    }
  }
  else if (r >= 0xB0 && r <= 0xB5)
    v = m_sci[0].Read(r - 0xB0);
  else if (r >= 0xB8 && r <= 0xBD)
    v = m_sci[1].Read(r - 0xB8);
  else if (r >= 0xE0 && r <= 0xE9)
    v = m_adc.Read(r - 0xE0);
  else
  {
    switch (r)
    {
    case 0xDA: v = m_p4pcr; break;
    case 0xF2: v = m_syscr; break;
    case 0xF4: v = m_iscr; break;
    case 0xF5: v = m_ier; break;
    case 0xF6: m_isrRead = m_isr; v = m_isr; break;
    case 0xF8: v = m_icra; break;
    case 0xF9: v = m_icrb; break;
    default: v = m_other[r]; break;
    }
  }
  if (m_logRegs > 0)
  {
    --m_logRegs;
    fprintf(stderr, "H8/3002 %06X: read  %06X = %02X\n", m_cpu.GetPC(), a, v);
  }
  return v;
}

void CH83002::RegWrite8(uint32_t a, uint8_t data)
{
  const uint8_t r = uint8_t(a);
  if (m_logRegs > 0)
  {
    --m_logRegs;
    fprintf(stderr, "H8/3002 %06X: write %06X = %02X\n", m_cpu.GetPC(), a, data);
  }
  bool isDDR;
  if (SH8Port *p = Port(a, isDDR))
  {
    if (r != 0xCE)
    {
      if (isDDR) p->ddr = data; else p->dr = data;
      PortChanged(int(p - m_port));
    }
  }
  else if (r >= 0x60 && r < 0xA0)
  {
    if (r == 0x60) m_tstr = data | 0xE0;
    else if (r == 0x61) m_tsnc = data | 0xE0;
    else if (r == 0x62) m_tmdr = data | 0x80;
    else if (r == 0x63) m_tfcr = data | 0xC0;
    else if (r == 0x90) m_toer = data | 0xC0;
    else if (r == 0x91) m_tocr = data | 0xEC;
    else
    {
      for (int ch = 4; ch >= 0; ch--)
      {
        if (r >= kTimerBase[ch])
        {
          const int off = r - kTimerBase[ch];
          if (off < 4)
            m_timer[ch].Write8(off, data);
          else
          {
            const int reg = (off - 4) >> 1;
            const uint16_t w = m_timer[ch].Read16(reg);
            m_timer[ch].Write16(reg, (off & 1) ? uint16_t((w & 0xFF00) | data) : uint16_t((w & 0x00FF) | (data << 8)));
          }
          break;
        }
      }
    }
  }
  else if (r >= 0xB0 && r <= 0xB5)
    m_sci[0].Write(r - 0xB0, data);
  else if (r >= 0xB8 && r <= 0xBD)
    m_sci[1].Write(r - 0xB8, data);
  else if (r >= 0xE0 && r <= 0xE9)
    m_adc.Write(r - 0xE0, data);
  else
  {
    switch (r)
    {
    case 0xDA: m_p4pcr = data; break;
    case 0xF2: m_syscr = data; break;
    case 0xF4: m_iscr = data; break;
    case 0xF5: m_ier = data; break;
    case 0xF6:
      m_isr &= data;
      for (int i = 0; i < 6; i++)   // a low level sets its flag again
        if (!((m_iscr >> i) & 1) && ((m_irqPins >> i) & 1))
          m_isr |= uint8_t(1 << i);
      break;
    case 0xF8: m_icra = data; break;
    case 0xF9: m_icrb = data; break;
    default: m_other[r] = data; break;
    }
  }
  m_cpu.RequestIRQ();
}

uint8_t CH83002::Read8(uint32_t addr)
{
  if (addr >= 0xFFFD10 && addr < 0xFFFF10)
    return m_ram[addr - 0xFFFD10];
  if (addr >= 0xFFFF10)
    return RegRead8(addr);
  return m_host->ExtRead8(addr);
}

uint16_t CH83002::Read16(uint32_t addr)
{
  if (addr >= 0xFFFD10 && addr < 0xFFFF10)
  {
    const uint32_t o = addr - 0xFFFD10;
    return uint16_t((m_ram[o] << 8) | m_ram[o + 1]);
  }
  if (addr >= 0xFFFF10)
  {
    // the timer's 16-bit registers are read whole
    const uint8_t r = uint8_t(addr);
    for (int ch = 4; ch >= 0; ch--)
    {
      if (r >= kTimerBase[ch] && r < 0xA0 && r != 0x90)
      {
        const int off = r - kTimerBase[ch];
        if (off >= 4 && off < (ch >= 3 ? 14 : 10))
          return m_timer[ch].Read16((off - 4) >> 1);
        break;
      }
    }
    const uint8_t hi = RegRead8(addr);
    return uint16_t((hi << 8) | RegRead8(addr + 1));
  }
  return m_host->ExtRead16(addr);
}

void CH83002::Write8(uint32_t addr, uint8_t data)
{
  if (addr >= 0xFFFD10 && addr < 0xFFFF10)
    m_ram[addr - 0xFFFD10] = data;
  else if (addr >= 0xFFFF10)
    RegWrite8(addr, data);
  else
    m_host->ExtWrite8(addr, data);
}

void CH83002::Write16(uint32_t addr, uint16_t data)
{
  if (addr >= 0xFFFD10 && addr < 0xFFFF10)
  {
    const uint32_t o = addr - 0xFFFD10;
    m_ram[o] = uint8_t(data >> 8);
    m_ram[o + 1] = uint8_t(data);
  }
  else if (addr >= 0xFFFF10)
  {
    const uint8_t r = uint8_t(addr);
    if (r == 0xA8 || r == 0xAA)
    {
      // watchdog: the upper byte is a password (A5: TCSR or RSTCSR, 5A: TCNT)
      m_other[r + ((data >> 8) == 0x5A ? 1 : 0)] = uint8_t(data);
      return;
    }
    for (int ch = 4; ch >= 0; ch--)
    {
      if (r >= kTimerBase[ch] && r < 0xA0 && r != 0x90)
      {
        const int off = r - kTimerBase[ch];
        if (off >= 4 && off < (ch >= 3 ? 14 : 10))
        {
          m_timer[ch].Write16((off - 4) >> 1, data);
          return;
        }
        break;
      }
    }
    RegWrite8(addr, uint8_t(data >> 8));
    RegWrite8(addr + 1, uint8_t(data));
  }
  else
    m_host->ExtWrite16(addr, data);
}

void CH83002::SaveState(CBlockFile *file, const char *name)
{
  m_cpu.SaveState(file, name);
  const std::string chip = std::string(name) + " Chip";
  file->NewBlock(chip.c_str(), __FILE__);
  file->Write(m_ram, sizeof(m_ram));
  file->Write(&m_iscr, sizeof(m_iscr));
  file->Write(&m_ier, sizeof(m_ier));
  file->Write(&m_isr, sizeof(m_isr));
  file->Write(&m_isrRead, sizeof(m_isrRead));
  file->Write(&m_icra, sizeof(m_icra));
  file->Write(&m_icrb, sizeof(m_icrb));
  file->Write(&m_irqPins, sizeof(m_irqPins));
  file->Write(&m_syscr, sizeof(m_syscr));
  for (auto &s : m_sci)
    s.SaveState(file);
  for (auto &t : m_timer)
    t.SaveState(file);
  file->Write(&m_tstr, sizeof(m_tstr));
  file->Write(&m_tsnc, sizeof(m_tsnc));
  file->Write(&m_tmdr, sizeof(m_tmdr));
  file->Write(&m_tfcr, sizeof(m_tfcr));
  file->Write(&m_toer, sizeof(m_toer));
  file->Write(&m_tocr, sizeof(m_tocr));
  m_adc.SaveState(file);
  file->Write(m_port, sizeof(m_port));
  file->Write(&m_p4pcr, sizeof(m_p4pcr));
  file->Write(m_lastOut, sizeof(m_lastOut));
  file->Write(m_other, sizeof(m_other));
}

void CH83002::LoadState(CBlockFile *file, const char *name)
{
  m_cpu.LoadState(file, name);
  const std::string chip = std::string(name) + " Chip";
  if (file->FindBlock(chip.c_str()) != Result::OKAY)
  {
    fprintf(stderr, "Unable to load %s state. Save state file is corrupt.\n", chip.c_str());
    return;
  }
  file->Read(m_ram, sizeof(m_ram));
  file->Read(&m_iscr, sizeof(m_iscr));
  file->Read(&m_ier, sizeof(m_ier));
  file->Read(&m_isr, sizeof(m_isr));
  file->Read(&m_isrRead, sizeof(m_isrRead));
  file->Read(&m_icra, sizeof(m_icra));
  file->Read(&m_icrb, sizeof(m_icrb));
  file->Read(&m_irqPins, sizeof(m_irqPins));
  file->Read(&m_syscr, sizeof(m_syscr));
  for (auto &s : m_sci)
    s.LoadState(file);
  for (auto &t : m_timer)
    t.LoadState(file);
  file->Read(&m_tstr, sizeof(m_tstr));
  file->Read(&m_tsnc, sizeof(m_tsnc));
  file->Read(&m_tmdr, sizeof(m_tmdr));
  file->Read(&m_tfcr, sizeof(m_tfcr));
  file->Read(&m_toer, sizeof(m_toer));
  file->Read(&m_tocr, sizeof(m_tocr));
  m_adc.LoadState(file);
  file->Read(m_port, sizeof(m_port));
  file->Read(&m_p4pcr, sizeof(m_p4pcr));
  file->Read(m_lastOut, sizeof(m_lastOut));
  file->Read(m_other, sizeof(m_other));
  m_cpu.RequestIRQ();
}
