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
 * NamcoSystem22.cpp
 *
 * Namco System 22 system board. See NamcoSystem22.h.
 *
 * Based on original work by Phil Stroffolino, hap and R. Belmont in MAME.
 * Portions Copyright (c) Phil Stroffolino, hap, R. Belmont, used under the
 * BSD 3-Clause License: see Docs/README.txt.
 *
 * Ported to Supermodel from MAME (src/mame/namco/namcos22.cpp, namcos22.h).
 *
 * Memory map (68020, 32-bit addresses, big-endian 32-bit bus):
 *
 *  00000000-001FFFFF   program ROM
 *  10000000-1001FFFF   main RAM (128 KB, mirrored at 18000000)
 *  20000000-2000000F   keycus (protection, random numbers)
 *  20010000-20013FFF   C139 SCI buffer (the link)
 *  20020000-2002000F   C139 SCI registers
 *  40000000-4000001F   system controller (C383): interrupts, DSP and MCU control
 *  50000000-50000003   DIP switches (read), CPU board LEDs (write)
 *  50000008-5000000B   developer pads (SNES-type, not connected)
 *  58000000-58001FFF   EEPROM (28C64)
 *  60004000-6000BFFF   RAM shared with the sound MCU (C74)
 *  70000000-7001FFFF   polygon RAM, shared with the master DSP (24 bits)
 *  90010000-90017FFF   depth cueing table
 *  90020000-90027FFF   mixer (C305)
 *  90028000-9003FFFF   palette RAM (red, green, blue: 0x8000 bytes each)
 *  90080000-9009FFFF   character RAM (the text tilemap at 9009E000)
 *  900A0000-900A000F   text layer registers
 *
 * Timing: the 68020 runs at 49.152 MHz / 2. The video: a 25.6 MHz pixel
 * clock (MAME's, twice the real one: interlace isn't emulated), 814 x 525,
 * 640 x 480 visible, 59.9042 Hz. The vblank interrupt at the start of vblank
 * (line 480), the position interrupt at a programmable line.
 *
 * The DSPs (C71s, TMS320C25 at 40 MHz) run after the 68020 in each quarter
 * line. Master: program 4000-7FFF (external RAM), data 1000-3FFF (RAM),
 * 4000-7FFF (the external RAM), 8000-FFFF (the polygon RAM, 16 bits at a
 * time); I/O ports to the point ROM/RAM, the PDP and the slave. Slave:
 * program and data 8000-9FFF (RAM the master uploads to).
 *
 * The I/O board's C74 isn't emulated: as MAME, its job is done at each
 * vblank (handle_driving_io: the controls into the shared RAM, the coins
 * counted).
 */

#include "NamcoSystem22/NamcoSystem22.h"
#include "NamcoSystem22/NamcoTextureDump.h"
#include "Graphics/NamcoSystem22Render.h"
#include "Graphics/SuperAA.h"
#include "GameInfo.h"
#include "ROMSet.h"
#include "BlockFile.h"
#include "Inputs/Inputs.h"
#include "OSD/Logger.h"
#include "OSD/Video.h"
#include "OSD/Audio.h"
#include "OSD/RefreshRate.h"
#include "OSD/Outputs.h"
#include "Util/MemoryDump.h"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <set>
#include <string>

namespace
{
  constexpr double MAIN_HZ = 49152000.0 / 2;
  constexpr double PIXEL_CLOCK = 51200000.0 / 4 * 2;
  constexpr int HTOTAL = 814;
  constexpr int TOTAL_LINES = 525;
  constexpr int VBLANK_LINE = 480;
  constexpr double FRAME_HZ = PIXEL_CLOCK / (HTOTAL * TOTAL_LINES);
  constexpr int SLICES_PER_LINE = 4;
  constexpr double DSP_HZ = 40000000.0;   // the C71s' clock (input clocks: 4 a cycle)
  constexpr double SERIAL_HZ = 100.0;     // MAME's SERIAL_IO_PERIOD

  CNamcoSystem22 *s_board = nullptr;   // for the 68020's interrupt acknowledge callback

  inline bool BIT(unsigned v, unsigned n) { return ((v >> n) & 1) != 0; }
  inline int32_t Signed24(uint32_t v) { return int32_t(v << 8) >> 8; }

  inline uint32_t GetBE32(const uint8_t *p)
  {
    return uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | p[3];
  }

  // a 32-bit write of the bytes whose lanes are in the mask
  inline void PutBE32(uint8_t *p, uint32_t data, uint32_t mask)
  {
    for (int i = 0; i < 4; i++)
    {
      const int shift = 24 - 8 * i;
      if ((mask >> shift) & 0xFF)
        p[i] = uint8_t(data >> shift);
    }
  }

  // the cycles a slice gets, with the fraction carried over
  int TakeCycles(double &credit, double hz)
  {
    const double perSlice = hz / (FRAME_HZ * TOTAL_LINES * SLICES_PER_LINE);
    credit += perSlice;
    const double cycles = std::floor(credit);
    credit -= cycles;
    return int(cycles);
  }
}


/******************************************************************************
 System controller (namcos22.cpp: syscon_*, s22_syscon_w)
******************************************************************************/

// The 68020's interrupt input: the highest level asserted. A change while it
// runs (from one of its own accesses) is taken after the current instruction,
// as MAME's (Musashi would take it at once, inside the instruction)
void CNamcoSystem22::UpdateIRQ()
{
  int level = 0;
  for (int i = 7; i > 0; i--)
    if (m_levelAsserted[i])
    {
      level = i;
      break;
    }
  if (level == m_irqLevel)
    return;
  m_irqLevel = level;
  if (m_inRun)
    M68KEndTimeslice();
  else
    M68KSetIRQ(level);
}

void CNamcoSystem22::SetLevel(int level, bool asserted)
{
  if (level <= 0 || level > 7)
    return;
  m_levelAsserted[level] = asserted;
  UpdateIRQ();
}

int CNamcoSystem22::IRQAck(int level)
{
  (void) level;
  return M68K_INT_ACK_AUTOVECTOR;
}

void CNamcoSystem22::RaiseIRQ(unsigned line)
{
  if (m_irqEnabled & (1u << line))
  {
    m_irqState |= 1u << line;
    SetLevel(m_syscontrol[line] & 7, true);
  }
}

void CNamcoSystem22::SysconIRQLevel(unsigned offset, uint8_t data)
{
  const unsigned line = 1u << offset;
  const int oldLevel = m_syscontrol[offset] & 7;
  const int newLevel = data & 7;
  m_irqEnabled &= ~line;
  if (m_super)
    m_irqEnabled |= newLevel != 0 ? line : 0;
  else
    m_irqEnabled |= BIT(data, 4) ? line : 0;   // (always sets 30 to enable)
  if (m_irqState & line)
  {
    if (!(m_irqEnabled & line))
      SysconIRQAck(offset);
    else if (oldLevel != newLevel)
    {
      SetLevel(oldLevel, false);
      SetLevel(newLevel, true);
    }
  }
}

void CNamcoSystem22::SysconIRQAck(unsigned offset)
{
  const unsigned line = 1u << offset;
  m_irqState &= ~line;
  SetLevel(m_syscontrol[offset] & 7, false);
}

void CNamcoSystem22::SysconDSPControl(uint8_t data)
{
  // 0: DSPs off; 1: DSPs and the rendering on; FF: the master only (to
  // upload code to the DSPs)
  if (data == 0)
  {
    MasterEnable(false);
    SlaveEnable(false);
    m_dspIRQEnabled = false;
  }
  else if (data == 1)
  {
    MasterEnable(true);
    SlaveEnable(true);
    m_dspIRQEnabled = true;
  }
  else if (data == 0xFF)
  {
    MasterEnable(true);
    m_dspIRQEnabled = false;
  }
}


/******************************************************************************
 DSPs (namcos22.cpp: master_dsp_*, slave_dsp_*)
******************************************************************************/

// A DSP held in reset doesn't run; it starts from reset when released
void CNamcoSystem22::MasterEnable(bool enable)
{
  if (!m_dspsPresent)
    return;
  if (enable && !m_masterOn)
    m_master.Reset();
  m_masterOn = enable;
}

void CNamcoSystem22::SlaveEnable(bool enable)
{
  if (!m_dspsPresent)
    return;
  if (enable && !m_slaveOn)
    m_slave.Reset();
  m_slaveOn = enable;
}

// The polygon RAM seen 16 bits at a time from the master (data 8000-FFFF);
// the bank (I/O port D) picks the half
uint16_t CNamcoSystem22::DSPRAM16Read(unsigned offset)
{
  const uint32_t value = m_polygonRAM[offset & 0x7FFF];
  switch (m_dspRAMBank & 3)
  {
  case 0:
    return uint16_t(value);
  case 1:
    return uint16_t(value >> 16);
  case 2:
    m_dspRAM16Latch = uint16_t(value >> 16);
    return uint16_t(value);
  default:
    return 0;   // (ready status?)
  }
}

void CNamcoSystem22::DSPRAM16Write(unsigned offset, uint16_t data)
{
  uint32_t &w = m_polygonRAM[offset & 0x7FFF];
  uint16_t lo = uint16_t(w), hi = uint16_t(w >> 16);
  switch (m_dspRAMBank & 3)
  {
  case 0: lo = data; break;
  case 1: hi = data; break;
  case 2: lo = data; hi = m_dspRAM16Latch; break;
  default: break;
  }
  w = uint32_t(hi) << 16 | lo;
  PolygonRAMWritten(offset);
}

// The point ROM, and the point RAM above it
int32_t CNamcoSystem22::PointRead(uint32_t offs) const
{
  offs &= 0x00FFFFFF;
  if (offs < m_pointROM.size())
    return m_pointROM[offs];
  const uint32_t base = m_game.stepping == Game::Stepping::NAMCOSYSTEM22_SUPER ? 0xF80000 : 0xF00000;
  int32_t result = -1;
  if (offs >= base && offs < base + 0x20000)
    result = int32_t(m_pointRAM[offs - base]);
  return Signed24(uint32_t(result));
}

void CNamcoSystem22::PointWrite(uint32_t offs, uint32_t data)
{
  offs &= 0x00FFFFFF;
  const uint32_t base = m_game.stepping == Game::Stepping::NAMCOSYSTEM22_SUPER ? 0xF80000 : 0xF00000;
  if (offs >= base && offs < base + 0x20000)
    m_pointRAM[offs - base] = data & 0x00FFFFFF;
}

// The master's port 7: commands, and code for the slave's external RAM
void CNamcoSystem22::UploadToSlave(uint16_t data)
{
  switch (m_uploadState)
  {
  case UPLOAD_READY:
    switch (data)
    {
    case 0x00: SlaveEnable(false); break;
    case 0x01: m_uploadState = UPLOAD_DEST; break;
    case 0x02: break;   // (custom IC poke)
    case 0x03: SlaveEnable(true); break;
    case 0x04: break;
    case 0x10: SlaveEnable(true); break;   // (serial I/O related?)
    default:
      DebugLog("Namco System 22: master DSP %04X: port 7 = %04X\n", m_master.GetPPC(), data);
      break;
    }
    break;
  case UPLOAD_DEST:
    m_uploadDest = data;
    m_uploadState = UPLOAD_DATA;
    break;
  case UPLOAD_DATA:
    m_slaveExtRAM[m_uploadDest & 0x1FFF] = data;
    m_uploadDest++;
    break;
  }
}

uint16_t CNamcoSystem22::CMasterDSPBus::ProgramRead(uint16_t addr)
{
  if (addr >= 0x4000 && addr < 0x8000)
    return b.m_masterExtRAM[addr - 0x4000];
  return 0;
}

void CNamcoSystem22::CMasterDSPBus::ProgramWrite(uint16_t addr, uint16_t data)
{
  (void) addr;    // (MAME: the external RAM isn't written from the program side)
  (void) data;
}

uint16_t CNamcoSystem22::CMasterDSPBus::DataRead(uint16_t addr)
{
  if (addr >= 0x8000)
    return b.DSPRAM16Read(addr - 0x8000);
  if (addr >= 0x4000)
    return b.m_masterExtRAM[addr - 0x4000];
  if (addr >= 0x1000)
    return b.m_masterDataRAM[addr - 0x1000];
  return 0;
}

void CNamcoSystem22::CMasterDSPBus::DataWrite(uint16_t addr, uint16_t data)
{
  if (addr >= 0x8000)
    b.DSPRAM16Write(addr - 0x8000, data);
  else if (addr >= 0x4000)
    b.m_masterExtRAM[addr - 0x4000] = data;
  else if (addr >= 0x1000)
    b.m_masterDataRAM[addr - 0x1000] = data;
}

// The PDP: it follows the display list (its own commands move data between the
// polygon RAM and the point RAM; the render commands themselves are parsed by the
// slave simulation, so they're skipped here). The master DSP adds to the list as
// the PDP goes: it ends what it has written with a "goto self", where the PDP waits
// until the DSP changes that goto to go on (PolygonRAMWritten)
void CNamcoSystem22::PDPCommands(uint16_t offs)
{
  auto rd = [this](uint32_t a) { return m_polygonRAM[a & 0x7FFF]; };
  auto wr = [this](uint32_t a, uint32_t d) { m_polygonRAM[a & 0x7FFF] = uint32_t(Signed24(d)); };
  m_pdpWaiting = false;
  for (int guard = 0; guard < 0x8000; guard++)
  {
    offs &= 0x7FFF;
    const uint16_t start = offs;
    const uint16_t cmd = uint16_t(rd(offs++));
    uint32_t src, dst, n;
    switch (cmd)
    {
    case 0xFFF0:    // (no operation: the PDP loop test)
      break;
    case 0xFFF5:    // a word to the point RAM
      dst = rd(offs++);
      PointWrite(dst, rd(offs++));
      break;
    case 0xFFF6:    // a word from the point RAM
      src = rd(offs++);
      dst = rd(offs++);
      wr(dst, uint32_t(PointRead(src)));
      break;
    case 0xFFF7:    // a block within the polygon RAM
      src = rd(offs++);
      dst = rd(offs++);
      n = rd(offs++) & 0xFFFF;
      while (n--)
        wr(dst++, rd(src++));
      break;
    case 0xFFF8:    // the point address of FFF9's table
      m_pdpTable = rd(offs++) & 0xFFFFFF;
      break;
    case 0xFFF9:    // vertices, each to every place it's used in the point RAM
      PDPScatter(offs);
      break;
    case 0xFFFE:    // (unknown: one word, usually 400 or 0)
      offs++;
      break;
    case 0xFFFA:    // a block from the point RAM
      src = rd(offs++);
      dst = rd(offs++);
      n = rd(offs++) & 0xFFFF;
      while (n--)
        wr(dst++, uint32_t(PointRead(src++)));
      break;
    case 0xFFFB:    // a block to the point RAM
      dst = rd(offs++);
      n = rd(offs++) & 0xFFFF;
      while (n--)
        PointWrite(dst++, rd(offs++));
      break;
    case 0xFFFC:    // point RAM to point RAM
      src = rd(offs++);
      dst = rd(offs++);
      n = rd(offs++) & 0xFFFF;
      while (n--)
        PointWrite(dst++, uint32_t(PointRead(src++)));
      break;
    case 0xFFFD:    // straight to the render device (skipped)
      n = rd(offs++) & 0xFFFF;
      offs = uint16_t(offs + n);
      break;
    case 0xFFFF:    // goto (a goto to itself: wait there)
      offs = uint16_t(rd(offs) & 0x7FFF);
      if (offs == start)
      {
        m_pdpWaiting = true;
        m_pdpWaitAt = start;
        return;
      }
      break;
    default:        // a render command (code, length, data): skipped; anything else stops it
      n = rd(offs) & 0xFFFF;
      if (cmd >= 0xFFF0 || (n != 0x15 && n != 0x10 && n != 0x0A && n != 0x0D))
        return;
      offs = uint16_t(offs + 1 + n);
      break;
    }
  }
}

