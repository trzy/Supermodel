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
 * NamcoSystem21WinRun.cpp
 *
 * Namco System 21, the original board (the Winning Run series). Ported from
 * MAME's namcos21.cpp, namcos21_dsp.cpp, namco65.cpp, namco_c148.cpp and
 * mb87077.cpp.
 *
 * Based on original work by Phil Stroffolino, David Haywood, K.Wilkins, Angelo
 * Salese, Fabio Priuli, Philip Bennett and hap in MAME. Portions Copyright (c)
 * Phil Stroffolino, David Haywood, K.Wilkins, Angelo Salese, Fabio Priuli,
 * Philip Bennett and hap, used under the BSD 3-Clause License: see
 * Docs/README.txt.
 *
 * The CPUs run in slices of half a scan line (MAME: a quantum of 1/60000 s),
 * in turn: the master 68000, the slave 68000, the GPU 68000, the DSP, the C65,
 * the 6809.
 *
 * The DSP (a TMS320C25 in microprocessor mode) runs a program the master
 * uploads; it reads the display list from the master's RAM (polydata) and the
 * objects from the point ROM, and writes quads (screen coordinates) to the
 * polygon frame buffers (NamcoSystem21Video). It starts when the last word of its
 * program is written. The master swaps the frame buffers when it swaps the
 * DSP's communication RAM banks.
 *
 * The GPU 68000 draws the bitmap layer (0x400 lines of 0x200 pixels, written 8
 * pixels at a time through a mask); its registers scroll it, and a write to
 * them draws the lines up to the current one first (MAME's partial updates:
 * each run of lines starts at the line register 1 names). It has a position
 * interrupt for splitting the screen.
 *
 * Memory map, the master and the slave:
 *  600000-60FFFF  the GPU's communication RAM
 *  800000-87FFFF  data ROM
 *  900000-90FFFF  shared RAM
 *  A00000-A00FFF  DPRAM (low byte; shared with the C65 and the 6809)
 *  B00000-B03FFF  C139 serial RAM, B80000-B8000F its registers
 * Master: 000000-03FFFF ROM, 100000-10FFFF RAM, 180000-183FFF NVRAM (low
 * byte), 1C0000-1FFFFF C148, 250000-25FFFF the DSP's display list (polydata),
 * 260000-26FFFF RAM, 280000-281FFF the DSP's program (write only),
 * 380000-38000F the DSP's control (380004 bit 0: the communication RAM bank;
 * 380008: busy), 3C0000-3C0FFF the DSP's communication RAM, 400000 point RAM
 * control, 440000 point RAM data. Slave: 000000-03FFFF ROM, 100000-13FFFF RAM,
 * 1C0000-1FFFFF C148.
 * GPU: 000000-07FFFF ROM, 100000 the bitmap layer's colour bank, 180000-19FFFF
 * RAM, 1C0000-1FFFFF C148 (ext: the frame's parity; ext1 bit 1: the video
 * enable), 200000-20FFFF the communication RAM, 400000-40FFFF palette (R << 8
 * | G), 410000-41FFFF its extension (B; word 1 bits 8-10: the mixing mode),
 * 600000-6FFFFF graphics ROM, C00000-CFFFFF the bitmap layer (a word: colour
 * << 8 | the mask of the 8 pixels written), D00000-D0000F the scroll
 * registers, E0000D the position interrupt (the lines from now, inverted).
 */

#include "NamcoSystem21/NamcoSystem21WinRun.h"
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
  constexpr double PIXEL_CLOCK = 38808000.0 / 4 * 2;
  constexpr int HTOTAL = 616;
  constexpr int TOTAL_LINES = 525;
  constexpr int VBLANK_LINE = 480;
  constexpr double FRAME_HZ = PIXEL_CLOCK / (HTOTAL * TOTAL_LINES);
  constexpr int SLICES_PER_LINE = 2;
  constexpr double SLICE_HZ = FRAME_HZ * TOTAL_LINES * SLICES_PER_LINE;
  constexpr double M68K_HZ = 49152000.0 / 4;
  constexpr double DSP_HZ = 40000000.0;            // (the TMS320C25 core counts input clocks)
  constexpr double C65_HZ = 49152000.0 / 24 / 4;   // the HD63705's cycles
  constexpr double SOUND_HZ = 49152000.0 / 24;     // the 6809E's E clock
  constexpr unsigned C140_CLOCK = 49152000 / 8 / 288;
  constexpr unsigned YM2151_CLOCK = 3579545;
  constexpr double OUTPUT_RATE = 44100.0;
  constexpr int MAX_SAMPLES_PER_FRAME = 2048;
  enum { CPU_MASTER, CPU_SLAVE, CPU_GPU, CPU_DSP, CPU_C65, CPU_SOUND };

  CNamcoSystem21WinRun *s_board = nullptr;   // for the 68000s' interrupt acknowledge callback

  inline bool BIT(unsigned v, unsigned n) { return ((v >> n) & 1) != 0; }

  int TakeCycles(double &credit, double hz)
  {
    credit += hz / SLICE_HZ;
    const double cycles = std::floor(credit);
    credit -= cycles;
    return int(cycles);
  }

  inline uint16_t GetBE16(const std::vector<uint8_t> &v, size_t offset)
  {
    return offset + 1 < v.size() ? uint16_t(v[offset] << 8 | v[offset + 1]) : 0;
  }

  void PutBE16(std::vector<uint8_t> &v, size_t offset, uint16_t data, uint16_t mask)
  {
    if (offset + 1 >= v.size())
      return;
    if (mask & 0xFF00)
      v[offset] = uint8_t(data >> 8);
    if (mask & 0x00FF)
      v[offset + 1] = uint8_t(data);
  }

  inline void Combine(uint16_t &w, uint16_t data, uint16_t mask)
  {
    w = uint16_t((w & ~mask) | (data & mask));
  }
}


/******************************************************************************
 The 68000s' buses
******************************************************************************/

UINT8 CNamcoSystem21WinRun::C68KBus::Read8(UINT32 addr)
{
  const uint16_t w = b.ReadWord(m_cpu, addr & 0xFFFFFE);
  return (addr & 1) ? uint8_t(w) : uint8_t(w >> 8);
}

void CNamcoSystem21WinRun::C68KBus::Write8(UINT32 addr, UINT8 data)
{
  if (addr & 1)
    b.WriteWord(m_cpu, addr & 0xFFFFFE, data, 0x00FF);
  else
    b.WriteWord(m_cpu, addr & 0xFFFFFE, uint16_t(data << 8), 0xFF00);
}

