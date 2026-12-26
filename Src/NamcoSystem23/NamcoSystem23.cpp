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
 * NamcoSystem23.cpp
 *
 * Namco System 23. The port follows MAME's namco/namcos23.cpp (the System 23
 * map, namcos23_state).
 *
 * The main CPU's map (28-bit addresses):
 *   00000000-00FFFFFF  main RAM
 *   0100001C-0100002B  C435 DMA: address, size, start; busy (32-bit)
 *   01000060           C435: restart the word buffer
 *   02000000-0200000F  C417: status / C435 PIO, RAM address, point ROM
 *                      address, test, RAM, point ROM data, interrupt ack
 *   04400000-0440FFFF  RAM shared with the sub CPU (the C416)
 *   04C3FF00-04C3FF0F  sub CPU control: +4 its interrupt ack, +A run / reset
 *   06000000-0600FFFF  backup RAM
 *   06200000-06203FFF  C422 RAM; 06400000-0640000F its registers
 *   06800000-0681FFFF  text layer (C361): characters, then the tile map at
 *                      0681E000; 06820000 its registers
 *   06A08000-06A087FF  C404 (mixer) registers and gamma
 *   06A10000-06A3FFFF  palette
 *   08000000-0BFFFFFF  data ROM (two 16 MB halves, each mirrored)
 *   0C000000-0C000019  C412; 0C400000-0C400007 C421
 *   0C800010/16        C435 state; 0CC00000/2 the direct polygon buffer
 *   0D000000-0D00000D  CTL: LEDs, status (DIP switches), developer pads,
 *                      vblank ack, direct polygons
 *   0E800000-0E800003  sub CPU serial (status, data)
 *   0FC00000-0FFFFFFF  program ROM (the boot vector 0xBFC00000 is in it)
 *
 * System 22.5 (the Gorgon, 1997; Final Furlong) is the board before it. It has
 * the same CPUs, C417 and C435, but Super System 22's sprites and fog, and no
 * C412 or C421. Its own part of the map:
 *   0100005C           C435: bit 0, what its word port takes: sprites or commands
 *   06080000-0608000F  the fog's registers; 06080200-060803FF its tables
 *   06108000-061087FF  C404; 06110000-0613FFFF palette
 *   06300000-06300003  the C404's sprite attributes: index, data
 *   06400000-0641FFFF  text layer; 06420000 its registers
 *   08000000-087FFFFF  data ROM
 *   0C000000-0C00FFFF  backup RAM
 *   0F000000-0F000003  sub CPU serial
 *   0F200000-0F203FFF  C422 RAM; 0F300000-0F30000F its registers
 *
 * The interrupts (MAME's System 23 numbers): vblank IP2, the C361 or the sub
 * CPU IP3, the C435 IP4, the C422 IP5, the sub CPU serial IP7.
 */

#include "NamcoSystem23/NamcoSystem23.h"
#include "Graphics/NamcoSystem23Render.h"
#include "Graphics/SuperAA.h"
#include "BlockFile.h"
#include "Inputs/Inputs.h"
#include "OSD/Audio.h"
#include "OSD/Logger.h"
#include "OSD/RefreshRate.h"
#include "OSD/Video.h"
#include "ROMSet.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <string>

static inline uint32_t BE32(const uint8_t *p) { return uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | p[3]; }


/******************************************************************************
 The main CPU's bus
******************************************************************************/

void CNamcoSystem23::LogUnmapped(const char *what, uint32_t addr, uint32_t data)
{
  if (m_unmappedLogs < 200)
  {
    m_unmappedLogs++;
    DebugLog("Namco System 23: unmapped %s %07X = %08X (PC=%08X)\n", what, addr, data, m_main.GetPC());
  }
}

uint8_t CNamcoSystem23::CMainBus::Read8(uint32_t addr)
{
  const uint16_t w = b.Read16(addr & ~1u);
  return (addr & 1) ? uint8_t(w) : uint8_t(w >> 8);
}

void CNamcoSystem23::CMainBus::Write8(uint32_t addr, uint8_t data)
{
  if (addr & 1)
    b.Write16(addr & ~1u, data, 0x00FF);
  else
    b.Write16(addr, uint16_t(data << 8), 0xFF00);
}

uint32_t CNamcoSystem23::CMainBus::Read32(uint32_t addr)
{
  return b.Read32Slow(addr);
}

void CNamcoSystem23::CMainBus::Write32(uint32_t addr, uint32_t data)
{
  b.Write32Slow(addr, data);
}

uint32_t CNamcoSystem23::Read32Slow(uint32_t addr)
{
  if (m_evo2)
  {
    // the interrupt status registers: reading clears the causes they show
    // (MAME's irq_lv3/5/6_status_r, c450_irq_status_r)
    auto take = [this](uint32_t cause, uint32_t bit) -> uint32_t
    {
      if (!(m_irqCause & cause))
        return 0;
      SetCause(cause, false);
      return bit;
    };
    switch (addr)
    {
    case 0x100000A8: { uint32_t d = take(IRQ_SUBCPU, 1); return d | take(IRQ_C422, 2); }
    case 0x100000B0: { uint32_t d = take(IRQ_C451, 1); return d | take(IRQ_C361, 2); }
    case 0x100000B4: return take(IRQ_C450, 2);
    case 0x1040001C: return (m_irqCause & IRQ_C450) ? 1 : 0;
    default: break;
    }
  }
  switch (addr)
  {
  case 0x01000028:      // C435: 1 when it's not busy
    return m_c435DMAEnd ? 0 : 1;
  default:
    break;
  }
  return uint32_t(Read16(addr)) << 16 | Read16(addr + 2);
}

void CNamcoSystem23::Write32Slow(uint32_t addr, uint32_t data)
{
  if (m_evo2)
  {
    switch (addr)
    {
    case 0x10000058: return;
    case 0x10000080: SetCause(IRQ_VBLANK, false); return;     // vblank ack
    // The C450: a DMA to the C435's PIO port, started by the size, then its
    // interrupt (MAME's c450_dma_addr_w, c450_dma_size_w)
    case 0x10400000: m_c435DMAAddr = data; return;
    case 0x1040000C:
      m_c435DMASize = data;
      for (uint32_t pos = 0; pos < m_c435DMASize; pos += 2)
        m_poly.PIOWrite(DMARead16((m_c435DMAAddr + pos) & 0x1FFFFFFF));
      SetCause(IRQ_C450, true);
      return;
    default: break;
    }
  }
  switch (addr)
  {
  case 0x0100001C: m_c435DMAAddr = data; return;
  case 0x01000020: m_c435DMASize = data; return;
  case 0x01000024:      // C435 DMA start: the words go to its PIO port
    if (data & 1)
    {
      // (one still waiting for the CPU goes to its end first)
      while (m_c435DMAEnd)
        RunC435DMA();
      m_c435DMAPos = m_c435DMAAddr;
      m_c435DMAEnd = m_c435DMAAddr + m_c435DMASize;
      RunC435DMA();
    }
    return;
  case 0x01000060: m_poly.ClearBufferPos(); return;
  case 0x0100005C:      // Super System 23: the C361's interrupt ack (MAME's c435_c361_ack_w)
    if (m_game.stepping == Game::Stepping::NAMCOSYSTEM23_SUPER)
    {
      SetCause(IRQ_C361, false);
      return;
    }
    if (m_gorgon)
    {
      m_poly.SetSpriteMode((data & 1) != 0);
      return;
    }
    break;
  default:
    break;
  }
  Write16(addr, uint16_t(data >> 16), 0xFFFF);
  Write16(addr + 2, uint16_t(data), 0xFFFF);
}

/*
 * The C435's DMA, up to its end or to where the list raises the C435's
 * interrupt. The C435 waits there until the CPU acknowledges it (0200000E).
 *
 * Gunmen Wars changes the view this way: its list has an interrupt where a new
 * view starts, and the handler sends the viewport and clip window. Without the
 * wait they come after all of the list's models, and its attract is drawn in
 * the default view of 90 degrees where the board's is 60 or less.
 */
void CNamcoSystem23::RunC435DMA()
{
  m_c435Interrupted = false;
  while (m_c435DMAPos < m_c435DMAEnd && !m_c435Interrupted)
  {
    m_poly.PIOWrite(DMARead16(m_c435DMAPos & 0x1FFFFFFF));
    m_c435DMAPos += 2;
  }

  if (m_c435DMAPos >= m_c435DMAEnd)
    m_c435DMAEnd = 0;
}

// The C435's DMA reads (main RAM, mostly)
uint16_t CNamcoSystem23::DMARead16(uint32_t addr)
{
  if (m_evo2)
  {
    addr &= 0x1FFFFFFF;
    if (addr < 0x1000000)
      return uint16_t(m_mainRAM[addr >> 2] >> ((addr & 2) ? 0 : 16));
    if (addr >= 0x18000000 && addr < 0x1C000000)
    {
      const uint32_t o = ((addr >> 25) & 1) * 0x1000000 + (addr & 0xFFFFFF);
      return uint16_t(m_dataROM[o >> 2] >> ((o & 2) ? 0 : 16));
    }
    if (addr >= 0x1F800000)
      return uint16_t(m_programROM[(addr & 0x7FFFFF) >> 2] >> ((addr & 2) ? 0 : 16));
    return Read16(addr);
  }
  addr &= 0x0FFFFFFF;
  if (addr < 0x1000000)
    return uint16_t(m_mainRAM[addr >> 2] >> ((addr & 2) ? 0 : 16));
  if (addr >= 0x08000000 && addr < 0x0C000000)
  {
    const uint32_t o = ((addr >> 25) & 1) * 0x1000000 + (addr & 0xFFFFFF);
    return uint16_t(m_dataROM[o >> 2] >> ((o & 2) ? 0 : 16));
  }
  if (addr >= 0x0FC00000)
    return uint16_t(m_programROM[(addr & 0x3FFFFF) >> 2] >> ((addr & 2) ? 0 : 16));
  return Read16(addr);
}

uint16_t CNamcoSystem23::Read16(uint32_t addr)
{
  if (m_evo2)
  {
    uint16_t data;
    if (Evo2Read16(addr, data))
      return data;
    if (addr < 0x10000000)
    {
      LogUnmapped("read", addr, 0);
      return 0;
    }
    addr -= 0x10000000;
  }
  if (m_gorgon)
  {
    uint16_t data;
    if (GorgonRead16(addr, data))
      return data;
    addr = GorgonToSystem23(addr);
  }
  // C417
  if ((addr & ~0xFu) == 0x02000000)
  {
    switch (addr & 0xF)
    {
    case 0x0: return uint16_t(0x008E | (m_c417TestMode ? 0x8000 : 0));     // status
    case 0x2: return m_c417Addr;
    case 0x6: m_c417TestMode = false; return 0;                           // test done
    case 0x8: return m_c417RAM[m_c417Addr];
    case 0xA: return m_c417PointAddr < m_pointROM.size() ? uint16_t(m_pointROM[m_c417PointAddr] >> 16) : 0xFFFF;
    case 0xC: return m_c417PointAddr < m_pointROM.size() ? uint16_t(m_pointROM[m_c417PointAddr++]) : 0xFFFF;
    default: return 0;
    }
  }
  // C422
  if (addr >= 0x06200000 && addr < 0x06204000)
    return m_link.ReadRAM((addr & 0x3FFF) >> 1);
  if ((addr & ~0xFu) == 0x06400000)
    return m_link.ReadRegister((addr & 0xF) >> 1);
  // C361
  if ((addr & ~0xFu) == 0x06820000)
  {
    switch (addr & 0xF)
    {
    case 0xA:     // the beam position (MAME's c361_vpos_r)
      // The lines since vblank began, 0 to 524 (MAME gives the line from the
      // top of the picture times 2, with the vblank in bit 0). The games'
      // timeouts add 525 when it wraps. Downhill Bikers copies its text
      // layer's characters after each frame's work, as many as it has time
      // for before the count reaches 500: its race starts that work at
      // vblank and reaches the copy some 20 lines later, so with the count
      // from the top of the picture the copy got nothing, and the race's
      // messages, labels and speed never appeared. The line interrupt counts
      // from the same place (see RunLine), as on System 22's C361, and the
      // games set it to half the count they want.
      SetCause(IRQ_C361, false);
      return uint16_t((m_line + TOTAL_LINES - VISIBLE_LINES) % TOTAL_LINES);
    case 0xC:     // vblank (MAME's c361_vblank_r)
    {
      const uint16_t data = ((m_irqCause & IRQ_C361) || m_line >= VISIBLE_LINES) ? 1 : 0;
      SetCause(IRQ_C361, false);
      return data;
    }
    default:
      return 0;
    }
  }
  // C404
  if (addr >= 0x06A08000 && addr < 0x06A08800)
    return m_c404[(addr & 0x7FF) >> 1];
  // C412
  if ((addr & ~0x1Fu) == 0x0C000000)
  {
    switch (addr & 0x1F)
    {
    case 0x06: return 0x0002;
    case 0x10: return uint16_t(m_c412Addr);
    case 0x12: return uint16_t(m_c412Addr >> 16);
    case 0x14:
      if (m_c412Addr < 0x100000) return m_c412SDRAMA[m_c412Addr & 0xFFFFF];
      if (m_c412Addr < 0x200000) return m_c412SDRAMB[m_c412Addr & 0xFFFFF];
      if (m_c412Addr < 0x220000) return m_c412SRAM[m_c412Addr & 0x1FFFF];
      if (m_c412Addr < 0x220200) return m_c412PCZ[m_c412Addr & 0x1FF];
      return 0xFFFF;
    case 0x18: m_c412Status ^= 1; return m_c412Status;
    default: return 0;
    }
  }
  // C421
  if ((addr & ~0x7u) == 0x0C400000)
  {
    switch (addr & 0x7)
    {
    case 0x0:
    {
      const uint32_t offset = m_c421Addr & 0xFFFFF;
      if (offset < 0x40000) return m_c421DRAMA[offset & 0x3FFFF];
      if (offset < 0x80000) return m_c421DRAMB[offset & 0x3FFFF];
      if (offset < 0x88000) return m_c421SRAM[offset & 0x7FFF];
      return 0xFFFF;
    }
    case 0x4: return uint16_t(m_c421Addr >> 16);
    case 0x6: return uint16_t(m_c421Addr);
    default: return 0;
    }
  }
  // CTL
  if ((addr & ~0xFu) == 0x0D000000)
  {
    switch (addr & 0xF)
    {
    case 0x2:
      // the DIP switches (all off, but see below); bit 10 the C361's
      // interrupt; bits 13 and 14 the two sources of the C422's interrupt
      // line, low while one asks: 13 the C422, 14 a device at 0E008000 (not
      // emulated: never). 500 GP's handler (8009A48C) calls each one's
      // routine while its bit is low; with 14 low it waits on that device for
      // good.
      //
      // DIP switch 2 (bit 6, active low) on tells Gunmen Wars and Final Furlong 2 there is no
      // GMEN (camera) board: with it off, the game uploads the board's SH-2
      // program and waits for its answer, and there is no SH-2 here. The
      // game then runs without the camera features. Race On! has one too, bit
      // 5, but it can't take the player's photo that way, and waits for the
      // picture for good: it has CNamcoGMEN. Its bit 4 off runs a test of the
      // steering wheel's motor, which isn't here either.
      return uint16_t((m_raceOn ? 0x00EF : m_gmen ? 0x00BF : 0x00FF) | ((m_irqCause & IRQ_C361) ? 0x400 : 0) | ((m_irqCause & IRQ_C422) ? 0 : 0x2000) | 0x4000);
    case 0x4: case 0x6: return 1;         // developer pads: none
    default: return 0;
    }
  }
  if (m_raceOn && addr >= CNamcoGMEN::BASE && addr < CNamcoGMEN::END)
    return m_gmenBoard.Read16(addr);
  // Sub CPU serial (MAME: always ready, no data)
  if (addr == 0x0E800000)
  {
    SetCause(IRQ_RS232, false);
    return 3;
  }
  if (addr == 0x0E800002)
    return 0;
  LogUnmapped("read", addr, 0);
  return 0;
}

void CNamcoSystem23::Write16(uint32_t addr, uint16_t data, uint16_t mask)
{
  auto combine = [data, mask](uint16_t &dest) { dest = uint16_t((dest & ~mask) | (data & mask)); };
  if (m_evo2)
  {
    if (Evo2Write16(addr, data, mask))
      return;
    if (addr < 0x10000000)
    {
      LogUnmapped("write", addr, data);
      return;
    }
    addr -= 0x10000000;
  }
  if (m_gorgon)
  {
    if (GorgonWrite16(addr, data, mask))
      return;
    addr = GorgonToSystem23(addr);
  }
  // C417
  if ((addr & ~0xFu) == 0x02000000)
  {
    switch (addr & 0xF)
    {
    case 0x0: m_poly.PIOWrite(data); return;
    case 0x2: combine(m_c417Addr); return;
    case 0x4: m_c417PointAddr = (m_c417PointAddr << 16) | data; return;
    case 0x6: m_c417PointAddr = 0; m_c417TestMode = true; return;
    case 0x8: combine(m_c417RAM[m_c417Addr]); return;
    case 0xE:   // the C435's interrupt: 1 acknowledges it (the games write 1, then 0)
      if (data & 1)
      {
        SetCause(IRQ_C435, false);
        if (m_c435DMAEnd)
          RunC435DMA();
      }
      return;
    default: break;
    }
  }
  // Sub CPU control (MAME's mcuen_w)
  if ((addr & ~0xFu) == 0x04C3FF00)
  {
    switch ((addr & 0xF) >> 1)
    {
    case 2: SetCause(IRQ_SUBCPU, false); return;
    case 5:
      // nonzero: (re)start the H8/3002 from reset; zero: hold it in reset
      if (data)
        m_sub.Reset();
      m_subRunning = data != 0;
      DebugLog("Namco System 23: sub CPU %s\n", data ? "started" : "stopped");
      return;
    default: return;
    }
  }
  // C422
  if (addr >= 0x06200000 && addr < 0x06204000)
  {
    m_link.WriteRAM((addr & 0x3FFF) >> 1, data, mask);
    return;
  }
  if ((addr & ~0xFu) == 0x06400000)
  {
    const unsigned reg = (addr & 0xF) >> 1;
    m_link.WriteRegister(reg, data, mask);
    return;
  }
  // C361
  if ((addr & ~0xFu) == 0x06820000)
  {
    switch (addr & 0xF)
    {
    case 0x0: m_c361XScroll = data; return;
    case 0x2: m_c361YScroll = data; return;
    case 0x8: m_c361Line = data & 0x1FF; m_c361Armed = true; return;
    default: return;
    }
  }
  // C404
  if (addr >= 0x06A08000 && addr < 0x06A08800)
  {
    combine(m_c404[(addr & 0x7FF) >> 1]);
    return;
  }
  // C412
  if ((addr & ~0x1Fu) == 0x0C000000)
  {
    switch (addr & 0x1F)
    {
    // The control register's bit 2 picks the half of the PCZ RAM in use, the
    // fog's table. Panic Park fills the other half for each new scene and
    // then changes the bit; the other games seen stay with the second half.
    case 0x00: combine(m_c412Control); return;
    // Bit 0 turns the fog on. Crisis Zone turns it off for its attract
    case 0x04: combine(m_c412Flags); return;
    case 0x10: m_c412Addr = (m_c412Addr & ~uint32_t(mask)) | (data & mask); return;
    case 0x12: m_c412Addr = (m_c412Addr & ~(uint32_t(mask) << 16)) | (uint32_t(data & mask) << 16); return;
    case 0x14:
      if (m_c412Addr < 0x100000) combine(m_c412SDRAMA[m_c412Addr & 0xFFFFF]);
      else if (m_c412Addr < 0x200000) combine(m_c412SDRAMB[m_c412Addr & 0xFFFFF]);
      else if (m_c412Addr < 0x220000) combine(m_c412SRAM[m_c412Addr & 0x1FFFF]);
      else if (m_c412Addr < 0x220200) combine(m_c412PCZ[m_c412Addr & 0x1FF]);
      m_c412Addr++;
      return;
    default: return;
    }
  }
  // C421
  if ((addr & ~0x7u) == 0x0C400000)
  {
    switch (addr & 0x7)
    {
    case 0x0:
    {
      const uint32_t offset = m_c421Addr & 0xFFFFF;
      if (offset < 0x40000) combine(m_c421DRAMA[offset & 0x3FFFF]);
      else if (offset < 0x80000) combine(m_c421DRAMB[offset & 0x3FFFF]);
      else if (offset < 0x88000) combine(m_c421SRAM[offset & 0x7FFF]);
      m_c421Addr += 2;
      return;
    }
    case 0x4: m_c421Addr = (m_c421Addr & ~(uint32_t(mask) << 16)) | (uint32_t(data & mask) << 16); return;
    case 0x6: m_c421Addr = (m_c421Addr & ~uint32_t(mask)) | (data & mask); return;
    default: return;
    }
  }
  // C435 state, direct polygons
  switch (addr)
  {
  case 0x0C800010: m_poly.StateReset(); return;
  case 0x0C800016: m_poly.StatePIOWrite(data); return;
  case 0x0CC00000: m_poly.DirectBufWrite(data); return;
  case 0x0CC00002: m_poly.DirectBufStart(data); return;
  default: break;
  }
  // CTL
  if ((addr & ~0xFu) == 0x0D000000)
  {
    switch (addr & 0xF)
    {
    case 0x0: m_ctlLED = uint8_t(data); return;
    case 0x4: case 0x6: return;   // developer pads: the latch strobe
    case 0x8: SetCause(IRQ_C422, false); return;   // the C422's interrupt ack (the games' handlers write it first)
    case 0xA:     // vblank ack
      if (m_vblankActive)
      {
        m_vblankActive = false;
        SetCause(IRQ_VBLANK, false);
      }
      return;
    case 0xC: m_poly.CtlDirectPolyWrite(data); return;
    default: return;
    }
  }
  if (m_raceOn && addr >= CNamcoGMEN::BASE && addr < CNamcoGMEN::END)
  {
    m_gmenBoard.Write16(addr, data, mask);
    return;
  }
  // Sub CPU serial: data out (MAME: the interrupt raised, nothing sent)
  if (addr == 0x0E800002)
  {
    SetCause(IRQ_RS232, true);
    return;
  }
  // Program ROM: writes do nothing
  if (addr >= 0x0FC00000)
    return;
  LogUnmapped("write", addr, data);
}

// Super System 23 Evolution 2 (MAME's crszone_state::mips_map): the registers
// that aren't System 23's moved up by 0x10000000
bool CNamcoSystem23::Evo2Read16(uint32_t addr, uint16_t &data)
{
  switch (addr)
  {
  case 0x12000000: data = m_c417TestMode ? 0x8000 : 0; return true;   // C417 status (MAME: only the test bit)
  // the debug serial port (an MC6850 ACIA with no clock; MAME's acia_r):
  // nothing received, the transmitter empty
  case 0x1F000000: data = 0x0002; return true;
  case 0x1F000002: data = 0; return true;
  default: return false;
  }
}

bool CNamcoSystem23::Evo2Write16(uint32_t addr, uint16_t data, uint16_t mask)
{
  (void) data; (void) mask;
  if (addr == 0x1CC00000 || addr == 0x1CC00002)   // direct polygons: MAME leaves them unmapped
    return true;
  if ((addr & ~3u) == 0x1F000000)                 // the ACIA
    return true;
  if (addr >= 0x1F800000)                         // program ROM
    return true;
  return false;
}

// System 22.5: where System 23 has the same thing. An address System 23 has no
// match for comes out past the end of its map, so that nothing answers.
uint32_t CNamcoSystem23::GorgonToSystem23(uint32_t addr)
{
  struct Range
  {
    uint32_t start;
    uint32_t size;
    uint32_t system23;
  };
  static const Range ranges[] =
  {
    { 0x06108000, 0x800,  0x06A08000 },    // C404
    { 0x06420000, 0x10,   0x06820000 },    // C361
    { 0x0F000000, 0x4,    0x0E800000 },    // sub CPU serial
    { 0x0F200000, 0x4000, 0x06200000 },    // C422 RAM
    { 0x0F300000, 0x10,   0x06400000 }     // C422
  };
  for (const Range &r : ranges)
    if (addr - r.start < r.size)
      return r.system23 + (addr - r.start);

  // the C417, the sub CPU's control, the CTL and the program ROM don't move
  if (addr < 0x06000000 || (addr >= 0x0D000000 && addr < 0x0E000000) || addr >= 0x0FC00000)
    return addr;
  return addr | 0x40000000;
}

bool CNamcoSystem23::GorgonRead16(uint32_t addr, uint16_t &data)
{
  if (addr >= 0x06080000 && addr < 0x06080010)
  {
    data = m_czAttr[(addr & 0xF) >> 1];
    return true;
  }
  if (addr >= 0x06080200 && addr < 0x06080400)
  {
    data = m_czRAM[m_czAttr[5] & 3][(addr & 0x1FF) >> 1];
    return true;
  }
  return false;
}

bool CNamcoSystem23::GorgonWrite16(uint32_t addr, uint16_t data, uint16_t mask)
{
  auto combine = [data, mask](uint16_t &dest)
  {
    dest = uint16_t((dest & ~mask) | (data & mask));
  };

  if (addr >= 0x06080000 && addr < 0x06080010)
  {
    combine(m_czAttr[(addr & 0xF) >> 1]);
    return true;
  }
  if (addr >= 0x06080200 && addr < 0x06080400)
  {
    // a write goes to every table that isn't protected
    for (int bank = 0; bank < 4; bank++)
      if (!((m_czAttr[4] >> (bank * 4)) & 1))
        combine(m_czRAM[bank][(addr & 0x1FF) >> 1]);
    return true;
  }
  if (addr == 0x06300000)
  {
    m_spriteAttrIndex = data >> 1;
    return true;
  }
  if (addr == 0x06300002)
  {
    m_spriteAttr[(m_spriteAttrIndex >> 2) % CNamcoSystem23Poly::MAX_SPRITES][m_spriteAttrIndex & 3] = data;
    m_spriteAttrIndex++;
    return true;
  }
  if (addr >= 0x06000000 && addr < 0x06000004)   // (written once at power on; not known what it does)
    return true;
  return false;
}

/******************************************************************************
 The sub CPU (H8/3002): MAME's s23h8rwmap and mcu_p*_r/w

 000000-07FFFF  program ROM
 080000-08FFFF  shared RAM (the main CPU's 04400000; the same big-endian bytes)
 280000-287FFF  C352
 300020         0x3170 written: the main CPU's sub CPU interrupt

 Port 6 bit 1: JVS sense; port 8 bit 1: the IRQ1 pin; port A bit 0 and port B
 bit 5: the chip enables of the RTC4543 and the settings chip; port B bit 0:
 JVS RTS; port B bit 7: vblank. SCI0 is the JVS port, SCI1 (clocked
 synchronous) talks to the RTC4543 and the settings chip.
******************************************************************************/

uint8_t CNamcoSystem23::SubRead8(uint32_t addr)
{
  const uint16_t w = SubRead16(addr & ~1u);
  return (addr & 1) ? uint8_t(w) : uint8_t(w >> 8);
}

uint16_t CNamcoSystem23::SubRead16(uint32_t addr)
{
  if (addr < 0x80000)
    return uint16_t((m_subROM[addr] << 8) | m_subROM[addr + 1]);
  if (addr >= 0x80000 && addr < 0x90000)
    return reinterpret_cast<const uint16_t *>(m_sharedRAM.data())[((addr & 0xFFFF) ^ 2) >> 1];
  if (addr >= 0x280000 && addr < 0x288000)
  {
    UpdateSound();
    return m_c352.Read((addr & 0x7FFF) >> 1);
  }
  if (addr >= 0x300000 && addr < 0x300040)
    return 0;
  if (m_subUnmappedLogs < 100)
  {
    m_subUnmappedLogs++;
    DebugLog("Namco System 23: sub CPU read %06X (PC=%06X)\n", addr, m_sub.CPU().GetPC());
  }
  return 0xFFFF;
}

void CNamcoSystem23::SubWrite16(uint32_t addr, uint16_t data, uint16_t mask)
{
  if (addr >= 0x80000 && addr < 0x90000)
  {
    uint16_t &w = reinterpret_cast<uint16_t *>(m_sharedRAM.data())[((addr & 0xFFFF) ^ 2) >> 1];
    w = uint16_t((w & ~mask) | (data & mask));
    return;
  }
  if (addr >= 0x280000 && addr < 0x288000)
  {
    UpdateSound();
    m_c352.Write((addr & 0x7FFF) >> 1, data, mask);
    return;
  }
  if (addr == 0x300020)
  {
    if (mask == 0xFFFF && data == 0x3170)
      SetCause(IRQ_SUBCPU, true);
    return;
  }
  if (addr >= 0x300000 && addr < 0x300040)
    return;
  if (addr < 0x80000)
    return;
  if (m_subUnmappedLogs < 100)
  {
    m_subUnmappedLogs++;
    DebugLog("Namco System 23: sub CPU write %06X = %04X & %04X (PC=%06X)\n", addr, data, mask, m_sub.CPU().GetPC());
  }
}

uint8_t CNamcoSystem23::SubPortRead(int port)
{
  switch (port)
  {
  case 6:    // bit 1: JVS sense (low: an I/O board, initialized)
  {
    const bool sense = (m_ioPresent && m_io.SenseInitialized()) || (m_fcaPresent && m_fca.SenseInitialized());
    return uint8_t(0xFD | (sense ? 0 : 0x02));
  }
  case 7: return m_evo2 ? 0x80 : 0;    // (MAME: Crisis Zone's 0x80)
  case 8: return m_subPort8;
  case 0xA: return m_subPortA;
  case 0xB: return m_subPortB;
  default: return 0xFF;
  }
}

void CNamcoSystem23::SubPortWrite(int port, uint8_t data, uint8_t ddr)
{
  (void) ddr;
  switch (port)
  {
  case 8: m_subPort8 = uint8_t((data & ~0x02) | (m_subPort8 & 0x02)); break;
  case 0xA: m_subPortA = data; SubChipEnables(); break;
  case 0xB: m_subPortB = uint8_t((m_subPortB & 0xC0) | (data & 0x3F)); SubChipEnables(); break;
  default: break;
  }
}

void CNamcoSystem23::SubSCITransmit(int ch, uint8_t data)
{
  // SCI0: the JVS bus, when this end drives it (port B bit 0: RTS)
  if (m_jvsLog && ch == 0)
    fprintf(stderr, "JVS host->io %02X%s\n", data, (m_subPortB & 1) ? "" : " (host not driving: lost)");
  if (ch == 0 && m_ioPresent && (m_subPortB & 1))
    m_io.JVSToIO(data);
  if (ch == 0 && m_amcPresent && (m_subPortB & 1))
    m_amc.JVSToIO(data);
  if (ch == 0 && m_fcaPresent && (m_subPortB & 1))
    m_fca.JVSToIO(data);
}

// The chip enables of SCI1's devices (MAME): port B bit 5 with port A bit 0
// for the RTC, without it for the settings chip
void CNamcoSystem23::SubChipEnables()
{
  const bool rtc = (m_subPortB & 0x20) && (m_subPortA & 1);
  const bool settings = (m_subPortB & 0x20) && !(m_subPortA & 1);
  if (rtc && !m_rtcCE)
  {
    // a read starts: the time now (the host's), BCD; Sunday is 7
    m_rtcBit = 0;
    const time_t now = time(nullptr);
    const struct tm *t = localtime(&now);
    auto bcd = [](int v) { return uint8_t(((v / 10) << 4) | (v % 10)); };
    m_rtcRegs[0] = t ? bcd(t->tm_sec % 60) : 0;
    m_rtcRegs[1] = t ? bcd(t->tm_min) : 0;
    m_rtcRegs[2] = t ? bcd(t->tm_hour) : 0;
    m_rtcRegs[3] = t ? bcd(t->tm_wday == 0 ? 7 : t->tm_wday) : 1;
    m_rtcRegs[4] = t ? bcd(t->tm_mday) : 1;
    m_rtcRegs[5] = t ? bcd(t->tm_mon + 1) : 1;
    m_rtcRegs[6] = t ? bcd(t->tm_year % 100) : 0;
  }
  if (settings && !m_settingsCE)
    m_settingsBit = 0;
  m_rtcCE = rtc;
  m_settingsCE = settings;
}

// SCI1, clocked: 8 clocks. The RTC (its clock inverted) puts out a bit on
// each falling edge of SCK, LSB first: seconds, minutes, hours, the day of
// the week (4 bits), day, month, year (MAME's rtc4543, its write line not
// connected). The settings chip takes 8 bits of address (LSB first), then 8
// of value (MSB first), on the rising edges (MAME's namco_settings, which
// does nothing with them).
uint8_t CNamcoSystem23::SubSCISync(int ch, int tx)
{
  if (ch != 1)
    return 0xFF;
  uint8_t rx = 0xFF;
  if (m_rtcCE)
  {
    rx = 0;
    for (int i = 0; i < 8; i++)
    {
      int bit = 0;
      if (m_rtcBit < 56)
      {
        bit = (m_rtcRegs[m_rtcBit / 8] >> (m_rtcBit & 7)) & 1;
        if (++m_rtcBit == 28)
          m_rtcBit += 4;      // the day of the week has 4 bits
      }
      else
        bit = (m_rtcRegs[6] >> 7) & 1;   // (the last bit stays)
      rx |= uint8_t(bit << i);
    }
  }
  if (m_settingsCE && tx >= 0)
  {
    for (int i = 0; i < 8; i++)
    {
      const int bit = (tx >> i) & 1;
      if (m_settingsBit < 8)
        m_settingsAddr = uint8_t((m_settingsAddr >> 1) | (bit << 7));
      else
        m_settingsValue = uint8_t((m_settingsValue << 1) | bit);
      if (++m_settingsBit == 16)
      {
        m_settingsBit = 0;
        if (getenv("SUPERMODEL_NAMCOSYSTEM23_LOG"))
          DebugLog("Namco System 23: settings %02X = %02X\n", m_settingsAddr, m_settingsValue);
      }
    }
  }
  return rx;
}

void CNamcoSystem23::RunSub(double states)
{
  m_subOwed += states;
  const int n = int(m_subOwed);
  if (n <= 0)
    return;
  m_subOwed -= n;
  if (m_subRunning)
  {
    const int done = m_sub.Run(n);
    m_subOwed -= done - n;
    m_subTime += uint64_t(done);
  }
  else
    m_subTime += uint64_t(n);   // (held in reset, its time still goes on: the C352 keeps time by it)
}


/******************************************************************************
 Sound
******************************************************************************/

namespace
{
  constexpr double OUTPUT_RATE = 44100.0;
  constexpr int MAX_SAMPLES_PER_FRAME = 2048;
}

void CNamcoSystem23::UpdateSound()
{
  const uint64_t target = SubNow() / SUB_STATES_PER_SAMPLE;
  const uint64_t have = m_sndBase + m_snd[0].size();
  if (target > have)
    GenerateSound(size_t(target - have));
}

void CNamcoSystem23::GenerateSound(size_t n)
{
  const size_t old = m_snd[0].size();
  float *out[4];
  for (int c = 0; c < 4; c++)
  {
    m_snd[c].resize(old + n);
    out[c] = &m_snd[c][old];
  }
  m_c352.Generate(out, int(n));
}

// The output restarts at the current time (power on, reset and state load:
// the samples aren't saved). Each frame of emulated time is shown at
// RefreshRate, so its audio is 44.1 kHz / RefreshRate samples long.
void CNamcoSystem23::ResetAudio()
{
  m_outRate = OUTPUT_RATE * FRAME_HZ / RefreshRate::GetHz(m_config, FRAME_HZ);
  const double now = double(SubNow()) / SUB_CLOCK;   // seconds
  m_outCount = uint64_t(now * m_outRate);
  m_sampleRemainder = 0.0;
  for (auto &s : m_snd)
    s.clear();
  m_sndBase = uint64_t(double(m_outCount) * (double(SUB_CLOCK) / SUB_STATES_PER_SAMPLE) / m_outRate);
}

// MAME's routes: the front and rear outputs both to the stereo speakers (1.0
// each), resampled to the output rate (linear interpolation, as the other
// boards). The host's stereo mix averages front and rear, so both carry the
// sum.
void CNamcoSystem23::MixAudio()
{
  if (m_outRate != OUTPUT_RATE * FRAME_HZ / RefreshRate::GetHz(m_config, FRAME_HZ))
    ResetAudio();   // RefreshRate changed
  const double samples = m_outRate / FRAME_HZ + m_sampleRemainder;
  const int numSamples = std::min(int(samples), MAX_SAMPLES_PER_FRAME);
  m_sampleRemainder = samples - numSamples;

  UpdateSound();
  const double perOutput = (double(SUB_CLOCK) / SUB_STATES_PER_SAMPLE) / m_outRate;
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
    if (i + 2 > m_sndBase + m_snd[0].size())
      GenerateSound(size_t(i + 2 - (m_sndBase + m_snd[0].size())));
    const size_t j = size_t(i - m_sndBase);
    const auto at = [&](int c) { return m_snd[c][j] + (m_snd[c][j + 1] - m_snd[c][j]) * frac; };
    m_outL[k] = at(0) + at(2);
    m_outR[k] = at(1) + at(3);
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
  for (int k = 0; k < numSamples; k++)
  {
    m_outL[k] *= scale;
    m_outR[k] *= scale;
    m_outRL[k] = m_outL[k];
    m_outRR[k] = m_outR[k];
  }
  // TEMP: the output as raw 16-bit stereo at 44.1 kHz
  if (const char *wav = getenv("SUPERMODEL_NAMCOSYSTEM23_AUDIO"))
  {
    static FILE *fp = fopen(wav, "wb");
    if (fp)
      for (int k = 0; k < numSamples; k++)
      {
        int16_t s[2] = { int16_t(std::clamp(m_outL[k], -32768.0f, 32767.0f)), int16_t(std::clamp(m_outR[k], -32768.0f, 32767.0f)) };
        fwrite(s, sizeof(s), 1, fp);
      }
  }
  OutputAudio(unsigned(numSamples), m_outL.data(), m_outR.data(), m_outRL.data(), m_outRR.data(),
    m_config["FlipStereo"].ValueAsDefault<bool>(false));
}


/******************************************************************************
 Interrupts
******************************************************************************/

void CNamcoSystem23::SetCause(uint32_t cause, bool on)
{
  const uint32_t old = m_irqCause;
  m_irqCause = on ? (m_irqCause | cause) : (m_irqCause & ~cause);
  if (m_irqCause != old)
    UpdateIRQs();
}

void CNamcoSystem23::UpdateIRQs()
{
  if (m_evo2)
  {
    // MAME's crszone_state::machine_start; the C435 has no line
    m_main.SetIRQLine(0, (m_irqCause & IRQ_RS232) != 0);
    m_main.SetIRQLine(1, (m_irqCause & (IRQ_SUBCPU | IRQ_C422)) != 0);
    m_main.SetIRQLine(2, (m_irqCause & IRQ_VBLANK) != 0);
    m_main.SetIRQLine(3, (m_irqCause & (IRQ_C361 | IRQ_C451)) != 0);
    m_main.SetIRQLine(4, (m_irqCause & IRQ_C450) != 0);
    m_main.SetIRQLine(5, false);
    return;
  }
  m_main.SetIRQLine(0, (m_irqCause & IRQ_VBLANK) != 0);
  m_main.SetIRQLine(1, (m_irqCause & (IRQ_C361 | IRQ_SUBCPU)) != 0);
  m_main.SetIRQLine(2, (m_irqCause & IRQ_C435) != 0);
  m_main.SetIRQLine(3, (m_irqCause & IRQ_C422) != 0);
  m_main.SetIRQLine(5, (m_irqCause & IRQ_RS232) != 0);
}


/******************************************************************************
 Running
******************************************************************************/

void CNamcoSystem23::RunLine(int line)
{
  m_line = line;
  // the C422: its interrupt held on the board until the game acknowledges it
  // (CTL +8)
  m_link.Tick([this]()
  {
    SetCause(IRQ_C422, true);
    return true;
  });
  if (line == VISIBLE_LINES)
  {
    m_link.FrameSync();   // (the frames sent this frame, to and from the other machines)
    m_vblankActive = true;
    m_gmenBoard.VBlank();
    SetCause(IRQ_VBLANK, true);
    m_subPortB |= 0x80;
    if (m_subRunning)
      m_sub.ADTrigger();
  }
  else if (line == 0)
  {
    SetCause(IRQ_VBLANK, false);
    m_subPortB &= ~0x80;
  }
  // the C361's line interrupt (MAME: a one-shot timer, set by each write of
  // the line; at line 0x1FF it clears the interrupt instead). The register
  // counts pairs of lines from the start of vblank, as on System 22: the
  // games' 0xC8 is line 400 of the beam position's count, line 355 of the
  // picture's. None when that is past the end of the frame.
  const int c361Line = (m_c361Line == 0x1FF) ? 0x1FF
    : (2 * m_c361Line < TOTAL_LINES) ? (2 * m_c361Line + VISIBLE_LINES) % TOTAL_LINES : -1;
  if (m_c361Armed && line == c361Line)
  {
    m_c361Armed = false;
    SetCause(IRQ_C361, m_c361Line != 0x1FF);
  }
  // the text layer's x scroll, line by line
  if (line < VISIBLE_LINES)
    m_rowScroll[line] = m_c361XScroll;

  const double cyclesPerLine = double(m_mainClock) / FRAME_HZ / TOTAL_LINES;
  static double owed = 0;
  owed += cyclesPerLine;
  const int cycles = int(owed);
  owed -= cycles;
  m_main.Run(cycles);

  // The sub CPU: its IRQ1 is asserted at the start of each of lines 0-71 and
  // released 32 pixels in (MAME's subcpu_scanline_on/off timers)
  static const double subStatesPerLine = double(SUB_CLOCK) / FRAME_HZ / TOTAL_LINES;
  if (m_gorgon)
  {
    // (System 22.5: it is the vblank)
    const bool vblank = line >= VISIBLE_LINES;
    m_sub.SetIRQ(1, vblank);
    m_subPort8 = uint8_t(vblank ? (m_subPort8 & ~0x02) : (m_subPort8 | 0x02));
    RunSub(subStatesPerLine);
  }
  else
  {
    const double first = subStatesPerLine * 32.0 / 814.0;
    if (line < 72)
    {
      m_sub.SetIRQ(1, true);
      m_subPort8 &= ~0x02;
    }
    RunSub(first);
    m_sub.SetIRQ(1, false);
    m_subPort8 |= 0x02;
    RunSub(subStatesPerLine - first);
  }

  // the TSS-I/O board
  if (m_ioPresent)
  {
    static const double ioStatesPerLine = double(CNamcoTSSIO::CLOCK) / FRAME_HZ / TOTAL_LINES;
    m_ioOwed += ioStatesPerLine;
    const int n = int(m_ioOwed);
    m_ioOwed -= n;
    if (m_raft)
      UpdateRaft();
    m_io.Run(n);
  }
  // the AMC board
  if (m_amcPresent)
  {
    static const double amcCyclesPerLine = double(CNamcoAMC::CLOCK) / FRAME_HZ / TOTAL_LINES;
    m_amcOwed += amcCyclesPerLine;
    const int n = int(m_amcOwed);
    m_amcOwed -= n;
    m_amc.Run(n);
    m_io.SetDownstream(true, m_amc.SenseInitialized());
  }
  // the FCA-1 board, in bit times
  if (m_fcaPresent)
  {
    static const double bitsPerLine = double(CNamcoFCA1::BIT_RATE) / FRAME_HZ / TOTAL_LINES;
    m_ioOwed += bitsPerLine;
    const int n = int(m_ioOwed);
    m_ioOwed -= n;
    m_fca.Run(n);
  }
}

// Rapid River's seat stands on a base with an actuator at each corner, one to
// an output, and a sensor for each: front right and left, rear right and left
// on ADC channels 2 to 5. The game waits for the sensors to follow. How fast
// they do, and how far, are MAME's
void CNamcoSystem23::UpdateRaft()
{
  constexpr int kLinesPerStep = 79;   // 200 steps a second
  constexpr int kStep = 0x280;
  constexpr int kDown = 0x40;
  constexpr int kUp = 0x1100;
  if (++m_raftLines >= kLinesPerStep)
  {
    m_raftLines = 0;
    for (int i = 0; i < RAFT_CORNERS; i++)
    {
      const bool up = (m_io.Output() >> (7 - i)) & 1;
      const int pressure = m_raftPressure[i];
      m_raftPressure[i] = uint16_t(up ? std::min(kUp, pressure + kStep) : std::max(kDown, pressure - kStep));
    }
  }
  for (int i = 0; i < RAFT_CORNERS; i++)
  {
    // (two of them are the other way round)
    const bool negative = i == 1 || i == 2;
    const uint16_t value = negative ? uint16_t(-m_raftPressure[i]) : m_raftPressure[i];
    m_io.SetAnalog(2 + i, value >> 6);
  }
}

// Time Crisis II's controls, on the TSS-I/O board
void CNamcoSystem23::UpdateInputs()
{
  auto sw = [](const std::shared_ptr<CSwitchInput> &in) -> bool { return in && in->value; };
  if (m_inputs && m_fcaPresent)
  {
    UpdateFCA1Inputs();
    return;
  }
  if (!m_inputs || !m_ioPresent)
    return;
  // the test switch stays where it's put, so the Test key flips it
  const bool testKey = sw(m_inputs->test[0]);
  if (testKey && !m_testKeyWas)
    m_testSwitch = !m_testSwitch;
  m_testKeyWas = testKey;

  CNamcoTSSIO::SInputs in;
  in.coin = sw(m_inputs->coin[0]);
  in.coin2 = sw(m_inputs->coin[1]);
  in.test = m_testSwitch;
  in.service = sw(m_inputs->service[0]);
  // the operator's buttons (user service Enter, Up, Down)
  in.enter = sw(m_inputs->start[0]);
  in.up = sw(m_inputs->service[1]);
  in.down = sw(m_inputs->test[1]);
  // Gunmen Wars and Final Furlong 2 take the middle of their controls from where
  // they are when they first read the I/O board, some 11 seconds after power on,
  // so until then they are at rest: a mouse on the stick would leave it anywhere
  const bool atRest = m_restFrames > 0;
  if (atRest)
    m_restFrames--;

  if (m_asca3)
  {
    // Downhill Bikers (MAME's downhill ports): the confirm button (Enter) on
    // Start 1, Start on Start 2; the handlebar (MAME's PADDLE, 0x8000 in the
    // middle) on ADC channel 6; the brake levers, both from the brake; the
    // pedal turns rotary encoder 1, its speed from the accelerator
    in.enter = sw(m_inputs->start[0]);
    in.start = sw(m_inputs->start[1]);
    const unsigned steer = m_inputs->steering ? std::min(unsigned(m_inputs->steering->value), 255u) : 0x80;
    in.analog[6] = uint16_t((steer << 2) | (steer >> 6));
    const unsigned brake = m_inputs->brake ? std::min(unsigned(m_inputs->brake->value), 255u) : 0;
    in.brakeL = in.brakeR = brake >= 0x40;
    const unsigned pedal = m_inputs->accelerator ? std::min(unsigned(m_inputs->accelerator->value), 255u) : 0;
    m_pedalCount += kPedalCountsPerFrame * pedal / 255.0;
    in.rotary[0] = uint8_t(int64_t(m_pedalCount));
  }
  else if (m_raceOn)
  {
    // Race On!: the steering wheel, the gas and the brake on ADC channels 0 to
    // 2; View Change on player 1's button 2. A pedal's value falls as it goes
    // down, and the game takes it as 0 at 1020 and full at 636 (its switch
    // test shows them)
    auto pedal = [](int value)
    {
      return uint16_t(1020 - std::clamp(value, 0, 255) * (1020 - 636) / 255);
    };
    const int wheel = std::clamp(int(m_inputs->steering->value), 0, 255);
    in.analog[0] = uint16_t((wheel << 2) | (wheel >> 6));
    in.analog[1] = pedal(m_inputs->accelerator->value);
    in.analog[2] = pedal(m_inputs->brake->value);
    in.start1 = sw(m_inputs->viewChange);
  }
  else if (m_motocross)
  {
    // Motocross Go!: the handlebar, the throttle, the brake lever and the bike's
    // lean on ADC channels 0 to 3; View Change on player 1's button 2 (Start is
    // Enter, on button 1). Channel 4, at rest here, is the AMC board's
    // FREEZE/RELAY signal
    const int handle = std::clamp(int(m_inputs->steering->value), 0, 255);
    const int lean = std::clamp(int(m_inputs->analogJoyX->value), 0, 255);
    in.analog[0] = uint16_t((handle << 2) | (handle >> 6));
    in.analog[1] = uint16_t(0x200 + std::clamp(int(m_inputs->accelerator->value), 0, 255) * 0x1FF / 255);
    in.analog[2] = uint16_t(0x200 - std::clamp(int(m_inputs->brake->value), 0, 255) * 0x200 / 255);
    in.analog[3] = uint16_t((lean << 2) | (lean >> 6));
    in.start1 = sw(m_inputs->viewChange);
  }
  else if (m_gmen && !m_horse)
  {
    // Gunmen Wars: the slide the player stands on, right to left then back to
    // forward, on ADC channels 0 and 1; the gun's turn, left to right, on 2;
    // its trigger on player 1's button 8 (Downhill Bikers' right brake).
    //
    // Its gun test shows them, good from about 380 to each side, and turning
    // round at 512.
    auto adc = [atRest](int value)
    {
      const int middle = 0x80;
      const int v = atRest ? 0 : std::clamp(value, 0, 255) - middle;
      return 0x200 + v * 400 / middle;
    };
    in.analog[0] = uint16_t(0x400 - adc(m_inputs->analogJoyX->value));
    in.analog[1] = uint16_t(0x400 - adc(m_inputs->analogJoyY->value));
    in.analog[2] = uint16_t(adc(m_inputs->analogJoy2X->value));
    in.brakeR = sw(m_inputs->analogJoyTrigger1);
  }
  else if (m_raft)
  {
    // Rapid River: the paddle's yaw and pitch on ADC channels 0 and 1, signed,
    // so 0 in the middle; Start on player 1's button 2, and the operator's
    // Enter on button 1
    auto paddle = [](int value)
    {
      const int v = std::clamp(value, 0, 255) - 0x80;
      return uint16_t((v * 0xCD / 0x80) & 0x3FF);
    };
    in.analog[0] = paddle(0x100 - int(m_inputs->analogJoyY->value));
    in.analog[1] = paddle(m_inputs->analogJoyX->value);
    in.start1 = sw(m_inputs->start[0]);
    in.enter = sw(m_inputs->start[1]);
  }
  else if (m_horse)
  {
    // The Final Furlongs: the horse rocks (the whole of ADC channel 0) and its
    // head turns (0xC0 to each side of the middle of channel 1, left at the high
    // end, as their I/O tests ask); a whip button on each side of the head, left
    // on player 1's button 1 and right on Start 2
    const int rock = atRest ? 0x80 : std::clamp(int(m_inputs->analogJoyY->value), 0, 255);
    const int head = atRest ? 0x80 : std::clamp(int(m_inputs->analogJoyX->value), 0, 255);
    in.analog[0] = uint16_t((rock << 2) | (rock >> 6));
    in.analog[1] = uint16_t(0x200 - (head - 0x80) * 0xC0 / 0x80);
    in.start1 = sw(m_inputs->analogJoyTrigger1);
    in.start2 = sw(m_inputs->analogJoyTrigger2);
  }
  else if (!(m_game.inputs & Game::INPUT_GUN1))
  {
    // Panic Park: Start 1 and 2, Enter on the first lever's button; the two
    // levers (MAME's AD_STICK_X, 0x8000 in the middle) on ADC channels 0, 1
    in.start1 = sw(m_inputs->start[0]);
    in.start2 = sw(m_inputs->start[1]);
    in.enter = sw(m_inputs->analogJoyTrigger1);
    auto adc = [](const std::shared_ptr<CAxisInput> &axis) -> uint16_t
    {
      const unsigned v = axis ? std::min(unsigned(axis->value), 255u) : 0x80;
      return uint16_t((v << 2) | (v >> 6));
    };
    in.analog[0] = adc(m_inputs->analogJoyX);
    in.analog[1] = adc(m_inputs->analogJoy2X);
  }
  in.trigger = m_inputs->trigger[0] && m_inputs->trigger[0]->value;
  in.pedal = sw(m_inputs->gunPedal);
  // The cabinet's side, wired in its harness (MAME's "Link ID"): a twin
  // cabinet's two boards need different ones, or the game shows LINK
  // MALFUNCTION 2
  in.linkRight = m_linkRight;
  // the gun: Supermodel's range ([150,651] x [80,465]) scaled to MAME's (91-824
  // x 38-285, tuned for a CRT); at an edge of it, or with the off-screen
  // input, it's off screen
  in.offscreen = true;
  if (m_inputs->gunX[0] && m_inputs->gunY[0])
  {
    const int x = std::clamp(int(m_inputs->gunX[0]->value), 150, 651);
    const int y = std::clamp(int(m_inputs->gunY[0]->value), 80, 465);
    in.offscreen = (m_inputs->trigger[0] && m_inputs->trigger[0]->offscreenValue) ||
      x == 150 || x == 651 || y == 80 || y == 465;
    in.gunX = uint16_t(91 + (x - 150) * 733 / (651 - 150));
    in.gunY = uint16_t(38 + (y - 80) * 247 / (465 - 80));
  }
  // TEMP: scripted inputs for tests, "name@first-last,..." in frames (names:
  // coin, trigger, pedal, test, service, enter, up, down; gun=x:y moves the gun)
  if (const char *script = getenv("SUPERMODEL_NAMCOSYSTEM23_FAKEINPUT"))
  {
    in.offscreen = false;
    in.gunX = 91 + 733 / 2;
    in.gunY = 38 + 247 / 2;
    std::string sc(script);
    size_t pos = 0;
    while (pos < sc.size())
    {
      size_t end = sc.find(',', pos);
      if (end == std::string::npos) end = sc.size();
      const std::string tok = sc.substr(pos, end - pos);
      pos = end + 1;
      const size_t at = tok.find('@');
      if (at == std::string::npos) continue;
      const std::string name = tok.substr(0, at);
      unsigned first = 0, last = 0, gx = 0, gy = 0;
      if (name.rfind("gun=", 0) == 0)
        sscanf(name.c_str() + 4, "%u:%u", &gx, &gy);
      if (sscanf(tok.c_str() + at + 1, "%u-%u", &first, &last) < 2)
        last = first;
      if (m_frameNumber < first || m_frameNumber > last) continue;
      if (name == "coin") in.coin = true;
      else if (name == "trigger") in.trigger = true;
      else if (name == "pedal") in.pedal = true;
      else if (name == "test") in.test = true;
      else if (name == "service") in.service = true;
      else if (name == "enter") in.enter = true;
      else if (name == "up") in.up = true;
      else if (name == "down") in.down = true;
      else if (name == "start1") in.start1 = true;
      else if (name == "start2") in.start2 = true;
      else if (name == "coin2") in.coin2 = true;
      else if (name == "start") in.start = true;
      else if (name == "brake") in.brakeL = in.brakeR = true;
      else if (name == "fire") in.brakeR = true;
      else if (sscanf(name.c_str(), "rock=%u", &gx) == 1 && gx) in.analog[0] = uint16_t(512 + 500 * std::sin(6.2832 * double(m_frameNumber) / gx));   // (gx: frames a swing)
      else if (sscanf(name.c_str(), "row=%u:%u", &gx, &gy) == 2 && gx)   // (gx: frames a turn; gy: 1 the other way)
      {
        const double turn = 6.2832 * double(m_frameNumber) / gx;
        in.analog[0] = uint16_t(int(190 * std::sin(turn)) & 0x3FF);
        in.analog[1] = uint16_t(int((gy ? -190 : 190) * std::cos(turn)) & 0x3FF);
      }
      else if (sscanf(name.c_str(), "wheel=%u", &gx) == 1) in.analog[0] = uint16_t(gx);
      else if (sscanf(name.c_str(), "gas=%u", &gx) == 1) in.analog[1] = uint16_t(gx);
      else if (sscanf(name.c_str(), "brk=%u", &gx) == 1) in.analog[2] = uint16_t(gx);
      else if (sscanf(name.c_str(), "bank=%u", &gx) == 1) in.analog[3] = uint16_t(gx);
      else if (sscanf(name.c_str(), "head=%u", &gx) == 1) in.analog[1] = uint16_t(gx);
      else if (sscanf(name.c_str(), "steer=%u", &gx) == 1) in.analog[6] = uint16_t(std::min(gx, 255u) << 2);
      else if (sscanf(name.c_str(), "pedal=%u", &gx) == 1) { m_pedalCount += kPedalCountsPerFrame * std::min(gx, 255u) / 255.0; in.rotary[0] = uint8_t(int64_t(m_pedalCount)); }
      else if (name.rfind("gun=", 0) == 0) { in.gunX = uint16_t(gx); in.gunY = uint16_t(gy); }
    }
  }
  m_io.SetInputs(in);
}

// 500 GP's and Angler King's controls, on the FCA-1 board (MAME's 500gp and
// aking ports)
void CNamcoSystem23::UpdateFCA1Inputs()
{
  auto sw = [](const std::shared_ptr<CSwitchInput> &in) -> bool { return in && in->value; };
  const bool testKey = sw(m_inputs->test[0]);
  if (testKey && !m_testKeyWas)
    m_testSwitch = !m_testSwitch;
  m_testKeyWas = testKey;

  bool start = sw(m_inputs->start[0]), service = sw(m_inputs->service[0]);
  bool up = sw(m_inputs->gearShiftUp) || sw(m_inputs->service[1]);
  bool down = sw(m_inputs->gearShiftDown) || sw(m_inputs->test[1]);
  bool view = sw(m_inputs->viewChange);
  CNamcoFCA1::SInputs in;
  in.coin[0] = sw(m_inputs->coin[0]);
  in.coin[1] = sw(m_inputs->coin[1]);
  // the analog inputs: 0x0100-0xFFFF (MAME's), from Supermodel's 0-255
  auto analog = [](unsigned v) -> uint16_t { return uint16_t(0x0100 + std::min(v, 255u) * (0xFFFF - 0x0100) / 255); };
  in.analog[0] = analog(m_inputs->accelerator ? unsigned(m_inputs->accelerator->value) : 0);     // the throttle
  in.analog[1] = analog(m_inputs->brake ? unsigned(m_inputs->brake->value) : 0);                 // the brake
  in.analog[2] = analog(m_inputs->steering ? unsigned(m_inputs->steering->value) : 0x80);        // the bank
  const bool fishing = (m_game.inputs & Game::INPUT_FISHING) != 0;
  unsigned reel = 0;
  if (fishing)
  {
    // the arm that holds the rod, then the rod (0 is left or up)
    in.analog[0] = analog(255 - std::min(unsigned(m_inputs->fishingStickX->value), 255u));
    in.analog[1] = analog(unsigned(m_inputs->fishingStickY->value));
    in.analog[2] = analog(unsigned(m_inputs->fishingRodX->value));
    in.analog[3] = analog(unsigned(m_inputs->fishingRodY->value));
    reel = unsigned(m_inputs->fishingReel->value);
    start = start || sw(m_inputs->fishingCast);   // Enter
    down = down || sw(m_inputs->fishingSelect);   // Select Down
  }
  // TEMP: scripted inputs for tests, "name@first-last,..." in frames (names:
  // coin, start, test, service, up, down, view; thr=N, brk=N, bank=N set the
  // analog inputs, 0-255)
  if (const char *script = getenv("SUPERMODEL_NAMCOSYSTEM23_FAKEINPUT"))
  {
    std::string sc(script);
    size_t pos = 0;
    while (pos < sc.size())
    {
      size_t end = sc.find(',', pos);
      if (end == std::string::npos) end = sc.size();
      const std::string tok = sc.substr(pos, end - pos);
      pos = end + 1;
      const size_t at = tok.find('@');
      if (at == std::string::npos) continue;
      const std::string name = tok.substr(0, at);
      unsigned first = 0, last = 0;
      if (sscanf(tok.c_str() + at + 1, "%u-%u", &first, &last) < 2)
        last = first;
      if (m_frameNumber < first || m_frameNumber > last) continue;
      unsigned v = 0;
      if (name == "coin") in.coin[0] = true;
      else if (name == "start") start = true;
      else if (name == "test") m_testSwitch = true;
      else if (name == "service") service = true;
      else if (name == "up") up = true;
      else if (name == "down") down = true;
      else if (name == "view") view = true;
      else if (sscanf(name.c_str(), "thr=%u", &v) == 1) in.analog[0] = analog(v);
      else if (sscanf(name.c_str(), "brk=%u", &v) == 1) in.analog[1] = analog(v);
      else if (sscanf(name.c_str(), "bank=%u", &v) == 1) in.analog[2] = analog(v);
      else if (sscanf(name.c_str(), "rody=%u", &v) == 1) in.analog[3] = analog(v);
      else if (sscanf(name.c_str(), "reel=%u", &v) == 1) reel = v;
    }
  }
  in.system = m_testSwitch ? 0x80 : 0;
  // Start (button 1), Select Up and Down, service, and 500 GP's View (button
  // 9) and cabinet (button 10: set for the standard one)
  in.player = (start ? 0x02 : 0) | (down ? 0x10 : 0) | (up ? 0x20 : 0) | (service ? 0x40 : 0);
  if (fishing)
  {
    m_reelCount = uint16_t(m_reelCount + reel * kReelCountsPerFrame / 255);
    in.rotary[0] = m_reelCount;
  }
  else
    in.player |= (view ? 0x200 : 0) | 0x100;
  m_fca.SetInputs(in);
}

void CNamcoSystem23::RunFrame(void)
{
  UpdateInputs();
  // From the start of the frame to its end; the picture is made at the start
  // of vblank
  for (int line = 0; line < TOTAL_LINES; line++)
  {
    RunLine(line);
    if (line == VISIBLE_LINES - 1)
      MakeImage();
  }
  m_frameNumber++;
  MixAudio();
  if (getenv("SUPERMODEL_NAMCOSYSTEM23_LOG") && (m_frameNumber % 60) == 0)
    DebugLog("Namco System 23 frame %llu: PC=%08X causes=%02X sub=%d subPC=%06X\n", (unsigned long long) m_frameNumber, m_main.GetPC(), m_irqCause, m_subRunning ? 1 : 0, m_sub.CPU().GetPC());
  if (const char *trace = getenv("SUPERMODEL_NAMCOSYSTEM23_TRACE"))
  {
    unsigned frame = 0, count = 0;
    if (sscanf(trace, "%u:%u", &frame, &count) == 2 && m_frameNumber == frame)
      m_main.m_trace = int(count);
  }
  if (const char *trace = getenv("SUPERMODEL_NAMCOSYSTEM23_SUBTRACE"))
  {
    unsigned frame = 0, count = 0;
    if (sscanf(trace, "%u:%u", &frame, &count) == 2 && m_frameNumber == frame)
      m_sub.CPU().m_trace = int(count);
  }
  if (const char *regs = getenv("SUPERMODEL_NAMCOSYSTEM23_SUBREGS"))
  {
    unsigned frame = 0, count = 0;
    if (sscanf(regs, "%u:%u", &frame, &count) == 2 && m_frameNumber == frame)
      m_sub.m_logRegs = int(count);
  }
  WriteDump();
  RenderFrame();
}

/******************************************************************************
 The picture: the C404's background colour, the 3D (CNamcoSystem23Poly), then the
 C361's text layer and the C404's fade (MAME's screen_update,
 draw_text_layer and mix_text_layer; not its gamma, see the end).

 Text layer: 64 x 64 tiles of 16 x 16 pixels, 4 bits a pixel; tile codes at
 0681E000 (16 bits: palette 4, flip y 1, flip x 1, code 10), characters at
 06800000 (128 bytes each, the first pixel in the top 4 bits). Pen 15 is
 clear. Palette: pen n's red, green and blue at bytes 2n + 1 of the three
 0x10000-byte parts of the palette RAM.
******************************************************************************/

namespace
{
  inline uint8_t BEByte(const std::vector<uint32_t> &v, uint32_t a)
  {
    return uint8_t(v[a >> 2] >> (8 * (3 - (a & 3))));
  }
  inline uint16_t BEHalf(const std::vector<uint32_t> &v, uint32_t a)
  {
    return uint16_t(v[a >> 2] >> ((a & 2) ? 0 : 16));
  }
}

void CNamcoSystem23::MakeImage()
{
  const uint16_t *c404 = m_c404;
  const uint8_t fadeFlags = uint8_t(c404[0x1A]);
  const int fadeFactor = c404[0x19] & 0xFF;
  const int fadeR = c404[0x16] & 0xFF, fadeG = c404[0x17] & 0xFF, fadeB = c404[0x18] & 0xFF;
  const uint16_t palBase = uint16_t((c404[0x1B] << 8) & 0x7F00);
  const uint8_t layerFlags = uint8_t(c404[0x1F]);

  // background
  int bgR = c404[0x08] & 0xFF, bgG = c404[0x09] & 0xFF, bgB = c404[0x0A] & 0xFF;
  if ((fadeFlags & 1) && fadeFactor)
  {
    const int s1 = 0xFF - fadeFactor, s2 = 0x100 - s1;
    bgR = (bgR * s1 + fadeR * s2) >> 8;
    bgG = (bgG * s1 + fadeG * s2) >> 8;
    bgB = (bgB * s1 + fadeB * s2) >> 8;
  }
  m_bgColor = uint32_t((bgR << 16) | (bgG << 8) | bgB);
  const bool gpu = !m_softwareRender;
  if (gpu)
    std::fill(m_textLayer.begin(), m_textLayer.end(), 0);
  else
    std::fill(m_image.begin(), m_image.end(), m_bgColor);

  // the palette's colours
  for (uint32_t n = 0; n < 0x8000; n++)
    m_pens[n] = uint32_t((BEByte(m_paletteRAM, 2 * n + 1) << 16) | (BEByte(m_paletteRAM, 0x10000 + 2 * n + 1) << 8) | BEByte(m_paletteRAM, 0x20000 + 2 * n + 1));

  // 3D (on the GPU, its triangles and the stencil as it is now)
  if (m_gorgon)
    m_poly.SetFogBanks(m_czRAM, m_czAttr);
  else
  {
    const uint16_t *fogTable = &m_c412PCZ[(m_c412Control & 4) ? 0x100 : 0];
    m_poly.SetFog((m_c412Flags & 1) ? fogTable : nullptr);
  }
  if (gpu)
  {
    m_poly.SetWideExtension(m_render ? int(std::ceil(m_render->WideExtension())) : 0);
    m_poly.Render(nullptr, m_pens.data(), &m_gpuList);
    m_gpuStencil = m_c412SRAM;
  }
  else
    m_poly.Render(m_image.data(), m_pens.data());

  // text layer, over the 3D (MAME draws it under and over, by its priority
  // bitmap: the polygons always mark theirs for the text to go over them)
  if (layerFlags & 4)
  {
    const bool fade = (fadeFlags & 2) && fadeFactor;
    const int f = 0xFF - fadeFactor, finv = 0x100 - f;
    // the text's alpha (MAME's mix_text_layer): pens whose low 4 bits are the
    // alpha mask, or whose low 8 bits are from check12 to check13 (MAME
    // keeps the pen in 8 bits; Time Crisis II's "AREA 1 START" panel is pen
    // 0x0D of palette 0x7F00, with both checks at 0x0D)
    const int alphaFactor = c404[0x15] & 0xFF, alphaMask = c404[0x14] & 0xFF;
    const int check12 = c404[0x12] & 0xFF, check13 = c404[0x13] & 0xFF;
    const int af = 0xFF - alphaFactor, afinv = 0x100 - af;
    for (int y = 0; y < VISIBLE_LINES; y++)
    {
      const uint32_t sy = uint32_t(y + m_c361YScroll) & 0x3FF;
      const uint32_t tmy = (sy >> 4) & 0x3F, ty = sy & 15;
      // A scroll written during line n shows from line n + 8 (MAME's two
      // 4-line offsets); Time Crisis II's banner tears without it.
      // m_rowScroll[n] holds the value at the start of line n.
      const uint32_t scrollX = uint32_t(m_rowScroll[std::max(0, y - 7)] - 0x35C) & 0x3FF;
      uint32_t *dst = &m_image[size_t(y) * CNamcoSystem23Render::WIDTH];
      uint32_t *layer = &m_textLayer[size_t(y) * CNamcoSystem23Render::WIDTH];
      for (int x = 0; x < CNamcoSystem23Render::WIDTH; x++)
      {
        const uint32_t sx = (uint32_t(x) + scrollX) & 0x3FF;
        const uint16_t tile = BEHalf(m_textRAM, 0x1E000 + 2 * ((tmy << 6) | ((sx >> 4) & 0x3F)));
        const uint32_t row = (tile & 0x800) ? (15 - ty) : ty;
        const uint32_t col = (tile & 0x400) ? (15 - (sx & 15)) : (sx & 15);
        const uint32_t charAddr = (uint32_t(tile & 0x3FF) << 7) + row * 8 + (col >> 1);
        const uint8_t bits = BEByte(m_textRAM, charAddr);
        const uint8_t pen = (col & 1) ? (bits & 15) : (bits >> 4);
        if (pen == 15)
          continue;
        const uint32_t n = uint32_t(palBase | ((tile >> 12) << 4) | pen);
        int r = (m_pens[n] >> 16) & 0xFF, g = (m_pens[n] >> 8) & 0xFF, b = m_pens[n] & 0xFF;
        if (fade)
        {
          r = (r * f + fadeR * finv) >> 8;
          g = (g * f + fadeG * finv) >> 8;
          b = (b * f + fadeB * finv) >> 8;
        }
        const int pen8 = int(n & 0xFF);
        const bool alpha = alphaFactor && ((pen8 & 0xF) == alphaMask || (pen8 >= check12 && pen8 <= check13));
        if (gpu)
        {
          layer[x] = (uint32_t(alpha ? af : 0xFF) << 24) | uint32_t((r << 16) | (g << 8) | b);
          continue;
        }
        if (alpha)
        {
          const uint32_t d = dst[x];
          r = (r * af + int((d >> 16) & 0xFF) * afinv) >> 8;
          g = (g * af + int((d >> 8) & 0xFF) * afinv) >> 8;
          b = (b * af + int(d & 0xFF) * afinv) >> 8;
        }
        dst[x] = uint32_t((r << 16) | (g << 8) | b);
      }
    }
  }

  if (!gpu)
    m_poly.DrawSpritesOverText(m_image.data());

  // The C404's gamma RAM (06A08200-06A087FF), last, over everything (MAME's
  // screen update; see CNamcoSystem23Render::ApplyGamma, which does it on the GPU)
  if (!gpu)
  {
    const uint16_t *gamma = &c404[0x100];
    for (uint32_t &p : m_image)
      p = uint32_t((uint8_t(gamma[(p >> 16) & 0xFF]) << 16) | (uint8_t(gamma[0x100 + ((p >> 8) & 0xFF)]) << 8) | uint8_t(gamma[0x200 + (p & 0xFF)]));
  }
}

void CNamcoSystem23::WriteDump()
{
  // Debugging aid: "n:prefix" writes every n-th frame to prefix_<frame>.bmp
  const char *every = getenv("SUPERMODEL_NAMCOSYSTEM23_DUMP_EVERY");
  if (!every)
    return;
  unsigned n = 0;
  char prefix[1000] = { 0 };
  if (sscanf(every, "%u:%999s", &n, prefix) != 2 || !n || (m_frameNumber % n) != 0)
    return;
  if (const char *from = getenv("SUPERMODEL_NAMCOSYSTEM23_DUMP_FROM"))   // TEMP
    if (m_frameNumber < unsigned(atoi(from)))
      return;
  char file[1024];
  snprintf(file, sizeof(file), "%s_%05u.bmp", prefix, unsigned(m_frameNumber));
  if (!m_softwareRender)
  {
    // (the GPU's picture, at the output resolution)
    if (m_render)
      m_render->RequestDump(file);
    return;
  }
  if (FILE *fp = fopen(file, "wb"))
  {
    const int w = CNamcoSystem23Render::WIDTH, h = CNamcoSystem23Render::HEIGHT;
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
        const uint32_t c = m_image[size_t(y) * w + x];
        row[size_t(x) * 3 + 0] = uint8_t(c);
        row[size_t(x) * 3 + 1] = uint8_t(c >> 8);
        row[size_t(x) * 3 + 2] = uint8_t(c >> 16);
      }
      fwrite(row.data(), 1, row.size(), fp);
    }
    fclose(fp);
  }
}