// FFF9 (Alpine Racer 2's title: the logo's mesh between two shapes): FFF9, fields
// (bits 0-3, and again in 4-7), count, then that many vertices. A vertex has, for each
// field: bit 0, 1 word (brightness); bit 1, 2 (u, v); bit 2, 3 (x, y, z); bit 3, 3.
// FFF8's table has, for each vertex, the number of places it's used and then, for each
// field, that many point addresses (a quad's word for the corner's brightness, its
// u and v, its x, y and z)
void CNamcoSystem22::PDPScatter(uint16_t &offs)
{
  auto rd = [this](uint32_t a) { return m_polygonRAM[a & 0x7FFF]; };
  static constexpr int fieldWords[4] = { 1, 2, 3, 3 };
  const unsigned fields = rd(offs++) & 0xF;
  unsigned n = rd(offs++) & 0xFFFF;
  while (n--)
  {
    const uint32_t uses = uint32_t(PointRead(m_pdpTable++)) & 0xFFFF;
    for (int f = 0; f < 4; f++)
    {
      if (!BIT(fields, f))
        continue;
      for (uint32_t i = 0; i < uses; i++)
      {
        const uint32_t dst = uint32_t(PointRead(m_pdpTable++));
        for (int w = 0; w < fieldWords[f]; w++)
        {
          const uint32_t value = rd(offs + w) & 0xFFFF;
          const uint32_t old = uint32_t(PointRead(dst + w)) & 0xFFFFFF;
          if (f == 0)   // (brightness: bits 16-23)
            PointWrite(dst, (old & 0x00FFFF) | (value & 0xFF) << 16);
          else if (f == 1)   // (u and v: bits 0-15)
            PointWrite(dst + w, (old & 0xFF0000) | value);
          else
            PointWrite(dst + w, uint32_t(int32_t(int16_t(value))));
        }
      }
      offs = uint16_t(offs + fieldWords[f]);
    }
  }
}

// A write to the polygon RAM: the PDP goes on if it was waiting on that goto and it now goes somewhere
// else. If the goto itself is overwritten, the list is being rebuilt (the DSP tests do this): the wait
// ends, and the next PDP start runs it.
void CNamcoSystem22::PolygonRAMWritten(unsigned offset)
{
  offset &= 0x7FFF;
  if (!m_pdpWaiting)
    return;
  if (offset == m_pdpWaitAt)
  {
    if ((m_polygonRAM[offset] & 0xFFFF) != 0xFFFF)
      m_pdpWaiting = false;
  }
  else if (offset == ((m_pdpWaitAt + 1u) & 0x7FFF) && (m_polygonRAM[offset] & 0x7FFF) != m_pdpWaitAt)
    PDPCommands(m_pdpWaitAt);
}

uint16_t CNamcoSystem22::CMasterDSPBus::IORead(unsigned port)
{
  switch (port & 0xF)
  {
  case 0x0:   // point data, low word (the address counts up)
    b.m_pointData = uint32_t(b.PointRead(b.m_pointAddress));
    b.m_pointAddress++;
    return uint16_t(b.m_pointData);
  case 0x1:   // point data, high byte (bit 15: busy? set)
    return uint16_t(0x8000 | ((b.m_pointData >> 16) & 0xFF));
  case 0x2:   // the PDP (the display list parser) starts
    b.m_pdpFrame = b.m_screenFrame + (b.m_line >= VBLANK_LINE ? 1 : 0);
    b.m_pdpRenderDone = true;
    b.m_dspMasterBioz = 1;
    if (b.m_super)   // (Super 22: its commands, from the address in the last word)
      b.PDPCommands(uint16_t(b.m_polygonRAM[0x7FFF]));
    return 0;
  case 0x3:
    b.m_dspMasterBioz = 0;
    b.m_uploadState = UPLOAD_READY;
    return 0;
  case 0x8:   // bit 0: busy
    return 0;
  case 0x9:   // custom IC status (bit 0: done)
    return 0x0063;
  case 0xF:   // bit 0: the slave's upload not done yet
    return 0;
  default:
    return 0;
  }
}

void CNamcoSystem22::CMasterDSPBus::IOWrite(unsigned port, uint16_t data)
{
  switch (port & 0xF)
  {
  case 0x0:   // point data, low word: written, the address counts up
    b.m_pointData = (b.m_pointData & ~0xFFFFu) | data;
    b.PointWrite(b.m_pointAddress++, b.m_pointData);
    break;
  case 0x1:
    b.m_pointData = (b.m_pointData & 0xFFFF) | uint32_t(data) << 16;
    break;
  case 0x2:   // where the display list goes (Ridge Racer)
    b.m_pdpBase = data;
    break;
  case 0x3:   // the point address, 16 bits at a time
    b.m_pointAddress = (b.m_pointAddress << 16) | data;
    break;
  case 0x7:
    b.UploadToSlave(data);
    break;
  case 0x8:   // the direct polygon buffer cleared
    b.m_renderBufSize = 0;
    b.m_renderRefresh = true;
    break;
  case 0xC:   // a direct polygon to the render device
    if (b.m_renderBufSize < 0x1C)
    {
      b.m_renderBuf[b.m_renderBufSize++] = data;
      if (b.m_renderBufSize == 0x1C)
        b.m_polygons.AddDirect(b.m_renderBuf);
    }
    break;
  case 0xD:
    b.m_dspRAMBank = data;
    break;
  default:    // 4, 9, A (?), B (RINT related?), E (LEDs), F
    break;
  }
}

uint16_t CNamcoSystem22::CSlaveDSPBus::ProgramRead(uint16_t addr)
{
  if (addr >= 0x8000 && addr < 0xA000)
    return b.m_slaveExtRAM[addr - 0x8000];
  return 0;
}

uint16_t CNamcoSystem22::CSlaveDSPBus::DataRead(uint16_t addr)
{
  if (addr >= 0x8000 && addr < 0xA000)
    return b.m_slaveExtRAM[addr - 0x8000];
  return 0;
}

void CNamcoSystem22::CSlaveDSPBus::DataWrite(uint16_t addr, uint16_t data)
{
  if (addr >= 0x8000 && addr < 0xA000)
    b.m_slaveExtRAM[addr - 0x8000] = data;
}

uint16_t CNamcoSystem22::CSlaveDSPBus::IORead(unsigned port)
{
  // 4-6: the slave's input from the master's side (MAME: not connected), 8:
  // the render device's status, B: the render device
  return (port & 0xF) == 0x3 ? 0x0010 : 0;
}

// The DSPs' share of a slice, and the serial interrupts (MAME pulses them at
// 100 Hz: a guess)
void CNamcoSystem22::RunDSPs()
{
  const int masterClocks = TakeCycles(m_masterFrac, DSP_HZ);
  const int slaveClocks = TakeCycles(m_slaveFrac, DSP_HZ);
  m_serialClock -= masterClocks;
  if (m_serialClock <= 0)
  {
    m_serialClock += int64_t(DSP_HZ / SERIAL_HZ);
    if (m_dspIRQEnabled)
    {
      m_serialSlaveToMasterCurrent = m_serialSlaveToMasterNext;
      for (CTMS32025 *dsp: { &m_master, &m_slave })
      {
        dsp->SetInputLine(CTMS32025::RINT, CTMS32025::HOLD);
        dsp->SetInputLine(CTMS32025::XINT, CTMS32025::HOLD);
      }
    }
  }
  if (m_masterOn && masterClocks > 0)
    m_masterFrac -= double(m_master.Run(masterClocks) - masterClocks);  // (an overshoot is paid back)
  if (m_slaveOn && slaveClocks > 0)
    m_slaveFrac -= double(m_slave.Run(slaveClocks) - slaveClocks);
}

void CNamcoSystem22::SysconWrite(unsigned offset, uint8_t data)
{
  offset &= 0x1F;
  if (m_super)
  {
    // MAME's ss22_syscon_w
    switch (offset)
    {
    case 0x00: case 0x01: case 0x02: case 0x03:   // interrupt levels: vblank, position, SCI, ?
      SysconIRQLevel(offset, data);
      break;
    case 0x04: case 0x05: case 0x06: case 0x07:   // acknowledge
      SysconIRQAck(offset - 4);
      break;
    case 0x14:  // watchdog
      break;
    case 0x16:  // the sound MCU's reset (0 = held)
      m_mcu.SetResetLine(data == 0);
      break;
    case 0x1C:  // DSP control
      if (data != m_syscontrol[offset])
        SysconDSPControl(data);
      break;
    default:
      break;
    }
    m_syscontrol[offset] = data;
    return;
  }
  switch (offset)
  {
  case 0x00: case 0x01: case 0x02: case 0x03: case 0x04:   // interrupt levels: position, ?, SCI, ?, vblank
    SysconIRQLevel(offset, data);
    break;
  case 0x05: case 0x06: case 0x07: case 0x08: case 0x09:   // acknowledge
    SysconIRQAck(offset - 5);
    break;
  case 0x16:  // watchdog
    break;
  case 0x18:  // the sound MCU's reset (0 = held)
    m_mcu.SetResetLine(data == 0 || m_c74ROM.empty());   // (no program without its ROM)
    break;
  case 0x1A:  // DSP control
    if (data != m_syscontrol[offset])
      SysconDSPControl(data);
    break;
  default:
    break;
  }
  m_syscontrol[offset] = data;
}


/******************************************************************************
 Text layer registers, keycus
******************************************************************************/

uint16_t CNamcoSystem22::TilemapAttrRead(unsigned offset) const
{
  switch (offset & 7)
  {
  // The beam's position from the start of vblank. It counts to 525 in each field,
  // twice the number of scanlines (262.5): without interlace, as here, the same
  // as the line. Armadillo Racing shows its load as a percentage of 525, Dirt
  // Dash waits for 504, just before the next vblank, Prop Cycle times its EEPROM
  // writes with it
  case 5: return uint16_t((m_line + TOTAL_LINES - VBLANK_LINE) % TOTAL_LINES);

  // Bit 0: the interlace field, which changes at the start of vblank. Alpine
  // Surfer picks the odd or the even lines of its scroll table with it
  case 7:
  {
    const uint64_t field = m_screenFrame + (m_line >= VBLANK_LINE ? 1 : 0);
    return uint16_t(field & 1);
  }

  default: return m_tilemapAttr[offset & 7];
  }
}

void CNamcoSystem22::TilemapAttrWrite(unsigned offset, uint16_t data, uint16_t mask)
{
  offset &= 7;
  if (offset == 0)
    m_videoChip.UpdateRowScroll(CurrentLine(), m_screenFrame);
  m_tilemapAttr[offset] = uint16_t((m_tilemapAttr[offset] & ~mask) | (data & mask));
  if (offset == 4)
    PosIRQUpdate();
}

// The position interrupt: at line (2 x register 4 + 480) mod 525, 480 being the
// start of vblank; none when 2 x register 4 is past the last line
void CNamcoSystem22::PosIRQUpdate()
{
  const int scanline = 2 * m_tilemapAttr[4];
  m_posIRQLine = scanline < TOTAL_LINES ? (scanline + VBLANK_LINE) % TOTAL_LINES : -1;
}

uint16_t CNamcoSystem22::Rand()
{
  m_random = m_random * 1664525u + 1013904223u;
  return uint16_t(m_random >> 16);
}

uint16_t CNamcoSystem22::KeycusRead(unsigned offset)
{
  // the protection id, at its game's offset (MAME's namcos22_keycus_r: Ridge
  // Racer 2 0x0172 at 0)
  if (m_keycusOffset >= 0 && offset == unsigned(m_keycusOffset))
    return m_keycusID;
  // Air Combat 22's board has none (MAME: 0)
  if (m_airCombat)
    return 0;
  // otherwise random numbers (never the same twice in a row)
  const uint16_t old = m_keycusRNG;
  do
    m_keycusRNG = Rand();
  while (m_keycusRNG == old);
  return m_keycusRNG;
}


/******************************************************************************
 68020 address space
******************************************************************************/

uint32_t CNamcoSystem22::ReadLong(uint32_t addr, uint32_t mask)
{
  // a MAME 16-bit handler on the 32-bit bus: the two halves
  auto read16 = [&](uint32_t base, auto &&handler) -> uint32_t
  {
    const unsigned offset = (addr - base) >> 1;
    uint32_t v = 0;
    if (mask & 0xFFFF0000)
      v |= uint32_t(handler(offset)) << 16;
    if (mask & 0x0000FFFF)
      v |= handler(offset + 1);
    return v;
  };

  if (m_super)
    return ReadLongSuper(addr, mask);
  if (addr < 0x00200000)
    return GetBE32(&m_programROM[addr]);
  if ((addr & ~0x08000000u) >= 0x10000000 && (addr & ~0x08000000u) < 0x10020000)
    return GetBE32(&m_mainRAM[addr & 0x1FFFF]);
  if (addr >= 0x20000000 && addr < 0x20000010)
    return read16(0x20000000, [this](unsigned o) { return KeycusRead(o); });
  if (addr >= 0x20010000 && addr < 0x20014000)
    return read16(0x20010000, [this](unsigned o) { return m_link.ReadRAM(o); });
  if (addr >= 0x20020000 && addr < 0x20020010)
    return read16(0x20020000, [this](unsigned o) { return m_link.ReadRegister(o); });
  if (addr >= 0x40000000 && addr < 0x40000020)
  {
    const unsigned o = addr & 0x1F;
    return uint32_t(SysconRead(o)) << 24 | uint32_t(SysconRead(o + 1)) << 16 | uint32_t(SysconRead(o + 2)) << 8 | SysconRead(o + 3);
  }
  if (addr >= 0x50000000 && addr < 0x50000004)
    return m_dipSwitches;
  if (addr >= 0x50000008 && addr < 0x5000000C)
    return read16(0x50000008, [](unsigned) { return uint16_t(1); });  // no developer pads
  if (addr >= 0x58000000 && addr < 0x58002000)
    return GetBE32(&m_eeprom[addr & 0x1FFF]);
  if (addr >= 0x60004000 && addr < 0x6000C000)
    return read16(0x60004000, [this](unsigned o) { return m_sharedRAM[o]; });
  if (addr >= 0x70000000 && addr < 0x70020000)
    return m_polygonRAM[(addr >> 2) & 0x7FFF] | 0xFF000000;   // (only bits 0-23 are connected)
  if (addr >= 0x90010000 && addr < 0x90018000)
    return GetBE32(&m_czRAM[addr & 0x7FFF]);
  if (addr >= 0x90020000 && addr < 0x90028000)
    return GetBE32(&m_mixerRAM[addr & 0x7FFF]);
  if (addr >= 0x90028000 && addr < 0x90040000)
    return GetBE32(&m_paletteRAM[addr - 0x90028000]);
  if (addr >= 0x90080000 && addr < 0x900A0000)
    return GetBE32(&m_cgRAM[addr & 0x1FFFF]);
  if (addr >= 0x900A0000 && addr < 0x900A0010)
    return read16(0x900A0000, [this](unsigned o) { return TilemapAttrRead(o); });
  return 0;
}

