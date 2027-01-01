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
 * NamcoSystem21.cpp
 *
 * Namco System 21 (the C67 DSP board). Ported from MAME's namcos21_c67.cpp,
 * namcos21_dsp_c67.cpp, namcos21_de.cpp, namco_c148.cpp, namco68.cpp and
 * namco_c139.cpp.
 *
 * Based on original work by Phil Stroffolino, David Haywood, Naibo, Angelo
 * Salese and K.Wilkins in MAME. Portions Copyright (c) Phil Stroffolino, David
 * Haywood, Naibo, Angelo Salese and K.Wilkins, used under the BSD 3-Clause
 * License: see Docs/README.txt.
 *
 * The CPUs run in slices of half a scan line (MAME: a quantum of 1/60000 s),
 * in turn: the master 68000, the slave 68000, the DSPs, the C68, the 6809.
 *
 * The DSPs are as MAME's: the master C67 (TMS320C25 with Namco's internal
 * ROM), and one slave doing the four slaves' work at 4 times the clock; the
 * transfer of the display list from the master to the slaves (the IDC) is
 * high level, as MAME's (transfer_dsp_data). The slave's output, the quads in
 * screen coordinates, goes to the polygon frame buffers (NamcoSystem21Video).
 *
 * Memory map (both 68000s; the master's and the slave's own below):
 *  200000-20FFFF  DSP RAM (the master DSP's data memory 8000-FFFF)
 *  400000         point RAM control (bit 5: the depth cue bank)
 *  440000         point RAM data (low byte, auto increment)
 *  480000-4807FF  depth cue tables (low byte)
 *  700000-71FFFF  C355 sprite RAM
 *  720000-720007  C355 position (scroll)
 *  740000-74FFFF  palette (R << 8 | G), 750000-75FFFF its extension (B; word 0 bits 8-10: the mixing mode)
 *  760000         video enable (bit 6)
 *  800000-8FFFFF  data ROM
 *  900000-90FFFF  shared RAM
 *  A00000-A00FFF  DPRAM (low byte; shared with the C68 and the 6809)
 *  B00000-B03FFF  C139 serial RAM, B80000-B8000F its registers
 *  C00000-DFFFFF  extra data ROM
 * Master: 000000-0FFFFF ROM, 100000-10FFFF RAM, 180000-183FFF NVRAM (low
 * byte), 1C0000-1FFFFF C148. Slave: 000000-07FFFF ROM, 100000-13FFFF RAM,
 * 1C0000-1FFFFF C148.
 *
 * Driver's Eyes is this board with Winning Run's DSP (one TMS320C25, MAME's
 * namcos21_dsp: see its section) and the two MB87077 volume controls, as
 * MAME's namcos21_de.cpp. It has three of these board stacks, one a screen,
 * linked by their C139s: the centre's sends, the sides' receive. Here each is
 * an instance (SUPERMODEL_NAMCOSYSTEM21_SCREEN=left or right for a side), the link
 * NamcoSystem22::CLink over the network.
 */

#include "NamcoSystem21/NamcoSystem21.h"
#include "Graphics/NamcoSystem21Render.h"
#include "Sound/YM2151.h"
#include "Graphics/SuperAA.h"
#include "GameInfo.h"
#include "ROMSet.h"
#include "BlockFile.h"
#include "Inputs/Inputs.h"
#include "OSD/Logger.h"
#include "OSD/Video.h"
#include "OSD/Audio.h"
#include "OSD/RefreshRate.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <set>
#include <string>

namespace
{
  constexpr double PIXEL_CLOCK = 38769220.0 / 4 * 2;
  constexpr int HTOTAL = 616;
  constexpr int TOTAL_LINES = 525;
  constexpr double FRAME_HZ = PIXEL_CLOCK / (HTOTAL * TOTAL_LINES);
  constexpr int SLICES_PER_LINE = 2;
  constexpr double SLICE_HZ = FRAME_HZ * TOTAL_LINES * SLICES_PER_LINE;
  constexpr double M68K_HZ = 49152000.0 / 4;
  constexpr double DSP_HZ = 40000000.0;           // (the TMS320C25 core counts input clocks)
  constexpr double C68_HZ = 49152000.0 / 6 / 4;   // the M37450's cycles (its input clock / 4, MAME's m3745x)
  constexpr double SOUND_HZ = 49152000.0 / 24;    // the 6809E's E clock
  constexpr unsigned C140_CLOCK = 49152000 / 8 / 288;
  constexpr unsigned YM2151_CLOCK = 3579545;
  constexpr double OUTPUT_RATE = 44100.0;
  constexpr int MAX_SAMPLES_PER_FRAME = 2048;
  enum { CPU_MASTER, CPU_SLAVE, CPU_DSP, CPU_C68, CPU_SOUND };

  CNamcoSystem21 *s_board = nullptr;   // for the 68000s' interrupt acknowledge callback

  inline bool BIT(unsigned v, unsigned n) { return ((v >> n) & 1) != 0; }

  int TakeCycles(double &credit, double hz)
  {
    credit += hz / SLICE_HZ;
    const double cycles = std::floor(credit);
    credit -= cycles;
    return int(cycles);
  }

  double OutputRefreshHz(Util::Config::Node &config)
  {
    return RefreshRate::GetHz(config, FRAME_HZ);
  }

  inline uint16_t GetBE16(const std::vector<uint8_t> &v, size_t offset)
  {
    return offset + 1 < v.size() ? uint16_t(v[offset] << 8 | v[offset + 1]) : 0;
  }
}


/******************************************************************************
 The 68000s' buses
******************************************************************************/

UINT8 CNamcoSystem21::C68KBus::Read8(UINT32 addr)
{
  const uint16_t w = b.ReadWord(m_cpu, addr & 0xFFFFFE);
  return (addr & 1) ? uint8_t(w) : uint8_t(w >> 8);
}

void CNamcoSystem21::C68KBus::Write8(UINT32 addr, UINT8 data)
{
  if (addr & 1)
    b.WriteWord(m_cpu, addr & 0xFFFFFE, data, 0x00FF);
  else
    b.WriteWord(m_cpu, addr & 0xFFFFFE, uint16_t(data << 8), 0xFF00);
}

uint16_t CNamcoSystem21::ReadWord(int cpu, uint32_t addr)
{
  addr &= 0xFFFFFF;
  if (addr < 0x200000)
  {
    if (cpu == MASTER)
    {
      if (addr < 0x100000)
        return GetBE16(m_masterROM, addr);
      if (addr < 0x110000)
        return GetBE16(m_masterRAM, addr - 0x100000);
      if (addr >= 0x180000 && addr < 0x184000)
        return m_nvram[(addr - 0x180000) >> 1];
    }
    else
    {
      if (addr < 0x80000)
        return GetBE16(m_slaveROM, addr);
      if (addr >= 0x100000 && addr < 0x140000)
        return GetBE16(m_slaveRAM, addr - 0x100000);
    }
    if (addr >= 0x1C0000)
      return C148Read(cpu, addr - 0x1C0000);
    return 0;
  }
  if (m_gameType == DRIVEYES && cpu == MASTER)
  {
    uint16_t data;
    if (DEReadWord(addr, data))
      return data;
  }
  switch (addr >> 16)
  {
  case 0x20:
    return m_dspRAM[(addr >> 1) & 0x7FFF];
  case 0x44: case 0x45: case 0x46: case 0x47:
    if (addr < 0x440002)
      return m_pointRAM[m_dsp.pointRAMIndex];
    return 0;
  case 0x48:
    if (addr < 0x480800)
      return m_depthcue[(m_dsp.pointRAMControl & 0x20) ? 1 : 0][(addr >> 1) & 0x3FF];
    return 0;
  case 0x70: case 0x71:
    return m_spriteRAM[(addr - 0x700000) >> 1];
  case 0x72:
    if (addr < 0x720008)
      return m_spritePosition[(addr >> 1) & 3];
    return 0;
  case 0x74:
    return m_paletteRAM[(addr >> 1) & 0x7FFF];
  case 0x75:
    return m_paletteExt[(addr >> 1) & 0x7FFF];
  case 0x76:
    return addr < 0x760002 ? m_videoEnable : 0;
  case 0x80: case 0x81: case 0x82: case 0x83: case 0x84: case 0x85: case 0x86: case 0x87:
  case 0x88: case 0x89: case 0x8A: case 0x8B: case 0x8C: case 0x8D: case 0x8E: case 0x8F:
    return GetBE16(m_dataROM, addr - 0x800000);
  case 0x90:
    return GetBE16(m_sharedRAM, addr - 0x900000);
  case 0xA0:
    if (addr < 0xA01000)
      return m_dpram[(addr >> 1) & 0x7FF];
    return 0;
  case 0xB0:
    if (m_gameType == DRIVEYES)
      return addr < 0xB04000 ? m_link.ReadRAM((addr - 0xB00000) >> 1) : 0;
    if (addr < 0xB04000)
      return GetBE16(m_c139RAM, addr - 0xB00000);
    return 0;
  case 0xB8:
    if (m_gameType == DRIVEYES)
      return addr < 0xB80010 ? m_link.ReadRegister((addr >> 1) & 7) : 0;
    if (addr < 0xB80002)
      return 4;   // (MAME's C139 status: "STATUS bit?")
    return 0;
  default:
    if (addr >= 0xC00000 && addr < 0xE00000)
      return GetBE16(m_edataROM, (addr - 0xC00000) & 0xFFFFF);
    return 0;
  }
}

void CNamcoSystem21::WriteWord(int cpu, uint32_t addr, uint16_t data, uint16_t mask)
{
  addr &= 0xFFFFFF;
  auto put = [&](std::vector<uint8_t> &v, size_t offset)
  {
    if (offset + 1 >= v.size())
      return;
    if (mask & 0xFF00)
      v[offset] = uint8_t(data >> 8);
    if (mask & 0x00FF)
      v[offset + 1] = uint8_t(data);
  };
  auto combine = [&](uint16_t &w) { w = uint16_t((w & ~mask) | (data & mask)); };
  if (addr < 0x200000)
  {
    if (cpu == MASTER)
    {
      if (addr >= 0x100000 && addr < 0x110000)
        return put(m_masterRAM, addr - 0x100000);
      if (addr >= 0x180000 && addr < 0x184000)
      {
        if (mask & 0x00FF)
          m_nvram[(addr - 0x180000) >> 1] = uint8_t(data);
        return;
      }
    }
    else if (addr >= 0x100000 && addr < 0x140000)
      return put(m_slaveRAM, addr - 0x100000);
    if (addr >= 0x1C0000)
      C148Write(cpu, addr - 0x1C0000, data);
    return;
  }
  if (m_gameType == DRIVEYES && cpu == MASTER && DEWriteWord(addr, data, mask))
    return;
  switch (addr >> 16)
  {
  case 0x20:
    DSPRAMWrite((addr >> 1) & 0x7FFF, data, mask);
    return;
  case 0x40:
    if (addr < 0x400002)
    {
      combine(m_dsp.pointRAMControl);
      m_dsp.pointRAMIndex = 0;   // (MAME: "HACK")
    }
    return;
  case 0x44:
    if (addr < 0x440002 && (mask & 0x00FF))
    {
      m_pointRAM[m_dsp.pointRAMIndex] = uint8_t(data);
      m_dsp.pointRAMIndex = (m_dsp.pointRAMIndex + 1) & (PTRAM_SIZE - 1);
    }
    return;
  case 0x48:
    if (addr < 0x480800 && (mask & 0x00FF))
      m_depthcue[(m_dsp.pointRAMControl & 0x20) ? 1 : 0][(addr >> 1) & 0x3FF] = uint8_t(data);
    return;
  case 0x70: case 0x71:
  {
    // (MAME's spriteram_w: the page 1 tables are also written to page 0's)
    const unsigned offset = (addr - 0x700000) >> 1;
    combine(m_spriteRAM[offset]);
    if (offset >= 0x8000 && offset < 0x9000)
      combine(m_spriteRAM[offset - 0x8000]);
    else if (offset >= 0xA000 && offset < 0xA200)
      combine(m_spriteRAM[offset - 0x9000]);
    return;
  }
  case 0x72:
    if (addr < 0x720008)
      combine(m_spritePosition[(addr >> 1) & 3]);
    return;
  case 0x74:
    combine(m_paletteRAM[(addr >> 1) & 0x7FFF]);
    return;
  case 0x75:
    combine(m_paletteExt[(addr >> 1) & 0x7FFF]);
    return;
  case 0x76:
    if (addr < 0x760002)
      combine(m_videoEnable);
    return;
  case 0x90:
    put(m_sharedRAM, addr - 0x900000);
    return;
  case 0xA0:
    if (addr < 0xA01000 && (mask & 0x00FF))
      m_dpram[(addr >> 1) & 0x7FF] = uint8_t(data);
    return;
  case 0xB0:
    if (m_gameType == DRIVEYES)
    {
      if (addr < 0xB04000)
        m_link.WriteRAM((addr - 0xB00000) >> 1, data, mask);
      return;
    }
    if (addr < 0xB04000)
      put(m_c139RAM, addr - 0xB00000);
    return;
  case 0xB8:
    if (m_gameType == DRIVEYES && addr < 0xB80010)
    {
      m_link.WriteRegister((addr >> 1) & 7, data, mask);
    }
    return;
  default:
    return;
  }
}


/******************************************************************************
 The C148s (namco_c148.cpp)
******************************************************************************/

// A 68000's interrupt input: the highest level asserted. A change while it
// runs (from one of its own accesses) is taken after the current instruction;
// the other 68000's is taken when it next runs.
void CNamcoSystem21::UpdateIRQ(int cpu)
{
  int level = 0;
  for (int i = 7; i > 0; i--)
    if (m_lines[cpu] & (1u << i))
    {
      level = i;
      break;
    }
  if (level == m_irqLevel[cpu])
    return;
  m_irqLevel[cpu] = level;
  if (m_activeCPU == cpu)
    M68KEndTimeslice();
}

void CNamcoSystem21::SetLine(int cpu, int level, bool asserted, bool hold)
{
  if (level <= 0 || level > 7)
    return;
  const uint8_t bit = uint8_t(1u << level);
  if (asserted)
  {
    m_lines[cpu] |= bit;
    if (hold)
      m_held[cpu] |= bit;
    else
      m_held[cpu] &= uint8_t(~bit);
  }
  else
  {
    m_lines[cpu] &= uint8_t(~bit);
    m_held[cpu] &= uint8_t(~bit);
  }
  UpdateIRQ(cpu);
}

// (a HOLD_LINE level is cleared by its acknowledge)
int CNamcoSystem21::IRQAck(int level)
{
  if (s_board && s_board->m_activeCPU >= 0 && level > 0 && level <= 7)
  {
    const int cpu = s_board->m_activeCPU;
    if (s_board->m_held[cpu] & (1u << level))
    {
      s_board->m_lines[cpu] &= uint8_t(~(1u << level));
      s_board->m_held[cpu] &= uint8_t(~(1u << level));
      int newLevel = 0;
      for (int i = 7; i > 0; i--)
        if (s_board->m_lines[cpu] & (1u << i))
        {
          newLevel = i;
          break;
        }
      s_board->m_irqLevel[cpu] = newLevel;
      M68KSetIRQ(newLevel);
    }
  }
  return M68K_INT_ACK_AUTOVECTOR;
}

void CNamcoSystem21::C148Reset(int cpu)
{
  C148 &c = m_c148[cpu];
  for (uint8_t *level : { &c.vblank, &c.pos, &c.cpu, &c.ex, &c.sci })
  {
    SetLine(cpu, *level, false);
    *level = 0;
  }
}

uint16_t CNamcoSystem21::C148Read(int cpu, uint32_t offset)
{
  C148 &c = m_c148[cpu];
  switch (offset >> 13)
  {
  case 0x04000 >> 13: return c.bus;
  case 0x06000 >> 13: return c.cpu & 7;
  case 0x08000 >> 13: return c.ex & 7;
  case 0x0A000 >> 13: return c.pos & 7;
  case 0x0C000 >> 13: return c.sci & 7;
  case 0x0E000 >> 13: return c.vblank & 7;
  case 0x16000 >> 13: SetLine(cpu, c.cpu, false); return 0;
  case 0x18000 >> 13: SetLine(cpu, c.ex, false); return 0;
  case 0x1A000 >> 13: SetLine(cpu, c.pos, false); return 0;
  case 0x1C000 >> 13: SetLine(cpu, c.sci, false); return 0;
  case 0x1E000 >> 13: SetLine(cpu, c.vblank, false); return 0;
  case 0x20000 >> 13: return 7;   // (ext: "EEPROM ready status")
  default: return 0;
  }
}

void CNamcoSystem21::C148Write(int cpu, uint32_t offset, uint16_t data)
{
  C148 &c = m_c148[cpu];
  auto level = [&](uint8_t &l)
  {
    SetLine(cpu, l, false);   // (the old level's acknowledged)
    l = uint8_t(data & 7);
  };
  switch (offset >> 13)
  {
  case 0x04000 >> 13: c.bus = uint8_t(data & 7); break;
  case 0x06000 >> 13: level(c.cpu); break;
  case 0x08000 >> 13: level(c.ex); break;
  case 0x0A000 >> 13: level(c.pos); break;
  case 0x0C000 >> 13: level(c.sci); break;
  case 0x0E000 >> 13: level(c.vblank); break;
  case 0x10000 >> 13:
    // the other CPU's interrupt (MAME: "Starblade relies on this for showing
    // large polygons")
    SetLine(cpu ^ 1, m_c148[cpu ^ 1].cpu, true);
    break;
  case 0x16000 >> 13: SetLine(cpu, c.cpu, false); break;
  case 0x18000 >> 13: SetLine(cpu, c.ex, false); break;
  case 0x1A000 >> 13: SetLine(cpu, c.pos, false); break;
  case 0x1C000 >> 13: SetLine(cpu, c.sci, false); break;
  case 0x1E000 >> 13: SetLine(cpu, c.vblank, false); break;
  case 0x22000 >> 13:
    if (cpu == MASTER)
      SoundReset(uint8_t(data & 7));
    break;
  case 0x24000 >> 13:
    if (cpu == MASTER)
      ResetSubCPUs(!BIT(data, 0));
    break;
  default:
    break;
  }
}

void CNamcoSystem21::SoundReset(uint8_t data)
{
  const bool reset = !BIT(data, 0);
  if (reset && !m_soundHalted)
    m_soundCPU.Reset();
  else if (!reset && m_soundHalted)
    m_soundCPU.Reset();
  m_soundHalted = reset;
  if (BIT(data, 2) && m_gameType != DRIVEYES)
    ResetKickstart();
}

void CNamcoSystem21::ResetSubCPUs(bool asserted)
{
  // the slave 68000 (its context can't change while the master runs: after
  // it). Only a change of the reset line counts: the master writes the
  // register with the line released again and again while the slave runs.
  const bool slaveHeld = m_slaveResetPending >= 0 ? m_slaveResetPending != 0 : m_slaveHalted;
  if (!asserted && !slaveHeld)
    ;
  else if (m_activeCPU == MASTER)
    m_slaveResetPending = asserted ? 1 : 0;
  else
  {
    M68KSetContext(&m_68K[SLAVE]);
    M68KReset();
    M68KGetContext(&m_68K[SLAVE]);
    m_slaveHalted = asserted;
  }
  // the C68
  if (asserted || m_c68Halted)
    m_c68.Reset();
  m_c68Halted = asserted;
  // the DSPs (not Driver's Eyes': MAME's reset_all_subcpus)
  if (m_gameType != DRIVEYES)
    ResetDSPs(asserted);
  if (asserted)
    C148Reset(SLAVE);
}


/******************************************************************************
 The DSPs (namcos21_dsp_c67.cpp)
******************************************************************************/

void CNamcoSystem21::DSPDeviceReset()
{
  m_polygons.Swap();
  m_polygons.Swap();
  m_dsp.masterSourceAddress = 0;
  m_dsp.slaveBytesAvailable = 0;
  m_dsp.slaveBytesAdvertised = 0;
  m_dsp.slaveInputStart = 0;
  m_dsp.slaveOutputSize = 0;
  m_dsp.masterDDrawSize = 0;
  m_dsp.masterFinished = 0;
  m_dsp.slaveActive = 0;
  m_dsp.pointRAMIndex = 0;
  m_dsp.pointRAMControl = 0;
  m_dsp.pointROMIndex = 0;
  m_dsp.pointData = 0;
  m_dsp.pointDataAvailable = 0;
  m_dsp.needKickstart = 1;
}

void CNamcoSystem21::ResetDSPs(bool asserted)
{
  // (MAME: "starblad/solvalou exiting service mode requires this otherwise 3d
  // becomes non-functional")
  if (asserted)
    DSPDeviceReset();
  if (m_dspsPresent && (asserted || m_dspsHalted))
  {
    m_masterDSP.Reset();
    m_slaveDSP.Reset();
  }
  m_dspsHalted = asserted;
}

void CNamcoSystem21::ResetKickstart()
{
  if (!m_dsp.needKickstart)
    return;
  m_dsp.needKickstart = 0;
  Kickstart();
}

void CNamcoSystem21::Kickstart()
{
  m_polygons.Swap();
  m_dsp.masterSourceAddress = 0;
  m_dsp.slaveOutputSize = 0;
  m_dsp.masterFinished = 0;
  m_dsp.slaveActive = 0;
  if (!m_dspsPresent)
    return;
  m_masterDSP.SetInputLine(CTMS32025::INT0, CTMS32025::HOLD);
  // (MAME: a pulse of the slave's reset line; from the slave's own access,
  // after its instruction)
  if (m_slaveDSPRunning)
  {
    m_slaveDSPResetPending = true;
    m_slaveDSP.AbortTimeslice();
  }
  else
    m_slaveDSP.Reset();
}

uint16_t CNamcoSystem21::CuskeyRead()
{
  // (MAME's: the protection's answers by the master DSP's PC)
  const uint16_t pc = m_masterDSP.GetPC();
  switch (m_gameType)
  {
  case SOLVALOU:
    switch (pc)
    {
    case 0x805E: return 0x0000;
    case 0x805F: return 0xFEBA;
    case 0x8067: return 0xFFFF;
    case 0x806E: return 0x0145;
    default: return 0;
    }
  case CYBERSLED:
    switch (pc)
    {
    case 0x8061: return 0xFE95;
    case 0x8069: return 0xFFFF;
    case 0x8070: return 0x016A;
    default: return 0;
    }
  case AIRCOMBAT:
    switch (pc)
    {
    case 0x8062: return 0xFEB9;
    case 0x806A: return 0xFFFF;
    case 0x8071: return 0x0146;
    default: return 0;
    }
  default:
    return 0;
  }
}

void CNamcoSystem21::TransmitWordToSlave(uint16_t data)
{
  const uint32_t offs = uint32_t(m_dsp.slaveInputStart + m_dsp.slaveBytesAvailable++);
  m_slaveInput[offs % DSP_BUF_MAX] = data;
  m_dsp.slaveActive = 1;
  if (m_dsp.slaveBytesAvailable >= int(DSP_BUF_MAX))
  {
    ErrorLog("Namco System 21: the IDC overflowed.");
    m_dsp.slaveBytesAvailable = DSP_BUF_MAX - 1;
  }
}

void CNamcoSystem21::TransferDSPData(bool first)
{
  uint16_t addr = m_dsp.masterSourceAddress;
  const bool mode = BIT(addr, 15);
  addr &= 0x7FFF;
  if (!addr)
    return;
  for (;;)
  {
    const uint16_t old = addr;
    const uint16_t code = m_dspRAM[addr];
    addr = (addr + 1) & 0x7FFF;
    if (!mode)
    {
      if (code == 0xFFFF)
      {
        m_dsp.masterSourceAddress = 0;
        return;
      }
      // a direct data transfer
      TransmitWordToSlave(code);
      for (int i = 0; i < code; i++)
      {
        TransmitWordToSlave(m_dspRAM[addr]);
        addr = (addr + 1) & 0x7FFF;
      }
    }
    else if (code == 0xFFFF)
    {
      addr = m_dspRAM[addr];
      m_dsp.masterSourceAddress = addr;
      addr &= 0x7FFF;
      if (old == addr)
        return;     // (a goto to itself: wait for the next)
      continue;
    }
    else if (first)
    {
      // the header
      TransmitWordToSlave(uint16_t(code + 1));
      for (int i = 0; i < code; i++)
      {
        TransmitWordToSlave(m_dspRAM[addr]);
        addr = (addr + 1) & 0x7FFF;
      }
    }
    else
    {
      // an object
      int32_t masterAddr = PointROM(code);
      const uint16_t len = m_dspRAM[addr];
      addr = (addr + 1) & 0x7FFF;
      for (;;)
      {
        int32_t subAddr = PointROM(uint32_t(masterAddr++));
        if (subAddr == 0xFFFFFF)
          break;
        const int primWords = uint16_t(PointROM(uint32_t(subAddr++)));
        if (primWords > 2)
        {
          TransmitWordToSlave(0);   // (pad)
          TransmitWordToSlave(uint16_t(len + 1));
          for (int i = 0; i < len; i++)
            TransmitWordToSlave(m_dspRAM[(addr + i) & 0x7FFF]);
          TransmitWordToSlave(0);   // (pad)
          TransmitWordToSlave(uint16_t(primWords + 1));
          for (int i = 0; i < primWords; i++)
            TransmitWordToSlave(uint16_t(PointROM(uint32_t(subAddr + i))));
        }
      }
      addr = uint16_t(addr + len);
    }
    first = false;
  }
}

uint16_t CNamcoSystem21::ReadWordFromSlaveInput()
{
  uint16_t data = 0;
  if (m_dsp.slaveBytesAvailable > 0)
  {
    data = m_slaveInput[size_t(m_dsp.slaveInputStart)];
    m_dsp.slaveInputStart = (m_dsp.slaveInputStart + 1) % int(DSP_BUF_MAX);
    m_dsp.slaveBytesAvailable--;
    if (m_dsp.slaveBytesAdvertised > 0)
      m_dsp.slaveBytesAdvertised--;
  }
  return data;
}

uint16_t CNamcoSystem21::InputBytesAdvertisedForSlave()
{
  if (m_dsp.slaveBytesAdvertised < m_dsp.slaveBytesAvailable)
    m_dsp.slaveBytesAdvertised++;
  else if (m_dsp.slaveActive && m_dsp.masterFinished && m_dsp.masterSourceAddress)
    Kickstart();
  return uint16_t(m_dsp.slaveBytesAdvertised);
}

void CNamcoSystem21::DSPRAMWrite(unsigned offset, uint16_t data, uint16_t mask)
{
  m_dspRAM[offset] = uint16_t((m_dspRAM[offset] & ~mask) | (data & mask));
  if (m_dsp.masterSourceAddress && offset == 1u + (m_dsp.masterSourceAddress & 0x7FFF))
    TransferDSPData(false);   // (the IDC goes on)
}

void CNamcoSystem21::RenderSlaveOutput(uint16_t data)
{
  if (m_dsp.slaveOutputSize >= 4096)
  {
    ErrorLog("Namco System 21: the slave DSP's output overflowed.");
    m_dsp.slaveOutputSize = 0;
  }
  m_slaveOutput[size_t(m_dsp.slaveOutputSize++)] = data;
  const uint16_t *source = m_slaveOutput.data();
  const uint16_t count = *source++;
  if (count && m_dsp.slaveOutputSize > count)
  {
    const uint16_t color = *source++;
    if (color & 0x8000)
      m_polygons.DrawDirectQuad(source, color);
    else
      m_polygons.DrawQuads(source, m_pointRAM.data(), PTRAM_SIZE, color);
    std::fill_n(m_slaveOutput.begin(), size_t(m_dsp.slaveOutputSize), uint16_t(0xFFFF));
    m_dsp.slaveOutputSize = 0;
  }
  else if (count == 0)
    m_dsp.slaveOutputSize = 0;   // (MAME: a fatal error)
}

uint16_t CNamcoSystem21::CMasterDSPBus::ProgramRead(uint16_t addr)
{
  if (addr >= 0x8000 && addr < 0xC000)
    return b.m_masterDSPProgram[addr - 0x8000];
  return 0;
}

void CNamcoSystem21::CMasterDSPBus::ProgramWrite(uint16_t addr, uint16_t data)
{
  if (addr >= 0x8000 && addr < 0xC000)
    b.m_masterDSPProgram[addr - 0x8000] = data;
}

uint16_t CNamcoSystem21::CMasterDSPBus::DataRead(uint16_t addr)
{
  if (addr >= 0x8000)
    return b.m_dspRAM[addr - 0x8000];
  if (addr >= 0x2000 && addr < 0x2010)
    return b.CuskeyRead();
  return 0;
}

void CNamcoSystem21::CMasterDSPBus::DataWrite(uint16_t addr, uint16_t data)
{
  if (addr >= 0x8000)
    b.DSPRAMWrite(addr - 0x8000u, data, 0xFFFF);
}

uint16_t CNamcoSystem21::CMasterDSPBus::IORead(unsigned port)
{
  DSPState &d = b.m_dsp;
  switch (port)
  {
  case 0x0:
    d.pointData = b.PointROM(d.pointROMIndex++);
    d.pointDataAvailable = 1;
    return uint16_t(d.pointData);
  case 0x1:
    if (d.pointDataAvailable)
    {
      d.pointDataAvailable = 0;
      return uint16_t((d.pointData >> 16) & 0xFF);
    }
    return 0x8000;    // (MAME: "IDC ack?")
  case 0x8: return 1;     // (the SMU's status)
  case 0xB: return 1;     // (configuration)
  case 0xF: return 0;     // (the master)
  default: return 0;
  }
}

void CNamcoSystem21::CMasterDSPBus::IOWrite(unsigned port, uint16_t data)
{
  DSPState &d = b.m_dsp;
  switch (port)
  {
  case 0x2:
    // the IDC's start
    d.masterSourceAddress = data;
    b.TransferDSPData(true);
    break;
  case 0x3:
    d.pointROMIndex = (d.pointROMIndex << 16) | data;
    break;
  case 0x8:
    if (~d.masterPortData[8] & data & 1)
      d.masterFinished = 1;
    d.masterPortData[8] = data;
    break;
  case 0xB:
    // (a direct quad on a rising edge)
    if (~d.masterPortData[0xB] & data & 1)
    {
      if (d.masterDDrawSize == 13)
      {
        const uint16_t color = d.masterDDrawBuffer[0];
        if (color & 0x8000)
          b.m_polygons.DrawDirectQuad(&d.masterDDrawBuffer[1], color);
      }
      d.masterDDrawSize = 0;
    }
    d.masterPortData[0xB] = data;
    break;
  case 0xC:
    if (d.masterDDrawSize < 256)
      d.masterDDrawBuffer[d.masterDDrawSize++] = data;
    break;
  default:
    break;
  }
}

uint16_t CNamcoSystem21::CSlaveDSPBus::ProgramRead(uint16_t addr)
{
  if (addr >= 0x8000 && addr < 0x9000)
    return b.m_slaveDSPProgram[addr - 0x8000];
  return 0;
}

void CNamcoSystem21::CSlaveDSPBus::ProgramWrite(uint16_t addr, uint16_t data)
{
  if (addr >= 0x8000 && addr < 0x9000)
    b.m_slaveDSPProgram[addr - 0x8000] = data;
}

uint16_t CNamcoSystem21::CSlaveDSPBus::IORead(unsigned port)
{
  switch (port)
  {
  case 0x0: return b.ReadWordFromSlaveInput();
  case 0x2: return b.InputBytesAdvertisedForSlave();
  case 0x3: return 0;   // (the render device's queue)
  case 0xF: return 1;   // (a slave)
  default: return 0;
  }
}

void CNamcoSystem21::CSlaveDSPBus::IOWrite(unsigned port, uint16_t data)
{
  if (port == 0)
    b.RenderSlaveOutput(data);
}


/******************************************************************************
 Driver's Eyes' DSP (namcos21_dsp.cpp, as Winning Run's)

 The master's map adds: 250000-25FFFF the DSP's tables (its data memory
 8000-FFFF), 280000-281FFF its program (writing the last word starts it),
 380000-38000F the communication RAM's control (word 2 bit 0: the bank the
 68000 sees; word 4: the DSP's busy flag), 3C0000-3C0FFF that bank.
******************************************************************************/

bool CNamcoSystem21::DEReadWord(uint32_t addr, uint16_t &data)
{
  switch (addr >> 16)
  {
  case 0x25:
    data = m_polyData[(addr >> 1) & 0x7FFF];
    return true;
  case 0x28:
    data = 0;
    return true;
  case 0x38:
  {
    const unsigned offset = (addr >> 1) & 7;
    data = addr >= 0x380010 ? 0 : offset == 4 ? m_deDSPState.busy : m_deDSPState.comRAMControl[offset];
    return true;
  }
  case 0x3C:
    data = addr < 0x3C1000 ? m_dspComRAM[0x800 * (m_deDSPState.comRAMControl[2] & 1) + ((addr >> 1) & 0x7FF)] : 0;
    return true;
  case 0x20: case 0x48:
    data = 0;   // (not the C67 board's DSP RAM and depth cue tables)
    return true;
  default:
    return false;
  }
}

bool CNamcoSystem21::DEWriteWord(uint32_t addr, uint16_t data, uint16_t mask)
{
  auto combine = [&](uint16_t &w) { w = uint16_t((w & ~mask) | (data & mask)); };
  switch (addr >> 16)
  {
  case 0x25:
    combine(m_polyData[(addr >> 1) & 0x7FFF]);
    return true;
  case 0x28:
    if (addr < 0x282000)
    {
      const unsigned offset = (addr >> 1) & 0xFFF;
      combine(m_deDSPProgram[offset]);
      if (offset == 0xFFF)
        m_deDSPSuspended = false;   // (MAME: "is this the real trigger?")
    }
    return true;
  case 0x38:
    if (addr < 0x380010)
    {
      const unsigned offset = (addr >> 1) & 7;
      const uint16_t prev = m_deDSPState.comRAMControl[offset];
      combine(m_deDSPState.comRAMControl[offset]);
      // (the polygon frame buffers swap with the communication RAM's banks;
      // as MAME's, the old value of the word written against word 2's)
      if ((prev ^ m_deDSPState.comRAMControl[2]) & 1)
        m_polygons.Swap();
    }
    return true;
  case 0x3C:
    if (addr < 0x3C1000)
      combine(m_dspComRAM[0x800 * (m_deDSPState.comRAMControl[2] & 1) + ((addr >> 1) & 0x7FF)]);
    return true;
  case 0x20: case 0x48:
    return true;
  default:
    return false;
  }
}

uint16_t CNamcoSystem21::DECuskeyRead()
{
  // (MAME's: the protection's answers by the DSP's PC, as Winning Run '91's)
  switch (m_deDSP.GetPC())
  {
  case 0x0064: return 0xFEBB;
  case 0x006C: return 0xFFFF;
  case 0x0073: return 0x0144;
  case 0x0075: return 0x0024;
  default: return 0;
  }
}

void CNamcoSystem21::DERenderWrite(uint16_t data)
{
  DEDSPState &d = m_deDSPState;
  if (d.polyIndex >= DE_MAX_POLY_PARAM)
  {
    ErrorLog("Namco System 21: the DSP's quad overflowed.");
    d.polyIndex = 0;
    return;
  }
  // (MAME: AR1 holds the vertices less one when the first word is written)
  if (d.polyIndex == 0)
    d.polySize = uint32_t(m_deDSP.GetAR(1) + 1) * 3 + 1;
  d.polyBuf[d.polyIndex++] = data;
  if (d.polyIndex == d.polySize)
  {
    const uint16_t *source = d.polyBuf;
    const uint16_t color = *source++;
    if (color & 0x8000)
      m_polygons.DrawDirectQuad(source, color);
    else
      m_polygons.DrawQuads(source, m_pointRAM.data(), PTRAM_SIZE, color);
    std::fill_n(d.polyBuf, d.polyIndex, uint16_t(0xFFFF));
    d.polyIndex = 0;
  }
}

void CNamcoSystem21::DECompleteWrite(uint16_t data)
{
  // (a rising edge resets the DSP: from its own access, after the instruction)
  if (~m_deDSPState.complete & data & 1)
  {
    m_deDSPState.polyIndex = 0;
    if (m_deDSPRunning)
    {
      m_deDSPResetPending = true;
      m_deDSP.AbortTimeslice();
    }
    else
      m_deDSP.Reset();
  }
  m_deDSPState.complete = data;
}

uint16_t CNamcoSystem21::CDEDSPBus::ProgramRead(uint16_t addr)
{
  return addr < 0x1000 ? b.m_deDSPProgram[addr] : 0;
}

void CNamcoSystem21::CDEDSPBus::ProgramWrite(uint16_t addr, uint16_t data)
{
  if (addr < 0x1000)
    b.m_deDSPProgram[addr] = data;
}

uint16_t CNamcoSystem21::CDEDSPBus::DataRead(uint16_t addr)
{
  if (addr >= 0x8000)
    return b.m_polyData[addr - 0x8000];
  if (addr >= 0x4000 && addr < 0x5000)
  {
    // (the bank the 68000 doesn't see)
    const unsigned bank = ~b.m_deDSPState.comRAMControl[2] & 1;
    return b.m_dspComRAM[(0x800 * bank + (addr - 0x4000)) & 0xFFF];
  }
  if (addr >= 0x2000 && addr < 0x2010)
    return b.DECuskeyRead();
  return 0;
}

void CNamcoSystem21::CDEDSPBus::DataWrite(uint16_t addr, uint16_t data)
{
  if (addr >= 0x4000 && addr < 0x5000)
  {
    const unsigned bank = ~b.m_deDSPState.comRAMControl[2] & 1;
    b.m_dspComRAM[(0x800 * bank + (addr - 0x4000)) & 0xFFF] = data;
  }
}

uint16_t CNamcoSystem21::CDEDSPBus::IORead(unsigned port)
{
  if (port == 0x8 || port == 0x9)
  {
    // the point ROM, auto increment
    DEDSPState &d = b.m_deDSPState;
    const uint16_t data = b.m_pointROM16.empty() ? 0 : b.m_pointROM16[d.pointROMAddr & (b.m_pointROM16.size() - 1)];
    d.pointROMAddr++;
    return data;
  }
  return 0;
}

void CNamcoSystem21::CDEDSPBus::IOWrite(unsigned port, uint16_t data)
{
  DEDSPState &d = b.m_deDSPState;
  switch (port)
  {
  case 0x8: d.pointROMAddr = (d.pointROMAddr & ~0xFFFFu) | data; break;
  case 0x9: d.pointROMAddr = (d.pointROMAddr & 0xFFFFu) | (uint32_t(data) << 16); break;
  case 0xA: b.DERenderWrite(data); break;
  case 0xB: d.busy = data; break;
  case 0xC: b.DECompleteWrite(data); break;
  default: break;
  }
}


/******************************************************************************
 The C68 (namco68.cpp)
******************************************************************************/

uint8_t CNamcoSystem21::CC68Bus::Read(uint16_t addr)
{
  if (addr >= 0x8000)
    return b.m_c68ROM[addr - 0x8000];
  if (addr == 0x2000)
    return b.m_dsw;
  if (addr == 0x3000)
    return b.m_mcuDI0;    // (DI0: Driver's Eyes' gearbox)
  if (addr >= 0x3001 && addr < 0x3004)
    return 0xFF;    // (DI1-3, unused)
  if (addr >= 0x5000 && addr < 0x5800)
    return b.m_dpram[addr - 0x5000];
  if (addr >= 0x6000 && addr < 0x7000)
  {
    b.m_c68.SetInputLine(CM740::INT1, false);   // (the vblank's acknowledge)
    return 0;
  }
  return 0;
}

void CNamcoSystem21::CC68Bus::Write(uint16_t addr, uint8_t data)
{
  if (addr >= 0x5000 && addr < 0x5800)
    b.m_dpram[addr - 0x5000] = data;
}

uint8_t CNamcoSystem21::CC68Bus::PortRead(int port)
{
  switch (port)
  {
  case 3:
  {
    // coins, test, service (the nibbles swapped)
    const uint8_t c = b.m_mcuC;
    return uint8_t((c >> 4) | (c << 4));
  }
  case 5:
  {
    // the players' inputs, multiplexed (MAME: "C68 looks like a drop-in
    // replacement for C65, so the port mappings must be scrambled")
    const uint16_t ret = uint16_t(b.m_mcuH << 8 | b.m_mcuB);
    static const int mux1[8] = { 14, 0, 2, 4, 12, 10, 8, 6 };   // (bits 0-7 from these)
    static const int mux0[8] = { 15, 1, 3, 5, 13, 11, 9, 7 };
    const int *m = b.m_playerMux ? mux1 : mux0;
    uint8_t v = 0;
    for (int i = 0; i < 8; i++)
      v |= uint8_t(((ret >> m[i]) & 1) << i);
    return v;
  }
  case 6:
    return 0;
  default:
    return 0xFF;
  }
}

void CNamcoSystem21::CC68Bus::PortWrite(int port, uint8_t data)
{
  if (port == 3)
    b.m_playerMux = (data & 0x80) ? 1 : 0;
}

uint8_t CNamcoSystem21::CC68Bus::ADRead(int channel)
{
  return b.m_analog[channel & 7];
}

void CNamcoSystem21::UpdateInputs()
{
  if (!m_inputs)
    return;
  auto sw = [](const std::shared_ptr<CSwitchInput> &in) -> bool { return in && in->value; };
  auto axis = [](const std::shared_ptr<CAxisInput> &in) { return in ? unsigned(in->value) : 0x80u; };
  // the test switch (MAME's DSW bit 0, "service mode") stays where it's put
  const bool testKey = sw(m_inputs->test[0]);
  if (testKey && !m_testKeyWas)
    m_testSwitch = !m_testSwitch;
  m_testKeyWas = testKey;

  if (m_gameType == DRIVEYES)
  {
    // (MAME's driveyes, the centre screen's stack; active low)
    m_mcuC = 0xFF;
    if (sw(m_inputs->coin[0])) m_mcuC &= ~0x20;
    if (sw(m_inputs->coin[1])) m_mcuC &= ~0x10;
    if (sw(m_inputs->service[0])) m_mcuC &= ~0x80;
    m_mcuB = 0xFF;                        // (bit 3: the clutch, released)
    m_mcuH = 0xFF;
    if (sw(m_inputs->start[0])) m_mcuH &= ~0x20;   // the green button
    if (sw(m_inputs->start[1])) m_mcuH &= ~0x08;   // the red button
    m_dsw = 0xFF;                         // (bits 2-3 set: the centre screen; bit 5: "PCM ROM" 2M)
    if (m_testSwitch)
      m_dsw &= ~0x01;
    for (auto &a : m_analog)
      a = 0xFF;
    auto analog = [](const std::shared_ptr<CAnalogInput> &in) { return in ? std::min(unsigned(in->value), 0xFFu) : 0u; };
    m_analog[1] = uint8_t(analog(m_inputs->accelerator) * 0x40 / 0xFF);
    m_analog[2] = uint8_t(std::min(axis(m_inputs->steering), 0xFFu));
    m_analog[3] = uint8_t(analog(m_inputs->brake) * 0x40 / 0xFF);
    // the gearbox: an H gate (MAME's namcoio_gearbox; active low up, down,
    // left, right), here moved a gear at a time by the shift up and down
    const bool up = sw(m_inputs->gearShiftUp), down = sw(m_inputs->gearShiftDown);
    if (up && !m_shiftUpWas && m_gear < 6) m_gear++;
    if (down && !m_shiftDownWas && m_gear > 0) m_gear--;
    m_shiftUpWas = up;
    m_shiftDownWas = down;
    static const uint8_t gate[7] = { 0x0F, 0x0A, 0x09, 0x0E, 0x0D, 0x06, 0x05 };   // N, 1-6
    m_mcuDI0 = uint8_t(0xF0 | gate[m_gear]);
    if (m_screen != SCREEN_CENTRE)
    {
      // a side screen's board: no controls (the centre's reach it over the
      // link); the screen DIP switches 3-4 (MAME's: 08 left, 04 right)
      m_mcuB = m_mcuC = m_mcuH = m_mcuDI0 = 0xFF;
      for (auto &a : m_analog)
        a = 0xFF;
      m_dsw &= m_screen == SCREEN_LEFT ? ~0x04 : ~0x08;
    }
    return;
  }

  // (MAME's starblad inputs, active low)
  // (Solvalou has no start buttons: its bits 7 and 6 are debug switches)
  m_mcuB = 0xFF;
  if (m_gameType != SOLVALOU)
  {
    if (sw(m_inputs->start[0])) m_mcuB &= ~0x80;
    if (sw(m_inputs->start[1])) m_mcuB &= ~0x40;
  }
  m_mcuC = 0xFF;
  if (sw(m_inputs->coin[0])) m_mcuC &= ~0x20;
  if (sw(m_inputs->coin[1])) m_mcuC &= ~0x10;
  if (sw(m_inputs->service[0])) m_mcuC &= ~0x80;
  m_mcuH = 0xFF;
  if (sw(m_inputs->analogJoyTrigger1)) m_mcuH &= ~0x20;
  if (sw(m_inputs->analogJoyTrigger2)) m_mcuH &= ~0x08;
  // (Solvalou has two buttons, Cyber Sled three)
  if (m_gameType != SOLVALOU)
  {
    if (sw(m_inputs->analogJoyEvent1)) m_mcuH &= ~0x02;
  }
  if (m_gameType == STARBLADE || m_gameType == AIRCOMBAT)
  {
    if (sw(m_inputs->analogJoyEvent2)) m_mcuH &= ~0x01;
  }
  m_dsw = 0xFF & ~0x20;   // ("PCM ROM": 4M)
  if (m_testSwitch)
  {
    // Air Combat's test switch is an input, not the DIP switch
    if (m_gameType == AIRCOMBAT)
      m_mcuC &= ~0x40;
    else
      m_dsw &= ~0x01;
  }
  for (auto &a : m_analog)
    a = 0xFF;
  const unsigned x = axis(m_inputs->analogJoyX), y = axis(m_inputs->analogJoyY);
  if (m_gameType == CYBERSLED)
  {
    // (MAME's cybsled: twin sticks, each axis 3F-BF; the left stick is
    // AN3/AN1, the right AN2/AN0; the view change button is MCUH bit 1)
    auto stick = [](unsigned v) { return uint8_t(0x3F + std::min(v, 0xFFu) * 0x80 / 0xFF); };
    m_analog[3] = stick(x);
    m_analog[1] = stick(y);
    m_analog[2] = stick(axis(m_inputs->analogJoy2X));
    m_analog[0] = stick(axis(m_inputs->analogJoy2Y));
    return;
  }
  if (m_gameType == AIRCOMBAT)
  {
    // (MAME's aircomb: the stick's X 40-C0 and Y 08-F8, the throttle 40-C0)
    const unsigned throttle = m_inputs->throttle ? unsigned(m_inputs->throttle->value) : 0u;
    m_analog[1] = uint8_t(0x40 + x * 0x80 / 0xFF);
    m_analog[2] = uint8_t(0x08 + y * (0xF8 - 0x08) / 0xFF);
    m_analog[3] = uint8_t(0x40 + std::min(throttle, 0xFFu) * 0x80 / 0xFF);
    return;
  }
  m_analog[1] = uint8_t(std::clamp(x, 1u, 0xFFu));
  if (m_gameType == STARBLADE)
    m_analog[2] = uint8_t(0x18 + y * (0xE8 - 0x18) / 0xFF);
  else
    m_analog[2] = uint8_t(std::clamp(y, 1u, 0xFFu));
}


/******************************************************************************
 Sound (the 6809, the C140, the YM2151)
******************************************************************************/

// The 6809's map:
//  0000-3FFF  banked ROM (16 KB banks, C001 bits 4-7)
//  4000-4001  YM2151
//  5000-5FFF  C140 (mirrored every 0x200)
//  7000-7FFF  DPRAM (mirrored)
//  8000-9FFF  RAM
//  C000-FFFF  ROM (the first 16 KB)
uint8_t CNamcoSystem21::CSoundBus::Read(uint16_t addr)
{
  if (addr < 0x4000)
  {
    const size_t banks = std::max<size_t>(1, b.m_audioROM.size() / 0x4000);
    return b.m_audioROM[(size_t(b.m_audioBank) % banks) * 0x4000 + addr];
  }
  if (addr >= 0xC000)
    return b.m_audioROM[addr - 0xC000];
  if (addr < 0x4002)
  {
    b.UpdateSound();
    return b.m_ym2151->Read(addr & 1);
  }
  if (addr >= 0x5000 && addr < 0x6000)
  {
    b.UpdateSound();
    return b.m_c140.Read(addr & 0x1FF);
  }
  if (addr >= 0x7000 && addr < 0x8000)
    return b.m_dpram[addr & 0x7FF];
  if (addr >= 0x8000 && addr < 0xA000)
    return b.m_soundRAM[addr - 0x8000];
  return 0;
}

void CNamcoSystem21::CSoundBus::Write(uint16_t addr, uint8_t data)
{
  if (addr < 0x4000)
    return;
  if (addr < 0x4002)
  {
    b.UpdateSound();
    b.m_ym2151->Write(addr & 1, data);
  }
  else if (addr >= 0x5000 && addr < 0x6000)
  {
    b.UpdateSound();
    b.m_c140.Write(addr & 0x1FF, data);
  }
  else if ((addr == 0x6000 || addr == 0x6001) && b.m_gameType == DRIVEYES)
    b.MB87077Write(0, addr & 1, data);
  else if ((addr == 0x6800 || addr == 0x6801) && b.m_gameType == DRIVEYES)
    b.MB87077Write(1, addr & 1, data);
  else if (addr >= 0x7000 && addr < 0x8000)
    b.m_dpram[addr & 0x7FF] = data;
  else if (addr >= 0x8000 && addr < 0xA000)
    b.m_soundRAM[addr - 0x8000] = data;
  else if (addr == 0xC001)
    b.m_audioBank = data >> 4;
}

// (Driver's Eyes: MB87077 0 the C140's volumes, 1 the YM2151's)
void CNamcoSystem21::MB87077Write(int chip, int offset, uint8_t data)
{
  MB87077 &m = m_mb87077[chip];
  if (offset & 1)
    m.control = data & 0x1F;
  else
  {
    UpdateSound();    // (the samples so far at the old gains)
    m.data = data & 0x3F;
    m.latch[m.control & 3] = uint16_t((m.control << 4 & 0x1C0) | m.data);
  }
}

namespace
{
  // An MB87077 channel's gain (MAME's gain_recalc): EN clear mutes, C32 -32
  // dB, C0 0 dB, else -0.5 dB a step of the inverted data
  float MBGain(uint16_t latch)
  {
    int index;
    if (~latch & 0x40)
      return 0.0f;
    if (latch & 0x100)
      index = 64;
    else if (latch & 0x80)
      index = 0;
    else
      index = ~latch & 0x3F;
    return std::pow(10.0f, (-0.5f * float(index)) / 20.0f);
  }
}

// The sound chips' samples up to the 6809's time
void CNamcoSystem21::UpdateSound()
{
  const uint64_t c140Target = m_soundCycles * C140_CLOCK / uint64_t(SOUND_HZ);
  if (c140Target > m_c140Done)
  {
    int16_t l[256], r[256];
    while (m_c140Done < c140Target)
    {
      const int n = int(std::min<uint64_t>(256, c140Target - m_c140Done));
      m_c140.Generate(l, r, n);
      for (int i = 0; i < n; i++)
      {
        m_c140L.push_back(l[i] / 32768.0f);
        m_c140R.push_back(r[i] / 32768.0f);
      }
      m_c140Done += uint64_t(n);
    }
  }
  const uint64_t ymNow = m_soundCycles * YM2151_CLOCK / uint64_t(SOUND_HZ);
  m_ym2151->RunTimers(ymNow);
  const uint64_t ymTarget = ymNow / 64;
  if (ymTarget > m_ymDone)
  {
    float l[256], r[256];
    while (m_ymDone < ymTarget)
    {
      const int n = int(std::min<uint64_t>(256, ymTarget - m_ymDone));
      m_ym2151->Generate(l, r, n);
      m_ymL.insert(m_ymL.end(), l, l + n);
      m_ymR.insert(m_ymR.end(), r, r + n);
      m_ymDone += uint64_t(n);
    }
  }
}

void CNamcoSystem21::ResetAudio()
{
  m_outRate = OUTPUT_RATE * FRAME_HZ / OutputRefreshHz(m_config);
  m_sampleRemainder = 0.0;
}

void CNamcoSystem21::MixAudio()
{
  if (m_outRate != OUTPUT_RATE * FRAME_HZ / OutputRefreshHz(m_config))
    ResetAudio();
  UpdateSound();
  const double samples = m_outRate / FRAME_HZ + m_sampleRemainder;
  const int numSamples = std::min(int(samples), MAX_SAMPLES_PER_FRAME);
  m_sampleRemainder = samples - numSamples;

  // each chip's frame of samples stretched to the output's (MAME's mix: the
  // C140 at 0.5, the YM2151 at 0.3)
  auto resample = [numSamples](const std::vector<float> &in, int k) -> float
  {
    if (in.empty())
      return 0.0f;
    const double pos = double(k) * double(in.size()) / double(numSamples);
    const size_t i = std::min(size_t(pos), in.size() - 1);
    const size_t j = std::min(i + 1, in.size() - 1);
    const float frac = float(pos - double(i));
    return in[i] + (in[j] - in[i]) * frac;
  };
  const bool emulateSound = m_config["EmulateSound"].ValueAsDefault<bool>(true);
  const float volume = float(std::clamp(m_config["SoundVolume"].ValueAsDefault<int>(100), 0, 200)) / 100.0f;
  // (Driver's Eyes: the side screens' boards have no speakers, as MAME's)
  const float scale = emulateSound && m_screen == SCREEN_CENTRE ? 32768.0f * volume : 0.0f;
  // (Driver's Eyes, as Winning Run: each of the four speakers' gains from the
  // MB87077s, channels 0 FR, 1 RR, 2 FL, 3 RL; the mixers at 0.5)
  float gc[4] = {}, gy[4] = {};
  for (int i = 0; i < 4 && m_gameType == DRIVEYES; i++)
  {
    gc[i] = MBGain(m_mb87077[0].latch[i]) * 0.5f * scale * 0.5f;
    gy[i] = MBGain(m_mb87077[1].latch[i]) * 0.3f * scale * 0.5f;
  }
  for (int k = 0; k < numSamples && m_gameType == DRIVEYES; k++)
  {
    const float cl = resample(m_c140L, k), cr = resample(m_c140R, k);
    const float yl = resample(m_ymL, k), yr = resample(m_ymR, k);
    m_outR[k] = cr * gc[0] + yr * gy[0];
    m_rearR[k] = cr * gc[1] + yr * gy[1];
    m_outL[k] = cl * gc[2] + yl * gy[2];
    m_rearL[k] = cl * gc[3] + yl * gy[3];
  }
  for (int k = 0; k < numSamples && m_gameType != DRIVEYES; k++)
  {
    const float l = (resample(m_c140L, k) * 0.5f + resample(m_ymL, k) * 0.3f) * scale;
    const float r = (resample(m_c140R, k) * 0.5f + resample(m_ymR, k) * 0.3f) * scale;
    if (m_gameType == CYBERSLED)
    {
      // (MAME: the speakers are front and rear, each in the middle: the
      // chips' right output in front, the left behind. Mixed to stereo, the
      // two come out at MAME's 0.25 and 0.15.)
      m_outL[k] = m_outR[k] = r;
      m_rearL[k] = m_rearR[k] = l;
    }
    else
    {
      m_outL[k] = m_rearL[k] = l;
      m_outR[k] = m_rearR[k] = r;
    }
  }
  m_c140L.clear();
  m_c140R.clear();
  m_ymL.clear();
  m_ymR.clear();
  if (const char *raw = getenv("SUPERMODEL_NAMCOSYSTEM21_AUDIO"))
  {
    static FILE *fp = fopen(raw, "wb");
    if (fp)
      for (int k = 0; k < numSamples; k++)
      {
        int16_t s[2] = { int16_t(std::clamp(m_outL[k], -32768.0f, 32767.0f)), int16_t(std::clamp(m_outR[k], -32768.0f, 32767.0f)) };
        fwrite(s, sizeof(s), 1, fp);
      }
  }
  OutputAudio(unsigned(numSamples), m_outL.data(), m_outR.data(), m_rearL.data(), m_rearR.data(),
    m_config["FlipStereo"].ValueAsDefault<bool>(false));
}


/******************************************************************************
 Video
******************************************************************************/

void CNamcoSystem21::VBlank()
{
  // (MAME's vblank_irq)
  SetLine(MASTER, m_c148[MASTER].vblank, true, true);
  SetLine(SLAVE, m_c148[SLAVE].vblank, true, true);
  m_c68.SetInputLine(CM740::INT1, true);
  MakeFrame();
}

void CNamcoSystem21::MakeFrame()
{
  // the colours (xBRG_888: the extension's low byte blue, the palette word red << 8 | green)
  for (int i = 0; i < NamcoSystem21::NUM_PENS; i++)
  {
    const uint16_t w = m_paletteRAM[size_t(i)], e = m_paletteExt[size_t(i)];
    m_palette[size_t(i)] = uint32_t(w >> 8) << 16 | uint32_t(w & 0xFF) << 8 | (e & 0xFF);
  }
  m_sprites.Render(m_spriteLayer.data());
  m_frameValid = true;
  const bool enabled = BIT(m_videoEnable, 6);
  const int pri1 = (m_paletteExt[0] >> 8) & 7;
  if (m_softwareRender)
  {
    if (!enabled)
      std::fill(m_image.begin(), m_image.end(), 0xFF000000u);
    else
    {
      if (m_gameType == DRIVEYES)
        NamcoSystem21::MixDriverEyes(m_pens.data(), m_spriteLayer.data(), m_polygons.VisiblePens());
      else
        NamcoSystem21::Mix(m_pens.data(), m_spriteLayer.data(), m_polygons.VisiblePens(), m_polygons.VisibleZ(), pri1);
      for (size_t i = 0; i < m_image.size(); i++)
        m_image[i] = 0xFF000000u | m_palette[m_pens[i] & 0x7FFF];
    }
  }
}

void CNamcoSystem21::WriteDump()
{
  // Debugging aid: "n:prefix" writes every n-th frame to prefix_<frame>.bmp
  // (the software renderer's image, or what the GPU drew)
  const char *every = getenv("SUPERMODEL_NAMCOSYSTEM21_DUMP_EVERY");
  if (!every || !m_frameValid)
    return;
  unsigned n = 0;
  char prefix[1000] = { 0 };
  if (sscanf(every, "%u:%999s", &n, prefix) != 2 || !n || (m_frameNumber % n) != 0)
    return;
  char file[1024];
  snprintf(file, sizeof(file), "%s_%05u.bmp", prefix, unsigned(m_frameNumber));
  if (!m_softwareRender)
  {
    if (m_render)
      m_render->RequestDump(file);
    return;
  }
  if (FILE *fp = fopen(file, "wb"))
  {
    const int w = NamcoSystem21::SCREEN_WIDTH, h = NamcoSystem21::SCREEN_HEIGHT;
    const uint32_t dataSize = uint32_t(w * h * 3), fileSize = 54 + dataSize;
    uint8_t header[54] = { 'B', 'M' };
    auto put32 = [&header](int at, uint32_t v) { for (int i = 0; i < 4; i++) header[at + i] = uint8_t(v >> (8 * i)); };
    put32(2, fileSize); put32(10, 54); put32(14, 40); put32(18, uint32_t(w)); put32(22, uint32_t(h));
    header[26] = 1; header[28] = 24; put32(34, dataSize);
    fwrite(header, 1, sizeof(header), fp);
    std::vector<uint8_t> row(size_t(w) * 3);
    for (int y = h - 1; y >= 0; y--)
    {
      for (int x = 0; x < w; x++)
      {
        const uint32_t p = m_image[size_t(y) * w + x];
        row[x * 3 + 0] = uint8_t(p);
        row[x * 3 + 1] = uint8_t(p >> 8);
        row[x * 3 + 2] = uint8_t(p >> 16);
      }
      fwrite(row.data(), 1, row.size(), fp);
    }
    fclose(fp);
  }
}

void CNamcoSystem21::RenderFrame(void)
{
  if (BeginFrameVideo() && m_render && m_frameValid)
  {
    CNamcoSystem21Render::VideoFrame frame;
    frame.valid = true;
    frame.enabled = BIT(m_videoEnable, 6);
    if (m_softwareRender)
      frame.softwareImage = &m_image;
    else
    {
      frame.quads = &m_polygons.VisibleQuads();
      frame.spriteLayer = m_spriteLayer.data();
      frame.palette = m_palette.data();
      frame.pri1 = (m_paletteExt[0] >> 8) & 7;
      frame.driverEyes = m_gameType == DRIVEYES;
    }
    m_render->DrawFrame(frame);
    if (m_superAA)
      m_superAA->Draw();
  }
  EndFrameVideo();
}


/******************************************************************************
 Running
******************************************************************************/

void CNamcoSystem21::Run68K(int cpu, int cycles)
{
  M68KSetContext(&m_68K[cpu]);   // (each context keeps its bus, attached at Init)
  // (active first: an interrupt can be taken, and acknowledged, in M68KSetIRQ)
  m_activeCPU = cpu;
  M68KSetIRQ(m_irqLevel[cpu]);
  while (cycles > 0)
  {
    const int done = M68KRun(cycles);
    M68KSetIRQ(m_irqLevel[cpu]);    // (a level changed during the run: taken now)
    cycles -= std::max(done, 1);
  }
  m_activeCPU = -1;
  M68KGetContext(&m_68K[cpu]);
  m_frac[cpu] += double(cycles);    // (an overshoot is paid back)

  if (m_slaveResetPending >= 0)
  {
    M68KSetContext(&m_68K[SLAVE]);
    M68KReset();
    M68KGetContext(&m_68K[SLAVE]);
    m_slaveHalted = m_slaveResetPending != 0;
    m_slaveResetPending = -1;
  }
}

void CNamcoSystem21::RunSlice()
{
  const int masterCycles = TakeCycles(m_frac[CPU_MASTER], M68K_HZ);
  Run68K(MASTER, masterCycles);
  const int slaveCycles = TakeCycles(m_frac[CPU_SLAVE], M68K_HZ);
  if (!m_slaveHalted)
    Run68K(SLAVE, slaveCycles);

  // the DSPs: the master's clocks, the slave 4 times as many
  const int dspClocks = TakeCycles(m_frac[CPU_DSP], DSP_HZ);
  if (m_dspsPresent && !m_dspsHalted)
  {
    m_masterDSP.Run(dspClocks);
    int slaveClocks = dspClocks * 4;
    m_slaveDSPRunning = true;
    while (slaveClocks > 0)
    {
      slaveClocks -= std::max(m_slaveDSP.Run(slaveClocks), 1);
      if (m_slaveDSPResetPending)
      {
        m_slaveDSPResetPending = false;
        m_slaveDSP.Reset();
      }
    }
    m_slaveDSPRunning = false;
  }
  if (m_gameType == DRIVEYES && !m_deDSPSuspended)
  {
    int clocks = dspClocks;
    m_deDSPRunning = true;
    while (clocks > 0)
    {
      clocks -= std::max(m_deDSP.Run(clocks), 1);
      if (m_deDSPResetPending)
      {
        m_deDSPResetPending = false;
        m_deDSP.Reset();
      }
    }
    m_deDSPRunning = false;
  }

  const int c68Cycles = TakeCycles(m_frac[CPU_C68], C68_HZ);
  if (!m_c68Halted && !m_c68ROM.empty())
    m_c68.Run(c68Cycles);

  const int soundCycles = TakeCycles(m_frac[CPU_SOUND], SOUND_HZ);
  if (!m_soundHalted)
    m_soundCPU.Run(soundCycles);
  m_soundCycles += uint64_t(soundCycles);
  UpdateSound();
}

void CNamcoSystem21::RunFrame(void)
{
  UpdateInputs();
  // From the start of vblank round to the end of the frame's last visible
  // line: the start of vblank (the interrupts, the frame drawn) ends the frame
  for (int line = 0; line < TOTAL_LINES; line++)
  {
    for (int s = 0; s < SLICES_PER_LINE; s++)
      RunSlice();
    if (m_gameType == DRIVEYES)
    {
      // the C139, once a line: its interrupt is the C148s' SCI level (the
      // slave's, on Driver's Eyes)
      m_link.Tick([this]()
      {
        bool raised = false;
        for (int cpu = 0; cpu < 2; cpu++)
          if (m_c148[cpu].sci)
          {
            SetLine(cpu, m_c148[cpu].sci, true);
            raised = true;
          }
        return raised;
      });
      // (the C139's interrupt output stays asserted until the game clears
      // its status: an acknowledge of the C148 alone doesn't lose it)
      if (m_link.RequestPending())
        for (int cpu = 0; cpu < 2; cpu++)
          if (m_c148[cpu].sci && !(m_lines[cpu] & (1u << m_c148[cpu].sci)))
            SetLine(cpu, m_c148[cpu].sci, true);
    }
  }
  if (m_gameType == DRIVEYES)
    m_link.FrameSync();   // (the frames sent this frame, to and from the other boards)
  VBlank();
  m_frameNumber++;
  MixAudio();
  if (const char *log = getenv("SUPERMODEL_NAMCOSYSTEM21_LOG"))
  {
    if ((m_frameNumber % 60) == 0 || (log[0] == '2' && m_frameNumber < 200))
    {
      M68KSetContext(&m_68K[MASTER]);
      const uint32_t masterPC = M68KGetPC();
      M68KSetContext(&m_68K[SLAVE]);
      const uint32_t slavePC = M68KGetPC();
      DebugLog("Namco System 21 frame %llu: master PC=%06X lines=%02X, slave PC=%06X lines=%02X halted=%d, DSPs halted=%d PC=%04X/%04X, C68 PC=%04X halted=%d, 6809 PC=%04X halted=%d, quads=%u video=%04X\n",
               (unsigned long long) m_frameNumber, masterPC, m_lines[MASTER], slavePC, m_lines[SLAVE], m_slaveHalted ? 1 : 0,
               m_dspsHalted ? 1 : 0, m_masterDSP.GetPC(), m_slaveDSP.GetPC(), m_c68.GetPC(), m_c68Halted ? 1 : 0,
               m_soundCPU.GetPC(), m_soundHalted ? 1 : 0, unsigned(m_polygons.VisibleQuads().size()), m_videoEnable);
    }
  }
  WriteDump();
  RenderFrame();
}

double CNamcoSystem21::GetNativeRefreshRateHz(void) const
{
  return FRAME_HZ;
}

void CNamcoSystem21::Reset(void)
{
  // (MAME's machine_reset: the sound CPU and the sub CPUs held in reset)
  m_audioBank = 0;
  m_soundCPU.Reset();
  m_soundHalted = true;
  m_c140.Reset();
  m_ym2151->Reset();
  m_videoEnable = 0;
  m_playerMux = 0;
  for (int cpu = 0; cpu < 2; cpu++)
  {
    m_c148[cpu] = C148();
    m_lines[cpu] = m_held[cpu] = 0;
    m_irqLevel[cpu] = 0;
  }
  m_slaveResetPending = -1;
  m_activeCPU = -1;
  M68KSetContext(&m_68K[SLAVE]);
  M68KSetIRQ(0);
  M68KReset();
  M68KGetContext(&m_68K[SLAVE]);
  ResetSubCPUs(true);
  M68KSetContext(&m_68K[MASTER]);
  M68KSetIRQ(0);
  M68KReset();
  M68KGetContext(&m_68K[MASTER]);
  if (m_gameType == DRIVEYES)
  {
    // (the DSP suspended until its program is loaded)
    for (auto &m : m_mb87077)
      m = MB87077();
    m_deDSPState = DEDSPState();
    std::fill(std::begin(m_deDSPState.polyBuf), std::end(m_deDSPState.polyBuf), uint16_t(0xFFFF));
    m_deDSPSuspended = true;
    m_deDSPResetPending = false;
    m_deDSP.Reset();
    m_polygons.Swap();
    m_polygons.Swap();
    m_gear = 0;
    m_link.Reset();
  }
  std::fill(std::begin(m_frac), std::end(m_frac), 0.0);
  ResetAudio();
  DebugLog("Namco System 21 reset\n");
}


/******************************************************************************
 Save states, NVRAM
******************************************************************************/

void CNamcoSystem21::SaveState(CBlockFile *file)
{
  file->NewBlock("Namco System 21", __FILE__);
  file->Write(m_masterRAM.data(), uint32_t(m_masterRAM.size()));
  file->Write(m_slaveRAM.data(), uint32_t(m_slaveRAM.size()));
  file->Write(m_sharedRAM.data(), uint32_t(m_sharedRAM.size()));
  file->Write(m_nvram.data(), uint32_t(m_nvram.size()));
  file->Write(m_dpram.data(), uint32_t(m_dpram.size()));
  file->Write(m_c139RAM.data(), uint32_t(m_c139RAM.size()));
  file->Write(m_paletteRAM.data(), uint32_t(m_paletteRAM.size() * 2));
  file->Write(m_paletteExt.data(), uint32_t(m_paletteExt.size() * 2));
  file->Write(m_spriteRAM.data(), uint32_t(m_spriteRAM.size() * 2));
  file->Write(m_spritePosition, sizeof(m_spritePosition));
  file->Write(&m_videoEnable, sizeof(m_videoEnable));
  file->Write(m_c148, sizeof(m_c148));
  file->Write(m_lines, sizeof(m_lines));
  file->Write(m_held, sizeof(m_held));
  file->Write(m_irqLevel, sizeof(m_irqLevel));
  file->Write(&m_slaveHalted, sizeof(m_slaveHalted));
  file->Write(&m_dspsHalted, sizeof(m_dspsHalted));
  file->Write(m_masterDSPProgram.data(), uint32_t(m_masterDSPProgram.size() * 2));
  file->Write(m_slaveDSPProgram.data(), uint32_t(m_slaveDSPProgram.size() * 2));
  file->Write(m_dspRAM.data(), uint32_t(m_dspRAM.size() * 2));
  file->Write(m_pointRAM.data(), uint32_t(m_pointRAM.size()));
  file->Write(m_depthcue, sizeof(m_depthcue));
  file->Write(&m_dsp, sizeof(m_dsp));
  file->Write(m_slaveInput.data(), uint32_t(m_slaveInput.size() * 2));
  file->Write(m_slaveOutput.data(), uint32_t(m_slaveOutput.size() * 2));
  file->Write(&m_c68Halted, sizeof(m_c68Halted));
  file->Write(&m_playerMux, sizeof(m_playerMux));
  file->Write(&m_testSwitch, sizeof(m_testSwitch));
  file->Write(&m_soundHalted, sizeof(m_soundHalted));
  file->Write(&m_audioBank, sizeof(m_audioBank));
  file->Write(m_soundRAM.data(), uint32_t(m_soundRAM.size()));
  file->Write(&m_soundCycles, sizeof(m_soundCycles));
  file->Write(&m_c140Done, sizeof(m_c140Done));
  file->Write(&m_ymDone, sizeof(m_ymDone));
  file->Write(m_frac, sizeof(m_frac));
  file->Write(&m_frameNumber, sizeof(m_frameNumber));
  for (int cpu = 0; cpu < 2; cpu++)
  {
    M68KSetContext(&m_68K[cpu]);
    M68KSaveState(file, cpu == MASTER ? "Namco System 21 master 68000" : "Namco System 21 slave 68000");
  }
  if (m_dspsPresent)
  {
    m_masterDSP.SaveState(file, "Namco System 21 master DSP");
    m_slaveDSP.SaveState(file, "Namco System 21 slave DSP");
  }
  m_c68.SaveState(file, "Namco System 21 C68");
  m_soundCPU.SaveState(file, "Namco System 21 6809");
  m_c140.SaveState(file, "Namco System 21 C140");
  m_ym2151->SaveState(file, "Namco System 21 YM2151");
  m_polygons.SaveState(file);
  if (m_gameType == DRIVEYES)
  {
    file->NewBlock("Namco System 21 Driver's Eyes", __FILE__);
    file->Write(&m_deDSPSuspended, sizeof(m_deDSPSuspended));
    file->Write(&m_deDSPState, sizeof(m_deDSPState));
    file->Write(m_deDSPProgram.data(), uint32_t(m_deDSPProgram.size() * 2));
    file->Write(m_polyData.data(), uint32_t(m_polyData.size() * 2));
    file->Write(m_dspComRAM.data(), uint32_t(m_dspComRAM.size() * 2));
    file->Write(m_mb87077, sizeof(m_mb87077));
    file->Write(&m_gear, sizeof(m_gear));
    file->Write(m_link.RAM(), 0x4000);
    m_deDSP.SaveState(file, "Namco System 21 DSP");
    m_link.SaveState(file);
  }
}

void CNamcoSystem21::LoadState(CBlockFile *file)
{
  if (file->FindBlock("Namco System 21") != Result::OKAY)
  {
    ErrorLog("Unable to load Namco System 21 state. Save state file is corrupt.");
    return;
  }
  file->Read(m_masterRAM.data(), uint32_t(m_masterRAM.size()));
  file->Read(m_slaveRAM.data(), uint32_t(m_slaveRAM.size()));
  file->Read(m_sharedRAM.data(), uint32_t(m_sharedRAM.size()));
  file->Read(m_nvram.data(), uint32_t(m_nvram.size()));
  file->Read(m_dpram.data(), uint32_t(m_dpram.size()));
  file->Read(m_c139RAM.data(), uint32_t(m_c139RAM.size()));
  file->Read(m_paletteRAM.data(), uint32_t(m_paletteRAM.size() * 2));
  file->Read(m_paletteExt.data(), uint32_t(m_paletteExt.size() * 2));
  file->Read(m_spriteRAM.data(), uint32_t(m_spriteRAM.size() * 2));
  file->Read(m_spritePosition, sizeof(m_spritePosition));
  file->Read(&m_videoEnable, sizeof(m_videoEnable));
  file->Read(m_c148, sizeof(m_c148));
  file->Read(m_lines, sizeof(m_lines));
  file->Read(m_held, sizeof(m_held));
  file->Read(m_irqLevel, sizeof(m_irqLevel));
  file->Read(&m_slaveHalted, sizeof(m_slaveHalted));
  file->Read(&m_dspsHalted, sizeof(m_dspsHalted));
  file->Read(m_masterDSPProgram.data(), uint32_t(m_masterDSPProgram.size() * 2));
  file->Read(m_slaveDSPProgram.data(), uint32_t(m_slaveDSPProgram.size() * 2));
  file->Read(m_dspRAM.data(), uint32_t(m_dspRAM.size() * 2));
  file->Read(m_pointRAM.data(), uint32_t(m_pointRAM.size()));
  file->Read(m_depthcue, sizeof(m_depthcue));
  file->Read(&m_dsp, sizeof(m_dsp));
  file->Read(m_slaveInput.data(), uint32_t(m_slaveInput.size() * 2));
  file->Read(m_slaveOutput.data(), uint32_t(m_slaveOutput.size() * 2));
  file->Read(&m_c68Halted, sizeof(m_c68Halted));
  file->Read(&m_playerMux, sizeof(m_playerMux));
  file->Read(&m_testSwitch, sizeof(m_testSwitch));
  file->Read(&m_soundHalted, sizeof(m_soundHalted));
  file->Read(&m_audioBank, sizeof(m_audioBank));
  file->Read(m_soundRAM.data(), uint32_t(m_soundRAM.size()));
  file->Read(&m_soundCycles, sizeof(m_soundCycles));
  file->Read(&m_c140Done, sizeof(m_c140Done));
  file->Read(&m_ymDone, sizeof(m_ymDone));
  file->Read(m_frac, sizeof(m_frac));
  file->Read(&m_frameNumber, sizeof(m_frameNumber));
  for (int cpu = 0; cpu < 2; cpu++)
  {
    M68KSetContext(&m_68K[cpu]);
    M68KLoadState(file, cpu == MASTER ? "Namco System 21 master 68000" : "Namco System 21 slave 68000");
    M68KGetContext(&m_68K[cpu]);
  }
  if (m_dspsPresent)
  {
    m_masterDSP.LoadState(file, "Namco System 21 master DSP");
    m_slaveDSP.LoadState(file, "Namco System 21 slave DSP");
  }
  m_c68.LoadState(file, "Namco System 21 C68");
  m_soundCPU.LoadState(file, "Namco System 21 6809");
  m_c140.LoadState(file, "Namco System 21 C140");
  m_ym2151->LoadState(file, "Namco System 21 YM2151");
  m_polygons.LoadState(file);
  if (m_gameType == DRIVEYES && file->FindBlock("Namco System 21 Driver's Eyes") == Result::OKAY)
  {
    file->Read(&m_deDSPSuspended, sizeof(m_deDSPSuspended));
    file->Read(&m_deDSPState, sizeof(m_deDSPState));
    file->Read(m_deDSPProgram.data(), uint32_t(m_deDSPProgram.size() * 2));
    file->Read(m_polyData.data(), uint32_t(m_polyData.size() * 2));
    file->Read(m_dspComRAM.data(), uint32_t(m_dspComRAM.size() * 2));
    file->Read(m_mb87077, sizeof(m_mb87077));
    file->Read(&m_gear, sizeof(m_gear));
    file->Read(m_link.RAM(), 0x4000);
    m_deDSP.LoadState(file, "Namco System 21 DSP");
    m_link.LoadState(file);
    m_deDSPResetPending = false;
  }
  m_slaveResetPending = -1;
  m_activeCPU = -1;
  m_c140L.clear(); m_c140R.clear(); m_ymL.clear(); m_ymR.clear();
}

void CNamcoSystem21::SaveNVRAM(CBlockFile *NVRAM)
{
  NVRAM->NewBlock("Namco System 21 NVRAM", __FILE__);
  NVRAM->Write(m_nvram.data(), uint32_t(m_nvram.size()));
}

void CNamcoSystem21::LoadNVRAM(CBlockFile *NVRAM)
{
  if (NVRAM->FindBlock("Namco System 21 NVRAM") != Result::OKAY)
    return;
  NVRAM->Read(m_nvram.data(), uint32_t(m_nvram.size()));
}

void CNamcoSystem21::ClearNVRAM(void)
{
  // (the game's defaults, its calibration included, if it has them; else 0)
  if (m_nvramDefault.size() == m_nvram.size())
    m_nvram = m_nvramDefault;
  else
    std::fill(m_nvram.begin(), m_nvram.end(), uint8_t(0));
}


/******************************************************************************
 Initialization
******************************************************************************/

void CNamcoSystem21::AttachRenderers(IRender2D *Render2DPtr, IRender3D *Render3DPtr, SuperAA *superAA)
{
  (void) Render3DPtr;
  m_render = dynamic_cast<CNamcoSystem21Render *>(Render2DPtr);
  m_superAA = superAA;
  if (!m_render)
    ErrorLog("Namco System 21: no renderer for it. Nothing will be drawn.");
  else
    m_render->SetWideScreen(m_config["WideScreen"].ValueAsDefault<bool>(false));
}

bool CNamcoSystem21::LoadROMs(const ROMSet &rom_set)
{
  auto load = [&](const char *region, std::vector<uint8_t> &dest, size_t size, bool required, uint8_t fill = 0) -> bool
  {
    dest.assign(size, fill);
    ROM rom = rom_set.GetROM(region);
    if (!rom.size)
    {
      if (required)
        ErrorLog("Namco System 21: ROM region '%s' is missing.", region);
      return !required;
    }
    rom.CopyTo(dest.data(), std::min(rom.size, size));
    return true;
  };
  std::vector<uint8_t> point, c140, c67;
  if (!load("maincpu", m_masterROM, 0x100000, true)
      || !load("slave", m_slaveROM, 0x80000, true)
      || !load("audiocpu", m_audioROM, std::max<size_t>(0x4000, rom_set.GetROM("audiocpu").size), true)
      || !load("sprite", m_spriteROM, 0x400000, true)
      || !load("data", m_dataROM, 0x100000, true)
      || !load("edata", m_edataROM, 0x100000, false, 0xFF)
      || !load("pointrom", point, 0x400000, true)
      || !load("c140", c140, 0x400000, true))
    return false;
  if (rom_set.GetROM("nvram").size)
    load("nvram", m_nvramDefault, 0x2000, false);
  else
    m_nvramDefault.clear();
  // (Driver's Eyes: the side screens' boards have their own sound program)
  if (m_screen != SCREEN_CENTRE && rom_set.GetROM("audioside").size)
    load("audioside", m_audioROM, std::max<size_t>(0x4000, rom_set.GetROM("audioside").size), true);

  if (m_gameType == DRIVEYES)
  {
    // (16-bit words, MAME's point16; a power of two of them, for the DSP's
    // address mask)
    const size_t bytes = rom_set.GetROM("pointrom").size;
    size_t words = 1;
    while (words < bytes / 2)
      words <<= 1;
    m_pointROM16.assign(words, 0);
    for (size_t i = 0; i < bytes / 2 && i * 2 + 1 < point.size(); i++)
      m_pointROM16[i] = uint16_t(point[i * 2] << 8 | point[i * 2 + 1]);
    m_pointROM.assign(1, 0);
  }
  else
  {
    m_pointROM.resize(point.size() / 4);
    for (size_t i = 0; i < m_pointROM.size(); i++)
      m_pointROM[i] = int32_t(uint32_t(point[i * 4]) << 24 | uint32_t(point[i * 4 + 1]) << 16 | uint32_t(point[i * 4 + 2]) << 8 | point[i * 4 + 3]);
  }
  m_c140ROM.resize(c140.size() / 2);
  for (size_t i = 0; i < m_c140ROM.size(); i++)
    m_c140ROM[i] = uint16_t(c140[i * 2] << 8 | c140[i * 2 + 1]);

  // the BIOS: the C67's (the DSPs) and the C68's internal ROMs
  if (load("c67", c67, 0x2000, false) && rom_set.GetROM("c67").size)
  {
    m_c67ROM.resize(0x1000);
    for (size_t i = 0; i < m_c67ROM.size(); i++)
      m_c67ROM[i] = uint16_t(c67[i * 2] << 8 | c67[i * 2 + 1]);
  }
  if (!load("c68", m_c68ROM, 0x8000, false) || !rom_set.GetROM("c68").size)
    m_c68ROM.clear();
  if (m_c67ROM.empty() && m_gameType != DRIVEYES)
    ErrorLog("Namco System 21: the C67 BIOS (c67.bin, the DSPs' program) is missing. There will be no 3D.");
  if (m_c68ROM.empty())
    ErrorLog("Namco System 21: the C68 BIOS (c68.bin, the I/O MCU's program) is missing. There will be no controls.");
  return true;
}

Result CNamcoSystem21::Init(const Game &game, const ROMSet &rom_set)
{
  m_game = game;
  s_board = this;
  m_softwareRender = m_config["SoftwareRendering"].ValueAsDefault<bool>(false);
  const std::string &name = game.parent.empty() ? game.name : game.parent;
  m_gameType = name == "solvalou" ? SOLVALOU : name == "cybsled" ? CYBERSLED : name == "aircomb" ? AIRCOMBAT
    : name == "driveyes" ? DRIVEYES : STARBLADE;
  // Driver's Eyes: the screen that this machine is (a DIP switch on the board).
  // The centre one, unless an environment variable asks for a side
  m_screen = SCREEN_CENTRE;
  if (const char *screen = getenv("SUPERMODEL_NAMCOSYSTEM21_SCREEN"); screen && m_gameType == DRIVEYES)
    m_screen = !strcmp(screen, "left") ? SCREEN_LEFT : !strcmp(screen, "right") ? SCREEN_RIGHT : SCREEN_CENTRE;
  if (!LoadROMs(rom_set))
    return Result::FAIL;
  if (name == "solvalou" && m_masterROM.size() >= 0x20CE8)
  {
    // (MAME's init_solvalou: the word at 20CE6 cleared, "$200128")
    m_masterROM[0x20CE6] = 0;
    m_masterROM[0x20CE7] = 0;
  }

  m_masterRAM.assign(0x10000, 0);
  m_slaveRAM.assign(0x40000, 0);
  m_sharedRAM.assign(0x10000, 0);
  m_nvram.assign(0x2000, 0);
  ClearNVRAM();
  m_dpram.assign(0x800, 0);
  m_c139RAM.assign(0x4000, 0);
  m_paletteRAM.assign(0x8000, 0);
  m_paletteExt.assign(0x8000, 0);
  m_spriteRAM.assign(0x10000, 0);
  m_soundRAM.assign(0x2000, 0);
  m_masterDSPProgram.assign(0x4000, 0);
  m_slaveDSPProgram.assign(0x1000, 0);
  m_dspRAM.assign(0x8000, 0);
  m_pointRAM.assign(PTRAM_SIZE, 0);
  m_slaveInput.assign(DSP_BUF_MAX, 0);
  m_slaveOutput.assign(4096, 0xFFFF);
  m_spriteLayer.assign(size_t(NamcoSystem21::SCREEN_WIDTH) * NamcoSystem21::SCREEN_HEIGHT, 0xFFFF);
  m_pens.assign(m_spriteLayer.size(), 0);
  m_image.assign(m_spriteLayer.size(), 0xFF000000u);
  m_palette.assign(NamcoSystem21::NUM_PENS, 0);
  m_outL.assign(MAX_SAMPLES_PER_FRAME, 0.0f);
  m_outR.assign(MAX_SAMPLES_PER_FRAME, 0.0f);
  m_rearL.assign(MAX_SAMPLES_PER_FRAME, 0.0f);
  m_rearR.assign(MAX_SAMPLES_PER_FRAME, 0.0f);

  m_polygons.Init(m_gameType == SOLVALOU || m_gameType == DRIVEYES ? 0x20 : 0x10, m_softwareRender);
  m_sprites.Attach(m_spriteROM.data(), m_spriteROM.size(), m_spriteRAM.data(), m_spritePosition);

  if (m_gameType == DRIVEYES)
  {
    m_deDSPProgram.assign(0x1000, 0);
    m_polyData.assign(0x8000, 0);
    m_dspComRAM.assign(0x1000, 0);
    m_deDSP.Init(&m_deDSPBus, nullptr);
    // the link: the centre screen's board sends, the sides' take it and pass
    // it on round the ring of instances (the Network options: -net, PortIn,
    // PortOut and AddressOut, the next instance's)
    m_link.SetRole(m_screen == SCREEN_CENTRE ? NamcoSystem22::CLink::Role::Sender : NamcoSystem22::CLink::Role::Relay);
    m_link.Init(m_server, LinkTypes::System21Link, m_config["AddressOut"].ValueAs<std::string>(), uint16_t(m_config["PortOut"].ValueAs<unsigned>()), true);
    InfoLog("Driver's Eyes: the %s screen's board%s.", m_screen == SCREEN_LEFT ? "left" : m_screen == SCREEN_RIGHT ? "right" : "centre",
            m_server ? ", linked" : " (no link: the network is off)");
  }
  m_dspsPresent = !m_c67ROM.empty() && m_gameType != DRIVEYES;
  if (m_dspsPresent)
  {
    m_masterDSP.Init(&m_masterDSPBus, m_c67ROM.data());
    m_slaveDSP.Init(&m_slaveDSPBus, m_c67ROM.data());
  }
  m_c68.Init(&m_c68Bus);
  m_soundCPU.Init(&m_soundBus);
  m_c140.Init(m_c140ROM.data(), m_c140ROM.size(), C140_CLOCK);
  m_c140.OnINT1 = [this](bool on) { m_soundCPU.SetInputLine(CM6809::FIRQ, on); };
  m_ym2151 = std::make_unique<CYM2151>(YM2151_CLOCK, 1);

  for (int cpu = 0; cpu < 2; cpu++)
  {
    M68KSetContext(&m_68K[cpu]);
    M68KInit();
    M68KAttachBus(cpu == MASTER ? static_cast<IBus *>(&m_masterBus) : static_cast<IBus *>(&m_slaveBus));
    M68KSetIRQCallback(IRQAck);
    M68KSetCPUType(M68K_CPU_TYPE_68000);
    M68KGetContext(&m_68K[cpu]);
  }

  // Print game information
  std::set<std::string> extra_hw;
  if (game.netboard_present)
    extra_hw.insert("Link (C139)");
  PrintGameInfo(game, extra_hw);

  InfoLog("Namco System 21: %s initialized.", game.title.c_str());
  return Result::OKAY;
}

CNamcoSystem21::CNamcoSystem21(Util::Config::Node &config, CInputs *inputs, COutputs *outputs, std::shared_ptr<CNetServer> server)
  : m_config(config),
    m_inputs(inputs),
    m_outputs(outputs),
    m_server(server)
{
  memset(&m_68K, 0, sizeof(m_68K));
}

CNamcoSystem21::~CNamcoSystem21(void)
{
  if (s_board == this)
    s_board = nullptr;
}