uint16_t CNamcoSystem21WinRun::ReadWord(int cpu, uint32_t addr)
{
  addr &= 0xFFFFFF;
  if (cpu == GPU)
    return ReadGPU(addr);
  if (addr < 0x200000)
  {
    if (cpu == MASTER)
    {
      if (addr < 0x40000)
        return GetBE16(m_masterROM, addr);
      if (addr >= 0x100000 && addr < 0x110000)
        return GetBE16(m_masterRAM, addr - 0x100000);
      if (addr >= 0x180000 && addr < 0x184000)
        return m_nvram[(addr - 0x180000) >> 1];
    }
    else
    {
      if (addr < 0x40000)
        return GetBE16(m_slaveROM, addr);
      if (addr >= 0x100000 && addr < 0x140000)
        return GetBE16(m_slaveRAM, addr - 0x100000);
    }
    if (addr >= 0x1C0000)
      return C148Read(cpu, addr - 0x1C0000);
    return 0;
  }
  if (cpu == MASTER)
  {
    switch (addr >> 16)
    {
    case 0x25:
      return m_polyData[(addr >> 1) & 0x7FFF];
    case 0x26:
      return GetBE16(m_dsp26RAM, addr - 0x260000);
    case 0x38:
      if (addr < 0x380010)
      {
        const unsigned offset = (addr >> 1) & 7;
        return offset == 4 ? m_dspState.busy : m_dspState.comRAMControl[offset];
      }
      return 0;
    case 0x3C:
      if (addr < 0x3C1000)
        return m_dspComRAM[0x800 * (m_dspState.comRAMControl[2] & 1) + ((addr >> 1) & 0x7FF)];
      return 0;
    case 0x44:
      if (addr < 0x440002)
        return m_pointRAM[m_dspState.pointRAMIndex];
      return 0;
    default:
      break;
    }
  }
  switch (addr >> 16)
  {
  case 0x60:
    return GetBE16(m_gpuComRAM, addr - 0x600000);
  case 0x80: case 0x81: case 0x82: case 0x83: case 0x84: case 0x85: case 0x86: case 0x87:
    return GetBE16(m_dataROM, addr - 0x800000);
  case 0x90:
    return GetBE16(m_sharedRAM, addr - 0x900000);
  case 0xA0:
    if (addr < 0xA01000)
      return m_dpram[(addr >> 1) & 0x7FF];
    return 0;
  case 0xB0:
    if (addr < 0xB04000)
      return GetBE16(m_c139RAM, addr - 0xB00000);
    return 0;
  case 0xB8:
    if (addr < 0xB80002)
      return 4;   // (MAME's C139 status: "STATUS bit?")
    return 0;
  default:
    return 0;
  }
}

void CNamcoSystem21WinRun::WriteWord(int cpu, uint32_t addr, uint16_t data, uint16_t mask)
{
  addr &= 0xFFFFFF;
  if (cpu == GPU)
    return WriteGPU(addr, data, mask);
  if (addr < 0x200000)
  {
    if (cpu == MASTER)
    {
      if (addr >= 0x100000 && addr < 0x110000)
        return PutBE16(m_masterRAM, addr - 0x100000, data, mask);
      if (addr >= 0x180000 && addr < 0x184000)
      {
        if (mask & 0x00FF)
          m_nvram[(addr - 0x180000) >> 1] = uint8_t(data);
        return;
      }
    }
    else if (addr >= 0x100000 && addr < 0x140000)
      return PutBE16(m_slaveRAM, addr - 0x100000, data, mask);
    if (addr >= 0x1C0000)
      C148Write(cpu, addr - 0x1C0000, data);
    return;
  }
  if (cpu == MASTER)
  {
    switch (addr >> 16)
    {
    case 0x25:
      Combine(m_polyData[(addr >> 1) & 0x7FFF], data, mask);
      return;
    case 0x26:
      PutBE16(m_dsp26RAM, addr - 0x260000, data, mask);
      return;
    case 0x28:
      if (addr < 0x282000)
      {
        const unsigned offset = (addr >> 1) & 0xFFF;
        Combine(m_dspProgram[offset], data, mask);
        if (offset == 0xFFF)
          m_dspSuspended = false;   // (MAME: "is this the real trigger?")
      }
      return;
    case 0x38:
      if (addr < 0x380010)
      {
        const unsigned offset = (addr >> 1) & 7;
        const uint16_t prev = m_dspState.comRAMControl[offset];
        Combine(m_dspState.comRAMControl[offset], data, mask);
        // (the polygon frame buffers swap with the communication RAM's banks)
        if ((prev ^ m_dspState.comRAMControl[2]) & 1)
          m_polygons.Swap();
      }
      return;
    case 0x3C:
      if (addr < 0x3C1000)
        Combine(m_dspComRAM[0x800 * (m_dspState.comRAMControl[2] & 1) + ((addr >> 1) & 0x7FF)], data, mask);
      return;
    case 0x40:
      if (addr < 0x400002)
      {
        Combine(m_dspState.pointRAMControl, data, mask);
        m_dspState.pointRAMIndex = 0;   // (MAME: "HACK")
      }
      return;
    case 0x44:
      if (addr < 0x440002 && (mask & 0x00FF))
      {
        m_pointRAM[m_dspState.pointRAMIndex] = uint8_t(data);
        m_dspState.pointRAMIndex = (m_dspState.pointRAMIndex + 1) & (PTRAM_SIZE - 1);
      }
      return;
    default:
      break;
    }
  }
  switch (addr >> 16)
  {
  case 0x60:
    PutBE16(m_gpuComRAM, addr - 0x600000, data, mask);
    return;
  case 0x90:
    PutBE16(m_sharedRAM, addr - 0x900000, data, mask);
    return;
  case 0xA0:
    if (addr < 0xA01000 && (mask & 0x00FF))
      m_dpram[(addr >> 1) & 0x7FF] = uint8_t(data);
    return;
  case 0xB0:
    if (addr < 0xB04000)
      PutBE16(m_c139RAM, addr - 0xB00000, data, mask);
    return;
  default:
    return;
  }
}

uint16_t CNamcoSystem21WinRun::ReadGPU(uint32_t addr)
{
  if (addr < 0x80000)
    return GetBE16(m_gpuROM, addr);
  switch (addr >> 16)
  {
  case 0x10:
    return addr < 0x100002 ? m_gpuColor : 0;
  case 0x18: case 0x19:
    return GetBE16(m_gpuRAM, addr - 0x180000);
  case 0x1C: case 0x1D: case 0x1E: case 0x1F:
    return C148Read(GPU, addr - 0x1C0000);
  case 0x20:
    return GetBE16(m_gpuComRAM, addr - 0x200000);
  case 0x40:
    return m_paletteRAM[(addr >> 1) & 0x7FFF];
  case 0x41:
    return m_paletteExt[(addr >> 1) & 0x7FFF];
  case 0x60: case 0x61: case 0x62: case 0x63: case 0x64: case 0x65: case 0x66: case 0x67:
  case 0x68: case 0x69: case 0x6A: case 0x6B: case 0x6C: case 0x6D: case 0x6E: case 0x6F:
    return GetBE16(m_gdataROM, addr - 0x600000);
  case 0xC0: case 0xC1: case 0xC2: case 0xC3: case 0xC4: case 0xC5: case 0xC6: case 0xC7:
  case 0xC8: case 0xC9: case 0xCA: case 0xCB: case 0xCC: case 0xCD: case 0xCE: case 0xCF:
  {
    const uint32_t offset = (addr - 0xC00000) >> 1;
    return uint16_t(m_gpuVideoRAM[offset & 0x7FFFF] << 8 | m_gpuVideoRAMMask);
  }
  case 0xD0:
    if (addr < 0xD00010)
      return m_gpuRegister[(addr >> 1) & 7];
    return 0;
  default:
    return 0;   // (E0000D, the position interrupt, reads 0)
  }
}