void CNamcoSystem22::WriteLong(uint32_t addr, uint32_t data, uint32_t mask)
{
  auto write16 = [&](uint32_t base, auto &&handler)
  {
    const unsigned offset = (addr - base) >> 1;
    if (mask & 0xFFFF0000)
      handler(offset, uint16_t(data >> 16), uint16_t(mask >> 16));
    if (mask & 0x0000FFFF)
      handler(offset + 1, uint16_t(data), uint16_t(mask));
  };

  if (m_super)
    WriteLongSuper(addr, data, mask);
  else if ((addr & ~0x08000000u) >= 0x10000000 && (addr & ~0x08000000u) < 0x10020000)
    PutBE32(&m_mainRAM[addr & 0x1FFFF], data, mask);
  else if (addr >= 0x20000000 && addr < 0x20000010)
    ;   // keycus
  else if (addr >= 0x20010000 && addr < 0x20014000)
    write16(0x20010000, [this](unsigned o, uint16_t d, uint16_t m) { m_link.WriteRAM(o, d, m); });
  else if (addr >= 0x20020000 && addr < 0x20020010)
    write16(0x20020000, [this](unsigned o, uint16_t d, uint16_t m) { m_link.WriteRegister(o, d, m); });
  else if (addr >= 0x40000000 && addr < 0x40000020)
  {
    for (int i = 0; i < 4; i++)
    {
      const int shift = 24 - 8 * i;
      if ((mask >> shift) & 0xFF)
        SysconWrite((addr & 0x1F) + unsigned(i), uint8_t(data >> shift));
    }
  }
  else if (addr >= 0x58000000 && addr < 0x58002000)
    PutBE32(&m_eeprom[addr & 0x1FFF], data, mask);
  else if (addr >= 0x60004000 && addr < 0x6000C000)
    write16(0x60004000, [this](unsigned o, uint16_t d, uint16_t m) { m_sharedRAM[o] = uint16_t((m_sharedRAM[o] & ~m) | (d & m)); });
  else if (addr >= 0x70000000 && addr < 0x70020000)
  {
    // only bits 0-23 are connected: a write to bits 16-23 sign-extends them
    if (mask & 0x00FF0000)
    {
      mask |= 0xFF000000;
      data = uint32_t(Signed24(data));
    }
    uint32_t &w = m_polygonRAM[(addr >> 2) & 0x7FFF];
    w = (w & ~mask) | (data & mask);
    PolygonRAMWritten((addr >> 2) & 0x7FFF);
  }
  else if (addr >= 0x90010000 && addr < 0x90018000)
    PutBE32(&m_czRAM[addr & 0x7FFF], data, mask);
  else if (addr >= 0x90020000 && addr < 0x90028000)
    PutBE32(&m_mixerRAM[addr & 0x7FFF], data, mask);
  else if (addr >= 0x90028000 && addr < 0x90040000)
    PutBE32(&m_paletteRAM[addr - 0x90028000], data, mask);
  else if (addr >= 0x90080000 && addr < 0x900A0000)
    PutBE32(&m_cgRAM[addr & 0x1FFFF], data, mask);
  else if (addr >= 0x900A0000 && addr < 0x900A0010)
    write16(0x900A0000, [this](unsigned o, uint16_t d, uint16_t m) { TilemapAttrWrite(o, d, m); });
  // (50000000: CPU board LEDs, 50000008: developer pad strobes, 60000000-60003FFF and 90000000: nothing)
}

// Super System 22 (MAME's namcos22s_am; the 68EC020 has a 24-bit address bus)
uint32_t CNamcoSystem22::ReadLongSuper(uint32_t addr, uint32_t mask)
{
  auto read16 = [&](uint32_t base, auto &&handler) -> uint32_t
  {
    const unsigned offset = (addr - base) >> 1;
    uint32_t v = 0;
    if (mask & 0xFFFF0000)
      v |= uint32_t(handler(offset)) << 16;
    if (mask & 0x0000FFFF)
      v |= handler(offset + 1);
    return v;
  };
  auto ram16 = [&](const std::vector<uint8_t> &ram, uint32_t base) -> uint32_t
  {
    return GetBE32(&ram[addr - base]);
  };

  addr &= 0xFFFFFF;
  if (addr < 0x400000)
  {
    // Alpine Surfer: 200000-3FFFFF is a bank of the ROM's upper 6 MB
    if (m_alpineSurfer && addr >= 0x200000 && m_programROM.size() >= 0x800000)
      return GetBE32(&m_programROM[0x200000 * (1 + m_romBank) + (addr - 0x200000)]);
    return GetBE32(&m_programROM[addr]);
  }
  if (addr < 0x400020)
    return read16(0x400000, [this](unsigned o) { return KeycusRead(o); });
  if (addr >= 0x410000 && addr < 0x414000)
    return read16(0x410000, [this](unsigned o) { return m_link.ReadRAM(o); });
  if (addr >= 0x420000 && addr < 0x420010)
    return read16(0x420000, [this](unsigned o) { return m_link.ReadRegister(o); });
  if (m_timeCrisis && addr >= 0x430000 && addr < 0x430010)
  {
    // Time Crisis's gun (MAME's gun_r, on bits 16-31): 430000 X, 430004 and
    // 430008 Y (the game adds them: their difference is unknown)
    const uint16_t v = addr < 0x430004 ? m_gunX : addr < 0x43000C ? m_gunY : 0;
    return uint32_t(v) << 16;
  }
  if (addr >= 0x440000 && addr < 0x440004)
    return 0xFFFFFFFF;    // DIP switches (all off)
  if (addr >= 0x450008 && addr < 0x45000C)
    return read16(0x450008, [](unsigned) { return uint16_t(1); });  // no developer pads
  if (addr >= 0x460000 && addr < 0x464000)
  {
    // the EEPROM's bytes on lanes 31-24 and 15-8 (umask 0xFF00FF00)
    const unsigned o = ((addr - 0x460000) >> 1) & 0x1FFE;
    return uint32_t(m_eeprom[o]) << 24 | uint32_t(m_eeprom[o + 1]) << 8 | 0x00FF00FF;
  }
  if (addr >= 0x700000 && addr < 0x700020)
  {
    const unsigned o = addr & 0x1F;
    return uint32_t(SysconRead(o)) << 24 | uint32_t(SysconRead(o + 1)) << 16 | uint32_t(SysconRead(o + 2)) << 8 | SysconRead(o + 3);
  }
  if (addr >= 0x810000 && addr < 0x810010)
    return read16(0x810000, [this](unsigned o) { return m_czAttr[o & 7]; });
  if (addr >= 0x810200 && addr < 0x810400)
  {
    const std::vector<uint16_t> &bank = m_czBank[m_czAttr[5] & 3];
    const unsigned o = ((addr - 0x810200) >> 2) * 2;
    return uint32_t(bank[o]) << 16 | bank[o + 1];
  }
  if (addr >= 0x824000 && addr < 0x824400)
    return GetBE32(&m_mixerRAM[addr - 0x824000]);
  if (addr >= 0x828000 && addr < 0x840000)
    return GetBE32(&m_paletteRAM[addr - 0x828000]);
  if (addr >= 0x860000 && addr < 0x860008)
    return read16(0x860000, [this](unsigned o) -> uint16_t
    {
      if (o != 2)
        return 0;
      const uint16_t v = m_spotRAM[(m_spotRAMAddress >> 1) & 0x7FF];
      m_spotRAMAddress += 2;
      return v;
    });
  if (addr >= 0x880000 && addr < 0x8A0000)
    return GetBE32(&m_cgRAM[addr & 0x1FFFF]);
  if (addr >= 0x8A0000 && addr < 0x8A0010)
    return read16(0x8A0000, [this](unsigned o) { return TilemapAttrRead(o); });
  if (addr >= 0x900000 && addr < 0x910000)
    return ram16(m_vicsData, 0x900000);
  if (addr >= 0x940000 && addr < 0x940080)
    return addr == 0x940000 ? 0 : ram16(m_vicsControl, 0x940000);   // (register 0: a status? reads 0)
  if (addr >= 0x980000 && addr < 0x988000)
    return ram16(m_spriteRAM, 0x980000);
  if (addr >= 0x9A0000 && addr < 0x9A0A00)
    return ram16(m_attributeRAM, 0x9A0000);
  if (addr >= 0xA04000 && addr < 0xA0C000)
    return read16(0xA04000, [this](unsigned o) { return m_sharedRAM[o]; });
  if (addr >= 0xC00000 && addr < 0xC20000)
    return m_polygonRAM[(addr >> 2) & 0x7FFF] | 0xFF000000;   // (only bits 0-23 are connected)
  if (addr >= 0xE00000 && addr < 0xE40000)
    return GetBE32(&m_workRAM[addr - 0xE00000]);
  return 0;
}

void CNamcoSystem22::WriteLongSuper(uint32_t addr, uint32_t data, uint32_t mask)
{
  if (m_alpineSurfer && (addr & 0xFFFFFC) == 0x300000)
  {
    m_romBank = std::min(data & 3, 2u);   // (MAME's rombank_w)
    return;
  }
  auto write16 = [&](uint32_t base, auto &&handler)
  {
    const unsigned offset = (addr - base) >> 1;
    if (mask & 0xFFFF0000)
      handler(offset, uint16_t(data >> 16), uint16_t(mask >> 16));
    if (mask & 0x0000FFFF)
      handler(offset + 1, uint16_t(data), uint16_t(mask));
  };

  addr &= 0xFFFFFF;
  if (addr >= 0x410000 && addr < 0x414000)
    write16(0x410000, [this](unsigned o, uint16_t d, uint16_t m) { m_link.WriteRAM(o, d, m); });
  else if (addr >= 0x420000 && addr < 0x420010)
    write16(0x420000, [this](unsigned o, uint16_t d, uint16_t m) { m_link.WriteRegister(o, d, m); });
  else if (addr >= 0x460000 && addr < 0x464000)
  {
    const unsigned o = ((addr - 0x460000) >> 1) & 0x1FFE;
    if (mask & 0xFF000000)
      m_eeprom[o] = uint8_t(data >> 24);
    if (mask & 0x0000FF00)
      m_eeprom[o + 1] = uint8_t(data >> 8);
  }
  else if (addr >= 0x700000 && addr < 0x700020)
  {
    for (int i = 0; i < 4; i++)
    {
      const int shift = 24 - 8 * i;
      if ((mask >> shift) & 0xFF)
        SysconWrite((addr & 0x1F) + unsigned(i), uint8_t(data >> shift));
    }
  }
  else if (addr >= 0x800000 && addr < 0x800004)
  {
    // chip enables (MAME's namcos22s_chipselect_w: bits 23-16, or 31-24 for a byte write)
    if (mask & 0x00FF0000)
      m_chipselect = int(data >> 16);
    else if (mask & 0xFF000000)
      m_chipselect = int(data >> 24);
  }
  else if (addr >= 0x810000 && addr < 0x810010)
    write16(0x810000, [this](unsigned o, uint16_t d, uint16_t m)
    {
      o &= 7;
      const uint16_t prev = m_czAttr[o];
      m_czAttr[o] = uint16_t((prev & ~m) | (d & m));
      if (o == 4)   // (the compare function changed: the tables are redone)
        for (int bank = 0; bank < 4; bank++)
          m_czWritten[bank] |= ((prev ^ m_czAttr[o]) >> (bank * 4)) & 2;
    });
  else if (addr >= 0x810200 && addr < 0x810400)
  {
    const unsigned o = ((addr - 0x810200) >> 2) * 2;
    for (int bank = 0; bank < 4; bank++)
    {
      if ((m_czAttr[4] >> (bank * 4)) & 1)    // (1 = the bank's write disabled)
        continue;
      std::vector<uint16_t> &b = m_czBank[bank];
      const uint32_t prev = uint32_t(b[o]) << 16 | b[o + 1];
      const uint32_t value = (prev & ~mask) | (data & mask);
      b[o] = uint16_t(value >> 16);
      b[o + 1] = uint16_t(value);
      m_czWritten[bank] |= prev ^ value;
    }
  }
  else if (addr >= 0x824000 && addr < 0x824400)
    PutBE32(&m_mixerRAM[addr - 0x824000], data, mask);
  else if (addr >= 0x828000 && addr < 0x840000)
    PutBE32(&m_paletteRAM[addr - 0x828000], data, mask);
  else if (addr >= 0x860000 && addr < 0x860008)
    write16(0x860000, [this](unsigned o, uint16_t d, uint16_t m)
    {
      switch (o)
      {
      case 0:   // the address
        m_spotRAMAddress = int((uint16_t(m_spotRAMAddress) & ~m) | (d & m));
        break;
      case 1:   // data (the address counts up)
      {
        uint16_t &w = m_spotRAM[(m_spotRAMAddress >> 1) & 0x7FF];
        w = uint16_t((w & ~m) | (d & m));
        m_spotRAMAddress += 2;
        break;
      }
      case 3:   // enable
        m_spotRAMEnable = int((uint16_t(m_spotRAMEnable) & ~m) | (d & m));
        break;
      default:
        break;
      }
    });
  else if (addr >= 0x880000 && addr < 0x8A0000)
    PutBE32(&m_cgRAM[addr & 0x1FFFF], data, mask);
  else if (addr >= 0x8A0000 && addr < 0x8A0010)
    write16(0x8A0000, [this](unsigned o, uint16_t d, uint16_t m) { TilemapAttrWrite(o, d, m); });
  else if (addr >= 0x900000 && addr < 0x910000)
    PutBE32(&m_vicsData[addr - 0x900000], data, mask);
  else if (addr >= 0x940000 && addr < 0x940080)
    PutBE32(&m_vicsControl[addr - 0x940000], data, mask);
  else if (addr >= 0x980000 && addr < 0x988000)
    PutBE32(&m_spriteRAM[addr - 0x980000], data, mask);
  else if (addr >= 0x9A0000 && addr < 0x9A0A00)
    PutBE32(&m_attributeRAM[addr - 0x9A0000], data, mask);
  else if (addr >= 0xA04000 && addr < 0xA0C000)
    write16(0xA04000, [this](unsigned o, uint16_t d, uint16_t m) { m_sharedRAM[o] = uint16_t((m_sharedRAM[o] & ~m) | (d & m)); });
  else if (addr >= 0xC00000 && addr < 0xC20000)
  {
    if (mask & 0x00FF0000)
    {
      mask |= 0xFF000000;
      data = uint32_t(Signed24(data));
    }
    uint32_t &w = m_polygonRAM[(addr >> 2) & 0x7FFF];
    w = (w & ~mask) | (data & mask);
    PolygonRAMWritten((addr >> 2) & 0x7FFF);
  }
  else if (addr >= 0xE00000 && addr < 0xE40000)
    PutBE32(&m_workRAM[addr - 0xE00000], data, mask);
  // (400000: keycus, 430000: LEDs, 450008: developer pad strobes, 820000: the old mixer: nothing)
}

// The 68020's accesses, split into the 32-bit bus cycles of their lanes
UINT8 CNamcoSystem22::Read8(UINT32 addr)
{
  const int shift = 24 - 8 * int(addr & 3);
  return uint8_t(ReadLong(addr & ~3u, 0xFFu << shift) >> shift);
}

UINT16 CNamcoSystem22::Read16(UINT32 addr)
{
  if ((addr & 3) == 3)
    return uint16_t(Read8(addr) << 8 | Read8(addr + 1));
  const int shift = 16 - 8 * int(addr & 3);
  return uint16_t(ReadLong(addr & ~3u, 0xFFFFu << shift) >> shift);
}

UINT32 CNamcoSystem22::Read32(UINT32 addr)
{
  const unsigned o = addr & 3;
  if (o == 0)
    return ReadLong(addr, 0xFFFFFFFF);
  const uint32_t a = addr & ~3u;
  const uint32_t hi = ReadLong(a, 0xFFFFFFFFu >> (8 * o)) << (8 * o);
  const uint32_t lo = ReadLong(a + 4, ~(0xFFFFFFFFu >> (8 * o))) >> (32 - 8 * o);
  return hi | lo;
}

void CNamcoSystem22::Write8(UINT32 addr, UINT8 data)
{
  const int shift = 24 - 8 * int(addr & 3);
  WriteLong(addr & ~3u, uint32_t(data) << shift, 0xFFu << shift);
}

void CNamcoSystem22::Write16(UINT32 addr, UINT16 data)
{
  if ((addr & 3) == 3)
  {
    Write8(addr, uint8_t(data >> 8));
    Write8(addr + 1, uint8_t(data));
    return;
  }
  const int shift = 16 - 8 * int(addr & 3);
  WriteLong(addr & ~3u, uint32_t(data) << shift, 0xFFFFu << shift);
}

void CNamcoSystem22::Write32(UINT32 addr, UINT32 data)
{
  const unsigned o = addr & 3;
  if (o == 0)
  {
    WriteLong(addr, data, 0xFFFFFFFF);
    return;
  }
  const uint32_t a = addr & ~3u;
  WriteLong(a, data >> (8 * o), 0xFFFFFFFFu >> (8 * o));
  WriteLong(a + 4, data << (32 - 8 * o), ~(0xFFFFFFFFu >> (8 * o)));
}