void CNamcoSystem23::RenderFrame(void)
{
  if (BeginFrameVideo() && m_render)
  {
    if (m_softwareRender)
      m_render->DrawFrame(m_image.data());
    else
    {
      CNamcoSystem23Render::GPUFrame frame;
      frame.polygons = &m_gpuList;
      frame.bgColor = m_bgColor;
      frame.textLayer = m_textLayer.data();
      frame.pens = m_pens.data();
      frame.stencil = m_gpuStencil.empty() ? m_c412SRAM.data() : m_gpuStencil.data();
      frame.textile = m_textureROM.data();
      frame.textileSize = m_textureROM.size();
      frame.tilemap = &m_poly.GPUTilemap();
      frame.tileIdMask = m_poly.TileIdMask();
      frame.gamma = &m_c404[0x100];
      frame.spriteROM = m_spriteROM.data();
      frame.spriteROMSize = m_spriteROM.size();
      m_render->DrawFrame(frame);
    }
    if (m_superAA)
      m_superAA->Draw();
  }
  EndFrameVideo();
}

double CNamcoSystem23::GetNativeRefreshRateHz(void) const
{
  return FRAME_HZ;
}

void CNamcoSystem23::Reset(void)
{
  m_main.Reset();
  m_irqCause = 0;
  m_vblankActive = false;
  m_c361Line = 0;
  m_c361Armed = false;
  m_c417TestMode = false;
  m_c417Addr = 0;
  m_c417PointAddr = 0;
  m_c412Addr = m_c421Addr = 0;
  m_c412Control = 0;
  m_c412Flags = 0;
  m_c435DMAAddr = 0;
  m_c435DMASize = 0;
  m_c435DMAPos = 0;
  m_c435DMAEnd = 0;
  memset(m_spriteAttr, 0, sizeof(m_spriteAttr));
  m_spriteAttrIndex = 0;
  memset(m_czAttr, 0, sizeof(m_czAttr));
  memset(m_czRAM, 0, sizeof(m_czRAM));
  m_link.Reset();
  m_subRunning = false;
  m_sub.Reset();
  if (m_ioPresent)
    m_io.Reset();
  if (m_amcPresent)
  {
    m_amc.Reset();
    m_io.SetDownstream(true, false);
  }
  if (m_fcaPresent)
    m_fca.Reset();
  m_gmenBoard.Reset();
  m_restFrames = REST_FRAMES;
  std::fill(std::begin(m_raftPressure), std::end(m_raftPressure), uint16_t(0));
  m_raftLines = 0;
  m_ioOwed = 0;
  m_amcOwed = 0;
  m_c352.Reset();
  ResetAudio();
  m_poly.Reset();
  m_subOwed = 0;
  m_subPort8 = 0x02;
  m_subPortA = 0;
  m_subPortB = 0x50;
  UpdateIRQs();
}