void CNamcoSystem21WinRun::WriteGPU(uint32_t addr, uint16_t data, uint16_t mask)
{
  switch (addr >> 16)
  {
  case 0x10:
    if (addr < 0x100002)
      Combine(m_gpuColor, data, mask);
    return;
  case 0x18: case 0x19:
    PutBE16(m_gpuRAM, addr - 0x180000, data, mask);
    return;
  case 0x1C: case 0x1D: case 0x1E: case 0x1F:
    C148Write(GPU, addr - 0x1C0000, data);
    return;
  case 0x20:
    PutBE16(m_gpuComRAM, addr - 0x200000, data, mask);
    return;
  case 0x40:
    Combine(m_paletteRAM[(addr >> 1) & 0x7FFF], data, mask);
    return;
  case 0x41:
    Combine(m_paletteExt[(addr >> 1) & 0x7FFF], data, mask);
    return;
  case 0xC0: case 0xC1: case 0xC2: case 0xC3: case 0xC4: case 0xC5: case 0xC6: case 0xC7:
  case 0xC8: case 0xC9: case 0xCA: case 0xCB: case 0xCC: case 0xCD: case 0xCE: case 0xCF:
  {
    // (MAME: "it always does word access") the colour to the pixels the mask names
    const uint32_t offset = (addr - 0xC00000) >> 1;
    m_gpuVideoRAMMask = uint8_t(data);
    const uint8_t color = uint8_t(data >> 8);
    for (int i = 0; i < 8; i++)
      if (BIT(m_gpuVideoRAMMask, unsigned(i)))
        m_gpuVideoRAM[(offset + unsigned(i)) & 0x7FFFF] = color;
    return;
  }
  case 0xD0:
    if (addr < 0xD00010)
    {
      // the lines so far are drawn with the registers as they were
      if (m_line < VBLANK_LINE)
        DrawBitmapLines(m_line - 1);
      Combine(m_gpuRegister[(addr >> 1) & 7], data, mask);
    }
    return;
  case 0xE0:
    if (addr == 0xE0000C && (mask & 0x00FF))
    {
      // the position interrupt, the lines (of 240) from now, inverted
      const unsigned vpos = m_line >= VBLANK_LINE ? 0 : unsigned(m_line / 2);
      m_posIRQLine = uint8_t(vpos + uint8_t(~data));
    }
    return;
  default:
    return;
  }
}


/******************************************************************************
 The C148s (namco_c148.cpp)
******************************************************************************/

void CNamcoSystem21WinRun::UpdateIRQ(int cpu)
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

void CNamcoSystem21WinRun::SetLine(int cpu, int level, bool asserted, bool hold)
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

int CNamcoSystem21WinRun::IRQAck(int level)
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

void CNamcoSystem21WinRun::C148Reset(int cpu)
{
  C148 &c = m_c148[cpu];
  for (uint8_t *level : { &c.vblank, &c.pos, &c.cpu, &c.ex, &c.sci })
  {
    SetLine(cpu, *level, false);
    *level = 0;
  }
}

uint16_t CNamcoSystem21WinRun::C148Read(int cpu, uint32_t offset)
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
  case 0x20000 >> 13:
    // ext: the GPU's reads the frame's parity
    return cpu == GPU ? uint16_t(m_frameNumber & 1) : 7;
  default: return 0;
  }
}

void CNamcoSystem21WinRun::C148Write(int cpu, uint32_t offset, uint16_t data)
{
  C148 &c = m_c148[cpu];
  auto level = [&](uint8_t &l)
  {
    SetLine(cpu, l, false);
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
    // the linked C148's CPU interrupt (the master's and the slave's)
    if (cpu != GPU)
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
    else if (cpu == GPU)
      m_videoEnable = BIT(data & 7, 1) ? 1 : 0;
    break;
  case 0x24000 >> 13:
    if (cpu == MASTER)
      ResetSubCPUs(!BIT(data, 0));
    break;
  default:
    break;
  }
}

void CNamcoSystem21WinRun::SoundReset(uint8_t data)
{
  const bool reset = !BIT(data, 0);
  if (reset != m_soundHalted)
    m_soundCPU.Reset();
  m_soundHalted = reset;
}

void CNamcoSystem21WinRun::ResetSubCPUs(bool asserted)
{
  // The slave, the GPU and the C65 are held while the line is asserted and
  // start (reset) when it's released; only a change of the line counts. A
  // 68000's context can't change while another runs: after it.
  if (asserted)
  {
    m_subHeld = true;
    m_subResetRequest = false;
    C148Reset(SLAVE);
    C148Reset(GPU);
  }
  else if (m_subHeld && !m_subResetRequest)
  {
    m_subResetRequest = true;
    if (m_activeCPU < 0)
      ApplySubResets();
  }
}

void CNamcoSystem21WinRun::ApplySubResets()
{
  if (!m_subResetRequest)
    return;
  m_subResetRequest = false;
  for (int cpu : { SLAVE, GPU })
  {
    M68KSetContext(&m_68K[cpu]);
    M68KReset();
    M68KGetContext(&m_68K[cpu]);
  }
  m_c65.Reset();
  m_subHeld = false;
}


/******************************************************************************
 The DSP (namcos21_dsp.cpp)
******************************************************************************/

uint16_t CNamcoSystem21WinRun::CuskeyRead()
{
  // (MAME's: the protection's answers by the DSP's PC, the same for every
  // game: winrun91 reads at 0x64, 0x6C and 0x73, winrun and winrungp at 0x75)
  switch (m_dsp.GetPC())
  {
  case 0x0064: return 0xFEBB;
  case 0x006C: return 0xFFFF;
  case 0x0073: return 0x0144;
  case 0x0075: return 0x0024;
  default: return 0;
  }
}