/******************************************************************************
 I/O (namcos22.cpp: handle_driving_io, handle_coinage)
******************************************************************************/

void CNamcoSystem22::UpdateInputs()
{
  auto sw = [](const std::shared_ptr<CSwitchInput> &in) -> bool { return in && in->value; };
  if (!m_inputs)
    return;
  // the test switch stays where it's put (the game leaves test mode when it's
  // turned off), so the Test key flips it
  const bool testKey = sw(m_inputs->test[0]);
  if (testKey && !m_testKeyWas)
    m_testSwitch = !m_testSwitch;
  m_testKeyWas = testKey;

  if (m_super && m_dirtDash)
  {
    // Dirt Dash's (MAME's INPUTS, active low): 0 coin 1, 2 service, 3 test,
    // 4 view change, 5 shift up, 6 shift down, 7 motion stop, 9 cabinet (0 standard)
    uint16_t flags = 0xFFFF & ~0x0200;
    if (sw(m_inputs->coin[0])) flags &= ~0x0001;
    if (sw(m_inputs->service[0])) flags &= ~0x0004;
    if (m_testSwitch) flags &= ~0x0008;
    if (sw(m_inputs->viewChange)) flags &= ~0x0010;
    if (sw(m_inputs->gearShiftUp)) flags &= ~0x0020;
    if (sw(m_inputs->gearShiftDown)) flags &= ~0x0040;
    m_superInputs = flags;

    // the A/D inputs, 10 bits: 0 the wheel (1-3FF, centre 200), 1 the gas
    // (0-140), 2 the brake (0-100)
    auto analog = [](const auto &in, unsigned rest) { return in ? unsigned(in->value) : rest; };
    const unsigned steer = analog(m_inputs->steering, 0x80);
    m_adc[0] = uint16_t(steer <= 0x80 ? 0x001 + steer * (0x200 - 0x001) / 0x80 : 0x200 + (steer - 0x80) * (0x3FF - 0x200) / 0x7F);
    m_adc[1] = uint16_t(analog(m_inputs->accelerator, 0) * 0x140 / 0xFF);
    m_adc[2] = uint16_t(analog(m_inputs->brake, 0) * 0x100 / 0xFF);
    m_adc[3] = 0;
    return;
  }

  if (m_super && m_cyberCycles)
  {
    // Cyber Cycles' (MAME's INPUTS, active low): 0 coin 1, 2 service, 3 test,
    // 4 start (also the view change)
    uint16_t flags = 0xFFFF;
    if (sw(m_inputs->coin[0])) flags &= ~0x0001;
    if (sw(m_inputs->service[0])) flags &= ~0x0004;
    if (m_testSwitch) flags &= ~0x0008;
    if (sw(m_inputs->start[0]) || sw(m_inputs->viewChange)) flags &= ~0x0010;
    m_superInputs = flags;

    // the A/D inputs, 10 bits: 0 the bike's bank (4-3FC, centre 200), 1 the
    // throttle grip (0-300), 2 the brake lever (0-100)
    auto analog = [](const auto &in, unsigned rest) { return in ? unsigned(in->value) : rest; };
    const unsigned bank = analog(m_inputs->steering, 0x80);
    m_adc[0] = uint16_t(bank <= 0x80 ? 0x004 + bank * (0x200 - 0x004) / 0x80 : 0x200 + (bank - 0x80) * (0x3FC - 0x200) / 0x7F);
    m_adc[1] = uint16_t(analog(m_inputs->accelerator, 0) * 0x300 / 0xFF);
    m_adc[2] = uint16_t(analog(m_inputs->brake, 0) * 0x100 / 0xFF);
    m_adc[3] = 0;
    return;
  }

  if (m_super && (m_propCycle || m_armadillo))
  {
    // Prop Cycle's and Armadillo Racing's (MAME's INPUTS, active low): 0 coin
    // 1, 2 service, 3 test, 8 start
    uint16_t flags = 0xFFFF;
    if (sw(m_inputs->coin[0])) flags &= ~0x0001;
    if (sw(m_inputs->service[0])) flags &= ~0x0004;
    if (m_testSwitch) flags &= ~0x0008;
    if (sw(m_inputs->start[0])) flags &= ~0x0100;
    m_superInputs = flags;
    m_adc[0] = m_adc[1] = m_adc[2] = m_adc[3] = 0;
    auto axis = [](const std::shared_ptr<CAxisInput> &in) { return in ? unsigned(in->value) : 0x80u; };
    if (m_propCycle)
    {
      // the A/D inputs, 10 bits, each 0BF-33F (centre 1FF): 0 the handlebar
      // stick's X (reversed), 1 its Y
      auto centred = [](unsigned v)   // 0-FF, centre 80
      {
        return uint16_t(v <= 0x80 ? 0x0BF + v * (0x1FF - 0x0BF) / 0x80 : 0x1FF + (v - 0x80) * (0x33F - 0x1FF) / 0x7F);
      };
      m_adc[0] = centred(0xFF - axis(m_inputs->analogJoyX));
      m_adc[1] = centred(axis(m_inputs->analogJoyY));
      // the pedal (MAME's OPT.0 - 80): forward with the accelerator,
      // backward with the brake
      const int forward = m_inputs->accelerator ? int(m_inputs->accelerator->value) : 0;
      const int backward = m_inputs->brake ? int(m_inputs->brake->value) : 0;
      m_pedal = (forward - backward) * 127 / 255;
    }
    else
    {
      // the trackball, from the analog stick: how far it is pushed is how fast
      // the ball rolls (right and up positive, as MAME's OPT ports)
      m_trackX = std::clamp((int(axis(m_inputs->analogJoyX)) - 0x80) / 127.0, -1.0, 1.0);
      m_trackY = std::clamp((0x80 - int(axis(m_inputs->analogJoyY))) / 127.0, -1.0, 1.0);
    }
    return;
  }

  if (m_super && m_alpine)
  {
    // Alpine Racer's (MAME's INPUTS, active low): 0 coin 1, 2 service, 3 test,
    // 4 start (decision, view change), 5 L select, 6 R select; 7 the steps
    // free, 8 locked (active high, the motor)
    uint16_t flags = 0xFFFF & ~0x0180;
    if (sw(m_inputs->coin[0])) flags &= ~0x0001;
    if (sw(m_inputs->service[0])) flags &= ~0x0004;
    if (m_testSwitch) flags &= ~0x0008;
    if (sw(m_inputs->start[0])) flags &= ~0x0010;
    if (sw(m_inputs->skiSelect1)) flags &= ~0x0020;
    if (sw(m_inputs->skiSelect3)) flags &= ~0x0040;
    flags |= uint16_t((m_motorStatus & 3) << 7);
    m_superInputs = flags;

    // the A/D inputs, 10 bits, each 080-380 (centre 200): 0 the steps' swing
    // (Ski X, which reads FF at its left), 1 their edge (Ski Y)
    auto centred = [](unsigned v)   // 0-FF, centre 80
    {
      return uint16_t(v <= 0x80 ? 0x080 + v * 0x180 / 0x80 : 0x200 + (v - 0x80) * 0x180 / 0x7F);
    };
    const unsigned skiX = m_inputs->skiX ? unsigned(m_inputs->skiX->value) : 0x80;
    m_adc[0] = centred(m_alpineSurfer ? skiX : 0xFF - skiX);   // (Alpine Surfer's is reversed)
    m_adc[1] = centred(m_inputs->skiY ? unsigned(m_inputs->skiY->value) : 0x80);
    m_adc[2] = m_adc[3] = 0;
    return;
  }

  if (m_super && m_tokyoWars)
  {
    // Tokyo Wars' (MAME's INPUTS, active low): 0 coin 1, 2 service, 3 test,
    // 4 start (also the view change), 5 the right trigger, 6 the left
    // trigger, 7 the cabinet (1 standard, 0 deluxe: the cannon's recoil)
    uint16_t flags = 0xFFFF;
    if (sw(m_inputs->coin[0])) flags &= ~0x0001;
    if (sw(m_inputs->service[0])) flags &= ~0x0004;
    if (m_testSwitch) flags &= ~0x0008;
    if (sw(m_inputs->start[0]) || sw(m_inputs->viewChange)) flags &= ~0x0010;
    if (sw(m_inputs->desertTankCannon)) flags &= ~0x0020;
    if (sw(m_inputs->desertTankMachineGun)) flags &= ~0x0040;
    m_superInputs = flags;

    // the A/D inputs, 10 bits: 0 the wheel (100-300, centre 200), 2 the
    // forward pedal (0-100), 3 the backward pedal (0-100)
    const unsigned steer = m_inputs->steering ? unsigned(m_inputs->steering->value) : 0x80;
    m_adc[0] = uint16_t(steer <= 0x80 ? 0x100 + steer * 0x100 / 0x80 : 0x200 + (steer - 0x80) * 0x100 / 0x7F);
    m_adc[1] = 0;
    m_adc[2] = uint16_t((m_inputs->accelerator ? unsigned(m_inputs->accelerator->value) : 0) * 0x100 / 0xFF);
    m_adc[3] = uint16_t((m_inputs->brake ? unsigned(m_inputs->brake->value) : 0) * 0x100 / 0xFF);
    return;
  }

  if (m_super && m_timeCrisis)
  {
    // Time Crisis's (MAME's INPUTS, active low): 0 coin 1, 2 service, 3 test,
    // 4 the gun's trigger, 5 the foot pedal
    uint16_t flags = 0xFFFF;
    if (sw(m_inputs->coin[0])) flags &= ~0x0001;
    if (sw(m_inputs->service[0])) flags &= ~0x0004;
    if (m_testSwitch) flags &= ~0x0008;
    if (m_inputs->trigger[0] && m_inputs->trigger[0]->value) flags &= ~0x0010;
    if (sw(m_inputs->gunPedal)) flags &= ~0x0020;
    m_superInputs = flags;
    m_adc[0] = m_adc[1] = m_adc[2] = m_adc[3] = 0;

    // the gun: Supermodel's range ([150,651] x [80,465]) scaled to MAME's
    // (68-694 x 43-284, tuned for a CRT); at an edge of it, or with the
    // off-screen input, it reads 0, 0 (off screen)
    m_gunX = m_gunY = 0;
    if (m_inputs->gunX[0] && m_inputs->gunY[0])
    {
      const int x = std::clamp(int(m_inputs->gunX[0]->value), 150, 651);
      const int y = std::clamp(int(m_inputs->gunY[0]->value), 80, 465);
      const bool offscreen = (m_inputs->trigger[0] && m_inputs->trigger[0]->offscreenValue) ||
        x == 150 || x == 651 || y == 80 || y == 465;
      if (!offscreen)
      {
        m_gunX = uint16_t(68 + (x - 150) * 626 / (651 - 150));
        m_gunY = uint16_t(43 + (y - 80) * 241 / (465 - 80));
      }
    }
    return;
  }

  if (m_super && m_airCombat)
  {
    // Air Combat 22's (MAME's INPUTS, active low): 0 coin 1, 2 service, 3 test,
    // 4 missile, 5 gun trigger, 6 start (also the view change)
    uint16_t flags = 0xFFFF;
    if (sw(m_inputs->coin[0])) flags &= ~0x0001;
    if (sw(m_inputs->service[0])) flags &= ~0x0004;
    if (m_testSwitch) flags &= ~0x0008;
    if (sw(m_inputs->analogJoyTrigger2)) flags &= ~0x0010;
    if (sw(m_inputs->analogJoyTrigger1)) flags &= ~0x0020;
    if (sw(m_inputs->start[0])) flags &= ~0x0040;
    m_superInputs = flags;

    // the A/D inputs, 10 bits, each 100-300 (centre 200): 0 the stick's X,
    // 1 its Y, 2 the throttle stick (it springs back to the centre; on the
    // second analog stick's Y axis)
    auto centred = [](const std::shared_ptr<CAxisInput> &in)   // 0-FF, centre 80
    {
      const unsigned v = in ? unsigned(in->value) : 0x80;
      return uint16_t(v <= 0x80 ? 0x100 + v * 0x100 / 0x80 : 0x200 + (v - 0x80) * 0x100 / 0x7F);
    };
    m_adc[0] = centred(m_inputs->analogJoyX);
    m_adc[1] = centred(m_inputs->analogJoyY);
    m_adc[2] = centred(m_inputs->analogJoy2Y);
    m_adc[3] = 0;
    return;
  }

  if (m_super)
  {
    // Aqua Jet's (MAME's INPUTS, active low): 0 coin 1, 2 service, 3 test, 4 start
    uint16_t flags = 0xFFFF;
    if (sw(m_inputs->coin[0])) flags &= ~0x0001;
    if (sw(m_inputs->service[0])) flags &= ~0x0004;
    if (m_testSwitch) flags &= ~0x0008;
    if (sw(m_inputs->start[0])) flags &= ~0x0010;
    m_superInputs = flags;

    // the A/D inputs, 10 bits (MAME's ADC ports, all reversed): 0 the
    // handlebar (0-3F8, centre 1FC), 1 the throttle (1FC released - E0),
    // 2 the handlebar's tilt (0-3F8)
    auto centred = [](unsigned v)   // 0-FF, centre 80, to 3F8-0
    {
      return uint16_t(v <= 0x80 ? 0x3F8 - v * 0x1FC / 0x80 : 0x1FC - (v - 0x80) * 0x1FC / 0x7F);
    };
    m_adc[0] = centred(m_inputs->steering ? unsigned(m_inputs->steering->value) : 0x80);
    m_adc[1] = uint16_t(0x1FC - (m_inputs->accelerator ? unsigned(m_inputs->accelerator->value) : 0) * (0x1FC - 0xE0) / 0xFF);
    m_adc[2] = centred(m_inputs->analogJoyY ? unsigned(m_inputs->analogJoyY->value) : 0x80);
    m_adc[3] = 0;
    return;
  }

  if (m_cyberCommando)
  {
    // Cyber Commando's (MAME's INPUTS, active low): 0 gun trigger, 1 missile,
    // 6 view, 9 coin 2, 10 test, 11 service, 12 coin 1; four A/D inputs,
    // 47-B7 (centre 7F): 0 the right stick's Y, 1 the left's Y, 2 the right's
    // X, 3 the left's X
    uint16_t flags = 0xFFFF;
    if (sw(m_inputs->analogJoyTrigger1)) flags &= ~0x0001;
    if (sw(m_inputs->analogJoyTrigger2)) flags &= ~0x0002;
    if (sw(m_inputs->viewChange)) flags &= ~0x0040;
    if (sw(m_inputs->coin[1])) flags &= ~0x0200;
    if (m_testSwitch) flags &= ~0x0400;
    if (sw(m_inputs->service[0])) flags &= ~0x0800;
    if (sw(m_inputs->coin[0])) flags &= ~0x1000;
    m_inputFlags = flags;
    auto stick = [](const std::shared_ptr<CAxisInput> &in)   // 0-FF, centre 80
    {
      return uint16_t(0x47 + (in ? unsigned(in->value) : 0x80) * (0xB7 - 0x47) / 0xFF);
    };
    m_adc[0] = stick(m_inputs->analogJoy2Y);
    m_adc[1] = stick(m_inputs->analogJoyY);
    m_adc[2] = stick(m_inputs->analogJoy2X);
    m_adc[3] = stick(m_inputs->analogJoyX);
    return;
  }

  // INPUTS (active low): 0 shift down, 1 shift up, 6 view, 8 cabinet
  // (0 standard), 9 coin 2, 10 test, 11 service, 12 coin 1
  uint16_t flags = 0xFFFF & ~0x0100;
  if (sw(m_inputs->gearShiftDown)) flags &= ~0x0001;
  if (sw(m_inputs->gearShiftUp)) flags &= ~0x0002;
  if (sw(m_inputs->viewChange)) flags &= ~0x0040;
  if (sw(m_inputs->coin[1])) flags &= ~0x0200;
  if (m_testSwitch) flags &= ~0x0400;
  if (sw(m_inputs->service[0])) flags &= ~0x0800;
  if (sw(m_inputs->coin[0])) flags &= ~0x1000;
  m_inputFlags = flags;

  // the A/D inputs, 12 bits: MAME's ranges (m_driving)
  auto analog = [](const auto &in, unsigned dflt) { return in ? unsigned(in->value) : dflt; };
  const DrivingSetup &d = m_driving;
  m_steer = uint16_t(d.steerMin + analog(m_inputs->steering, 0x80) * (d.steerMax - d.steerMin) / 0xFF);
  m_gas = uint16_t(analog(m_inputs->accelerator, 0) * d.gasMax / 0xFF);
  m_brake = uint16_t(analog(m_inputs->brake, 0) * d.brakeMax / 0xFF);
}