/******************************************************************************
 Save states and NVRAM
******************************************************************************/

void CNamcoSystem23::SaveState(CBlockFile *SaveState)
{
  SaveState->NewBlock("Namco System 23", __FILE__);
  SaveState->Write(m_mainRAM.data(), uint32_t(m_mainRAM.size() * 4));
  SaveState->Write(m_sharedRAM.data(), uint32_t(m_sharedRAM.size() * 4));
  SaveState->Write(m_nvram.data(), uint32_t(m_nvram.size() * 4));
  SaveState->Write(m_textRAM.data(), uint32_t(m_textRAM.size() * 4));
  SaveState->Write(m_paletteRAM.data(), uint32_t(m_paletteRAM.size() * 4));
  SaveState->Write(m_c404);
  SaveState->Write(m_link.RAM(), 0x4000);
  SaveState->Write(m_irqCause);
  SaveState->Write(m_vblankActive);
  SaveState->Write(m_c361Line);
  SaveState->Write(m_c361Armed);
  SaveState->Write(m_c361XScroll);
  SaveState->Write(m_c361YScroll);
  SaveState->Write(m_subRunning);
  SaveState->Write(m_subOwed);
  SaveState->Write(m_subPort8);
  SaveState->Write(m_subPortA);
  SaveState->Write(m_subPortB);
  SaveState->Write(m_rtcCE);
  SaveState->Write(m_settingsCE);
  SaveState->Write(m_rtcBit);
  SaveState->Write(m_rtcRegs);
  SaveState->Write(m_settingsBit);
  SaveState->Write(m_settingsAddr);
  SaveState->Write(m_settingsValue);
  SaveState->Write(m_subTime);

  // The memories the games fill once, at the start of a race: without the
  // C412's SRAM (the stencil) 500 GP's marshal on the pit wall is all holes
  SaveState->Write(m_c417RAM.data(), uint32_t(m_c417RAM.size() * 2));
  SaveState->Write(m_c412SDRAMA.data(), uint32_t(m_c412SDRAMA.size() * 2));
  SaveState->Write(m_c412SDRAMB.data(), uint32_t(m_c412SDRAMB.size() * 2));
  SaveState->Write(m_c412SRAM.data(), uint32_t(m_c412SRAM.size() * 2));
  SaveState->Write(m_c412PCZ.data(), uint32_t(m_c412PCZ.size() * 2));
  SaveState->Write(m_c421DRAMA.data(), uint32_t(m_c421DRAMA.size() * 2));
  SaveState->Write(m_c421DRAMB.data(), uint32_t(m_c421DRAMB.size() * 2));
  SaveState->Write(m_c421SRAM.data(), uint32_t(m_c421SRAM.size() * 2));
  SaveState->Write(m_c412Addr);
  SaveState->Write(m_c421Addr);
  SaveState->Write(m_c417Addr);
  SaveState->Write(m_c417PointAddr);
  SaveState->Write(m_c417TestMode);
  SaveState->Write(m_c412Status);
  SaveState->Write(m_c412Control);
  SaveState->Write(m_c412Flags);
  SaveState->Write(m_reelCount);
  SaveState->Write(m_restFrames);
  SaveState->Write(m_raftPressure);
  SaveState->Write(m_raftLines);
  SaveState->Write(m_spriteAttr);
  SaveState->Write(m_spriteAttrIndex);
  SaveState->Write(m_czAttr);
  SaveState->Write(m_czRAM);
  SaveState->Write(m_c435DMAAddr);
  SaveState->Write(m_c435DMASize);
  SaveState->Write(m_c435DMAPos);
  SaveState->Write(m_c435DMAEnd);

  m_main.SaveState(SaveState, "Namco System 23 R4650");
  m_sub.SaveState(SaveState, "Namco System 23 H8/3002");
  if (m_ioPresent)
    m_io.SaveState(SaveState);
  if (m_amcPresent)
    m_amc.SaveState(SaveState);
  if (m_fcaPresent)
    m_fca.SaveState(SaveState);
  if (m_raceOn)
    m_gmenBoard.SaveState(SaveState);
  m_c352.SaveState(SaveState, "Namco System 23 C352");
  m_poly.SaveState(SaveState);
  m_link.SaveState(SaveState);
}