void CNamcoSystem21WinRun::RenderWrite(uint16_t data)
{
  DSPState &d = m_dspState;
  if (d.polyIndex >= MAX_POLY_PARAM)
  {
    ErrorLog("Namco System 21: the DSP's quad overflowed.");
    d.polyIndex = 0;
    return;
  }
  // (MAME: "it doesn't publish the number of words it's going to write"; AR1
  // holds the vertices less one when the first is written)
  if (d.polyIndex == 0)
    d.polySize = uint32_t(m_dsp.GetAR(1) + 1) * 3 + 1;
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

void CNamcoSystem21WinRun::DSPCompleteWrite(uint16_t data)
{
  // (a rising edge resets the DSP: from its own access, after the instruction)
  if (~m_dspState.complete & data & 1)
  {
    m_dspState.polyIndex = 0;
    if (m_dspRunning)
    {
      m_dspResetPending = true;
      m_dsp.AbortTimeslice();
    }
    else
      m_dsp.Reset();
  }
  m_dspState.complete = data;
}

uint16_t CNamcoSystem21WinRun::CDSPBus::ProgramRead(uint16_t addr)
{
  return addr < 0x1000 ? b.m_dspProgram[addr] : 0;
}

void CNamcoSystem21WinRun::CDSPBus::ProgramWrite(uint16_t addr, uint16_t data)
{
  if (addr < 0x1000)
    b.m_dspProgram[addr] = data;
}

uint16_t CNamcoSystem21WinRun::CDSPBus::DataRead(uint16_t addr)
{
  if (addr >= 0x8000)
    return b.m_polyData[addr - 0x8000];
  if (addr >= 0x4000 && addr < 0x5000)
  {
    // (the bank the 68000 doesn't see)
    const unsigned bank = ~b.m_dspState.comRAMControl[2] & 1;
    return b.m_dspComRAM[(0x800 * bank + (addr - 0x4000)) & 0xFFF];
  }
  if (addr >= 0x2000 && addr < 0x2010)
    return b.CuskeyRead();
  return 0;
}

void CNamcoSystem21WinRun::CDSPBus::DataWrite(uint16_t addr, uint16_t data)
{
  if (addr >= 0x4000 && addr < 0x5000)
  {
    const unsigned bank = ~b.m_dspState.comRAMControl[2] & 1;
    b.m_dspComRAM[(0x800 * bank + (addr - 0x4000)) & 0xFFF] = data;
  }
}

uint16_t CNamcoSystem21WinRun::CDSPBus::IORead(unsigned port)
{
  if (port == 0x8 || port == 0x9)
  {
    // the point ROM, auto increment
    DSPState &d = b.m_dspState;
    const uint16_t data = b.m_pointROM.empty() ? 0 : b.m_pointROM[d.pointROMAddr & (b.m_pointROM.size() - 1)];
    d.pointROMAddr++;
    return data;
  }
  return 0;
}

void CNamcoSystem21WinRun::CDSPBus::IOWrite(unsigned port, uint16_t data)
{
  DSPState &d = b.m_dspState;
  switch (port)
  {
  case 0x8: d.pointROMAddr = (d.pointROMAddr & ~0xFFFFu) | data; break;
  case 0x9: d.pointROMAddr = (d.pointROMAddr & 0xFFFFu) | (uint32_t(data) << 16); break;
  case 0xA: b.RenderWrite(data); break;
  case 0xB: d.busy = data; break;
  case 0xC: b.DSPCompleteWrite(data); break;
  default: break;
  }
}


/******************************************************************************
 The C65 (namco65.cpp)
******************************************************************************/

uint8_t CNamcoSystem21WinRun::CC65Bus::Read(uint16_t addr)
{
  if (addr < 0x40)
  {
    switch (addr)
    {
    case 0x00: return 0;
    case 0x01: return b.m_mcuB;
    case 0x02: return b.m_mcuC;
    case 0x03:
    {
      // a digital version of the analog inputs
      uint8_t data = 0;
      for (int i = 0; i < 8; i++)
        if (b.m_analog[i] > 0x7F)
          data |= uint8_t(1u << i);
      return data;
    }
    case 0x07: return b.m_mcuH;
    case 0x10:
    {
      // (MAME: "ADEF flag is only cleared AFTER a read from control THEN a
      // read from DATA")
      if (b.m_analogComplete == 2)
        b.m_analogComplete = 1;
      return uint8_t((b.m_analogComplete ? 0x80 : 0) | (b.m_analogCtrl & 0x3F));
    }
    case 0x11:
      if (b.m_analogComplete == 1)
        b.m_analogComplete = 0;
      return b.m_analogData;
    default:
      return b.m_c65RAM[addr];
    }
  }
  if (addr >= 0x8000)
    return b.m_c65ROM[addr - 0x8000];
  if (addr == 0x2000)
    return b.m_dsw;
  if (addr >= 0x3000 && addr < 0x3004)
    return 0xFF;    // (DI0-3, unused)
  if (addr >= 0x5000 && addr < 0x5800)
    return b.m_dpram[addr - 0x5000];
  return 0;         // (6000-6FFF: the watchdog)
}

void CNamcoSystem21WinRun::CC65Bus::Write(uint16_t addr, uint8_t data)
{
  if (addr < 0x40)
  {
    if (addr == 0x10)
    {
      b.m_analogCtrl = data;
      if (data & 0x40)
      {
        // a conversion, at once (as MAME's)
        b.m_analogComplete = 2;
        b.m_analogData = b.m_analog[(data >> 2) & 7];
        if (data & 0x20)
          b.m_c65.PulseInputLine(CHD63705::ADCONV);
      }
    }
    else if (addr != 0x03 && addr != 0x11)
      b.m_c65RAM[addr] = data;
    return;
  }
  if (addr >= 0x5000 && addr < 0x5800)
    b.m_dpram[addr - 0x5000] = data;
}

void CNamcoSystem21WinRun::UpdateInputs()
{
  if (!m_inputs)
    return;
  auto sw = [](const std::shared_ptr<CSwitchInput> &in) -> bool { return in && in->value; };
  auto analog = [](const std::shared_ptr<CAnalogInput> &in) { return in ? unsigned(in->value) : 0u; };
  auto axis = [](const std::shared_ptr<CAxisInput> &in) { return in ? unsigned(in->value) : 0x80u; };
  // the test switch (DSW bit 0) stays where it's put
  const bool testKey = sw(m_inputs->test[0]);
  if (testKey && !m_testKeyWas)
    m_testSwitch = !m_testSwitch;
  m_testKeyWas = testKey;

  // (MAME's winrun inputs, active low)
  m_mcuB = 0xFF;
  if (sw(m_inputs->start[0])) m_mcuB &= ~0x20;
  if (sw(m_inputs->start[1])) m_mcuB &= ~0x10;
  m_mcuC = 0xFF;
  if (sw(m_inputs->coin[0])) m_mcuC &= ~0x20;
  if (sw(m_inputs->coin[1])) m_mcuC &= ~0x10;
  if (sw(m_inputs->service[0])) m_mcuC &= ~0x80;
  m_mcuH = 0xFF;
  if (sw(m_inputs->gearShiftDown)) m_mcuH &= ~0x08;
  if (sw(m_inputs->gearShiftUp)) m_mcuH &= ~0x20;
  m_dsw = 0xFF;
  if (m_gameType != WINRUN)
    m_dsw &= ~0x20;   // ("PCM ROM": 4M)
  if (m_testSwitch)
    m_dsw &= ~0x01;
  for (auto &a : m_analog)
    a = 0xFF;
  // (MAME's ranges: the pedals 00-40, as the default calibration expects)
  m_analog[1] = uint8_t(analog(m_inputs->accelerator) * 0x40 / 0xFF);
  m_analog[2] = uint8_t(std::min(axis(m_inputs->steering), 0xFFu));
  m_analog[3] = uint8_t(analog(m_inputs->brake) * 0x40 / 0xFF);
}


/******************************************************************************
 Sound (the 6809, the C140, the YM2151, the MB87077s)
******************************************************************************/

// The 6809's map:
//  0000-3FFF  banked ROM (16 KB banks, C001 bits 4-7)
//  4000-4001  YM2151
//  5000-5FFF  C140 (mirrored every 0x200)
//  6000-6001  MB87077 0 (the C140's volumes), 6800-6801 MB87077 1 (the YM2151's)
//  7000-7FFF  DPRAM (mirrored)
//  8000-9FFF  RAM
//  C000-FFFF  ROM (the first 16 KB)
uint8_t CNamcoSystem21WinRun::CSoundBus::Read(uint16_t addr)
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

void CNamcoSystem21WinRun::CSoundBus::Write(uint16_t addr, uint8_t data)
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
  else if (addr == 0x6000 || addr == 0x6001)
    b.MB87077Write(0, addr & 1, data);
  else if (addr == 0x6800 || addr == 0x6801)
    b.MB87077Write(1, addr & 1, data);
  else if (addr >= 0x7000 && addr < 0x8000)
    b.m_dpram[addr & 0x7FF] = data;
  else if (addr >= 0x8000 && addr < 0xA000)
    b.m_soundRAM[addr - 0x8000] = data;
  else if (addr == 0xC001)
    b.m_audioBank = data >> 4;
}