// The steering wheel's motor, on Rave Racer, Ace Driver and Victory Lap: the
// sound MCU sends the I/O board as many bytes from shared RAM 40 on as 2A says
// (they set 3), each frame. The first of them, the 68020's 41, is the motor's;
// bit 3 of the outputs at 20 is its relay. Rave Racer uses them only when
// FEEDBACK STEERING is on in its test menu (CHECK); it is off by default. Ridge
// Racer and Ridge Racer 2 have no motor, and leave the byte at 0.
void CNamcoSystem22::DrivingMotor()
{
  if (!m_hasWheelMotor)
    return;
  const bool sent = m_syscontrol[0x18] != 0 && (m_sharedRAM[0x2A / 2] & 0xF) != 0;
  const bool relay = BIT(unsigned(m_sharedRAM[0x20 / 2]), 3);

  // The relay takes a moment to close: a frame here. Rave Racer turns it on a
  // frame before it writes its first byte, and the 0 there is full strength.
  m_wheelMotor.SetCommand(uint8_t(m_sharedRAM[0x40 / 2]), sent && relay && m_wheelRelay);
  m_wheelRelay = relay;
}

void CNamcoSystem22::DrivingIO()
{
  DrivingMotor();
  if (m_syscontrol[0x18] == 0)   // (the sound MCU held in reset)
    return;
  // the game's offsets (MAME's, m_driving)
  m_sharedRAM[0x30 / 2] = m_inputFlags;
  if (m_cyberCommando)
  {
    // (MAME's handle_cybrcomm_io: the four A/D inputs x 10h)
    for (int i = 0; i < 4; i++)
      m_sharedRAM[0x32 / 2 + i] = uint16_t(m_adc[i] * 0x10);
  }
  else
  {
    m_sharedRAM[0x32 / 2] = uint16_t(m_steer + m_driving.steerAdd);
    m_sharedRAM[0x34 / 2] = uint16_t(m_gas + m_driving.gasAdd);
    m_sharedRAM[0x36 / 2] = uint16_t(m_brake + m_driving.brakeAdd);
  }

  // the coins: counted on their falling edges
  const int coinState = (m_inputFlags & 0x1000) >> 12 | (m_inputFlags & 0x0200) >> 8;
  if (BIT(unsigned(~coinState), 0) && BIT(unsigned(m_oldCoinState), 0))
    m_credits1++;
  if (BIT(unsigned(~coinState), 1) && BIT(unsigned(m_oldCoinState), 1))
    m_credits2++;
  m_oldCoinState = coinState;
  m_sharedRAM[0x3A / 2] = uint16_t(m_credits1 << 8 | m_credits2);

  // Lamps and coin counters (MAME's handle_driving_io: bits 0-7 of its
  // outputs; the names of the bits are not known). Cyber Commando has none.
  if (!m_cyberCommando && m_outputs)
    m_outputs->SetValue(OutputRawLamps, uint8_t(m_sharedRAM[0x20 / 2]));
}


/******************************************************************************
 Sound: the C74 MCU (namcos22.cpp: mcu_s22_program) and the C352
******************************************************************************/

namespace
{
  constexpr double MCU_HZ = 49152000.0 / 3 / 2;   // the C74's cycles: 16.384 MHz, 2 clocks a cycle
  constexpr int MCU_CYCLES_PER_SAMPLE = 96;       // the C352: 24.576 MHz / 288 = 85.333 kHz
  constexpr double C352_HZ = MCU_HZ / MCU_CYCLES_PER_SAMPLE;
  constexpr double OUTPUT_RATE = 44100.0;
  constexpr int MAX_SAMPLES_PER_FRAME = 2048;

  // The frames are shown at RefreshRate (see OSD/RefreshRate.h), and each one is
  // a frame of emulated time, so each frame's audio is 44.1 kHz / RefreshRate
  // samples long, as the other boards
  double OutputRefreshHz(Util::Config::Node &config)
  {
    return RefreshRate::GetHz(config, FRAME_HZ);
  }
}

// The MCU's memory map (16-bit little-endian bus):
//  002000-002FFF  C352
//  004000-00BFFF  RAM shared with the 68020 (60004000)
//  200000-27FFFF  data ROM
// (its internal registers, RAM and ROM at 0-27F and C000-FFFF are the core's)
uint16_t CNamcoSystem22::CMCUBus::ReadWord(uint32_t addr)
{
  addr &= 0xFFFFFE;
  if (addr >= 0x2000 && addr < 0x3000)
  {
    b.UpdateSound();
    return b.m_c352.Read((addr - 0x2000) >> 1);
  }
  if (addr >= 0x4000 && addr < 0xC000)
    return b.m_sharedRAM[(addr - 0x4000) >> 1];
  if (addr >= 0x200000 && addr < 0x280000)
  {
    const uint8_t *p = &b.m_mcuDataROM[addr - 0x200000];
    return uint16_t(p[0] | (p[1] << 8));
  }
  if (b.m_super && addr >= 0xC000 && addr < 0x10000)   // (Super 22: the program, from the data ROM)
  {
    const uint8_t *p = &b.m_mcuDataROM[addr];
    return uint16_t(p[0] | (p[1] << 8));
  }
  return 0;
}

void CNamcoSystem22::CMCUBus::WriteWord(uint32_t addr, uint16_t data, uint16_t mask)
{
  addr &= 0xFFFFFE;
  if (addr >= 0x2000 && addr < 0x3000)
  {
    b.UpdateSound();
    b.m_c352.Write((addr - 0x2000) >> 1, data, mask);
  }
  else if (addr >= 0x4000 && addr < 0xC000)
  {
    uint16_t &w = b.m_sharedRAM[(addr - 0x4000) >> 1];
    w = uint16_t((w & ~mask) | (data & mask));
  }
  else if (b.m_super && addr >= 0x308000 && addr < 0x308004 && (mask & 0xFF))
    b.VolumeWrite((addr - 0x308000) >> 1, uint8_t(data));
  // (Super 22: 300000 and 301000, a watchdog or LEDs?, do nothing)
}

// The MB87078 volume controller (Super 22; MAME's mb87077_device): its
// channel n sets the gain of the C352's output 3 - n
void CNamcoSystem22::VolumeWrite(unsigned offset, uint8_t data)
{
  if (offset & 1)
  {
    m_volControl = data & 0x1F;
    return;
  }
  UpdateSound();    // (the samples so far at the old gains)
  const int ch = m_volControl & 3;
  m_volLatch[ch] = uint16_t((m_volControl << 4 & 0x1C0) | (data & 0x3F));
  VolumeRecalc();
}

void CNamcoSystem22::VolumeRecalc()
{
  for (int ch = 0; ch < 4; ch++)
  {
    const uint16_t latch = m_volLatch[ch];
    float gain;
    if (!(latch & 0x40))        // EN = 0: off
      gain = 0.0f;
    else if (latch & 0x100)     // C32: -32 dB
      gain = std::pow(10.0f, -32.0f / 20.0f);
    else if (latch & 0x80)      // C0: 0 dB
      gain = 1.0f;
    else                        // 0 to -31.5 dB in 0.5 dB steps
      gain = std::pow(10.0f, (-0.5f * float(~latch & 0x3F)) / 20.0f);
    m_outputGain[ch ^ 3] = gain;
  }
}

// The C352's next n samples, at the volume controller's gains
void CNamcoSystem22::GenerateSound(size_t n)
{
  const size_t old = m_snd[0].size();
  float *out[4];
  for (int c = 0; c < 4; c++)
  {
    m_snd[c].resize(old + n);
    out[c] = &m_snd[c][old];
  }
  m_c352.Generate(out, int(n));
  for (int c = 0; c < 4; c++)
    if (m_outputGain[c] != 1.0f)
      for (size_t i = 0; i < n; i++)
        out[c][i] *= m_outputGain[c];
}

// Super 22's MCU ports (MAME's mcu_port4/5/6): port 4 bit 3 picks the half of
// the inputs port 5 reads; bits 5 and 6 rising latch port 5's outputs (lamps,
// motors, the coin counter)
uint8_t CNamcoSystem22::MCUPortRead(int port)
{
  switch (port)
  {
  case 4:
    return m_mcuIOControl;
  case 5:
    return BIT(m_mcuIOControl, 3) ? uint8_t(m_superInputs) : uint8_t(m_superInputs >> 8);
  case 6:
    return 0;
  default:
    return 0xFF;
  }
}

void CNamcoSystem22::MCUPortWrite(int port, uint8_t data)
{
  if (port == 4 && m_alpine && (~m_mcuIOControl & data & 0x20))
  {
    // Alpine Racer's step-lock motor (MAME's alpine_mcu_port4_w): output
    // bits 1+2 free the steps, bit 2 alone locks them
    if ((m_mcuOutData & 6) == 6 && m_motorStatus == 2)
    {
      m_motorStatus = 0;
      m_motorNext = 1;
      m_motorFrames = 30;
    }
    else if (BIT(m_mcuOutData, 2) && (m_mcuOutData & 6) != 6 && m_motorStatus == 1)
    {
      m_motorStatus = 0;
      m_motorNext = 2;
      m_motorFrames = 30;
    }
  }
  // Dirt Dash's output 1 is the relay of the wheel's motor
  if (port == 4 && m_dirtDash && (~m_mcuIOControl & data & 0x20))
  {
    m_wheelRelay = BIT(m_mcuOutData, 1);
    if (!m_wheelRelay)
      m_wheelMotor.SetForce(0);
  }
  // MAME's mcu_port4_w: bit 5 latches outputs 0-7 (0 is the coin counter),
  // bit 6 outputs 8-15. RawLamps has outputs 0-7 only (it is 8 bits).
  if (port == 4 && m_outputs)
  {
    if (~m_mcuIOControl & data & 0x20)
    {
      m_outputs->SetValue(OutputRawLamps, m_mcuOutData);
      if (m_startLampBit >= 0 && m_startLampBit < 8)
        m_outputs->SetValue(OutputLampStart, BIT(m_mcuOutData, m_startLampBit));
    }
    if ((~m_mcuIOControl & data & 0x40) && m_startLampBit >= 8)
      m_outputs->SetValue(OutputLampStart, BIT(m_mcuOutData, m_startLampBit - 8));
  }
  if (port == 4)
    m_mcuIOControl = data;
  else if (port == 5)
    m_mcuOutData = data;
}

uint16_t CNamcoSystem22::MCUADCRead(int channel)
{
  return (channel >= 0 && channel < 4) ? m_adc[channel] : 0;
}

UINT8 CNamcoSystem22::CMCUBus::Read8(UINT32 addr)
{
  const uint16_t w = ReadWord(addr);
  return UINT8((addr & 1) ? (w >> 8) : w);
}

UINT16 CNamcoSystem22::CMCUBus::Read16(UINT32 addr)
{
  return ReadWord(addr);
}

void CNamcoSystem22::CMCUBus::Write8(UINT32 addr, UINT8 data)
{
  const unsigned shift = (addr & 1) * 8;
  WriteWord(addr, uint16_t(data << shift), uint16_t(0xFF << shift));
}

void CNamcoSystem22::CMCUBus::Write16(UINT32 addr, UINT16 data)
{
  WriteWord(addr, data, 0xFFFF);
}

// (held in reset, its time still goes on: the C352 keeps time by it)
void CNamcoSystem22::RunMCU()
{
  const int budget = TakeCycles(m_mcuFrac, MCU_HZ);
  if (budget <= 0)
    return;
  const int done = m_mcu.Run(budget);
  m_mcuFrac -= double(done - budget);   // (an overshoot is paid back)
}

void CNamcoSystem22::UpdateSound()
{
  const uint64_t target = MCUNow() / MCU_CYCLES_PER_SAMPLE;
  const uint64_t have = m_sndBase + m_snd[0].size();
  if (target <= have)
    return;
  GenerateSound(size_t(target - have));
}

// The output restarts at the current time (power on, reset and state load:
// the samples aren't saved)
void CNamcoSystem22::ResetAudio()
{
  m_outRate = OUTPUT_RATE * FRAME_HZ / OutputRefreshHz(m_config);
  const double now = double(MCUNow()) / MCU_HZ;   // seconds
  m_outCount = uint64_t(now * m_outRate);
  m_sampleRemainder = 0.0;
  for (auto &s : m_snd)
    s.clear();
  m_sndBase = uint64_t(double(m_outCount) * C352_HZ / m_outRate);
}

// The C352's front outputs, and its rear ones on a cabinet with rear speakers
// (Games.xml audio QuadFrontRear: Cyber Commando; MAME's routes, 1.0 to each
// speaker), resampled to the output rate (linear interpolation, as the other
// boards). Other cabinets wire outputs 2 and 3 to a speaker of their own, in the
// seat or the gas tank: played in the middle, on both sides
void CNamcoSystem22::MixAudio()
{
  if (m_outRate != OUTPUT_RATE * FRAME_HZ / OutputRefreshHz(m_config))
    ResetAudio();   // RefreshRate changed
  const double samples = m_outRate / FRAME_HZ + m_sampleRemainder;
  const int numSamples = std::min(int(samples), MAX_SAMPLES_PER_FRAME);
  m_sampleRemainder = samples - numSamples;

  UpdateSound();
  const bool rearSpeakers = m_game.audio == Game::QUAD_1_FLR_2_RLR;
  const double perOutput = C352_HZ / m_outRate;
  uint64_t last = m_sndBase;
  for (int k = 0; k < numSamples; k++)
  {
    const double pos = double(m_outCount + k) * perOutput;
    uint64_t i = uint64_t(pos);
    float frac = float(pos - double(i));
    if (i < m_sndBase)
    {
      i = m_sndBase;
      frac = 0.0f;
    }
    // (the rest of the frame's samples, if the output got ahead of the MCU)
    if (i + 2 > m_sndBase + m_snd[0].size())
      GenerateSound(size_t(i + 2 - (m_sndBase + m_snd[0].size())));
    const size_t j = size_t(i - m_sndBase);
    const auto at = [&](int c) { return m_snd[c][j] + (m_snd[c][j + 1] - m_snd[c][j]) * frac; };
    const float ownSpeakers = at(2) * m_output2Speaker + at(3) * m_output3Speaker;
    m_outL[k] = at(0) + ownSpeakers;
    m_outR[k] = at(1) + ownSpeakers;
    if (rearSpeakers)
    {
      m_outRL[k] = at(2);
      m_outRR[k] = at(3);
    }
    last = i;
  }
  const size_t drop = size_t(last - m_sndBase);
  for (auto &s : m_snd)
    s.erase(s.begin(), s.begin() + drop);
  m_sndBase = last;
  m_outCount += numSamples;

  const bool emulateSound = m_config["EmulateSound"].ValueAsDefault<bool>(true);
  const float volume = float(std::clamp(m_config["SoundVolume"].ValueAsDefault<int>(100), 0, 200)) / 100.0f;
  const float scale = emulateSound ? 32768.0f * volume : 0.0f;
  // Without rear speakers the rear pair repeats the front: the host's stereo
  // mix averages front and rear (silent rears would halve the level)
  for (int k = 0; k < numSamples; k++)
  {
    m_outL[k] *= scale;
    m_outR[k] *= scale;
    m_outRL[k] = rearSpeakers ? m_outRL[k] * scale : m_outL[k];
    m_outRR[k] = rearSpeakers ? m_outRR[k] * scale : m_outR[k];
  }
  // Debugging aid: the output as raw 16-bit stereo at 44.1 kHz, and the MCU's state each second
  if (const char *wav = getenv("SUPERMODEL_NAMCOSYSTEM22_AUDIO"))
  {
    static FILE *fp = fopen(wav, "wb");
    if (fp)
      for (int k = 0; k < numSamples; k++)
      {
        int16_t s[2] = { int16_t(std::clamp(m_outL[k], -32768.0f, 32767.0f)), int16_t(std::clamp(m_outR[k], -32768.0f, 32767.0f)) };
        fwrite(s, sizeof(s), 1, fp);
      }
    if (fp && (m_frameNumber % 60) == 0)
      DebugLog("S22 MCU reset=%d PC=%06X syscon18=%02X\n", m_mcu.IsInReset() ? 1 : 0, m_mcu.GetPC(), m_syscontrol[0x18]);
  }
  OutputAudio(unsigned(numSamples), m_outL.data(), m_outR.data(), m_outRL.data(), m_outRR.data(),
    m_config["FlipStereo"].ValueAsDefault<bool>(false));
}