void CNamcoSystem23::LoadState(CBlockFile *SaveState)
{
  if (SaveState->FindBlock("Namco System 23") != Result::OKAY)
  {
    ErrorLog("Unable to load Namco System 23 state. Save state file is corrupt.");
    return;
  }
  SaveState->Read(m_mainRAM.data(), uint32_t(m_mainRAM.size() * 4));
  SaveState->Read(m_sharedRAM.data(), uint32_t(m_sharedRAM.size() * 4));
  SaveState->Read(m_nvram.data(), uint32_t(m_nvram.size() * 4));
  SaveState->Read(m_textRAM.data(), uint32_t(m_textRAM.size() * 4));
  SaveState->Read(m_paletteRAM.data(), uint32_t(m_paletteRAM.size() * 4));
  SaveState->Read(m_c404);
  SaveState->Read(m_link.RAM(), 0x4000);
  SaveState->Read(m_irqCause);
  SaveState->Read(m_vblankActive);
  SaveState->Read(m_c361Line);
  SaveState->Read(m_c361Armed);
  SaveState->Read(m_c361XScroll);
  SaveState->Read(m_c361YScroll);
  SaveState->Read(m_subRunning);
  SaveState->Read(m_subOwed);
  SaveState->Read(m_subPort8);
  SaveState->Read(m_subPortA);
  SaveState->Read(m_subPortB);
  SaveState->Read(m_rtcCE);
  SaveState->Read(m_settingsCE);
  SaveState->Read(m_rtcBit);
  SaveState->Read(m_rtcRegs);
  SaveState->Read(m_settingsBit);
  SaveState->Read(m_settingsAddr);
  SaveState->Read(m_settingsValue);
  SaveState->Read(m_subTime);
  SaveState->Read(m_c417RAM.data(), uint32_t(m_c417RAM.size() * 2));
  SaveState->Read(m_c412SDRAMA.data(), uint32_t(m_c412SDRAMA.size() * 2));
  SaveState->Read(m_c412SDRAMB.data(), uint32_t(m_c412SDRAMB.size() * 2));
  SaveState->Read(m_c412SRAM.data(), uint32_t(m_c412SRAM.size() * 2));
  SaveState->Read(m_c412PCZ.data(), uint32_t(m_c412PCZ.size() * 2));
  SaveState->Read(m_c421DRAMA.data(), uint32_t(m_c421DRAMA.size() * 2));
  SaveState->Read(m_c421DRAMB.data(), uint32_t(m_c421DRAMB.size() * 2));
  SaveState->Read(m_c421SRAM.data(), uint32_t(m_c421SRAM.size() * 2));
  SaveState->Read(m_c412Addr);
  SaveState->Read(m_c421Addr);
  SaveState->Read(m_c417Addr);
  SaveState->Read(m_c417PointAddr);
  SaveState->Read(m_c417TestMode);
  SaveState->Read(m_c412Status);
  SaveState->Read(m_c412Control);
  SaveState->Read(m_c412Flags);
  SaveState->Read(m_reelCount);
  SaveState->Read(m_restFrames);
  SaveState->Read(m_raftPressure);
  SaveState->Read(m_raftLines);
  SaveState->Read(m_spriteAttr);
  SaveState->Read(m_spriteAttrIndex);
  SaveState->Read(m_czAttr);
  SaveState->Read(m_czRAM);
  SaveState->Read(m_c435DMAAddr);
  SaveState->Read(m_c435DMASize);
  SaveState->Read(m_c435DMAPos);
  SaveState->Read(m_c435DMAEnd);

  m_main.LoadState(SaveState, "Namco System 23 R4650");
  m_sub.LoadState(SaveState, "Namco System 23 H8/3002");
  if (m_ioPresent)
    m_io.LoadState(SaveState);
  if (m_amcPresent)
  {
    m_amc.LoadState(SaveState);
    m_io.SetDownstream(true, m_amc.SenseInitialized());
  }
  if (m_fcaPresent)
    m_fca.LoadState(SaveState);
  if (m_raceOn)
    m_gmenBoard.LoadState(SaveState);
  m_c352.LoadState(SaveState, "Namco System 23 C352");
  ResetAudio();
  m_poly.LoadState(SaveState);
  m_link.LoadState(SaveState);
  UpdateIRQs();
}