void CNamcoSystem21WinRun::MB87077Write(int chip, int offset, uint8_t data)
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

void CNamcoSystem21WinRun::UpdateSound()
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

void CNamcoSystem21WinRun::ResetAudio()
{
  m_outRate = OUTPUT_RATE * FRAME_HZ / RefreshRate::GetHz(m_config, FRAME_HZ);
  m_sampleRemainder = 0.0;
}

void CNamcoSystem21WinRun::MixAudio()
{
  if (m_outRate != OUTPUT_RATE * FRAME_HZ / RefreshRate::GetHz(m_config, FRAME_HZ))
    ResetAudio();
  UpdateSound();
  const double samples = m_outRate / FRAME_HZ + m_sampleRemainder;
  const int numSamples = std::min(int(samples), MAX_SAMPLES_PER_FRAME);
  m_sampleRemainder = samples - numSamples;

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
  // MAME's mix: the C140 at 0.5 and the YM2151 at 0.3 into their mixers, each
  // speaker's gain from the MB87077s (channels 0 FR, 1 RR, 2 FL, 3 RL), the
  // mixers at 0.5 into the four speakers
  const bool emulateSound = m_config["EmulateSound"].ValueAsDefault<bool>(true);
  const float volume = float(std::clamp(m_config["SoundVolume"].ValueAsDefault<int>(100), 0, 200)) / 100.0f;
  const float scale = emulateSound ? 32768.0f * volume * 0.5f : 0.0f;
  float gc[4], gy[4];
  for (int i = 0; i < 4; i++)
  {
    gc[i] = MBGain(m_mb87077[0].latch[i]) * 0.5f * scale;
    gy[i] = MBGain(m_mb87077[1].latch[i]) * 0.3f * scale;
  }
  for (int k = 0; k < numSamples; k++)
  {
    const float cl = resample(m_c140L, k), cr = resample(m_c140R, k);
    const float yl = resample(m_ymL, k), yr = resample(m_ymR, k);
    m_outFR[k] = cr * gc[0] + yr * gy[0];
    m_outRR[k] = cr * gc[1] + yr * gy[1];
    m_outFL[k] = cl * gc[2] + yl * gy[2];
    m_outRL[k] = cl * gc[3] + yl * gy[3];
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
        int16_t s[2] = { int16_t(std::clamp(m_outFL[k], -32768.0f, 32767.0f)), int16_t(std::clamp(m_outFR[k], -32768.0f, 32767.0f)) };
        fwrite(s, sizeof(s), 1, fp);
      }
  }
  OutputAudio(unsigned(numSamples), m_outFL.data(), m_outFR.data(), m_outRL.data(), m_outRR.data(),
    m_config["FlipStereo"].ValueAsDefault<bool>(false));
}


/******************************************************************************
 Video
******************************************************************************/

void CNamcoSystem21WinRun::DrawBitmapLines(int lastLine)
{
  // (MAME's bitmap_draw for the lines of one partial update: the run starts
  // at the bitmap's line register 1 names)
  lastLine = std::min(lastLine, NamcoSystem21::SCREEN_HEIGHT - 1);
  if (lastLine < m_linesDrawn)
    return;
  const int top = m_linesDrawn;
  const int yscroll = int(m_gpuRegister[1]) - top;
  const int xscroll = m_gpuRegister[0] & 0xFF;
  const uint16_t base = uint16_t(0x1000 | (m_gpuColor << 8 & 0xF00));
  const uint16_t bg = uint16_t((m_gpuColor << 8 & 0xF00) | 0xFF);
  const uint16_t mode = uint16_t(((m_paletteExt[1] >> 8) & 7) | (m_videoEnable ? 0x100 : 0));
  for (int sy = top; sy <= lastLine; sy++)
  {
    const uint8_t *source = &m_gpuVideoRAM[size_t((yscroll + sy) & 0x3FF) * 0x200];
    uint16_t *dest = &m_bitmapLayer[size_t(sy) * NamcoSystem21::SCREEN_WIDTH];
    for (int sx = 0; sx < NamcoSystem21::SCREEN_WIDTH; sx++)
    {
      const uint8_t pen = source[(sx + xscroll) & 0x1FF];
      dest[sx] = pen == 0xFF ? 0xFFFF : uint16_t(base | pen);
    }
    m_lineInfo[size_t(sy) * 2] = bg;
    m_lineInfo[size_t(sy) * 2 + 1] = mode;
  }
  m_linesDrawn = lastLine + 1;
}

void CNamcoSystem21WinRun::MakeFrame()
{
  // the colours (xBRG_888: the extension's low byte blue, the palette word red << 8 | green)
  for (int i = 0; i < NamcoSystem21::NUM_PENS; i++)
  {
    const uint16_t w = m_paletteRAM[size_t(i)], e = m_paletteExt[size_t(i)];
    m_palette[size_t(i)] = uint32_t(w >> 8) << 16 | uint32_t(w & 0xFF) << 8 | (e & 0xFF);
  }
  m_frameValid = true;
  if (m_softwareRender)
  {
    NamcoSystem21::MixWinRun(m_pens.data(), m_bitmapLayer.data(), m_lineInfo.data(), m_polygons.VisiblePens());
    for (size_t i = 0; i < m_image.size(); i++)
      m_image[i] = m_pens[i] == 0xFFFF ? 0xFF000000u : 0xFF000000u | m_palette[m_pens[i] & 0x7FFF];
  }
}