/******************************************************************************
 Scheduling
******************************************************************************/

// Super 22's VICS: up to four blocks of its buffer copied to the sprite or
// attribute RAM at vblank (MAME's vics_copy_sprite_data). Registers at 40,
// 50, 60, 70: +0 bit 31-28 go (cleared when done), bit 24 the attribute RAM,
// bits 15-0 the size in bytes; +8 the source; +C the destination
void CNamcoSystem22::VicsCopySpriteData()
{
  auto reg = [this](unsigned offset) { return GetBE32(&m_vicsControl[offset]); };
  for (unsigned offset = 0x40; offset < 0x80; offset += 0x10)
  {
    const uint32_t control = reg(offset);
    if ((control & 0xF0000000) == 0)
      continue;
    int size = int(control & 0xFFFF) / 2;     // (words)
    const int src = int(reg(offset + 0x8) & 0xFFFF) / 2;
    const int dst = int(reg(offset + 0xC) & 0xFFFF) / 2;
    size = std::min(size, int(m_vicsData.size() / 2) - src);
    std::vector<uint8_t> &dest = (control & 0x1000000) ? m_attributeRAM : m_spriteRAM;
    const int destWords = int(dest.size() / 2);
    if (dst >= destWords)
      continue;
    size = std::min(size, destWords - dst);
    if (size > 0)
      memcpy(&dest[size_t(dst) * 2], &m_vicsData[size_t(src) * 2], size_t(size) * 2);
    PutBE32(&m_vicsControl[offset], control & ~0xF0000000u, 0xFFFFFFFF);
  }
}

int CNamcoSystem22::CurrentLine() const
{
  return m_line;
}

void CNamcoSystem22::RunSlice()
{
  int budget = TakeCycles(m_68kFrac, MAIN_HZ);
  M68KSetContext(&m_68K);
  while (budget > 0)
  {
    m_inRun = true;
    const int done = M68KRun(budget);
    m_inRun = false;
    M68KSetIRQ(m_irqLevel);   // (a level changed during the run: taken now)
    budget -= std::max(done, 1);
  }
  M68KGetContext(&m_68K);
  m_68kFrac += double(budget);  // (an overshoot is paid back)
}

// Prop Cycle's pedal and Armadillo Racing's trackball (MAME's pedal_update,
// pedal_interrupt, trackball_update and trackball_interrupt): the sensors'
// pulses, at rates set every 20 ms from the controls, clock the MCU's timers
// A2/A3 (event counters; the program counts them each frame). The rates are
// MAME's ("may need tweaking"); here the pulses fall on scanline boundaries.
void CNamcoSystem22::OpticalLine()
{
  constexpr double LINE_US = 814.0 / 25.6;   // (814 pixels at 25.6 MHz)
  m_opticalUpdate -= LINE_US;
  if (m_opticalUpdate <= 0.0)
  {
    m_opticalUpdate += 20000.0;
    OpticalUpdate();
  }
  for (OpticalTimer &t : m_optical)
  {
    if (t.period <= 0.0)
      continue;
    t.remaining -= LINE_US;
    while (t.remaining <= 0.0)
    {
      OpticalPulse(t.param);
      t.remaining += t.period;
    }
  }
}

void CNamcoSystem22::OpticalUpdate()
{
  // (MAME's adjust(min(period, remaining), param, period): a running timer
  // keeps its next pulse if that comes sooner)
  auto set = [](OpticalTimer &t, double period, int param)
  {
    t.remaining = (period > 0.0 && t.period > 0.0) ? std::min(period, t.remaining) : period;
    t.period = period;
    t.param = param;
  };
  if (m_propCycle)
  {
    // the faster the pedalling, the faster the pulses (timer A3; its up/down
    // pin set when pedalling backward)
    if (m_pedal != 0)
      set(m_optical[0], 750.0 + 100000.0 / std::abs(m_pedal), m_pedal < 0);
    else
      set(m_optical[0], 0.0, 0);
    return;
  }
  // the trackball's sensors are turned 45 degrees (MAME's "Natural"
  // orientation, its default, turns them back)
  const double scale = 1.0 / std::sqrt(2.0);
  const double x = (m_trackX - m_trackY) * scale;
  const double y = (m_trackY + m_trackX) * scale;
  // y clocks timer A3 (param bit 0 clear), x timer A2 (set); bit 1 is the
  // up/down pin
  const double speed[2] = { std::fabs(y), std::fabs(x) };
  const int params[2] = { y >= 0.0 ? 2 : 0, x <= 0.0 ? 3 : 1 };
  for (int a = 0; a < 2; a++)
  {
    if (speed[a] > 1.0 / 1250.0)
      set(m_optical[a], 1e6 / (20.0 + 1250.0 * speed[a]), params[a]);
    else
      set(m_optical[a], 0.0, a);
  }
}

void CNamcoSystem22::OpticalPulse(int param)
{
  CM37710::Line out = CM37710::TIMERA3OUT, in = CM37710::TIMERA3IN;
  bool up = param != 0;
  if (m_armadillo)
  {
    out = (param & 1) ? CM37710::TIMERA2OUT : CM37710::TIMERA3OUT;
    in = (param & 1) ? CM37710::TIMERA2IN : CM37710::TIMERA3IN;
    up = (param & 2) != 0;
  }
  m_mcu.SetInputLine(out, up ? CM37710::ASSERT : CM37710::CLEAR);
  m_mcu.SetInputLine(in, CM37710::HOLD);
}

void CNamcoSystem22::LineEvents()
{
  if (m_line == 0)
    m_screenFrame++;      // (MAME's frame number: counts up at the end of vblank)
  // the C139 (the SCI interrupt: syscon line 2 on both boards)
  m_link.Tick([this]()
  {
    if (!(m_irqEnabled & 4))
      return false;
    RaiseIRQ(2);
    return true;
  });
  if (m_line == VBLANK_LINE)
  {
    m_link.FrameSync();   // (the frames sent this frame, to and from the other machines)
    // the frame, drawn at the start of vblank as MAME's screen update
    // (MAME's render_frame_active: the display list is drawn until the
    // master starts a new frame of direct quads after the PDP ran)
    if (m_screenFrame > m_pdpFrame && m_renderRefresh)
      m_pdpRenderDone = false;
    m_renderRefresh = false;
    m_polygons.SetWideExtension((m_render && !m_softwareRender) ? int(std::ceil(m_render->WideExtension())) : 0);
    if (m_super)
    {
      NamcoSystem22::CVideo::Spot spot;
      spot.ram = m_spotRAM.data();
      spot.enabled = BIT(unsigned(m_spotRAMEnable), 0) && (m_chipselect & 0xC000);
      auto addScene = [this](int layers)
      {
        if (BIT(unsigned(layers), 1))
          m_polygons.AddSprites();
        if (BIT(unsigned(layers), 0) && m_pdpRenderDone && m_slaveOn)
          m_polygons.SimulateSlave();
      };
      if (m_softwareRender)
      {
        m_videoChip.DrawFrameSuper(m_image, m_screenFrame, spot, [this, &addScene](uint32_t *image, uint8_t *pri, int layers, const uint8_t *spotLight)
        {
          addScene(layers);
          m_polygons.Render(image, pri, spotLight);
        });
      }
      else
      {
        addScene(m_videoChip.SuperLayers());
        m_polygons.BuildGPU(m_gpuFrame);
        m_videoChip.BuildGPUFrameSuper(m_gpuFrame, m_screenFrame, spot);
      }
      VicsCopySpriteData();   // (MAME's screen_vblank: after the frame is drawn)
    }
    else if (m_softwareRender)
    {
      m_videoChip.DrawFrame(m_image, m_screenFrame, [this](uint32_t *image, uint8_t *pri)
      {
        if (m_pdpRenderDone && m_slaveOn)
          m_polygons.SimulateSlave();
        m_polygons.Render(image, pri);
      });
    }
    else
    {
      if (m_pdpRenderDone && m_slaveOn)
        m_polygons.SimulateSlave();
      m_polygons.BuildGPU(m_gpuFrame);
      m_videoChip.BuildGPUFrame(m_gpuFrame, m_screenFrame);
    }
    m_frameValid = true;
    // the vblank interrupt (MAME's namcos22_interrupt: the I/O board first;
    // Super 22's MCU reads the controls itself)
    if (!m_super)
      DrivingIO();
    RaiseIRQ(VBlankLine());
    if (m_dspIRQEnabled && m_masterOn)
      m_master.SetInputLine(CTMS32025::INT0, CTMS32025::HOLD);
  }
  if (m_line == m_posIRQLine)
    RaiseIRQ(PositionLine());
  if (m_super)
  {
    // the MCU's interrupts (MAME's mcu_irq: "TODO: real sources of these")
    if (m_line == VBLANK_LINE)
      m_mcu.SetInputLine(CM37710::IRQ0, CM37710::HOLD);
    else if (m_line == 240)
      m_mcu.SetInputLine(CM37710::IRQ2, CM37710::HOLD);
    if (m_propCycle || m_armadillo)
      OpticalLine();
  }
}

double CNamcoSystem22::GetNativeRefreshRateHz(void) const
{
  return FRAME_HZ;
}

