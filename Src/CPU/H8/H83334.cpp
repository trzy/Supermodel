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
 * H83334.cpp
 *
 * The Hitachi H8/3334. See H83334.h.
 *
 * Interrupt vectors (H8/3337 family): NMI 3, IRQ0-7 4-11, the free-running
 * timer 12-18, 8-bit timer 0 19-21 (CMIA, CMIB, OVI), timer 1 22-24, SCI0
 * 27-30 (ERI, RXI, TXI, TEI), SCI1 31-34, the A/D converter 35, the watchdog
 * 36. Their priority is fixed: the lower vector first. The H8/300 masks them
 * all with the CCR's I bit.
 */

#include "H83334.h"
#include "BlockFile.h"
#include <algorithm>
#include <cstdio>
#include <string>

namespace
{
  // MAME's H8_TIMER8_CHANNEL dividers: (CKS - 1) * 2 + ICKS
  const int kTimer8Div[2][6] =
  {
    { 8, 2, 64, 32, 1024, 256 },
    { 8, 2, 64, 128, 1024, 2048 }
  };
}

void CH83334::Init(IH83334Host *host)
{
  m_host = host;
  m_cpu.Init(this, false);
  m_sci[0].Init(host, 0);
  m_sci[1].Init(host, 1);
  m_timer8[0].Init(kTimer8Div[0]);
  m_timer8[1].Init(kTimer8Div[1]);
  m_adc.Init(host);
}

void CH83334::Reset()
{
  for (auto &s : m_sci)
    s.Reset();
  for (auto &t : m_timer8)
    t.Reset();
  m_adc.Reset();
  for (auto &p : m_port)
    p = SH8Port();
  m_port[5].mask = 0xF8; m_port[5].ddr = 0xF8;
  m_port[8].mask = 0x80; m_port[8].ddr = 0x80;
  m_stcr = 0;
  m_syscr = 0x09;
  m_iscr = m_ier = 0;
  m_frc = 0;
  m_ocr[0] = m_ocr[1] = 0xFFFF;
  m_frtTemp = m_frtTCSR = m_frtTCSRRead = m_frtTCR = 0;
  m_frtTOCR = 0xE0;
  m_frtPrescale = 0;
  for (int i = 1; i <= 9; i++)
  {
    m_lastOut[i] = 0xFFFF;
    PortChanged(i);
  }
  m_cpu.Reset();
}

int CH83334::Run(int states)
{
  int done = 0;
  while (done < states)
  {
    const int n = m_cpu.Run(std::min(states - done, 64));
    for (auto &s : m_sci)
      s.Advance(n);
    for (auto &t : m_timer8)
      t.Advance(n);
    m_adc.Advance(n);
    AdvanceFRT(n);
    m_cpu.RequestIRQ();
    done += n;
  }
  return done;
}

// The free-running timer: phi/2, /8 or /32 (CKS 3, an external clock, isn't
// emulated); a compare match with OCRA clears the counter when TCSR's CCLRA
// is set
void CH83334::AdvanceFRT(int states)
{
  static const uint32_t kDiv[3] = { 2, 8, 32 };
  const int cks = m_frtTCR & 3;
  if (cks == 3)
    return;
  m_frtPrescale += uint32_t(states);
  while (m_frtPrescale >= kDiv[cks])
  {
    m_frtPrescale -= kDiv[cks];
    if (m_frc == m_ocr[1])
      m_frtTCSR |= 0x04;
    if (m_frc == m_ocr[0])
    {
      m_frtTCSR |= 0x08;
      if (m_frtTCSR & 0x01)
      {
        m_frc = 0;
        continue;
      }
    }
    if (++m_frc == 0)
      m_frtTCSR |= 0x02;
  }
}