void CNamcoSystem23::SaveNVRAM(CBlockFile *NVRAM)
{
  NVRAM->NewBlock("Namco System 23 NVRAM", __FILE__);
  NVRAM->Write(m_nvram.data(), uint32_t(m_nvram.size() * 4));
}

void CNamcoSystem23::LoadNVRAM(CBlockFile *NVRAM)
{
  if (NVRAM->FindBlock("Namco System 23 NVRAM") != Result::OKAY)
    return;
  NVRAM->Read(m_nvram.data(), uint32_t(m_nvram.size() * 4));
}

void CNamcoSystem23::ClearNVRAM(void)
{
  if (m_defaultNVRAM.size() == m_nvram.size())
    m_nvram = m_defaultNVRAM;
  else
    std::fill(m_nvram.begin(), m_nvram.end(), 0u);
}


/******************************************************************************
 Initialization
******************************************************************************/

void CNamcoSystem23::AttachRenderers(IRender2D *Render2DPtr, IRender3D *Render3DPtr, SuperAA *superAA)
{
  (void) Render3DPtr;
  m_render = dynamic_cast<CNamcoSystem23Render *>(Render2DPtr);
  m_superAA = superAA;
  if (!m_render)
    ErrorLog("Namco System 23: no renderer for it. Nothing will be drawn.");
  else
  {
    m_render->SetWideScreen(m_config["WideScreen"].ValueAsDefault<bool>(false));
    // Transparency: 0 Original, 1 Moire. Blend (2) is Original: the half
    // blend covers every other pixel, so overlapping pieces (500 GP's bike
    // shadows) must not darken each other
    m_render->SetNativeCheckerboard(m_config["Transparency"].ValueAsDefault<int>(0) == 1);
  }
}