void CNamcoSystem22::RunFrame(void)
{
  if (m_motorFrames > 0 && --m_motorFrames == 0)
    m_motorStatus = m_motorNext;
  UpdateInputs();
  M68KSetContext(&m_68K);
  M68KAttachBus(this);
  M68KGetContext(&m_68K);

  // From the start of vblank round to the end of line 479, as System 32: the
  // start of vblank (the frame drawn, the interrupt) ends the frame
  for (int i = 0; i < TOTAL_LINES; i++)
  {
    m_line = (VBLANK_LINE + i) % TOTAL_LINES;
    if (i > 0)
      LineEvents();
    for (int s = 0; s < SLICES_PER_LINE; s++)
    {
      RunSlice();
      RunDSPs();
      RunMCU();
    }
  }
  m_line = VBLANK_LINE;
  LineEvents();
  m_frameNumber++;
  MixAudio();

  if (const char *log = getenv("SUPERMODEL_NAMCOSYSTEM22_LOG"))
  {
    if ((m_frameNumber % 60) == 0 || (log[0] == '2' && m_frameNumber < 200))   // (2: every frame at first)
    {
      M68KSetContext(&m_68K);
      DebugLog("Namco System 22 frame %llu: 68020 PC=%08X IRQ state=%02X enabled=%02X level=%d\n", (unsigned long long) m_frameNumber,
               M68KGetPC(), m_irqState, m_irqEnabled, m_irqLevel);
    }
  }

  // Debugging aid: "n:prefix" writes every n-th frame to prefix_<frame>.bmp
  if (const char *every = getenv("SUPERMODEL_NAMCOSYSTEM22_DUMP_EVERY"))
  {
    unsigned n = 0;
    char prefix[1000] = { 0 };
    if (m_frameValid && sscanf(every, "%u:%999s", &n, prefix) == 2 && n && (m_frameNumber % n) == 0)
    {
      // software: the emulated frame itself (640x480, 24-bit BMP); the GPU:
      // the viewport as drawn
      char file[1024];
      snprintf(file, sizeof(file), "%s_%05u.bmp", prefix, (unsigned) m_frameNumber);
      if (!m_softwareRender)
      {
        if (m_render)
          m_render->RequestDump(file);
      }
      else if (FILE *fp = fopen(file, "wb"))
      {
        const int w = NamcoSystem22::SCREEN_WIDTH, h = NamcoSystem22::SCREEN_HEIGHT;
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
  }

  RenderFrame();
}

void CNamcoSystem22::RenderFrame(void)
{
  if (BeginFrameVideo() && m_render && m_frameValid)
  {
    CNamcoSystem22Render::VideoFrame frame;
    frame.valid = true;
    if (m_softwareRender)
      frame.softwareImage = m_image;
    else
      frame.gpu = &m_gpuFrame;
    m_render->DrawFrame(frame);
    if (m_superAA)
      m_superAA->Draw();
  }
  EndFrameVideo();
}

void CNamcoSystem22::Reset(void)
{
  memset(m_syscontrol, 0, sizeof(m_syscontrol));
  m_wheelMotor.Stop();
  m_wheelRelay = false;
  m_link.Reset();
  m_irqState = m_irqEnabled = 0;
  std::fill(std::begin(m_levelAsserted), std::end(m_levelAsserted), false);
  m_irqLevel = 0;
  m_posIRQLine = -1;
  m_68kFrac = 0.0;
  m_videoChip.Reset();

  // the DSPs held in reset (MAME's machine_reset)
  m_masterOn = m_slaveOn = false;
  m_dspIRQEnabled = false;
  m_dspMasterBioz = 0;
  m_pdpWaiting = false;
  m_pdpTable = 0;
  m_uploadState = UPLOAD_READY;
  m_masterFrac = m_slaveFrac = 0.0;
  m_serialClock = int64_t(DSP_HZ / SERIAL_HZ);

  // the sound MCU held in reset (MAME's machine_reset)
  m_mcu.Reset();
  m_mcu.SetResetLine(true);
  m_mcuFrac = 0.0;
  m_c352.Reset();
  m_volControl = 0;
  std::fill(std::begin(m_volLatch), std::end(m_volLatch), uint16_t(0x7F));   // (all at 0 dB)
  VolumeRecalc();
  ResetAudio();
  m_mcuIOControl = m_mcuOutData = 0;
  m_motorStatus = m_motorNext = 2;
  m_motorFrames = 0;
  m_optical[0] = m_optical[1] = OpticalTimer();
  m_opticalUpdate = 20000.0;
  m_romBank = 0;
  m_chipselect = 0;
  m_spotRAMEnable = m_spotRAMAddress = 0;

  M68KSetContext(&m_68K);
  M68KSetIRQ(0);
  M68KReset();
  M68KGetContext(&m_68K);
  DebugLog("Namco System 22 reset\n");
}


/******************************************************************************
 Save states, NVRAM
******************************************************************************/

void CNamcoSystem22::SaveState(CBlockFile *SaveState)
{
  SaveState->NewBlock("Namco System 22", __FILE__);
  SaveState->Write(m_mainRAM.data(), uint32_t(m_mainRAM.size()));
  SaveState->Write(m_link.RAM(), 0x4000);
  SaveState->Write(m_sharedRAM.data(), uint32_t(m_sharedRAM.size() * 2));
  SaveState->Write(m_polygonRAM.data(), uint32_t(m_polygonRAM.size() * 4));
  SaveState->Write(m_czRAM.data(), uint32_t(m_czRAM.size()));
  SaveState->Write(m_mixerRAM.data(), uint32_t(m_mixerRAM.size()));
  SaveState->Write(m_paletteRAM.data(), uint32_t(m_paletteRAM.size()));
  SaveState->Write(m_cgRAM.data(), uint32_t(m_cgRAM.size()));
  SaveState->Write(m_eeprom.data(), uint32_t(m_eeprom.size()));
  SaveState->Write(m_tilemapAttr);
  SaveState->Write(m_syscontrol);
  SaveState->Write(m_irqState);
  SaveState->Write(m_irqEnabled);
  SaveState->Write(m_levelAsserted);
  SaveState->Write(m_irqLevel);
  SaveState->Write(m_posIRQLine);
  SaveState->Write(m_random);
  SaveState->Write(m_keycusRNG);
  SaveState->Write(m_oldCoinState);
  SaveState->Write(m_credits1);
  SaveState->Write(m_credits2);
  SaveState->Write(m_68kFrac);
  SaveState->Write(m_frameNumber);
  SaveState->Write(m_screenFrame);
  M68KSetContext(&m_68K);
  M68KSaveState(SaveState, "Namco System 22 68020");
  m_videoChip.SaveState(SaveState);
  SaveState->NewBlock("Namco System 22 DSPs", __FILE__);
  SaveState->Write(m_masterDataRAM.data(), uint32_t(m_masterDataRAM.size() * 2));
  SaveState->Write(m_masterExtRAM.data(), uint32_t(m_masterExtRAM.size() * 2));
  SaveState->Write(m_slaveExtRAM.data(), uint32_t(m_slaveExtRAM.size() * 2));
  SaveState->Write(m_pointRAM.data(), uint32_t(m_pointRAM.size() * 4));
  SaveState->Write(m_masterOn);
  SaveState->Write(m_slaveOn);
  SaveState->Write(m_dspIRQEnabled);
  SaveState->Write(m_dspMasterBioz);
  SaveState->Write(m_pointAddress);
  SaveState->Write(m_pointData);
  SaveState->Write(m_dspRAMBank);
  SaveState->Write(m_dspRAM16Latch);
  SaveState->Write(m_uploadState);
  SaveState->Write(m_uploadDest);
  SaveState->Write(m_pdpBase);
  SaveState->Write(m_pdpFrame);
  SaveState->Write(m_pdpRenderDone);
  SaveState->Write(m_pdpWaiting);
  SaveState->Write(m_pdpWaitAt);
  SaveState->Write(m_pdpTable);
  SaveState->Write(m_renderRefresh);
  SaveState->Write(m_serialSlaveToMasterNext);
  SaveState->Write(m_serialSlaveToMasterCurrent);
  SaveState->Write(m_renderBufSize);
  SaveState->Write(m_renderBuf);
  SaveState->Write(m_masterFrac);
  SaveState->Write(m_slaveFrac);
  SaveState->Write(m_serialClock);
  if (m_dspsPresent)
  {
    m_master.SaveState(SaveState, "Namco System 22 master DSP");
    m_slave.SaveState(SaveState, "Namco System 22 slave DSP");
  }
  SaveState->NewBlock("Namco System 22 sound", __FILE__);
  SaveState->Write(m_mcuFrac);
  m_mcu.SaveState(SaveState, "Namco System 22 C74");
  m_c352.SaveState(SaveState, "Namco System 22 C352");
  SaveState->NewBlock("Namco System 22 volume", __FILE__);
  SaveState->Write(&m_volControl, sizeof(m_volControl));
  SaveState->Write(m_volLatch, sizeof(m_volLatch));
  SaveState->NewBlock("Namco System 22 switches", __FILE__);
  SaveState->Write(m_testSwitch);
  m_link.SaveState(SaveState);
  if (m_super)
  {
    SaveState->NewBlock("Namco System Super 22", __FILE__);
    SaveState->Write(m_workRAM.data(), uint32_t(m_workRAM.size()));
    SaveState->Write(m_spriteRAM.data(), uint32_t(m_spriteRAM.size()));
    SaveState->Write(m_attributeRAM.data(), uint32_t(m_attributeRAM.size()));
    SaveState->Write(m_vicsData.data(), uint32_t(m_vicsData.size()));
    SaveState->Write(m_vicsControl.data(), uint32_t(m_vicsControl.size()));
    SaveState->Write(m_spotRAM.data(), uint32_t(m_spotRAM.size() * 2));
    for (const auto &bank : m_czBank)
      SaveState->Write(bank.data(), uint32_t(bank.size() * 2));
    SaveState->Write(m_czAttr, sizeof(m_czAttr));
    SaveState->Write(&m_spotRAMEnable, sizeof(m_spotRAMEnable));
    SaveState->Write(&m_spotRAMAddress, sizeof(m_spotRAMAddress));
    SaveState->Write(&m_chipselect, sizeof(m_chipselect));
    SaveState->Write(&m_mcuIOControl, sizeof(m_mcuIOControl));
    SaveState->Write(&m_mcuOutData, sizeof(m_mcuOutData));
    SaveState->Write(&m_motorStatus, sizeof(m_motorStatus));
    SaveState->Write(&m_motorNext, sizeof(m_motorNext));
    SaveState->Write(&m_motorFrames, sizeof(m_motorFrames));
    SaveState->Write(&m_romBank, sizeof(m_romBank));
    SaveState->Write(m_czWritten, sizeof(m_czWritten));
    SaveState->Write(m_polygons.RecalcCZData(), NamcoSystem22::CPolygons::RECALC_CZ_SIZE);
  }
  if (m_propCycle || m_armadillo)
  {
    // (its own block, so the other games' states are unchanged)
    SaveState->NewBlock("Namco System Super 22 Optical", __FILE__);
    SaveState->Write(m_optical, sizeof(m_optical));
    SaveState->Write(&m_opticalUpdate, sizeof(m_opticalUpdate));
  }
}

void CNamcoSystem22::LoadState(CBlockFile *SaveState)
{
  if (SaveState->FindBlock("Namco System 22") != Result::OKAY)
  {
    ErrorLog("Unable to load Namco System 22 state. Save state file is corrupt.");
    return;
  }
  SaveState->Read(m_mainRAM.data(), uint32_t(m_mainRAM.size()));
  SaveState->Read(m_link.RAM(), 0x4000);
  SaveState->Read(m_sharedRAM.data(), uint32_t(m_sharedRAM.size() * 2));
  SaveState->Read(m_polygonRAM.data(), uint32_t(m_polygonRAM.size() * 4));
  SaveState->Read(m_czRAM.data(), uint32_t(m_czRAM.size()));
  SaveState->Read(m_mixerRAM.data(), uint32_t(m_mixerRAM.size()));
  SaveState->Read(m_paletteRAM.data(), uint32_t(m_paletteRAM.size()));
  SaveState->Read(m_cgRAM.data(), uint32_t(m_cgRAM.size()));
  SaveState->Read(m_eeprom.data(), uint32_t(m_eeprom.size()));
  SaveState->Read(m_tilemapAttr);
  SaveState->Read(m_syscontrol);
  SaveState->Read(m_irqState);
  SaveState->Read(m_irqEnabled);
  SaveState->Read(m_levelAsserted);
  SaveState->Read(m_irqLevel);
  SaveState->Read(m_posIRQLine);
  SaveState->Read(m_random);
  SaveState->Read(m_keycusRNG);
  SaveState->Read(m_oldCoinState);
  SaveState->Read(m_credits1);
  SaveState->Read(m_credits2);
  SaveState->Read(m_68kFrac);
  SaveState->Read(m_frameNumber);
  SaveState->Read(m_screenFrame);
  M68KSetContext(&m_68K);
  M68KLoadState(SaveState, "Namco System 22 68020");
  M68KGetContext(&m_68K);
  m_videoChip.LoadState(SaveState);
  if (SaveState->FindBlock("Namco System 22 DSPs") != Result::OKAY)
  {
    ErrorLog("Unable to load Namco System 22 DSP state. Save state file is corrupt.");
    return;
  }
  SaveState->Read(m_masterDataRAM.data(), uint32_t(m_masterDataRAM.size() * 2));
  SaveState->Read(m_masterExtRAM.data(), uint32_t(m_masterExtRAM.size() * 2));
  SaveState->Read(m_slaveExtRAM.data(), uint32_t(m_slaveExtRAM.size() * 2));
  SaveState->Read(m_pointRAM.data(), uint32_t(m_pointRAM.size() * 4));
  SaveState->Read(m_masterOn);
  SaveState->Read(m_slaveOn);
  SaveState->Read(m_dspIRQEnabled);
  SaveState->Read(m_dspMasterBioz);
  SaveState->Read(m_pointAddress);
  SaveState->Read(m_pointData);
  SaveState->Read(m_dspRAMBank);
  SaveState->Read(m_dspRAM16Latch);
  SaveState->Read(m_uploadState);
  SaveState->Read(m_uploadDest);
  SaveState->Read(m_pdpBase);
  SaveState->Read(m_pdpFrame);
  SaveState->Read(m_pdpRenderDone);
  SaveState->Read(m_pdpWaiting);
  SaveState->Read(m_pdpWaitAt);
  SaveState->Read(m_pdpTable);
  SaveState->Read(m_renderRefresh);
  SaveState->Read(m_serialSlaveToMasterNext);
  SaveState->Read(m_serialSlaveToMasterCurrent);
  SaveState->Read(m_renderBufSize);
  SaveState->Read(m_renderBuf);
  SaveState->Read(m_masterFrac);
  SaveState->Read(m_slaveFrac);
  SaveState->Read(m_serialClock);
  if (m_dspsPresent)
  {
    m_master.LoadState(SaveState, "Namco System 22 master DSP");
    m_slave.LoadState(SaveState, "Namco System 22 slave DSP");
  }
  if (SaveState->FindBlock("Namco System 22 sound") == Result::OKAY)
  {
    SaveState->Read(m_mcuFrac);
    m_mcu.LoadState(SaveState, "Namco System 22 C74");
    m_c352.LoadState(SaveState, "Namco System 22 C352");
  }
  else
  {
    // (an older state, without the sound: the MCU starts over, if it was running)
    m_mcu.SetResetLine(true);
    m_mcu.SetResetLine(m_syscontrol[0x18] == 0 || m_c74ROM.empty());
    m_c352.Reset();
  }
  if (SaveState->FindBlock("Namco System 22 volume") == Result::OKAY)
  {
    SaveState->Read(&m_volControl, sizeof(m_volControl));
    SaveState->Read(m_volLatch, sizeof(m_volLatch));
  }
  else
  {
    m_volControl = 0;
    std::fill(std::begin(m_volLatch), std::end(m_volLatch), uint16_t(0x7F));
  }
  VolumeRecalc();
  ResetAudio();
  // the test switch is a slide switch: a state saved in the test menu stays in it
  m_testSwitch = false;
  if (SaveState->FindBlock("Namco System 22 switches") == Result::OKAY)
    SaveState->Read(m_testSwitch);
  m_link.LoadState(SaveState);
  if (m_super && SaveState->FindBlock("Namco System Super 22") == Result::OKAY)
  {
    SaveState->Read(m_workRAM.data(), uint32_t(m_workRAM.size()));
    SaveState->Read(m_spriteRAM.data(), uint32_t(m_spriteRAM.size()));
    SaveState->Read(m_attributeRAM.data(), uint32_t(m_attributeRAM.size()));
    SaveState->Read(m_vicsData.data(), uint32_t(m_vicsData.size()));
    SaveState->Read(m_vicsControl.data(), uint32_t(m_vicsControl.size()));
    SaveState->Read(m_spotRAM.data(), uint32_t(m_spotRAM.size() * 2));
    for (auto &bank : m_czBank)
      SaveState->Read(bank.data(), uint32_t(bank.size() * 2));
    SaveState->Read(m_czAttr, sizeof(m_czAttr));
    SaveState->Read(&m_spotRAMEnable, sizeof(m_spotRAMEnable));
    SaveState->Read(&m_spotRAMAddress, sizeof(m_spotRAMAddress));
    SaveState->Read(&m_chipselect, sizeof(m_chipselect));
    SaveState->Read(&m_mcuIOControl, sizeof(m_mcuIOControl));
    SaveState->Read(&m_mcuOutData, sizeof(m_mcuOutData));
    SaveState->Read(&m_motorStatus, sizeof(m_motorStatus));
    SaveState->Read(&m_motorNext, sizeof(m_motorNext));
    SaveState->Read(&m_motorFrames, sizeof(m_motorFrames));
    SaveState->Read(&m_romBank, sizeof(m_romBank));
    SaveState->Read(m_czWritten, sizeof(m_czWritten));
    SaveState->Read(m_polygons.RecalcCZData(), NamcoSystem22::CPolygons::RECALC_CZ_SIZE);
  }
  if ((m_propCycle || m_armadillo) && SaveState->FindBlock("Namco System Super 22 Optical") == Result::OKAY)
  {
    SaveState->Read(m_optical, sizeof(m_optical));
    SaveState->Read(&m_opticalUpdate, sizeof(m_opticalUpdate));
  }
}

void CNamcoSystem22::SaveNVRAM(CBlockFile *NVRAM)
{
  NVRAM->NewBlock("Namco System 22 EEPROM", __FILE__);
  NVRAM->Write(m_eeprom.data(), uint32_t(m_eeprom.size()));
}

void CNamcoSystem22::LoadNVRAM(CBlockFile *NVRAM)
{
  if (NVRAM->FindBlock("Namco System 22 EEPROM") != Result::OKAY)
    return;
  NVRAM->Read(m_eeprom.data(), uint32_t(m_eeprom.size()));
}

void CNamcoSystem22::ClearNVRAM(void)
{
  // (MAME's: the game's defaults if it has them, else an erased EEPROM)
  if (m_eepromDefault.size() == m_eeprom.size())
    m_eeprom = m_eepromDefault;
  else
    std::fill(m_eeprom.begin(), m_eeprom.end(), uint8_t(0xFF));
}


/******************************************************************************
 Initialization
******************************************************************************/

void CNamcoSystem22::AttachRenderers(IRender2D *Render2DPtr, IRender3D *Render3DPtr, SuperAA *superAA)
{
  (void) Render3DPtr;
  m_render = dynamic_cast<CNamcoSystem22Render *>(Render2DPtr);
  m_superAA = superAA;
  if (!m_render)
    ErrorLog("Namco System 22: no renderer for it. Nothing will be drawn.");
  else
    m_render->SetWideScreen(m_config["WideScreen"].ValueAsDefault<bool>(false));
}

bool CNamcoSystem22::LoadROMs(const ROMSet &rom_set)
{
  auto load = [&](const char *region, std::vector<uint8_t> &dest, size_t size, bool required) -> bool
  {
    dest.assign(size, 0);
    ROM rom = rom_set.GetROM(region);
    if (!rom.size)
    {
      if (required)
        ErrorLog("Namco System 22: ROM region '%s' is missing.", region);
      return !required;
    }
    rom.CopyTo(dest.data(), std::min(rom.size, size));
    return true;
  };
  if (!load("maincpu", m_programROM, m_super ? std::max<size_t>(0x400000, rom_set.GetROM("maincpu").size) : 0x200000, true)
      || !load("mcu", m_mcuDataROM, 0x80000, true)
      || !load("textile", m_textileROM, 0x1000000, true)
      || !load("textilemap", m_textilemapROM, 0x280000, true)
      || !load("c352", m_c352ROM, 0x1000000, true))
    return false;
  // (Time Crisis: the first sample ROM is byte-swapped, in a region of its own)
  if (ROM swapped = rom_set.GetROM("c352_swapped"); swapped.size)
    swapped.CopyTo(m_c352ROM.data(), std::min<size_t>(swapped.size, m_c352ROM.size()));
  if (m_super)
  {
    // the sprites (unfilled: FF), and the EEPROM's defaults (if any)
    if (!load("sprite", m_spriteROM, 0x1000000, true))
      return false;
    if (rom_set.GetROM("sprite").size < 0x1000000)
      std::fill(m_spriteROM.begin() + std::ptrdiff_t(rom_set.GetROM("sprite").size), m_spriteROM.end(), uint8_t(0xFF));
    m_gammaPROMs.assign(0x300, 0);    // (Super 22 has none)
  }
  else if (!load("gamma_proms", m_gammaPROMs, 0x300, true))
    return false;
  if (rom_set.GetROM("eeprom").size)   // (the EEPROM's defaults, if any: Rave Racer and some Super 22 games)
    load("eeprom", m_eepromDefault, 0x2000, false);

  // the point ROM: 24-bit big-endian words in 32, sign-extended (MAME's init_tables)
  std::vector<uint8_t> point;
  // (8 MB on both boards, as MAME's region: Rave Racer fills it; past a
  // smaller set's ROMs it reads 0)
  if (!load("pointrom", point, 0x800000, true))
    return false;
  m_pointROM.resize(point.size() / 4);
  for (size_t i = 0; i < m_pointROM.size(); i++)
    m_pointROM[i] = Signed24(GetBE32(&point[i * 4]));

  // the BIOS: the C71's (both DSPs) and the C74's internal ROMs
  std::vector<uint8_t> c71;
  if (load("c71", c71, 0x2000, false) && rom_set.GetROM("c71").size)
  {
    m_c71ROM.resize(0x1000);
    for (size_t i = 0; i < m_c71ROM.size(); i++)
      m_c71ROM[i] = uint16_t(c71[i * 2] << 8 | c71[i * 2 + 1]);   // (big-endian words)
  }
  if (load("c74", m_c74ROM, 0x4000, false) && !rom_set.GetROM("c74").size)
    m_c74ROM.clear();
  if (m_c71ROM.empty())
    ErrorLog("Namco System 22: the C71 BIOS (c71.bin, the DSPs' program) is missing. There will be no 3D.");
  if (m_c74ROM.empty() && !m_super)   // (Super 22's MCU has no internal ROM)
    ErrorLog("Namco System 22: the C74 BIOS (c74.bin, the sound MCU's program) is missing. There will be no sound.");
  return true;
}

Result CNamcoSystem22::Init(const Game &game, const ROMSet &rom_set)
{
  m_game = game;
  m_super = game.stepping == Game::Stepping::NAMCOSYSTEM22_SUPER;
  s_board = this;
  m_softwareRender = m_config["SoftwareRendering"].ValueAsDefault<bool>(false);
  if (!LoadROMs(rom_set))
    return Result::FAIL;

  m_mainRAM.assign(0x20000, 0);
  memset(m_link.RAM(), 0, 0x4000);
  m_sharedRAM.assign(0x4000, 0);
  m_polygonRAM.assign(0x8000, 0xCCCCCCCC);  // (MAME's init_tables)
  m_czRAM.assign(0x8000, 0);
  m_mixerRAM.assign(0x8000, 0);
  m_paletteRAM.assign(0x18000, 0);
  m_cgRAM.assign(0x20000, 0);
  m_eeprom.assign(0x2000, 0xFF);
  ClearNVRAM();   // (the game's default EEPROM if it has one; a saved NVRAM file replaces it)
  m_masterDataRAM.assign(0x3000, 0);
  m_masterExtRAM.assign(0x4000, 0);
  m_slaveExtRAM.assign(0x2000, 0);
  m_pointRAM.assign(0x20000, 0);
  if (m_super)
  {
    m_workRAM.assign(0x40000, 0);
    m_spriteRAM.assign(0x8000, 0);
    m_attributeRAM.assign(0xA00, 0);
    m_vicsData.assign(0x10000, 0);
    m_vicsControl.assign(0x80, 0);
    m_spotRAM.assign(0x800, 0);
    for (auto &bank : m_czBank)
      bank.assign(0x100, 0);
  }

  // the DSPs, if their ROM was found
  m_dspsPresent = !m_c71ROM.empty();
  if (m_dspsPresent)
  {
    m_master.Init(&m_masterBus, m_c71ROM.data());
    m_slave.Init(&m_slaveBus, m_c71ROM.data());
  }

  NamcoSystem22::CVideo::Memory memory;
  memory.cgram = m_cgRAM.data();
  memory.paletteRAM = m_paletteRAM.data();
  memory.mixer = m_mixerRAM.data();
  memory.tilemapAttr = m_tilemapAttr;
  memory.gammaPROMs = m_gammaPROMs.data();
  m_videoChip.Attach(memory);

  NamcoSystem22::CPolygons::Memory polyMemory;
  polyMemory.polygonRAM = m_polygonRAM.data();
  polyMemory.textile = m_textileROM.data();
  polyMemory.textilemap = m_textilemapROM.data();
  polyMemory.mixer = m_mixerRAM.data();
  polyMemory.czRAM = m_czRAM.data();
  polyMemory.paletteRAM = m_paletteRAM.data();
  polyMemory.pointRead = [this](uint32_t addr) { return PointRead(addr); };
  if (m_super)
  {
    polyMemory.super = true;
    polyMemory.czAttr = m_czAttr;
    for (int bank = 0; bank < 4; bank++)
      polyMemory.czBank[bank] = m_czBank[bank].data();
    polyMemory.czWritten = m_czWritten;
    polyMemory.spriteROM = m_spriteROM.data();
    polyMemory.spriteRAM = m_spriteRAM.data();
    polyMemory.attributeRAM = m_attributeRAM.data();
  }
  {
    // (MAME's init_tables: these games' texture tilemaps are remapped)
    const std::string &name = game.parent.empty() ? game.name : game.parent;
    polyMemory.remapTiles = name == "ridgerac" || name == "ridgera2" || name == "acedrive" || name == "cybrcomm";
    if (name == "ridgera2")
    {
      m_keycusOffset = 0;
      m_keycusID = 0x0172;
    }
    else if (name == "dirtdash")
    {
      m_keycusOffset = 0;
      m_keycusID = 0x01A2;
    }
    else if (name == "acedrive")
    {
      m_keycusOffset = 3;
      m_keycusID = 0x0173;
      // steering 200-E00 (centre 800), gas 0-480, brake 0-240
      m_driving = { 0x200, 0xE00, 0x480, 0x240, 2048, 992, 3008 };
    }
    else if (name == "victlap")
    {
      // Ace Driver's controls (MAME: its input ports and offsets), keycus 0188
      // at 2, no tile remap
      m_keycusOffset = 2;
      m_keycusID = 0x0188;
      m_driving = { 0x200, 0xE00, 0x480, 0x240, 2048, 992, 3008 };
    }
    else if (name == "raverace")
    {
      // no keycus; Ridge Racer's ranges with its own offsets (cabinet bits
      // 2000/0100: 2000 = standard, as the default flags)
      m_driving = { 0x280, 0xD80, 0x610, 0x610, 32, 992, 3008 };
    }
    m_dirtDash = name == "dirtdash";
    m_hasWheelMotor = name == "raverace" || name == "acedrive" || name == "victlap";
    m_airCombat = name == "airco22b";
    m_timeCrisis = name == "timecris";
    m_tokyoWars = name == "tokyowar";
    m_cyberCycles = name == "cybrcycc";
    if (m_cyberCycles)
    {
      m_keycusOffset = 0xF;
      m_keycusID = 0x0387;
    }
    m_propCycle = name == "propcycl";     // (no keycus: random numbers)
    m_armadillo = name == "adillor";
    m_cyberCommando = name == "cybrcomm";
    if (m_cyberCommando)
    {
      m_keycusOffset = 1;
      m_keycusID = 0x0185;
    }
    if (m_tokyoWars)
    {
      m_keycusOffset = 4;
      m_keycusID = 0x01A8;
    }
    // the skiing games (MAME's alpine_state): Alpine Racer's keycus 0187,
    // Alpine Surfer's 01A9 (with its program ROM banked), Alpine Racer 2's
    // none (random numbers)
    m_alpineSurfer = name == "alpines";
    m_alpineRacer2 = name == "alpinr2b";
    polyMemory.alpineRacer2 = m_alpineRacer2;
    m_alpine = name == "alpinerd" || m_alpineSurfer || m_alpineRacer2;

    // the speakers on the C352's outputs 2 and 3 (MAME's routes and levels). Air
    // Combat 22's subwoofer on output 2 isn't played: it gets the front outputs'
    // sound again, and the cabinet lets only the bass through
    if (m_tokyoWars)
    {
      m_output2Speaker = 0.5f;    // a bass shaker
      m_output3Speaker = 1.0f;    // the headrest: the crew's voices
    }
    else if (m_cyberCycles || name == "aquajet")
      m_output2Speaker = 1.0f;    // in the gas tank
    else if (m_dirtDash)
      m_output3Speaker = 0.5f;    // the road's noise

    // Ridge Racer's three monitor version: a board for each screen, linked by
    // their C139s, with the switches SW2:1 and 2 for which one it is (0 = on).
    // The centre one, unless an environment variable asks for a side.
    // The centre's board sends the race and the sides' take it, as Driver's Eyes
    // (the cable is said to be split like that in Ridge Racer Full Scale; this
    // cabinet's isn't known. The game only turns the sides' view 60 degrees: it
    // allows for no difference in time between them)
    m_dipSwitches = ALL_SWITCHES_OFF;
    m_threeMonitors = game.name == "ridgerac3m";
    if (m_threeMonitors)
    {
      const char *setting = getenv("SUPERMODEL_NAMCOSYSTEM22_SCREEN");
      const std::string screen = setting ? setting : "";
      if (screen == "left")
        m_dipSwitches &= ~SWITCH_2_1;
      else if (screen != "right")
        m_dipSwitches &= ~SWITCH_2_2;

      const bool centre = !(m_dipSwitches & SWITCH_2_2);
      m_link.SetRole(centre ? NamcoSystem22::CLink::Role::Sender : NamcoSystem22::CLink::Role::Relay);
      InfoLog("Ridge Racer: the %s screen's board%s.", centre ? "centre" : screen.c_str(),
              m_server ? ", linked" : " (no link: the network is off)");
    }

    // the start lamp's MCU output (MAME's table above mcu_port4_w)
    if (m_airCombat || m_tokyoWars)
      m_startLampBit = 1;
    else if (m_propCycle)
      m_startLampBit = 2;
    else if (m_alpine || m_armadillo || name == "aquajet")
      m_startLampBit = 4;
    else if (m_cyberCycles)
      m_startLampBit = 9;
    if (name == "alpinerd" || m_alpineSurfer)
    {
      m_keycusOffset = 1;
      m_keycusID = m_alpineSurfer ? 0x01A9 : 0x0187;
    }
  }
  m_polygons.Attach(polyMemory);

  // the sound MCU (without its ROM it stays in reset) and the C352
  if (m_super)
  {
    // (Super 22: an M37710S4, running the data ROM's program)
    m_mcu.Init(CM37710::M37710S4, &m_mcuBus, nullptr, 0);
    m_mcu.portRead = [this](int port) { return MCUPortRead(port); };
    m_mcu.portWrite = [this](int port, uint8_t data) { MCUPortWrite(port, data); };
    m_mcu.adcRead = [this](int channel) { return MCUADCRead(channel); };
    // Dirt Dash's MCU sends the wheel's motor board its byte itself, each frame
    // (MAME: the mother board's J2 pin 7, /TXD)
    m_mcu.uartTransmit = [this](int uart, uint8_t data)
    {
      if (m_dirtDash && uart == 0)
        m_wheelMotor.SetCommand(data, m_wheelRelay);
    };
  }
  else
  {
    m_mcu.Init(CM37710::M37702M2, &m_mcuBus, m_c74ROM.empty() ? nullptr : m_c74ROM.data(), m_c74ROM.size());
    m_mcu.portRead = [](int port) -> uint8_t { return port == 4 ? 0x10 : 0xFF; };   // (port 4: 0x10 = the sound MCU's role)
  }
  m_c352.SetROM(m_c352ROM.data(), m_c352ROM.size());

  // the link: to the next machine with the network on (the Network options,
  // as the Model 1, 2 and 3 boards)
  if (game.netboard_present)
    m_link.Init(m_server, LinkTypes::System22Link, m_config["AddressOut"].ValueAs<std::string>(), uint16_t(m_config["PortOut"].ValueAs<unsigned>()),
                m_threeMonitors || m_config["NetFrameSync"].ValueAsDefault<bool>(true));
  m_outL.assign(MAX_SAMPLES_PER_FRAME, 0.0f);
  m_outR.assign(MAX_SAMPLES_PER_FRAME, 0.0f);
  m_outRL.assign(MAX_SAMPLES_PER_FRAME, 0.0f);
  m_outRR.assign(MAX_SAMPLES_PER_FRAME, 0.0f);

  // the 68020
  M68KSetContext(&m_68K);
  M68KInit();
  M68KAttachBus(this);
  M68KSetIRQCallback(IRQAck);
  M68KSetCPUType(m_super ? M68K_CPU_TYPE_68EC020 : M68K_CPU_TYPE_68020);
  M68KGetContext(&m_68K);

  // Print game information. The C139 that links machines is on the main
  // board, but only some games use it.
  std::set<std::string> extra_hw;
  if (game.netboard_present)
    extra_hw.insert("Link (C139)");
  PrintGameInfo(game, extra_hw);

  InfoLog("Namco System 22: %s initialized.", game.title.c_str());
  return Result::OKAY;
}

CNamcoSystem22::CNamcoSystem22(Util::Config::Node &config, CInputs *inputs, COutputs *outputs, std::shared_ptr<CNetServer> server)
  : m_config(config),
    m_inputs(inputs),
    m_outputs(outputs),
    m_server(server)
{
  m_wheelMotor.Init(inputs, config["ForceFeedback"].ValueAsDefault<bool>(false));
}

// The textures are in the ROMs, so the files are the same each time
void CNamcoSystem22::DumpTextures(void) const
{
  NamcoTextureDump::WriteBanks(m_polygons.Tilemap(), [this](uint32_t x, uint32_t y) { return m_polygons.TexturePen(x, y); });
  NamcoTextureDump::WriteSprites(m_spriteROM);   // (Super 22 only)
}

CNamcoSystem22::~CNamcoSystem22(void)
{
  // The 8-bit regions are in the byte order of the 68020 (big endian). The
  // other regions are in host byte order. Super 22 regions are empty on
  // System 22 and are not written.
  if (m_config["DumpMemory"].ValueAsDefault<bool>(false))
  {
    Util::DumpMemory("main RAM", "main_ram.bin", m_mainRAM);
    Util::DumpMemory("work RAM", "work_ram.bin", m_workRAM);
    Util::DumpMemory("shared RAM", "shared_ram.bin", m_sharedRAM);
    Util::DumpMemory("polygon RAM", "polygon_ram.bin", m_polygonRAM);
    Util::DumpMemory("point RAM", "point_ram.bin", m_pointRAM);
    Util::DumpMemory("palette RAM", "palette_ram.bin", m_paletteRAM);
    Util::DumpMemory("CG RAM", "cg_ram.bin", m_cgRAM);
    Util::DumpMemory("mixer RAM", "mixer_ram.bin", m_mixerRAM);
    Util::DumpMemory("cz RAM", "cz_ram.bin", m_czRAM);
    Util::DumpMemory("sprite RAM", "sprite_ram.bin", m_spriteRAM);
    Util::DumpMemory("attribute RAM", "attribute_ram.bin", m_attributeRAM);
    Util::DumpMemory("VICS data", "vics_data.bin", m_vicsData);
    Util::DumpMemory("VICS control", "vics_control.bin", m_vicsControl);
    Util::DumpMemory("spot RAM", "spot_ram.bin", m_spotRAM);
    Util::DumpMemory("master DSP data RAM", "dsp_master_data_ram.bin", m_masterDataRAM);
    Util::DumpMemory("master DSP external RAM", "dsp_master_ext_ram.bin", m_masterExtRAM);
    Util::DumpMemory("slave DSP external RAM", "dsp_slave_ext_ram.bin", m_slaveExtRAM);
    Util::DumpMemory("link buffer", "link_ram.bin", std::vector<uint16_t>(m_link.RAM(), m_link.RAM() + 0x2000));
    Util::DumpMemory("EEPROM", "eeprom.bin", m_eeprom);
  }
  if (m_config["DumpTextures"].ValueAsDefault<bool>(false))
    DumpTextures();

  if (s_board == this)
    s_board = nullptr;
}