bool CH83334::Requested(int v) const
{
  switch (v)
  {
  case 19: return m_timer8[0].CMIA();
  case 20: return m_timer8[0].CMIB();
  case 21: return m_timer8[0].OVI();
  case 22: return m_timer8[1].CMIA();
  case 23: return m_timer8[1].CMIB();
  case 24: return m_timer8[1].OVI();
  case 27: return m_sci[0].ERI();
  case 28: return m_sci[0].RXI();
  case 29: return m_sci[0].TXI();
  case 30: return m_sci[0].TEI();
  case 31: return m_sci[1].ERI();
  case 32: return m_sci[1].RXI();
  case 33: return m_sci[1].TXI();
  case 34: return m_sci[1].TEI();
  case 35: return m_adc.ADI();
  default: return false;
  }
}

int CH83334::PendingIRQ(uint8_t ccr)
{
  if (ccr & CH8::F_I)
    return -1;
  for (int v = 19; v <= 35; v++)
    if (Requested(v))
      return v;
  return -1;
}

SH8Port *CH83334::Port(uint8_t r, bool &isDDR, int &number)
{
  isDDR = false;
  switch (r)
  {
  case 0xB0: isDDR = true; number = 1; break;
  case 0xB1: isDDR = true; number = 2; break;
  case 0xB2: number = 1; break;
  case 0xB3: number = 2; break;
  case 0xB4: isDDR = true; number = 3; break;
  case 0xB5: isDDR = true; number = 4; break;
  case 0xB6: number = 3; break;
  case 0xB7: number = 4; break;
  case 0xB8: isDDR = true; number = 5; break;
  case 0xB9: isDDR = true; number = 6; break;
  case 0xBA: number = 5; break;
  case 0xBB: number = 6; break;
  case 0xBD: isDDR = true; number = 8; break;
  case 0xBE: number = 7; break;
  case 0xBF: number = 8; break;
  case 0xC0: isDDR = true; number = 9; break;
  case 0xC1: number = 9; break;
  default: return nullptr;
  }
  return &m_port[number];
}

uint8_t CH83334::PortValue(int i)
{
  const SH8Port &p = m_port[i];
  uint8_t res = uint8_t(p.mask | (p.dr & p.ddr));
  if (uint8_t(p.ddr | p.mask) != 0xFF)
    res |= uint8_t(m_host->PortRead(i) & ~p.ddr & ~p.mask);
  return res;
}

void CH83334::PortChanged(int i)
{
  const SH8Port &p = m_port[i];
  const uint8_t data = uint8_t((p.dr | ~p.ddr) & ~p.mask);
  const uint8_t ddr = uint8_t(p.ddr & ~p.mask);
  const uint16_t out = uint16_t((ddr << 8) | data);
  if (out != m_lastOut[i])
  {
    m_lastOut[i] = out;
    m_host->PortWrite(i, data, ddr);
  }
}

uint8_t CH83334::RegRead8(uint8_t r)
{
  uint8_t v;
  bool isDDR;
  int number = 0;
  if (Port(r, isDDR, number))
    v = isDDR ? 0xFF : PortValue(number);
  else if (r >= 0x88 && r <= 0x8D)
    v = m_sci[1].Read(r - 0x88);
  else if (r >= 0xD8 && r <= 0xDD)
    v = m_sci[0].Read(r - 0xD8);
  else if (r >= 0xC8 && r <= 0xCC)
    v = m_timer8[0].Read(r - 0xC8);
  else if (r >= 0xD0 && r <= 0xD4)
    v = m_timer8[1].Read(r - 0xD0);
  else if (r >= 0xE0 && r <= 0xE9)
    v = m_adc.Read(r - 0xE0);
  else
  {
    switch (r)
    {
    // the free-running timer's 16-bit registers: reading the upper byte
    // latches the lower one
    case 0x91: v = m_frtTCSR; m_frtTCSRRead = m_frtTCSR & 0xFE; break;
    case 0x92: v = uint8_t(m_frc >> 8); m_frtTemp = uint8_t(m_frc); break;
    case 0x93: v = m_frtTemp; break;
    case 0x94: { const uint16_t o = m_ocr[(m_frtTOCR >> 4) & 1]; v = uint8_t(o >> 8); m_frtTemp = uint8_t(o); break; }
    case 0x95: v = m_frtTemp; break;
    case 0x96: v = m_frtTCR; break;
    case 0x97: v = m_frtTOCR; break;
    case 0xC3: v = m_stcr; break;
    case 0xC4: v = m_syscr; break;
    case 0xC6: v = m_iscr; break;
    case 0xC7: v = m_ier; break;
    default: v = m_other[r & 0x7F]; break;
    }
  }
  if (m_logRegs > 0)
  {
    m_logRegs--;
    fprintf(stderr, "H8/3334 PC=%04X read FF%02X = %02X\n", unsigned(m_cpu.GetPC()), r, v);
  }
  return v;
}