bool CNamcoSystem23::LoadROMs(const ROMSet &rom_set)
{
  auto load = [&](const char *region, std::vector<uint8_t> &dest, size_t size, bool required, uint8_t fill = 0) -> bool
  {
    dest.assign(size, fill);
    ROM rom = rom_set.GetROM(region);
    if (!rom.size)
    {
      if (required)
        ErrorLog("Namco System 23: ROM region '%s' is missing.", region);
      return !required;
    }
    rom.CopyTo(dest.data(), std::min(rom.size, size));
    return true;
  };
  // (big-endian bytes to native words)
  auto words = [](const std::vector<uint8_t> &bytes, std::vector<uint32_t> &dest)
  {
    dest.resize(bytes.size() / 4);
    for (size_t i = 0; i < dest.size(); i++)
      dest[i] = BE32(&bytes[i * 4]);
  };
  std::vector<uint8_t> program, data, point;
  if (!load("maincpu", program, m_evo2 ? 0x800000 : 0x400000, true)
      || !load("data", data, 0x2000000, true)
      || !load("subcpu", m_subROM, 0x80000, true)
      || !load("c352", m_c352ROM, 0x1000000, true)
      || !load("textile", m_textureROM, 0x2000000, true, 0xFF)
      || !load("textilemapl", m_tilemapLROM, 0x400000, true)
      || !load("textilemaph", m_tilemapHROM, 0x200000, true)
      || !load("pointrom", point, 0x2000000, true)
      || (m_gorgon && !load("sprites", m_spriteROM, 0x1000000, true, 0xFF)))
    return false;
  // (the texture tilemap's size sets the tile ids' mask, as in MAME)
  if (const size_t n = rom_set.GetROM("textilemapl").size; n && n < m_tilemapLROM.size())
    m_tilemapLROM.resize(n);
  // The JVS I/O board: the gun games' TSS-I/O, Downhill Bikers' ASCA-3 (MAME's
  // namco_asca3: the bike's handlebar and pedal), 500 GP's and
  // Angler King's FCA-1 (at the packet level, needing no ROM), else an ASCA-3A (MAME's
  // namco_asca3a, Panic Park's; Final Furlong's ASCA-1 has fewer inputs)
  const bool tssio = (m_game.inputs & Game::INPUT_GUN1) != 0;
  m_asca3 = m_game.name == "downhill" || m_game.parent == "downhill";
  m_fcaPresent = !tssio && !m_asca3 && !m_gmen && !m_motocross && (m_game.inputs & (Game::INPUT_VEHICLE | Game::INPUT_FISHING)) != 0;
  // (Crisis Zone's CSZ1 MIU-I/O: a TSS-I/O with its own program)
  // (Gunmen Wars and Race On! have an ASCA-5. Without its program they get the
  // ASCA-3A's: the same hardware, and Namco's own test board for all of these
  // games, the ASCA-4A, is an ASCA-3A but for the ROM's package)
  const bool asca5 = m_gmen && !m_horse && rom_set.GetROM("asca5").size;
  const char *ioRegion = asca5 ? "asca5" : tssio ? (m_evo2 ? "csz1" : "tssio") : m_asca3 ? "asca3" : m_gorgon ? "asca1" : "asca3a";
  m_jvsLog = getenv("SUPERMODEL_NAMCOSYSTEM23_JVSLOG") != nullptr;
  if (m_fcaPresent)
    m_fca.Init(&m_ioHost);
  else
  {
    load(ioRegion, m_ioROM, 0x40000, false);
    if (!rom_set.GetROM(ioRegion).size)
    {
      if (tssio && m_evo2)
        ErrorLog("Namco System 23: the CSZ1 I/O board's program (csz1prg0a.8f in namco_csz1.zip) is missing. There will be no controls.");
      else if (tssio)
        ErrorLog("Namco System 23: the TSS-I/O board's program (tssioprog.ic3 in namco_tssio.zip) is missing. There will be no controls.");
      else if (m_asca3)
        ErrorLog("Namco System 23: the ASCA-3 I/O board's program (asc3_io-c.ic14 in namco_asca3.zip) is missing. There will be no controls.");
      else if (m_gorgon)
        ErrorLog("Namco System 22.5: the ASCA-1 I/O board's program (asc1_io-a.ic13 in namco_asca1.zip) is missing. There will be no controls.");
      else
        ErrorLog("Namco System 23: the ASCA-3A I/O board's program (asca-3a.ic14 in namco_asca3a.zip) is missing. There will be no controls.");
    }
    else
    {
      m_ioPresent = true;
      if (const char *n = getenv("SUPERMODEL_NAMCOSYSTEM23_IOREGS"))
        m_io.Chip().m_logRegs = atoi(n);
      m_io.Init(&m_ioHost, tssio ? CNamcoTSSIO::Board::TSSIO : m_asca3 ? CNamcoTSSIO::Board::ASCA3 : m_gorgon ? CNamcoTSSIO::Board::ASCA1 : CNamcoTSSIO::Board::ASCA3A, m_ioROM.data(), m_ioROM.size());
    }
  }
  // Motocross Go!'s second I/O board, the AMC
  if (m_motocross && load("amc", m_amcROM, 0x20000, true))
  {
    m_amcPresent = true;
    m_amc.Init(&m_amcHost, m_amcROM.data(), m_amcROM.size());
  }
  // The link: the C422, System 22's C139 (the same buffer and registers; the
  // games drive it as System 22's do). To the next machine with the network
  // on (the Network options, as System 22's); without it nothing is received,
  // as a cabinet with no link cable.
  m_linkRight = m_config["NamcoSystem23LinkRight"].ValueAsDefault<bool>(false);
  if (m_server)
    m_link.Init(m_server, m_gorgon ? LinkTypes::System225Link : LinkTypes::System23Link, m_config["AddressOut"].ValueAs<std::string>(), uint16_t(m_config["PortOut"].ValueAs<unsigned>()),
                m_config["NetFrameSync"].ValueAsDefault<bool>(true));
  // A default NVRAM (MAME's "nvram" region: its memory as is, 32-bit
  // little-endian words)
  m_defaultNVRAM.clear();
  if (ROM rom = rom_set.GetROM("nvram"); rom.size)
  {
    std::vector<uint8_t> bytes(0x10000, 0);
    rom.CopyTo(bytes.data(), std::min<size_t>(rom.size, bytes.size()));
    m_defaultNVRAM.resize(bytes.size() / 4);
    for (size_t i = 0; i < m_defaultNVRAM.size(); i++)
      m_defaultNVRAM[i] = uint32_t(bytes[4 * i]) | (uint32_t(bytes[4 * i + 1]) << 8) | (uint32_t(bytes[4 * i + 2]) << 16) | (uint32_t(bytes[4 * i + 3]) << 24);
  }
  // (Evolution 2's program: MAME's ROM_LOAD16_WORD_SWAP)
  if (m_evo2)
    for (size_t i = 0; i + 1 < program.size(); i += 2)
      std::swap(program[i], program[i + 1]);
  words(program, m_programROM);
  words(data, m_dataROM);
  // (the point ROM: MAME's ROM_LOAD32_WORD_SWAP, each 16-bit half byte-swapped)
  for (size_t i = 0; i + 1 < point.size(); i += 2)
    std::swap(point[i], point[i + 1]);
  words(point, m_pointROM);
  // (the sub CPU's program: MAME's ROM_LOAD16_WORD_SWAP)
  for (size_t i = 0; i + 1 < m_subROM.size(); i += 2)
    std::swap(m_subROM[i], m_subROM[i + 1]);
  return true;
}