void CNamcoSystem21WinRun::WriteDump()
{
  // Debugging aid: "n:prefix" writes every n-th frame to prefix_<frame>.bmp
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

void CNamcoSystem21WinRun::RenderFrame(void)
{
  if (BeginFrameVideo() && m_render && m_frameValid)
  {
    CNamcoSystem21Render::VideoFrame frame;
    frame.valid = true;
    frame.enabled = true;   // (per line: lineInfo)
    if (m_softwareRender)
      frame.softwareImage = &m_image;
    else
    {
      frame.winRun = true;
      frame.quads = &m_polygons.VisibleQuads();
      frame.spriteLayer = m_bitmapLayer.data();
      frame.lineInfo = m_lineInfo.data();
      frame.palette = m_palette.data();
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

void CNamcoSystem21WinRun::Run68K(int cpu, int cycles)
{
  M68KSetContext(&m_68K[cpu]);
  M68KAttachBus(cpu == MASTER ? static_cast<IBus *>(&m_masterBus) : cpu == SLAVE ? static_cast<IBus *>(&m_slaveBus) : static_cast<IBus *>(&m_gpuBus));
  // (active first: an interrupt can be taken, and acknowledged, in M68KSetIRQ)
  m_activeCPU = cpu;
  M68KSetIRQ(m_irqLevel[cpu]);
  while (cycles > 0)
  {
    const int done = M68KRun(cycles);
    M68KSetIRQ(m_irqLevel[cpu]);
    cycles -= std::max(done, 1);
  }
  m_activeCPU = -1;
  M68KGetContext(&m_68K[cpu]);
  m_frac[cpu] += double(cycles);    // (an overshoot is paid back)
  ApplySubResets();
}

void CNamcoSystem21WinRun::ScanLine(int line)
{
  m_line = line;
  if (line == 0)
    m_linesDrawn = 0;
  if (line == VBLANK_LINE)
  {
    // the frame's last lines, and the interrupts (MAME's screen_scanline)
    DrawBitmapLines(NamcoSystem21::SCREEN_HEIGHT - 1);
    SetLine(MASTER, m_c148[MASTER].vblank, true, true);
    SetLine(SLAVE, m_c148[SLAVE].vblank, true, true);
    SetLine(GPU, m_c148[GPU].vblank, true, true);
    m_c65.SetInputLine(CHD63705::IRQ1, CHD63705::HOLD);
  }
  if (line == m_posIRQLine * 2)
    SetLine(GPU, m_c148[GPU].pos, true);
}

void CNamcoSystem21WinRun::RunSlice()
{
  const int masterCycles = TakeCycles(m_frac[CPU_MASTER], M68K_HZ);
  Run68K(MASTER, masterCycles);
  const int slaveCycles = TakeCycles(m_frac[CPU_SLAVE], M68K_HZ);
  const int gpuCycles = TakeCycles(m_frac[CPU_GPU], M68K_HZ);
  if (!m_subHeld)
  {
    Run68K(SLAVE, slaveCycles);
    Run68K(GPU, gpuCycles);
  }

  const int dspClocks = TakeCycles(m_frac[CPU_DSP], DSP_HZ);
  if (!m_dspSuspended)
  {
    int clocks = dspClocks;
    m_dspRunning = true;
    while (clocks > 0)
    {
      clocks -= std::max(m_dsp.Run(clocks), 1);
      if (m_dspResetPending)
      {
        m_dspResetPending = false;
        m_dsp.Reset();
      }
    }
    m_dspRunning = false;
  }

  const int c65Cycles = TakeCycles(m_frac[CPU_C65], C65_HZ);
  if (!m_subHeld)
    m_c65.Run(c65Cycles);

  const int soundCycles = TakeCycles(m_frac[CPU_SOUND], SOUND_HZ);
  if (!m_soundHalted)
    m_soundCPU.Run(soundCycles);
  m_soundCycles += uint64_t(soundCycles);
  UpdateSound();
}

void CNamcoSystem21WinRun::RunFrame(void)
{
  UpdateInputs();
  // From the start of vblank (line 480, its interrupts raised at the end of
  // the previous frame) round to the end of the last visible line
  for (int i = 0; i < TOTAL_LINES; i++)
  {
    const int line = (VBLANK_LINE + i) % TOTAL_LINES;
    if (i)
      ScanLine(line);
    for (int s = 0; s < SLICES_PER_LINE; s++)
      RunSlice();
  }
  ScanLine(VBLANK_LINE);
  MakeFrame();
  m_frameNumber++;
  MixAudio();
  if (const char *log = getenv("SUPERMODEL_NAMCOSYSTEM21_LOG"))
  {
    if ((m_frameNumber % 60) == 0 || (log[0] == '2' && m_frameNumber < 200))
    {
      uint32_t pc[NUM_68K];
      for (int cpu = 0; cpu < NUM_68K; cpu++)
      {
        M68KSetContext(&m_68K[cpu]);
        pc[cpu] = M68KGetPC();
      }
      DebugLog("Namco System 21 (Winning Run) frame %llu: master PC=%06X lines=%02X, slave PC=%06X, GPU PC=%06X lines=%02X, subs held=%d, DSP suspended=%d PC=%04X, C65 PC=%04X, 6809 PC=%04X halted=%d, quads=%u video=%d pri=%d\n",
               (unsigned long long) m_frameNumber, pc[MASTER], m_lines[MASTER], pc[SLAVE], pc[GPU], m_lines[GPU], m_subHeld ? 1 : 0,
               m_dspSuspended ? 1 : 0, m_dsp.GetPC(), m_c65.GetPC(), m_soundCPU.GetPC(), m_soundHalted ? 1 : 0,
               unsigned(m_polygons.VisibleQuads().size()), m_videoEnable, (m_paletteExt[1] >> 8) & 7);
    }
  }
  WriteDump();
  RenderFrame();
}

double CNamcoSystem21WinRun::GetNativeRefreshRateHz(void) const
{
  return FRAME_HZ;
}

void CNamcoSystem21WinRun::Reset(void)
{
  // (MAME's machine_reset: the sound CPU and the sub CPUs held in reset; the
  // DSP suspended until its program is loaded)
  m_audioBank = 0;
  m_soundCPU.Reset();
  m_soundHalted = true;
  m_c140.Reset();
  m_ym2151->Reset();
  for (auto &m : m_mb87077)
    m = MB87077();
  m_videoEnable = 0;
  m_gpuColor = 0;
  std::fill(std::begin(m_gpuRegister), std::end(m_gpuRegister), uint16_t(0));
  m_posIRQLine = 0;
  for (int cpu = 0; cpu < NUM_68K; cpu++)
  {
    m_c148[cpu] = C148();
    m_lines[cpu] = m_held[cpu] = 0;
    m_irqLevel[cpu] = 0;
  }
  m_activeCPU = -1;
  m_subResetRequest = false;
  m_subHeld = true;
  for (int cpu = 0; cpu < NUM_68K; cpu++)
  {
    M68KSetContext(&m_68K[cpu]);
    M68KSetIRQ(0);
    M68KReset();
    M68KGetContext(&m_68K[cpu]);
  }
  m_c65.Reset();
  m_analogCtrl = 0;
  m_analogData = 0xAA;
  m_analogComplete = 0;
  m_dspState = DSPState();
  std::fill(std::begin(m_dspState.polyBuf), std::end(m_dspState.polyBuf), uint16_t(0xFFFF));
  m_dspSuspended = true;
  m_dspResetPending = false;
  m_dsp.Reset();
  m_polygons.Swap();
  m_polygons.Swap();
  m_line = 0;
  m_linesDrawn = 0;
  std::fill(std::begin(m_frac), std::end(m_frac), 0.0);
  ResetAudio();
  DebugLog("Namco System 21 (Winning Run) reset\n");
}


/******************************************************************************
 Save states, NVRAM
******************************************************************************/

void CNamcoSystem21WinRun::SaveState(CBlockFile *file)
{
  file->NewBlock("Namco System 21 Winning Run", __FILE__);
  for (auto *v : { &m_masterRAM, &m_slaveRAM, &m_gpuRAM, &m_gpuComRAM, &m_sharedRAM, &m_nvram, &m_dpram, &m_c139RAM, &m_dsp26RAM, &m_gpuVideoRAM, &m_pointRAM, &m_soundRAM })
    file->Write(v->data(), uint32_t(v->size()));
  for (auto *v : { &m_paletteRAM, &m_paletteExt, &m_dspProgram, &m_polyData, &m_dspComRAM, &m_bitmapLayer, &m_lineInfo })
    file->Write(v->data(), uint32_t(v->size() * 2));
  file->Write(m_c148, sizeof(m_c148));
  file->Write(m_lines, sizeof(m_lines));
  file->Write(m_held, sizeof(m_held));
  file->Write(m_irqLevel, sizeof(m_irqLevel));
  file->Write(&m_subHeld, sizeof(m_subHeld));
  file->Write(&m_gpuVideoRAMMask, sizeof(m_gpuVideoRAMMask));
  file->Write(&m_gpuColor, sizeof(m_gpuColor));
  file->Write(m_gpuRegister, sizeof(m_gpuRegister));
  file->Write(&m_posIRQLine, sizeof(m_posIRQLine));
  file->Write(&m_videoEnable, sizeof(m_videoEnable));
  file->Write(&m_dspSuspended, sizeof(m_dspSuspended));
  file->Write(&m_dspState, sizeof(m_dspState));
  file->Write(m_c65RAM, sizeof(m_c65RAM));
  file->Write(&m_analogCtrl, sizeof(m_analogCtrl));
  file->Write(&m_analogData, sizeof(m_analogData));
  file->Write(&m_analogComplete, sizeof(m_analogComplete));
  file->Write(&m_testSwitch, sizeof(m_testSwitch));
  file->Write(&m_soundHalted, sizeof(m_soundHalted));
  file->Write(&m_audioBank, sizeof(m_audioBank));
  file->Write(m_mb87077, sizeof(m_mb87077));
  file->Write(&m_soundCycles, sizeof(m_soundCycles));
  file->Write(&m_c140Done, sizeof(m_c140Done));
  file->Write(&m_ymDone, sizeof(m_ymDone));
  file->Write(&m_linesDrawn, sizeof(m_linesDrawn));
  file->Write(m_frac, sizeof(m_frac));
  file->Write(&m_frameNumber, sizeof(m_frameNumber));
  static const char *names[NUM_68K] = { "Namco System 21 master 68000", "Namco System 21 slave 68000", "Namco System 21 GPU 68000" };
  for (int cpu = 0; cpu < NUM_68K; cpu++)
  {
    M68KSetContext(&m_68K[cpu]);
    M68KSaveState(file, names[cpu]);
  }
  m_dsp.SaveState(file, "Namco System 21 DSP");
  m_c65.SaveState(file, "Namco System 21 C65");
  m_soundCPU.SaveState(file, "Namco System 21 6809");
  m_c140.SaveState(file, "Namco System 21 C140");
  m_ym2151->SaveState(file, "Namco System 21 YM2151");
  m_polygons.SaveState(file);
}

void CNamcoSystem21WinRun::LoadState(CBlockFile *file)
{
  if (file->FindBlock("Namco System 21 Winning Run") != Result::OKAY)
  {
    ErrorLog("Unable to load Namco System 21 state. Save state file is corrupt.");
    return;
  }
  for (auto *v : { &m_masterRAM, &m_slaveRAM, &m_gpuRAM, &m_gpuComRAM, &m_sharedRAM, &m_nvram, &m_dpram, &m_c139RAM, &m_dsp26RAM, &m_gpuVideoRAM, &m_pointRAM, &m_soundRAM })
    file->Read(v->data(), uint32_t(v->size()));
  for (auto *v : { &m_paletteRAM, &m_paletteExt, &m_dspProgram, &m_polyData, &m_dspComRAM, &m_bitmapLayer, &m_lineInfo })
    file->Read(v->data(), uint32_t(v->size() * 2));
  file->Read(m_c148, sizeof(m_c148));
  file->Read(m_lines, sizeof(m_lines));
  file->Read(m_held, sizeof(m_held));
  file->Read(m_irqLevel, sizeof(m_irqLevel));
  file->Read(&m_subHeld, sizeof(m_subHeld));
  file->Read(&m_gpuVideoRAMMask, sizeof(m_gpuVideoRAMMask));
  file->Read(&m_gpuColor, sizeof(m_gpuColor));
  file->Read(m_gpuRegister, sizeof(m_gpuRegister));
  file->Read(&m_posIRQLine, sizeof(m_posIRQLine));
  file->Read(&m_videoEnable, sizeof(m_videoEnable));
  file->Read(&m_dspSuspended, sizeof(m_dspSuspended));
  file->Read(&m_dspState, sizeof(m_dspState));
  file->Read(m_c65RAM, sizeof(m_c65RAM));
  file->Read(&m_analogCtrl, sizeof(m_analogCtrl));
  file->Read(&m_analogData, sizeof(m_analogData));
  file->Read(&m_analogComplete, sizeof(m_analogComplete));
  file->Read(&m_testSwitch, sizeof(m_testSwitch));
  file->Read(&m_soundHalted, sizeof(m_soundHalted));
  file->Read(&m_audioBank, sizeof(m_audioBank));
  file->Read(m_mb87077, sizeof(m_mb87077));
  file->Read(&m_soundCycles, sizeof(m_soundCycles));
  file->Read(&m_c140Done, sizeof(m_c140Done));
  file->Read(&m_ymDone, sizeof(m_ymDone));
  file->Read(&m_linesDrawn, sizeof(m_linesDrawn));
  file->Read(m_frac, sizeof(m_frac));
  file->Read(&m_frameNumber, sizeof(m_frameNumber));
  static const char *names[NUM_68K] = { "Namco System 21 master 68000", "Namco System 21 slave 68000", "Namco System 21 GPU 68000" };
  for (int cpu = 0; cpu < NUM_68K; cpu++)
  {
    M68KSetContext(&m_68K[cpu]);
    M68KLoadState(file, names[cpu]);
    M68KGetContext(&m_68K[cpu]);
  }
  m_dsp.LoadState(file, "Namco System 21 DSP");
  m_c65.LoadState(file, "Namco System 21 C65");
  m_soundCPU.LoadState(file, "Namco System 21 6809");
  m_c140.LoadState(file, "Namco System 21 C140");
  m_ym2151->LoadState(file, "Namco System 21 YM2151");
  m_polygons.LoadState(file);
  m_subResetRequest = false;
  m_dspResetPending = false;
  m_activeCPU = -1;
  m_line = VBLANK_LINE;
  m_c140L.clear(); m_c140R.clear(); m_ymL.clear(); m_ymR.clear();
}

void CNamcoSystem21WinRun::SaveNVRAM(CBlockFile *NVRAM)
{
  NVRAM->NewBlock("Namco System 21 NVRAM", __FILE__);
  NVRAM->Write(m_nvram.data(), uint32_t(m_nvram.size()));
}

void CNamcoSystem21WinRun::LoadNVRAM(CBlockFile *NVRAM)
{
  if (NVRAM->FindBlock("Namco System 21 NVRAM") != Result::OKAY)
    return;
  NVRAM->Read(m_nvram.data(), uint32_t(m_nvram.size()));
}

void CNamcoSystem21WinRun::ClearNVRAM(void)
{
  // (the game's defaults, its calibration included; else MAME's all ones)
  if (m_nvramDefault.size() == m_nvram.size())
    m_nvram = m_nvramDefault;
  else
    std::fill(m_nvram.begin(), m_nvram.end(), uint8_t(0xFF));
}


/******************************************************************************
 Initialization
******************************************************************************/

void CNamcoSystem21WinRun::AttachRenderers(IRender2D *Render2DPtr, IRender3D *Render3DPtr, SuperAA *superAA)
{
  (void) Render3DPtr;
  m_render = dynamic_cast<CNamcoSystem21Render *>(Render2DPtr);
  m_superAA = superAA;
  if (!m_render)
    ErrorLog("Namco System 21: no renderer for it. Nothing will be drawn.");
  else
    m_render->SetWideScreen(m_config["WideScreen"].ValueAsDefault<bool>(false));
}

bool CNamcoSystem21WinRun::LoadROMs(const ROMSet &rom_set)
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
  std::vector<uint8_t> point, c140;
  const size_t pointSize = std::max<size_t>(0x40000, rom_set.GetROM("pointrom").size);
  if (!load("maincpu", m_masterROM, 0x40000, true)
      || !load("slave", m_slaveROM, 0x40000, true)
      || !load("gpu", m_gpuROM, 0x80000, true)
      || !load("audiocpu", m_audioROM, std::max<size_t>(0x4000, rom_set.GetROM("audiocpu").size), true)
      || !load("data", m_dataROM, 0x80000, true)
      || !load("gdata", m_gdataROM, 0x100000, true)
      || !load("pointrom", point, pointSize, true)
      || !load("c140", c140, 0x400000, true)
      || !load("c65ext", m_c65ROM, 0x8000, true))
    return false;
  if (rom_set.GetROM("nvram").size)
    load("nvram", m_nvramDefault, 0x2000, false);
  else
    m_nvramDefault.clear();

  // (the point ROM's words: a power of two, for the DSP's address mask)
  size_t words = 1;
  while (words < point.size() / 2)
    words <<= 1;
  m_pointROM.assign(words, 0);
  for (size_t i = 0; i < point.size() / 2; i++)
    m_pointROM[i] = uint16_t(point[i * 2] << 8 | point[i * 2 + 1]);
  m_c140ROM.resize(c140.size() / 2);
  for (size_t i = 0; i < m_c140ROM.size(); i++)
    m_c140ROM[i] = uint16_t(c140[i * 2] << 8 | c140[i * 2 + 1]);

  // the C65's internal ROM
  if (!load("c65", m_c65Internal, 0x2000, false) || !rom_set.GetROM("c65").size)
  {
    m_c65Internal.clear();
    ErrorLog("Namco System 21: the C65 BIOS (sys2mcpu.bin in namcoc65.zip, the I/O MCU's program) is missing. There will be no controls.");
  }
  return true;
}

Result CNamcoSystem21WinRun::Init(const Game &game, const ROMSet &rom_set)
{
  m_game = game;
  s_board = this;
  m_softwareRender = m_config["SoftwareRendering"].ValueAsDefault<bool>(false);
  if (!LoadROMs(rom_set))
    return Result::FAIL;
  const std::string &name = game.parent.empty() ? game.name : game.parent;
  m_gameType = name == "winrun" ? WINRUN : name == "winrungp" ? WINRUNGP : WINRUN91;

  m_masterRAM.assign(0x10000, 0);
  m_slaveRAM.assign(0x40000, 0);
  m_gpuRAM.assign(0x20000, 0);
  m_gpuComRAM.assign(0x10000, 0);
  m_sharedRAM.assign(0x10000, 0);
  m_nvram.assign(0x2000, 0);
  ClearNVRAM();
  m_dpram.assign(0x800, 0);
  m_c139RAM.assign(0x4000, 0);
  m_dsp26RAM.assign(0x10000, 0);
  m_paletteRAM.assign(0x8000, 0);
  m_paletteExt.assign(0x8000, 0);
  m_soundRAM.assign(0x2000, 0);
  m_gpuVideoRAM.assign(0x80000, 0);
  m_dspProgram.assign(0x1000, 0);
  m_polyData.assign(0x8000, 0);
  m_dspComRAM.assign(0x1000, 0);
  m_pointRAM.assign(PTRAM_SIZE, 0);
  const size_t pixels = size_t(NamcoSystem21::SCREEN_WIDTH) * NamcoSystem21::SCREEN_HEIGHT;
  m_bitmapLayer.assign(pixels, 0xFFFF);
  m_lineInfo.assign(size_t(NamcoSystem21::SCREEN_HEIGHT) * 2, 0);
  m_pens.assign(pixels, 0);
  m_image.assign(pixels, 0xFF000000u);
  m_palette.assign(NamcoSystem21::NUM_PENS, 0);
  m_outFL.assign(MAX_SAMPLES_PER_FRAME, 0.0f);
  m_outFR.assign(MAX_SAMPLES_PER_FRAME, 0.0f);
  m_outRL.assign(MAX_SAMPLES_PER_FRAME, 0.0f);
  m_outRR.assign(MAX_SAMPLES_PER_FRAME, 0.0f);

  m_polygons.Init(0x20, m_softwareRender, true);
  m_dsp.Init(&m_dspBus, nullptr);
  m_c65.Init(&m_c65Bus, m_c65Internal.empty() ? nullptr : m_c65Internal.data());
  m_soundCPU.Init(&m_soundBus);
  m_c140.Init(m_c140ROM.data(), m_c140ROM.size(), C140_CLOCK);
  m_c140.OnINT1 = [this](bool on) { m_soundCPU.SetInputLine(CM6809::FIRQ, on); };
  m_ym2151 = std::make_unique<CYM2151>(YM2151_CLOCK, 1);

  for (int cpu = 0; cpu < NUM_68K; cpu++)
  {
    M68KSetContext(&m_68K[cpu]);
    M68KInit();
    M68KAttachBus(cpu == MASTER ? static_cast<IBus *>(&m_masterBus) : cpu == SLAVE ? static_cast<IBus *>(&m_slaveBus) : static_cast<IBus *>(&m_gpuBus));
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

CNamcoSystem21WinRun::CNamcoSystem21WinRun(Util::Config::Node &config, CInputs *inputs, COutputs *outputs, std::shared_ptr<CNetServer> server)
  : m_config(config),
    m_inputs(inputs),
    m_outputs(outputs),
    m_server(server)
{
  memset(&m_68K, 0, sizeof(m_68K));
}

CNamcoSystem21WinRun::~CNamcoSystem21WinRun(void)
{
  if (s_board == this)
    s_board = nullptr;
}