void CH83334::RegWrite8(uint8_t r, uint8_t data)
{
  if (m_logRegs > 0)
  {
    m_logRegs--;
    fprintf(stderr, "H8/3334 PC=%04X write FF%02X = %02X\n", unsigned(m_cpu.GetPC()), r, data);
  }
  bool isDDR;
  int number = 0;
  if (SH8Port *p = Port(r, isDDR, number))
  {
    if (number == 7)
      return;
    if (isDDR)
      p->ddr = uint8_t(data | p->mask);
    else
      p->dr = data;
    PortChanged(number);
  }
  else if (r >= 0x88 && r <= 0x8D)
    m_sci[1].Write(r - 0x88, data);
  else if (r >= 0xD8 && r <= 0xDD)
    m_sci[0].Write(r - 0xD8, data);
  else if (r >= 0xC8 && r <= 0xCC)
    m_timer8[0].Write(r - 0xC8, data);
  else if (r >= 0xD0 && r <= 0xD4)
    m_timer8[1].Write(r - 0xD0, data);
  else if (r >= 0xE0 && r <= 0xE9)
    m_adc.Write(r - 0xE0, data);
  else
  {
    switch (r)
    {
    case 0x91:
      // the flags are cleared by writing 0 after reading 1; CCLRA is written
      m_frtTCSR = uint8_t((m_frtTCSR & 0xFE & (data | ~m_frtTCSRRead)) | (data & 0x01));
      m_frtTCSRRead = 0;
      break;
    case 0x92: case 0x94: m_frtTemp = data; break;
    case 0x93: m_frc = uint16_t((m_frtTemp << 8) | data); break;
    case 0x95: m_ocr[(m_frtTOCR >> 4) & 1] = uint16_t((m_frtTemp << 8) | data); break;
    case 0x96: m_frtTCR = data; break;
    case 0x97: m_frtTOCR = uint8_t(data | 0xE0); break;
    case 0xC3:
      m_stcr = data;
      m_timer8[0].SetExtraClockBit(data & 1);
      m_timer8[1].SetExtraClockBit((data >> 1) & 1);
      break;
    case 0xC4: m_syscr = uint8_t((m_syscr & 0x08) | (data & ~0x08)); break;
    case 0xC6: m_iscr = data; break;
    case 0xC7: m_ier = data; break;
    default: m_other[r & 0x7F] = data; break;
    }
  }
  m_cpu.RequestIRQ();
}

uint8_t CH83334::Read8(uint32_t addr)
{
  addr &= 0xFFFF;
  if (addr >= 0xFB80 && addr < 0xFF80)
    return m_ram[addr - 0xFB80];
  if (addr >= 0xFF80)
    return RegRead8(uint8_t(addr));
  return m_host->ExtRead8(uint16_t(addr));
}

uint16_t CH83334::Read16(uint32_t addr)
{
  addr &= 0xFFFE;
  return uint16_t((Read8(addr) << 8) | Read8(addr + 1));
}