Result CNamcoSystem23::Init(const Game &game, const ROMSet &rom_set)
{
  m_game = game;
  m_evo2 = game.stepping == Game::Stepping::NAMCOSYSTEM23_EVO2;
  auto isGame = [&game](const char *name)
  {
    return game.name == name || game.parent == name;
  };
  m_raceOn = isGame("raceon");
  m_motocross = isGame("motoxgo");
  m_gmen = m_raceOn || isGame("gunwars") || isGame("finfurl2");
  m_gorgon = game.stepping == Game::Stepping::NAMCOSYSTEM22_5;
  m_raft = isGame("rapidrvr");
  m_horse = (m_gorgon && !m_raft) || isGame("finfurl2");
  // (MAME: Crisis Zone's BUSCLOCK * 6, System 22.5's * 4)
  m_mainClock = m_evo2 ? 16934400 * 2 * 6 : m_gorgon ? 16934400 * 2 * 4 : MAIN_CLOCK;
  if (!LoadROMs(rom_set))
    return Result::FAIL;

  m_mainRAM.assign(0x1000000 / 4, 0);
  m_sharedRAM.assign(0x10000 / 4, 0);
  m_nvram.assign(0x10000 / 4, 0);
  m_textRAM.assign(0x20000 / 4, 0);
  m_paletteRAM.assign(0x30000 / 4, 0);
  m_c417RAM.assign(0x10000, 0);
  m_c412SDRAMA.assign(0x100000, 0);
  m_c412SDRAMB.assign(0x100000, 0);
  m_c412SRAM.assign(0x20000, 0);
  m_c412PCZ.assign(0x200, 0);
  m_c421DRAMA.assign(0x40000, 0);
  m_c421DRAMB.assign(0x40000, 0);
  m_c421SRAM.assign(0x8000, 0);
  m_image.assign(size_t(CNamcoSystem23Render::WIDTH) * CNamcoSystem23Render::HEIGHT, 0);
  m_textLayer.assign(size_t(CNamcoSystem23Render::WIDTH) * CNamcoSystem23Render::HEIGHT, 0);
  m_softwareRender = m_config["SoftwareRendering"].ValueAsDefault<bool>(false);

  m_main.Init(&m_mainBus);
  // (Evolution 2: 29-bit addresses, all but the main RAM 0x10000000 up, the
  // program ROM 8 MB at 0x1F800000)
  const uint32_t up = m_evo2 ? 0x10000000 : 0;
  m_main.SetAddrMask(m_evo2 ? 0x1FFFFFFF : 0x0FFFFFFF);
  m_main.MapFast(0x00000000, 0x1000000, m_mainRAM.data(), true);
  m_main.MapFast(up + 0x04400000, 0x10000, m_sharedRAM.data(), true);
  if (m_gorgon)
  {
    m_main.MapFast(0x06110000, 0x30000, m_paletteRAM.data(), true);
    m_main.MapFast(0x06400000, 0x20000, m_textRAM.data(), true);
    m_main.MapFast(0x08000000, 0x800000, m_dataROM.data(), false);
    m_main.MapFast(0x0C000000, 0x10000, m_nvram.data(), true);
  }
  else
  {
    m_main.MapFast(up + 0x06000000, 0x10000, m_nvram.data(), true);
    m_main.MapFast(up + 0x06800000, 0x20000, m_textRAM.data(), true);
    m_main.MapFast(up + 0x06A10000, 0x30000, m_paletteRAM.data(), true);
    m_main.MapFast(up + 0x08000000, 0x1000000, m_dataROM.data(), false);
    m_main.MapFast(up + 0x09000000, 0x1000000, m_dataROM.data(), false);
    m_main.MapFast(up + 0x0A000000, 0x1000000, m_dataROM.data() + 0x1000000 / 4, false);
    m_main.MapFast(up + 0x0B000000, 0x1000000, m_dataROM.data() + 0x1000000 / 4, false);
  }
  if (m_evo2)
    m_main.MapFast(0x1F800000, 0x800000, m_programROM.data(), false);
  else
    m_main.MapFast(0x0FC00000, 0x400000, m_programROM.data(), false);

  // the sub CPU; SCI0's external clock is MAME's JVSCLOCK / 8 (16 times 115200 bit/s)
  m_sub.Init(&m_subHost);
  m_sub.SetSCIExternalClock(0, double(SUB_CLOCK) / (14745600.0 / 8.0));
  m_c352.SetROM(m_c352ROM.data(), m_c352ROM.size());
  m_outL.assign(MAX_SAMPLES_PER_FRAME, 0.0f);
  m_outR.assign(MAX_SAMPLES_PER_FRAME, 0.0f);
  m_outRL.assign(MAX_SAMPLES_PER_FRAME, 0.0f);
  m_outRR.assign(MAX_SAMPLES_PER_FRAME, 0.0f);
  m_pens.assign(0x8000, 0);
  m_poly.Init(&m_polyHost, m_pointROM.data(), m_pointROM.size(), m_textureROM.data(), m_textureROM.size(),
              m_tilemapLROM.data(), m_tilemapLROM.size(), m_tilemapHROM.data(), m_tilemapHROM.size(),
              m_c412SRAM.data(), m_c404);
  if (m_gorgon)
    m_poly.InitSprites(m_spriteROM.data(), m_spriteROM.size(), &m_spriteAttr[0][0]);

  ClearNVRAM();
  Reset();
  return Result::OKAY;
}

CNamcoSystem23::CNamcoSystem23(Util::Config::Node &config, CInputs *inputs, COutputs *outputs, std::shared_ptr<CNetServer> server)
  : m_config(config),
    m_inputs(inputs),
    m_outputs(outputs),
    m_server(server)
{
}

CNamcoSystem23::~CNamcoSystem23(void)
{
}