void CH83334::Write8(uint32_t addr, uint8_t data)
{
  addr &= 0xFFFF;
  if (addr >= 0xFB80 && addr < 0xFF80)
    m_ram[addr - 0xFB80] = data;
  else if (addr >= 0xFF80)
    RegWrite8(uint8_t(addr), data);
  else
    m_host->ExtWrite8(uint16_t(addr), data);
}

void CH83334::Write16(uint32_t addr, uint16_t data)
{
  addr &= 0xFFFE;
  if (addr == 0xFFA8)
  {
    // watchdog: the upper byte is a password (A5: TCSR, 5A: TCNT)
    m_other[(addr & 0x7F) + ((data >> 8) == 0x5A ? 1 : 0)] = uint8_t(data);
    return;
  }
  Write8(addr, uint8_t(data >> 8));
  Write8(addr + 1, uint8_t(data));
}

void CH83334::SaveState(CBlockFile *file, const char *name)
{
  m_cpu.SaveState(file, name);
  const std::string chip = std::string(name) + " Chip";
  file->NewBlock(chip.c_str(), __FILE__);
  file->Write(m_ram, sizeof(m_ram));
  for (auto &s : m_sci)
    s.SaveState(file);
  for (auto &t : m_timer8)
    t.SaveState(file);
  m_adc.SaveState(file);
  file->Write(m_port, sizeof(m_port));
  file->Write(m_lastOut, sizeof(m_lastOut));
  file->Write(&m_stcr, sizeof(m_stcr));
  file->Write(&m_syscr, sizeof(m_syscr));
  file->Write(&m_iscr, sizeof(m_iscr));
  file->Write(&m_ier, sizeof(m_ier));
  file->Write(&m_frc, sizeof(m_frc));
  file->Write(m_ocr, sizeof(m_ocr));
  file->Write(&m_frtTemp, sizeof(m_frtTemp));
  file->Write(&m_frtTCSR, sizeof(m_frtTCSR));
  file->Write(&m_frtTCSRRead, sizeof(m_frtTCSRRead));
  file->Write(&m_frtTCR, sizeof(m_frtTCR));
  file->Write(&m_frtTOCR, sizeof(m_frtTOCR));
  file->Write(&m_frtPrescale, sizeof(m_frtPrescale));
  file->Write(m_other, sizeof(m_other));
}

void CH83334::LoadState(CBlockFile *file, const char *name)
{
  m_cpu.LoadState(file, name);
  const std::string chip = std::string(name) + " Chip";
  if (file->FindBlock(chip.c_str()) != Result::OKAY)
  {
    fprintf(stderr, "Unable to load %s state. Save state file is corrupt.\n", chip.c_str());
    return;
  }
  file->Read(m_ram, sizeof(m_ram));
  for (auto &s : m_sci)
    s.LoadState(file);
  for (auto &t : m_timer8)
    t.LoadState(file);
  m_adc.LoadState(file);
  file->Read(m_port, sizeof(m_port));
  file->Read(m_lastOut, sizeof(m_lastOut));
  file->Read(&m_stcr, sizeof(m_stcr));
  file->Read(&m_syscr, sizeof(m_syscr));
  file->Read(&m_iscr, sizeof(m_iscr));
  file->Read(&m_ier, sizeof(m_ier));
  file->Read(&m_frc, sizeof(m_frc));
  file->Read(m_ocr, sizeof(m_ocr));
  file->Read(&m_frtTemp, sizeof(m_frtTemp));
  file->Read(&m_frtTCSR, sizeof(m_frtTCSR));
  file->Read(&m_frtTCSRRead, sizeof(m_frtTCSRRead));
  file->Read(&m_frtTCR, sizeof(m_frtTCR));
  file->Read(&m_frtTOCR, sizeof(m_frtTOCR));
  file->Read(&m_frtPrescale, sizeof(m_frtPrescale));
  file->Read(m_other, sizeof(m_other));
  m_cpu.RequestIRQ();
}
