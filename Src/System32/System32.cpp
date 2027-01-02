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
 * System32.cpp
 *
 * Sega System 32 system board. See System32.h.
 *
 * Based on original work by Aaron Giles in MAME. Portions Copyright (c) Aaron
 * Giles, used under the BSD 3-Clause License: see Docs/README.txt.
 *
 * Ported to Supermodel from MAME (src/mame/sega/segas32.cpp, segas32.h,
 * segas32_v.cpp, 315_5296.cpp, src/devices/machine/msm6253.cpp).
 *
 * Memory map (V60, 24-bit addresses, little-endian 16-bit bus):
 *
 *  000000-1FFFFF   ROM
 *  200000-2FFFFF   work RAM (64 KB, mirrored)
 *  300000-3FFFFF   video RAM (128 KB, mirrored): tilemaps, text, registers at 31FF00
 *  400000-4FFFFF   sprite RAM (128 KB, mirrored)
 *  500000-5FFFFF   sprite control (low byte of each word, 8 registers)
 *  600000-60FFFF   palette RAM (mirrored with the mixer in 600000-6FFFFF)
 *  610000-61007F   mixer control
 *  700000-7FFFFF   RAM shared with the sound Z80 (8 KB, mirrored)
 *  800000-801003   communication board
 *  810000-810FFF   dual-board games: RAM shared by the two boards (4 KB)
 *  818000-818003   dual-board games: which board (0 the main board, 1 the sub board)
 *  A00000-A00007   Air Rescue's DSP board (main board: simulated, as MAME)
 *  C00000-C0001F   315-5296 I/O chip (low byte of each word, mirrored to CFFFFF)
 *  C00050-C00057   MSM6253 A/D converter (analog boards)
 *  C00040-C00057   three uPD4701A trackball counters (trackball board: SegaSonic)
 *  D00000-D0000F   interrupt controller and timers (mirrored to D7FFFF)
 *  D80000-DFFFFF   random number generator
 *  F00000-FFFFFF   ROM (the first MB, mirrored)
 *
 * Sound Z80 (memory): 0000-9FFF ROM, A000-BFFF banked ROM, C000-DFFF RF5C68,
 * E000-FFFF shared RAM. (I/O): 80-8F YM3438 #1, 90-9F YM3438 #2, A0/B0 bank,
 * C0-CF interrupt acknowledge / V60 interrupt, D0-D7 interrupt routing, F1.
 *
 * ROM regions (Games.xml), MAME's region layouts:
 *  maincpu     2 MB    V60 (byte 0 = little-endian low byte)
 *  maincpu_data        16-bit data ROMs, placed at maincpu 100000
 *  soundcpu    4 MB    Z80
 *  tiles       4 MB
 *  sprites     16 MB
 *
 * Timing: the V60 runs at 32.2159 MHz / 2, the Z80 and the YM3438s at
 * 32.2159 MHz / 4. 262 lines at 60 Hz, 224 visible; the vblank interrupt at
 * line 224, the end of vblank interrupt at line 0, and the automatic sprite
 * rendering 50 us after that.
 *
 * System Multi 32 (segas32.cpp multi32_map, sega_multi32_analog_state): a V70
 * at 40 MHz / 2, the Z80 and the YM3438 at 32 MHz / 4, a MultiPCM at
 * 40 MHz / 4, and two screens. Its differences from the map above:
 *
 *  200000-2FFFFF   work RAM (128 KB, mirrored)
 *  600000-67FFFF   palette RAM and mixer of screen 0 (mirrored)
 *  680000-6FFFFF   palette RAM and mixer of screen 1
 *  C00060          A/D bank: channels 2 and 3 from the first or second player
 *  C80000-C8001F   the second 315-5296 I/O chip (screen 1: player 2, the EEPROM)
 *  A00000-AFFFFF   (nothing)
 *
 * Its Z80: C000-DFFF the MultiPCM; I/O 80-8F the YM3438, B0 the MultiPCM's
 * sample banks.
 */

#include "Model1/YM3438.h"
#include "System32/System32.h"
#include "ROMSet.h"
#include "BlockFile.h"
#include "Inputs/Inputs.h"
#include "OSD/Logger.h"
#include "Graphics/SuperAA.h"
#include "OSD/Video.h"
#include "OSD/Audio.h"
#include "OSD/Outputs.h"
#include "OSD/RefreshRate.h"
#include "Sound/MultiPCM.h"
#include "Util/MemoryDump.h"
#include "Util/Format.h"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <iostream>
#include <set>

namespace
{
  constexpr double MAIN_CLOCK = 32215900.0;
  constexpr double MULTI32_MAIN_CLOCK = 32000000.0;   // the Multi 32's: the Z80, the YM3438 and timer 0
  constexpr double MULTI32_CLOCK = 40000000.0;        // the V70 (/ 2) and the MultiPCM (/ 4)
  constexpr double V25_HZ = 10000000.0;       // the protection CPU (Golden Axe 2)
  constexpr int TOTAL_LINES = 262;
  constexpr int VBLANK_LINE = 224;
  constexpr double FRAME_HZ = 60.0;
  constexpr int SLICES_PER_LINE = 4;          // V60 / Z80 interleave
  constexpr double SLICES_PER_SECOND = FRAME_HZ * TOTAL_LINES * SLICES_PER_LINE;   // (a whole number)

  constexpr int MAIN_IRQ_VBSTART = 0;
  constexpr int MAIN_IRQ_VBSTOP  = 1;
  constexpr int MAIN_IRQ_SOUND   = 2;
  constexpr int MAIN_IRQ_TIMER0  = 3;
  constexpr int MAIN_IRQ_TIMER1  = 4;

  constexpr int SOUND_IRQ_YM3438 = 0;
  constexpr int SOUND_IRQ_V60    = 1;

  CSystem32 *s_boards[2] = {};    // for the Z80's static interrupt callback (two: the dual-board games)

  inline bool BIT(unsigned v, unsigned n) { return ((v >> n) & 1) != 0; }

  // Golden Axe 2's V25: its opcode decryption table (MAME segas32_m.cpp,
  // license BSD-3-Clause, copyright holders Aaron Giles)
  #define xxxx 0x00
  const uint8_t s_ga2OpcodeTable[256] =
  {
    xxxx,xxxx,0xEA,xxxx,xxxx,0x8B,xxxx,xxxx,xxxx,xxxx,xxxx,xxxx,xxxx,xxxx,xxxx,xxxx,
    xxxx,xxxx,xxxx,xxxx,xxxx,xxxx,xxxx,xxxx,xxxx,xxxx,xxxx,xxxx,xxxx,xxxx,xxxx,0xFA,
    xxxx,xxxx,xxxx,xxxx,xxxx,xxxx,xxxx,xxxx,xxxx,xxxx,0x3B,xxxx,0x49,xxxx,xxxx,xxxx,
    xxxx,xxxx,xxxx,xxxx,xxxx,0xE8,xxxx,xxxx,0x75,xxxx,xxxx,xxxx,xxxx,0x3A,xxxx,xxxx,
    xxxx,xxxx,xxxx,xxxx,0x8D,xxxx,xxxx,xxxx,xxxx,xxxx,xxxx,xxxx,0xBF,xxxx,0x88,xxxx,
    xxxx,xxxx,xxxx,0x81,xxxx,xxxx,xxxx,xxxx,xxxx,xxxx,xxxx,xxxx,xxxx,xxxx,xxxx,xxxx,
    xxxx,xxxx,xxxx,xxxx,xxxx,xxxx,xxxx,xxxx,xxxx,xxxx,xxxx,xxxx,xxxx,xxxx,xxxx,xxxx,
    0x02,xxxx,xxxx,xxxx,xxxx,xxxx,xxxx,xxxx,xxxx,xxxx,xxxx,xxxx,xxxx,xxxx,xxxx,0xBC,
    xxxx,xxxx,xxxx,0x8A,xxxx,xxxx,xxxx,xxxx,xxxx,xxxx,0x83,xxxx,xxxx,xxxx,xxxx,xxxx,
    xxxx,xxxx,xxxx,xxxx,xxxx,xxxx,xxxx,xxxx,xxxx,xxxx,xxxx,xxxx,xxxx,0xB8,0x26,xxxx,
    xxxx,xxxx,xxxx,xxxx,xxxx,xxxx,xxxx,xxxx,xxxx,xxxx,xxxx,xxxx,xxxx,0xB5,xxxx,0xEB,
    xxxx,xxxx,xxxx,xxxx,xxxx,xxxx,xxxx,xxxx,xxxx,xxxx,xxxx,0xB2,xxxx,xxxx,xxxx,xxxx,
    xxxx,xxxx,xxxx,0xC3,xxxx,xxxx,xxxx,xxxx,xxxx,xxxx,xxxx,xxxx,xxxx,xxxx,xxxx,xxxx,
    xxxx,xxxx,xxxx,xxxx,xxxx,xxxx,xxxx,xxxx,0xB9,0xBB,xxxx,0x43,xxxx,xxxx,xxxx,xxxx,
    xxxx,xxxx,xxxx,xxxx,xxxx,xxxx,xxxx,xxxx,xxxx,xxxx,xxxx,xxxx,xxxx,xxxx,xxxx,xxxx,
    xxxx,xxxx,0x8E,xxxx,xxxx,xxxx,xxxx,xxxx,xxxx,xxxx,xxxx,0xBE,xxxx,0x80,xxxx,xxxx
  };

  // Arabian Fight's (MAME's arf_opcode_table)
  const uint8_t s_arfOpcodeTable[256] =
  {
    xxxx,xxxx,0x43,xxxx,xxxx,xxxx,0x83,xxxx,xxxx,xxxx,0xEA,xxxx,xxxx,0xBC,0x73,xxxx,
    xxxx,xxxx,xxxx,xxxx,xxxx,xxxx,xxxx,xxxx,xxxx,xxxx,xxxx,xxxx,xxxx,xxxx,xxxx,xxxx,
    0x3A,xxxx,xxxx,0xBE,xxxx,xxxx,xxxx,xxxx,xxxx,xxxx,xxxx,xxxx,xxxx,xxxx,0x80,xxxx,
    xxxx,0xB5,xxxx,xxxx,xxxx,xxxx,xxxx,0x26,xxxx,xxxx,xxxx,xxxx,xxxx,xxxx,xxxx,xxxx,
    xxxx,xxxx,xxxx,xxxx,xxxx,xxxx,xxxx,xxxx,xxxx,xxxx,xxxx,0xE8,0x8D,xxxx,0x8B,xxxx,
    xxxx,xxxx,xxxx,0xFA,xxxx,0x8A,xxxx,xxxx,xxxx,xxxx,xxxx,xxxx,xxxx,xxxx,xxxx,xxxx,
    xxxx,xxxx,xxxx,xxxx,xxxx,xxxx,xxxx,xxxx,xxxx,xxxx,xxxx,xxxx,xxxx,xxxx,xxxx,xxxx,
    xxxx,xxxx,xxxx,xxxx,xxxx,xxxx,xxxx,0xBA,0x88,xxxx,xxxx,xxxx,xxxx,xxxx,xxxx,xxxx,
    xxxx,xxxx,xxxx,xxxx,xxxx,xxxx,xxxx,xxxx,xxxx,xxxx,xxxx,xxxx,xxxx,xxxx,xxxx,xxxx,
    xxxx,xxxx,xxxx,xxxx,xxxx,xxxx,xxxx,0xBB,xxxx,xxxx,xxxx,xxxx,xxxx,xxxx,xxxx,xxxx,
    xxxx,xxxx,xxxx,xxxx,xxxx,xxxx,xxxx,xxxx,xxxx,xxxx,xxxx,xxxx,xxxx,0x75,xxxx,0xBF,
    xxxx,xxxx,xxxx,xxxx,xxxx,xxxx,xxxx,xxxx,0x03,0x3B,0x8E,0x74,xxxx,xxxx,0x81,xxxx,
    xxxx,xxxx,xxxx,0xC3,xxxx,xxxx,xxxx,xxxx,xxxx,xxxx,xxxx,xxxx,xxxx,xxxx,xxxx,xxxx,
    xxxx,xxxx,xxxx,xxxx,xxxx,xxxx,xxxx,0xB9,0xB2,xxxx,xxxx,xxxx,xxxx,0x49,xxxx,xxxx,
    xxxx,xxxx,xxxx,xxxx,xxxx,xxxx,xxxx,xxxx,0xEB,xxxx,xxxx,xxxx,xxxx,xxxx,xxxx,xxxx,
    xxxx,xxxx,xxxx,xxxx,xxxx,xxxx,xxxx,xxxx,xxxx,xxxx,xxxx,xxxx,xxxx,xxxx,0x02,0xB8
  };
  #undef xxxx

  // the V25 ROM's address lines, as MAME's bitswap<16>(i, 14, 11, 15, 12, 13,
  // 4, 3, 7, 5, 10, 2, 8, 9, 6, 1, 0)
  unsigned UnscrambleV25Address(unsigned i)
  {
    static const unsigned char from[16] = { 14, 11, 15, 12, 13, 4, 3, 7, 5, 10, 2, 8, 9, 6, 1, 0 };
    unsigned a = 0;
    for (int b = 0; b < 16; b++)
      a |= ((i >> from[b]) & 1) << (15 - b);
    return a;
  }
}


/******************************************************************************
 Interrupt controller (segas32.cpp)
******************************************************************************/

void CSystem32::UpdateIRQState()
{
  const uint8_t effirq = m_v60IRQControl[7] & ~m_v60IRQControl[6] & 0x1F;
  m_v60.SetIRQLine(effirq != 0);
}

void CSystem32::SignalV60IRQ(int which)
{
  if (which >= 0 && which < 5)
    m_v60IRQControl[7] |= 1 << which;
  UpdateIRQState();
}

int CSystem32::IRQAcknowledge()
{
  const uint8_t effirq = m_v60IRQControl[7] & ~m_v60IRQControl[6] & 0x1F;
  for (int vector = 0; vector < 5; vector++)
    if (BIT(effirq, vector))
      return m_v60IRQControl[vector];
  return 0;
}

uint8_t CSystem32::IntControlRead(unsigned offset)
{
  // MAME: all F's (the timer count down values at 8 and 10 aren't emulated)
  (void) offset;
  return 0xFF;
}

void CSystem32::IntControlWrite(unsigned offset, uint8_t data)
{
  switch (offset)
  {
  case 0: case 1: case 2: case 3: case 4:   // vectors
  case 5:                                   // unknown
    m_v60IRQControl[offset] = data;
    break;
  case 6:   // mask
    m_v60IRQControl[offset] = data;
    UpdateIRQState();
    break;
  case 7:   // acknowledge
    m_v60IRQControl[offset] &= data;
    UpdateIRQState();
    break;
  case 8: case 9:   // timer 0 count: 0x800 x count ticks of the main clock / 2 (System 32: the V60 clock)
  {
    m_v60IRQControl[offset] = data;
    const uint16_t duration = m_v60IRQControl[8] | ((m_v60IRQControl[9] << 8) & 0xF00);
    if (duration)   // (whole cycles, as MAME runs the CPU up to a timer; from now: RunTimers() takes off
                    // the whole Run(), cycles before this write too)
      m_timer[0] = int64_t(double(0x800 * duration) * m_v60Hz / m_timer0Hz) + std::max(m_v60.GetRunCycles(), 0);
    break;
  }
  case 10: case 11: // timer 1 count: 0x100 x count ticks of 50 MHz / 16
  {
    m_v60IRQControl[offset] = data;
    const uint16_t duration = m_v60IRQControl[10] | ((m_v60IRQControl[11] << 8) & 0xF00);
    if (duration)
      m_timer[1] = int64_t(double(0x100 * duration) * m_v60Hz / (50000000.0 / 16)) + std::max(m_v60.GetRunCycles(), 0);
    break;
  }
  case 12: case 13: case 14: case 15:   // signal an IRQ to the sound CPU
    SignalSoundIRQ(SOUND_IRQ_V60);
    break;
  }
}

void CSystem32::RunTimers(int v60Cycles)
{
  for (int i = 0; i < 2; i++)
  {
    if (m_timer[i] < 0)
      continue;
    m_timer[i] -= v60Cycles;
    if (m_timer[i] <= 0)
    {
      m_timer[i] = -1;
      SignalV60IRQ(i == 0 ? MAIN_IRQ_TIMER0 : MAIN_IRQ_TIMER1);
    }
  }
}


/******************************************************************************
 315-5296 I/O chip, A/D converter
******************************************************************************/

uint8_t CSystem32::IOPortInput(int chip, unsigned port)
{
  switch (port)
  {
  case 0: case 1: case 2: case 4:
    return m_inputPorts[chip][port];
  case 5:   // SERVICE34_A (and the Multi 32's SERVICE34_B): bit 7 is the EEPROM's data out
    return (m_inputPorts[chip][5] & 0x7F) | (m_eeprom.Read() ? 0x80 : 0x00);
  default:
    return 0xFF;
  }
}

void CSystem32::IOPortOutput(int chip, unsigned port, uint8_t data)
{
  switch (port)
  {
  case 3:   // D: coin counters; System 32: EEPROM (DI bit 7, CS bit 5, CLK bit 6)
    if (!m_multi32)
      m_eeprom.Write(BIT(data, 5), BIT(data, 6), BIT(data, 7));
    if (chip == 0 && m_outputs && (m_radm || m_radr || m_f1lap || m_dualRole == 0))   // MAME's radm_sw1_output (and Rad Rally's, F1 Exhaust Note's, Air Rescue's; F1 Super Lap's lamp 0)
      m_outputs->SetValue(OutputLampStart, BIT(data, 2));
    break;
  case 6:   // G: game specific outputs (SW2)
    if (chip == 0 && m_outputs && m_radr)   // MAME's radr_sw2_output: the link's entry and winner lamps (the winner lamp as the leader lamp)
      m_outputs->SetValue(OutputLampLeader, BIT(data, 1));
    else if (chip == 0 && m_outputs && m_radm)   // MAME's radm_sw2_output: the lights and the wiper
    {
      m_outputs->SetValue(OutputLampView1, BIT(data, 0));
      m_outputs->SetValue(OutputLampView2, BIT(data, 1));
    }
    break;
  case 7:   // H: external tile bank; on the Multi 32's second chip, the EEPROM
    if (chip == 0)
      m_tilebankExternal = data;
    else
      m_eeprom.Write(BIT(data, 5), BIT(data, 6), BIT(data, 7));
    break;
  }
}

void CSystem32::IOCntOutput(int chip, uint8_t cnt)
{
  m_displayEnable[chip] = BIT(cnt, 1);   // CNT1
  if (chip == 0)
    SetSoundReset(!BIT(cnt, 2));         // CNT2, inverted: low holds the Z80 in reset
}

uint8_t CSystem32::IOChipRead(int chip, unsigned offset)
{
  IOChip &io = m_io[chip];
  offset &= 0x3F;
  switch (offset)
  {
  case 0x0: case 0x1: case 0x2: case 0x3: case 0x4: case 0x5: case 0x6: case 0x7:
    // an output port reads back the last thing written
    if (BIT(io.dir, offset))
      return io.outputLatch[offset];
    return IOPortInput(chip, offset);
  case 0x8: return 'S';   // 'SEGA' protection
  case 0x9: return 'E';
  case 0xA: return 'G';
  case 0xB: return 'A';
  case 0xC: case 0xE:     // CNT register and mirror
    return io.cnt;
  case 0xD: case 0xF:     // port direction register and mirror
    return io.dir;
  default:
    return 0xFF;
  }
}

void CSystem32::IOChipWrite(int chip, unsigned offset, uint8_t data)
{
  IOChip &io = m_io[chip];
  offset &= 0x3F;
  switch (offset)
  {
  case 0x0: case 0x1: case 0x2: case 0x3: case 0x4: case 0x5: case 0x6: case 0x7:
    if (BIT(io.dir, offset))
      IOPortOutput(chip, offset, data);
    io.outputLatch[offset] = data;
    break;
  case 0xE:   // CNT register
    IOCntOutput(chip, data);
    io.cnt = data;
    break;
  case 0xF:   // port direction register: refresh the ports that changed
    for (unsigned i = 0; i < 8; i++)
      if (BIT(io.dir ^ data, i))
        IOPortOutput(chip, i, BIT(data, i) ? io.outputLatch[i] : 0);
    io.dir = data;
    break;
  default:
    break;
  }
}


/******************************************************************************
 Palette and mixer
******************************************************************************/

static uint16_t xBBBBBGGGGGRRRRR_to_xBGRBBBBGGGGRRRR(uint16_t value)
{
  const int r = (value >> 0) & 0x1F;
  const int g = (value >> 5) & 0x1F;
  const int b = (value >> 10) & 0x1F;
  value = (value & 0x8000) | ((b & 0x01) << 14) | ((g & 0x01) << 13) | ((r & 0x01) << 12);
  value |= ((b & 0x1E) << 7) | ((g & 0x1E) << 3) | ((r & 0x1E) >> 1);
  return value;
}

static uint16_t xBGRBBBBGGGGRRRR_to_xBBBBBGGGGGRRRRR(uint16_t value)
{
  const int r = ((value >> 12) & 0x01) | ((value << 1) & 0x1E);
  const int g = ((value >> 13) & 0x01) | ((value >> 3) & 0x1E);
  const int b = ((value >> 14) & 0x01) | ((value >> 7) & 0x1E);
  return (value & 0x8000) | (b << 10) | (g << 5) | (r << 0);
}

// The lower half of palette RAM is formatted xBBBBBGGGGGRRRRR, the upper half
// xBGRBBBBGGGGRRRR; everything is stored in the first format
uint16_t CSystem32::PaletteRead(int screen, unsigned offset)
{
  const bool convert = BIT(offset, 14);
  offset &= 0x3FFF;
  const uint16_t value = m_paletteRAM[screen][offset];
  return convert ? xBBBBBGGGGGRRRRR_to_xBGRBBBBGGGGRRRR(value) : value;
}

void CSystem32::PaletteWrite(int screen, unsigned offset, uint16_t data, uint16_t mask)
{
  const bool convert = BIT(offset, 14);
  offset &= 0x3FFF;
  auto write = [&](unsigned o)
  {
    uint16_t value = m_paletteRAM[screen][o];
    if (convert)
      value = xBBBBBGGGGGRRRRR_to_xBGRBBBBGGGGRRRR(value);
    value = (value & ~mask) | (data & mask);
    if (convert)
      value = xBGRBBBBGGGGRRRR_to_xBBBBBGGGGGRRRRR(value);
    m_paletteRAM[screen][o] = value;
  };
  write(offset);
  // if blending is enabled, writes go to both halves of palette RAM
  if (m_mixerControl[screen][0x4E / 2] & 0x0880)
    write(offset ^ 0x2000);
}


/******************************************************************************
 Sprite control (segas32_v.cpp)
******************************************************************************/

uint8_t CSystem32::SpriteControlRead(unsigned offset)
{
  switch (offset & 7)
  {
  case 0: return 0xFC | (m_videoChip.SelectedBufferB() ? 0 : 1);   // D0: the selected frame buffer
  case 1: return 0xFC | 1;                           // normal status
  case 2: return 0xFC | m_spriteControlLatched[2];   // flip
  case 3: return 0xFC | m_spriteControlLatched[3];   // manual mode, 30 Hz
  case 4: return 0xFC | m_spriteControlLatched[4];
  case 5: return 0xFC | m_spriteControlLatched[5];
  case 6: return 0xFC | (m_spriteControlLatched[6] & 1);   // 416 pixels
  default: return 0xFC;
  }
}

void CSystem32::SpriteSwapBuffers()
{
  m_videoChip.SwapSpriteBuffers();
  // latch any pending information
  memcpy(m_spriteControlLatched, m_spriteControl, sizeof(m_spriteControlLatched));
}

void CSystem32::UpdateSprites()
{
  // automatic mode: every frame (0) or every other frame (1)
  if (!BIT(m_spriteControl[3], 1))
  {
    if (m_spriteRenderCount-- == 0)
    {
      m_spriteControl[0] = 3;
      m_spriteRenderCount = m_spriteControl[3] & 1;
    }
  }
  // pending commands: erase the visible buffer (bit 1), swap and render the
  // list into the other one (bit 0); the rendering is done at once
  if (BIT(m_spriteControl[0], 1))
    m_videoChip.EraseSpriteBuffer();
  if (BIT(m_spriteControl[0], 0))
  {
    SpriteSwapBuffers();
    m_videoChip.RenderSpriteList();
  }
  m_spriteControl[0] = 0;
}


/******************************************************************************
 Main CPU memory
******************************************************************************/

uint16_t CSystem32::ReadWord(uint32_t addr, uint16_t mask)
{
  (void) mask;
  addr &= 0xFFFFFE;
  switch (addr >> 20)
  {
  case 0x0: case 0x1:
    return uint16_t(m_maincpu[addr] | (m_maincpu[addr + 1] << 8));
  case 0x2:
  {
    // Burning Rival's protection board writes into work RAM: MAME's
    // brival_protection_r gives 0 for 20BA00, 20BA04 and 20BA06 (word reads)
    if (m_brivalProtection && mask == 0xFFFF && (addr == 0x20BA00 || addr == 0x20BA04 || addr == 0x20BA06))
      return 0;
    const uint32_t a = addr & uint32_t(m_workRAM.size() - 1);
    return uint16_t(m_workRAM[a] | (m_workRAM[a + 1] << 8));
  }
  case 0x3:
    return m_videoRAM[(addr & 0x1FFFF) >> 1];
  case 0x4:
    return m_spriteRAM[(addr & 0x1FFFF) >> 1];
  case 0x5:
    return 0xFF00 | SpriteControlRead((addr & 0xF) >> 1);
  case 0x6:
  {
    const int screen = m_multi32 ? BIT(addr, 19) : 0;
    if (addr & 0x10000)
      return m_mixerControl[screen][(addr & 0x7F) >> 1];
    return PaletteRead(screen, (addr & 0xFFFF) >> 1);
  }
  case 0x7:
  {
    const uint32_t a = addr & 0x1FFF;
    return uint16_t(m_sharedRAM[a] | (m_sharedRAM[a + 1] << 8));
  }
  case 0xA:
    if (m_hasV25 && addr < 0xA01000)   // MB8421 dual-port RAM, low bytes
      return 0xFF00 | m_dualPortRAM[(addr & 0xFFF) >> 1];
    if (m_arescueDSP && addr < 0xA00008)
    {
      // Air Rescue's DSP (MAME's arescue_dsp_r): a read of the third word
      // runs the command in the first
      const unsigned o = (addr & 7) >> 1;
      if (o == 2)
      {
        switch (m_arescueDSPIO[0])
        {
        case 3:
          m_arescueDSPIO[0] = 0x8000;
          m_arescueDSPIO[1] = 0x0001;
          break;
        case 6:
          m_arescueDSPIO[0] = uint16_t(4 * m_arescueDSPIO[1]);
          break;
        default:   // (0-2: nothing; the rest unknown)
          break;
        }
      }
      return m_arescueDSPIO[o];
    }
    return 0xFFFF;
  case 0x8:
    // the communication board: its shared memory (low bytes), CN and FG
    if (addr < 0x801000)
      return 0xFF00 | m_comm.ReadShared((addr & 0xFFF) >> 1);
    if (addr == 0x801000)
      return 0xFF00 | m_comm.ReadCN();
    if (addr == 0x801002)
      return 0xFF00 | m_comm.ReadFG();
    // the dual-board games: the shared RAM, and which board this is (0 the
    // main board, 1 the sub board)
    if (m_dualComms)
    {
      if (addr >= 0x810000 && addr < 0x811000)
        return m_dualComms[(addr & 0xFFF) >> 1];
      if (addr >= 0x818000 && addr < 0x818004)
        return uint16_t(m_dualRole);
    }
    return 0xFFFF;
  case 0xC:
  {
    const uint32_t a = addr & 0x7F;
    const int chip = m_multi32 ? BIT(addr, 19) : 0;
    if (a < 0x20)
      return 0xFF00 | IOChipRead(chip, a >> 1);
    if (chip != 0)
      return 0xFFFF;
    if (m_has4Player && a >= 0x60 && a < 0x68)
    {
      // 8255: ports A-C are the extra inputs, then the control register
      return 0xFF00 | PPIRead((a - 0x60) >> 1);
    }
    if (m_hasTrackball)
      return (a >= 0x40 && a < 0x58) ? 0xFF00 | TrackballRead((a - 0x40) >> 1) : 0xFFFF;
    if (a >= 0x50 && a < 0x58)
    {
      // MSM6253: shift the next bit out on D7
      const bool msb = BIT(m_adcShift, 7);
      m_adcShift <<= 1;
      return 0xFF00 | (msb ? 0x80 : 0x00) | 0x7F;
    }
    return 0xFFFF;
  }
  case 0xD:
    if (addr < 0xD80000)
    {
      const unsigned o = addr & 0xF;
      return uint16_t(IntControlRead(o) | (IntControlRead(o + 1) << 8));
    }
    // random number generator: MAME's machine().rand(), the same generator
    // and seed, so the games make the same random choices as in MAME (the
    // voice after SegaSonic's player select). rand() returns the seed
    // rotated by 16 bits; its low 16 bits are read. (The dual-board games:
    // each board has its own generator, unlike MAME's one machine().rand())
    m_random = m_random * 1664525u + 1013904223u;
    return uint16_t(m_random >> 16);
  case 0xF:
    return uint16_t(m_maincpu[addr & 0xFFFFF] | (m_maincpu[(addr & 0xFFFFF) + 1] << 8));
  default:
    return 0xFFFF;
  }
}

void CSystem32::WriteWord(uint32_t addr, uint16_t data, uint16_t mask)
{
  addr &= 0xFFFFFE;
  auto combine = [&](uint16_t old) { return uint16_t((old & ~mask) | (data & mask)); };
  switch (addr >> 20)
  {
  case 0x2:
  {
    const uint32_t a = addr & uint32_t(m_workRAM.size() - 1);
    if (mask & 0x00FF) m_workRAM[a] = uint8_t(data);
    if (mask & 0xFF00) m_workRAM[a + 1] = uint8_t(data >> 8);
    if (m_sonicProtection && addr == 0x20E5C4)
      SonicLevelLoad();
    if (m_jleagueProtection && (addr == 0x20F700 || addr == 0x20F704))
    {
      // The J.League 1994's protection (MAME's jleague_protection_w; license
      // BSD-3-Clause, copyright holders Aaron Giles): the team browser's
      // selection mapped to the opponent's through the table at 7BBC0, and
      // the move on to the team browser
      const uint16_t w = uint16_t(m_workRAM[a] | (m_workRAM[a + 1] << 8));
      if (addr == 0x20F700)
        Write8(0x20F708, uint8_t(Read16(0x7BBC0 + w * 2)));
      else
        Write8(0x200016, uint8_t(w));
    }
    break;
  }
  case 0x3:
  {
    uint16_t &w = m_videoRAM[(addr & 0x1FFFF) >> 1];
    w = combine(w);
    break;
  }
  case 0x4:
  {
    uint16_t &w = m_spriteRAM[(addr & 0x1FFFF) >> 1];
    w = combine(w);
    break;
  }
  case 0x5:
    if (mask & 0x00FF)
      m_spriteControl[((addr & 0xF) >> 1) & 7] = uint8_t(data);
    break;
  case 0x6:
  {
    const int screen = m_multi32 ? BIT(addr, 19) : 0;
    if (addr & 0x10000)
    {
      uint16_t &w = m_mixerControl[screen][(addr & 0x7F) >> 1];
      w = combine(w);
    }
    else
      PaletteWrite(screen, (addr & 0xFFFF) >> 1, data, mask);
    break;
  }
  case 0x7:
  {
    const uint32_t a = addr & 0x1FFF;
    if (mask & 0x00FF) m_sharedRAM[a] = uint8_t(data);
    if (mask & 0xFF00) m_sharedRAM[a + 1] = uint8_t(data >> 8);
    break;
  }
  case 0x8:
    if (mask & 0x00FF)
    {
      if (addr < 0x801000)
        m_comm.WriteShared((addr & 0xFFF) >> 1, uint8_t(data));
      else if (addr == 0x801000)
        m_comm.WriteCN(uint8_t(data));
      else if (addr == 0x801002)
        m_comm.WriteFG(uint8_t(data));
    }
    if (m_dualComms && addr >= 0x810000 && addr < 0x811000)
    {
      uint16_t &w = m_dualComms[(addr & 0xFFF) >> 1];
      w = combine(w);
    }
    break;
  case 0xA:
    if (m_hasV25 && addr < 0xA01000 && (mask & 0x00FF))
      m_dualPortRAM[(addr & 0xFFF) >> 1] = uint8_t(data);
    else if (m_arescueDSP && addr < 0xA00008)
    {
      uint16_t &w = m_arescueDSPIO[(addr & 7) >> 1];
      w = combine(w);
    }
    else if (m_dbzvrvsProtection && addr < 0xA80000)
    {
      // Dragon Ball Z V.R.V.S.'s protection (MAME's dbzvrvs_protection_w; its
      // reads return FFFF): a write copies the word at 200044 to 2080C8
      // (license BSD-3-Clause, copyright holders Aaron Giles)
      Write16(0x2080C8, Read16(0x200044));
    }
    break;
  case 0xC:
  {
    const uint32_t a = addr & 0x7F;
    const int chip = m_multi32 ? BIT(addr, 19) : 0;
    if (a < 0x20)
    {
      if (mask & 0x00FF)
        IOChipWrite(chip, a >> 1, uint8_t(data));
    }
    else if (chip != 0)
      break;
    else if (m_multi32 && !m_has4Player && a == 0x60)
    {
      if (mask & 0x00FF)
        m_analogBank = data & 1;
    }
    else if (m_has4Player && a >= 0x60 && a < 0x68)
    {
      if (mask & 0x00FF)
        PPIWrite((a - 0x60) >> 1, uint8_t(data));
    }
    else if (m_hasTrackball)
    {
      // a write resets both counters of one uPD4701A
      if (a >= 0x40 && a < 0x58 && (mask & 0x00FF))
      {
        Trackball &t = m_trackball[(a - 0x40) >> 3];
        t.startX = t.x;
        t.startY = t.y;
      }
    }
    else if (a >= 0x50 && a < 0x58)
    {
      // MSM6253: fill the shift register from channel (offset & 3); on the
      // Multi 32, channels 2 and 3 come from the bank selected at C00060
      const unsigned channel = (a >> 1) & 3;
      if (mask & 0x00FF)
        m_adcShift = m_analog[(m_multi32 && channel >= 2) ? m_analogBank * 4 + channel : channel];
    }
    break;
  }
  case 0xD:
    if (addr < 0xD80000)
    {
      const unsigned o = addr & 0xF;
      if (mask & 0x00FF) IntControlWrite(o, uint8_t(data));
      if (mask & 0xFF00) IntControlWrite(o + 1, uint8_t(data >> 8));
    }
    break;   // (D80000-DFFFFF: random number seed, ignored)
  case 0xE:
    if (addr < 0xE00010)
    {
      if (mask & 0x00FF) SetMemTiming(addr & 0xF, uint8_t(data));
      if (mask & 0xFF00) SetMemTiming((addr & 0xF) + 1, uint8_t(data >> 8));
    }
    break;
  default:
    break;
  }
}

void CSystem32::SetMemTiming(unsigned megabyte, uint8_t code)
{
  // The V60's bus cycles in each megabyte, from the 315-5385's code (s32tech,
  // "Memory timing": 0 moderate, 1 short, 2 moderate, 3 long; "the length of
  // the wait state portion of a V60 bus access cycle"). The uPD70616 data
  // sheet has a standard cycle of four clocks and a short one of three; the
  // 315-5385 drives the V60's BMODE and wait inputs. Long as one wait state
  // more is the MiSTer core's reading (s32_v60bus.sv), which puts two real
  // Golden Axe 2 boards' attract load times about right (2.0x MAME's flat 8
  // clocks an instruction, against 1.7-2.4x on footage). Multi 32: the V70
  // has a 32-bit bus with two-clock cycles, which this model doesn't do; it
  // keeps the flat 8.
  m_memTiming[megabyte & 15] = code & 3;
  if (m_multi32)
    return;
  uint8_t clocks[16];
  for (unsigned i = 0; i < 16; i++)
    clocks[i] = m_memTiming[i] == 1 ? 3 : (m_memTiming[i] == 3 ? 5 : 4);
  m_v60.SetBusTiming(clocks);
}

UINT8 CSystem32::Read8(UINT32 addr)
{
  if (addr & 1)
    return (UINT8) (ReadWord(addr, 0xFF00) >> 8);
  return (UINT8) ReadWord(addr, 0x00FF);
}

UINT16 CSystem32::Read16(UINT32 addr)
{
  return ReadWord(addr, 0xFFFF);
}

void CSystem32::Write8(UINT32 addr, UINT8 data)
{
  if (addr & 1)
    WriteWord(addr, data << 8, 0xFF00);
  else
    WriteWord(addr, data, 0x00FF);
}

void CSystem32::Write16(UINT32 addr, UINT16 data)
{
  WriteWord(addr, data, 0xFFFF);
}


/******************************************************************************
 SegaSonic: the trackballs and the level loading protection
******************************************************************************/

// Offset (C00040-C00057 / 2): the uPD4701A in bits 2-3, then the axis (bit 1:
// Y) and the byte (bit 0: the upper four bits, with the switches, not wired)
uint8_t CSystem32::TrackballRead(unsigned offset) const
{
  if ((offset >> 2) >= 3)
    return 0xFF;
  const Trackball &t = m_trackball[offset >> 2];
  const uint16_t count = uint16_t((BIT(offset, 1) ? t.y - t.startY : t.x - t.startX) & 0xFFF);
  return uint8_t(BIT(offset, 0) ? count >> 8 : count);
}

// The protection chip (on the real board, with access to work RAM) writes the
// next level when the game writes the levels cleared (MAME segas32_m.cpp,
// license BSD-3-Clause, copyright holders Aaron Giles)
void CSystem32::SonicLevelLoad()
{
  constexpr unsigned CLEARED_LEVELS = 0xE5C4, CURRENT_LEVEL = 0xF06E;
  constexpr unsigned CURRENT_LEVEL_STATUS = 0xF0BC, LEVEL_ORDER_ARRAY = 0x263A;
  auto word = [this](unsigned a) -> uint16_t { return uint16_t(m_workRAM[a] | (m_workRAM[a + 1] << 8)); };
  auto setWord = [this](unsigned a, uint16_t v) { m_workRAM[a] = uint8_t(v); m_workRAM[a + 1] = uint8_t(v >> 8); };
  const uint16_t cleared = word(CLEARED_LEVELS);
  uint16_t level = 0x0007;
  if (cleared != 0)
  {
    const unsigned a = LEVEL_ORDER_ARRAY + cleared * 2;
    level = uint16_t(m_maincpu[(a - 1) & 0x1FFFFF] | (m_maincpu[(a - 2) & 0x1FFFFF] << 8));
  }
  setWord(CURRENT_LEVEL, level);
  setWord(CURRENT_LEVEL_STATUS, 0);
  setWord(CURRENT_LEVEL_STATUS + 2, 0);
}


// Dark Edge's FD1149 protection board, which writes into work RAM: MAME's
// darkedge_fd1149_vblank, at the start of each vblank (license BSD-3-Clause,
// copyright holders Aaron Giles)
void CSystem32::DarkEdgeVblank()
{
  Write16(0x20F072, 0);
  Write16(0x20F082, 0);
  if (Read8(0x20A12C) != 0)
  {
    Write8(0x20A12C, uint8_t(Read8(0x20A12C) - 1));
    if (Read8(0x20A12C) == 0)
      Write8(0x20A12E, 1);
  }
}


// F1 Super Lap's FD1149 protection board: MAME's f1lap_fd1149_vblank, at the
// start of each vblank (license BSD-3-Clause, copyright holders Aaron Giles)
void CSystem32::F1LapVblank()
{
  Write8(0x20F7C6, 0);
  if (Read8(0x20EE81) == 0xFF)   // needed to start a game
    Write8(0x20EE81, 0);
}


/******************************************************************************
 8255 of the 4-player board (MAME's i8255 in mode 0): ports A-C are EXTRA1-3;
 a port (or half of port C) programmed as an output reads its output latch,
 which a mode write clears (Arabian Fight and Burning Rival set port C's upper
 half to output and read 0 there)
******************************************************************************/

uint8_t CSystem32::PPIRead(unsigned port) const
{
  switch (port)
  {
  case 0: return BIT(m_ppiControl, 4) ? m_extraPorts[0] : m_ppiOutput[0];
  case 1: return BIT(m_ppiControl, 1) ? m_extraPorts[1] : m_ppiOutput[1];
  case 2:
  {
    const uint8_t upper = BIT(m_ppiControl, 3) ? m_extraPorts[2] : m_ppiOutput[2];
    const uint8_t lower = BIT(m_ppiControl, 0) ? m_extraPorts[2] : m_ppiOutput[2];
    return uint8_t((upper & 0xF0) | (lower & 0x0F));
  }
  default:
    return m_ppiControl;
  }
}

void CSystem32::PPIWrite(unsigned port, uint8_t data)
{
  if (port < 3)
    m_ppiOutput[port] = data;
  else if (BIT(data, 7))   // mode set: the outputs cleared
  {
    m_ppiControl = data;
    m_ppiOutput[0] = m_ppiOutput[1] = m_ppiOutput[2] = 0;
  }
  else                     // a bit of port C set or reset
  {
    const unsigned bit = (data >> 1) & 7;
    m_ppiOutput[2] = uint8_t((m_ppiOutput[2] & ~(1 << bit)) | ((data & 1) << bit));
  }
}


/******************************************************************************
 Protection CPU (Golden Axe 2): V25 ROM at 00000 and F0000, the dual-port RAM
 at 10000
******************************************************************************/

UINT8 CSystem32::CProtectionBus::Read8(UINT32 addr)
{
  addr &= 0xFFFFF;
  switch (addr >> 16)
  {
  case 0x0: case 0xF:
    return board->m_mcuROM[addr & 0xFFFF];
  case 0x1:
    return board->m_dualPortRAM[addr & 0x7FF];
  default:
    return 0x00;
  }
}

void CSystem32::CProtectionBus::Write8(UINT32 addr, UINT8 data)
{
  if (((addr >> 16) & 0xF) == 0x1)
    board->m_dualPortRAM[addr & 0x7FF] = data;
}


/******************************************************************************
 Sound CPU
******************************************************************************/

void CSystem32::UpdateSoundIRQState()
{
  const uint8_t effirq = m_soundIRQInput & ~m_soundIRQControl[3] & 0x07;
  // the highest priority unmasked interrupt pending
  for (int vector = 0; vector < 3; vector++)
    if (BIT(effirq, vector))
    {
      m_soundIRQVector = uint8_t(2 * vector);
      m_z80.SetINT(true);
      return;
    }
  m_z80.SetINT(false);
}

void CSystem32::SignalSoundIRQ(int which)
{
  for (int i = 0; i < 3; i++)
    if (m_soundIRQControl[i] == which)
      m_soundIRQInput |= 1 << i;
  UpdateSoundIRQState();
}

void CSystem32::ClearSoundIRQ(int which)
{
  for (int i = 0; i < 3; i++)
    if (m_soundIRQControl[i] == which)
      m_soundIRQInput &= ~(1 << i);
  UpdateSoundIRQState();
}

int CSystem32::SoundIRQCallback(CZ80 *z80)
{
  for (CSystem32 *board : s_boards)
    if (board && &board->m_z80 == z80)
      return board->m_soundIRQVector;
  return 0;
}

void CSystem32::SetSoundReset(bool held)
{
  // releasing the reset line starts the Z80 from its reset state
  if (m_soundResetHeld && !held)
    m_z80.Reset();
  m_soundResetHeld = held;
}

void CSystem32::YMSync()
{
  for (int i = 0; i < 2; i++)
  {
    if (!m_ym[i])
      continue;
    m_ym[i]->SetTime(m_z80Cycles);
    if (m_ym[i]->NextTimerTick() <= m_z80Cycles)
    {
      UpdateStream(STREAM_YM1 + i);   // a timer can key on (CSM): the samples before it first
      m_ym[i]->RunTimers(m_z80Cycles);
    }
  }
}


// The Multi 32's MultiPCM sample banks (MAME's multipcm_bank_w): 000000-0FFFFF
// is the first MB of the samples, 100000-17FFFF the 512 KB bank in bits 0-2,
// 180000-1FFFFF the one in bits 3-5
void CSystem32::SetPCMBank(uint8_t data)
{
  if (!m_multiPCM)
    return;
  m_pcmBank = data;
  const size_t banks = std::max<size_t>(m_pcmROM.size() / 0x80000, 1);
  const size_t lo = size_t(data & 7) % banks, hi = size_t((data >> 3) & 7) % banks;
  memcpy(&m_pcmBanked[0x00000], &m_pcmROM[lo * 0x80000], 0x80000);
  memcpy(&m_pcmBanked[0x80000], &m_pcmROM[hi * 0x80000], 0x80000);
  m_multiPCM->SetROMPage(0, &m_pcmROM[0]);
  m_multiPCM->SetROMPage(1, &m_pcmBanked[0]);
}


/******************************************************************************
 Sound output
******************************************************************************/

namespace
{
  constexpr double OUTPUT_RATE = 44100.0;
  constexpr int MAX_SAMPLES_PER_FRAME = 2048;

  // MAME's routes (segas32.cpp): each YM3438 0.30, the RF5C68 0.40; the
  // Multi 32's YM3438 0.15 and MultiPCM 0.35, each chip's left output to the
  // right speaker and its right output to the left one (a mono speaker in
  // each cabinet)
  constexpr float STREAM_GAIN[2][3] = { { 0.30f, 0.30f, 0.40f }, { 0.15f, 0.0f, 0.35f } };
}

void CSystem32::GenerateTo(int stream, uint64_t sampleCount)
{
  AudioStream &s = m_streams[stream];
  const uint64_t have = s.Generated();
  if (sampleCount <= have)
    return;
  const size_t n = size_t(sampleCount - have);
  const size_t old = s.l.size();
  s.l.resize(old + n);
  s.r.resize(old + n);
  if (stream != STREAM_PCM)
    m_ym[stream - STREAM_YM1]->Generate(&s.l[old], &s.r[old], int(n));
  else if (m_multiPCM)
    m_multiPCM->Generate(&s.r[old], &s.l[old], int(n));   // (the outputs crossed: see STREAM_GAIN)
  else
    m_rf5c68.Generate(&s.l[old], &s.r[old], int(n));
}

// MAME's stream->update(): all the samples that start before now
void CSystem32::UpdateStream(int stream)
{
  const AudioStream &s = m_streams[stream];
  GenerateTo(stream, (m_z80Cycles * s.num + s.den - 1) / s.den);
}

// The frames are shown at RefreshRate (see OSD/RefreshRate.h), and each one is
// 1/60 s of emulated time, so each frame's audio is 44.1 kHz / RefreshRate
// samples long, as the other sound boards: 1/60 s of sound played at the
// rate the frames are shown. (A frame of 1/60 s of samples shown at 57.524 Hz
// leaves the output 4% short, and it runs dry every second or so.)
static double OutputRefreshHz(Util::Config::Node &config)
{
  return RefreshRate::GetHz(config, FRAME_HZ);
}

// The streams restart at the current time (power on, reset and state load:
// the samples in them aren't saved)
void CSystem32::ResetAudio()
{
  m_outRate = OUTPUT_RATE * FRAME_HZ / OutputRefreshHz(m_config);
  m_outCount = uint64_t(double(m_z80Cycles) * m_outRate / m_z80Hz);
  m_sampleRemainder = 0.0;
  for (auto &s : m_streams)
  {
    s.l.clear();
    s.r.clear();
    s.base = uint64_t(double(m_outCount) * (m_z80Hz / m_outRate) * double(s.num) / double(s.den));
  }
}

// Each stream resampled to the output rate (linear interpolation, as the
// Model 1 sound board) and mixed with MAME's gains
void CSystem32::GenerateAudio(int numSamples)
{
  if (m_outRate != OUTPUT_RATE * FRAME_HZ / OutputRefreshHz(m_config))
    ResetAudio();   // RefreshRate changed
  std::fill(m_outL.begin(), m_outL.begin() + numSamples, 0.0f);
  std::fill(m_outR.begin(), m_outR.begin() + numSamples, 0.0f);

  for (int stream = 0; stream < NUM_STREAMS; stream++)
  {
    if (stream != STREAM_PCM && !m_ym[stream - STREAM_YM1])
      continue;
    AudioStream &s = m_streams[stream];
    const float gain = STREAM_GAIN[m_multi32 ? 1 : 0][stream];
    const double perOutput = (m_z80Hz / m_outRate) * double(s.num) / double(s.den);
    uint64_t last = s.base;
    for (int k = 0; k < numSamples; k++)
    {
      const double pos = double(m_outCount + k) * perOutput;
      uint64_t i = uint64_t(pos);
      float frac = float(pos - double(i));
      if (i < s.base)
      {
        i = s.base;
        frac = 0.0f;
      }
      GenerateTo(stream, i + 2);
      const size_t j = size_t(i - s.base);
      m_outL[k] += (s.l[j] + (s.l[j + 1] - s.l[j]) * frac) * gain;
      m_outR[k] += (s.r[j] + (s.r[j + 1] - s.r[j]) * frac) * gain;
      last = i;
    }

    // drop the samples no longer needed
    const size_t drop = size_t(last - s.base);
    s.l.erase(s.l.begin(), s.l.begin() + drop);
    s.r.erase(s.r.begin(), s.r.begin() + drop);
    s.base = last;
  }
  m_outCount += numSamples;
}

void CSystem32::MixAudio()
{
  if (m_outRate != OUTPUT_RATE * FRAME_HZ / OutputRefreshHz(m_config))
    ResetAudio();   // RefreshRate changed
  const double samples = m_outRate / FRAME_HZ + m_sampleRemainder;
  const int numSamples = std::min(int(samples), MAX_SAMPLES_PER_FRAME);
  m_sampleRemainder = samples - numSamples;

  // (the dual-board games: both boards' speakers, added as MAME's)
  GenerateAudio(numSamples);
  if (m_sub)
  {
    m_sub->GenerateAudio(numSamples);
    for (int k = 0; k < numSamples; k++)
    {
      m_outL[k] += m_sub->m_outL[k];
      m_outR[k] += m_sub->m_outR[k];
    }
  }

  const bool emulateSound = m_config["EmulateSound"].ValueAsDefault<bool>(true);
  const float volume = float(std::clamp(m_config["SoundVolume"].ValueAsDefault<int>(100), 0, 200)) / 100.0f;
  const float scale = emulateSound ? 32768.0f * volume : 0.0f;
  float peak[2] = {};
  for (int k = 0; k < numSamples; k++)
  {
    m_outL[k] *= scale;
    m_outR[k] *= scale;
    peak[0] = std::max(peak[0], std::fabs(m_outL[k]));
    peak[1] = std::max(peak[1], std::fabs(m_outR[k]));
  }

  // Debugging aid: the loudest sample of each second, left / right
  if (getenv("SUPERMODEL_SYSTEM32_LOG"))
  {
    m_peak[0] = std::max(m_peak[0], peak[0]);
    m_peak[1] = std::max(m_peak[1], peak[1]);
    if ((m_frameNumber % 60) == 0)
    {
      DebugLog("System 32 sound: peak %.0f / %.0f\n", m_peak[0], m_peak[1]);
      m_peak[0] = m_peak[1] = 0.0f;
    }
  }

  OutputAudio(unsigned(numSamples), m_outL.data(), m_outR.data(), m_outRL.data(), m_outRR.data(),
    m_config["FlipStereo"].ValueAsDefault<bool>(false));
}

UINT8 CSystem32::CSoundBus::Read8(UINT32 addr)
{
  CSystem32 &b = *board;
  addr &= 0xFFFF;
  if (addr < 0xA000)
    return b.m_soundROM[addr];
  if (addr < 0xC000)
    return b.m_soundROM[(size_t(b.m_soundBank) * 0x2000 + (addr & 0x1FFF)) % b.m_soundROM.size()];
  if (addr < 0xE000)
    return b.m_multiPCM ? b.m_multiPCM->Read() : b.m_rf5c68.Read(addr - 0xC000);
  return b.m_sharedRAM[addr & 0x1FFF];
}

void CSystem32::CSoundBus::Write8(UINT32 addr, UINT8 data)
{
  CSystem32 &b = *board;
  addr &= 0xFFFF;
  if (addr >= 0xC000 && addr < 0xE000)
  {
    b.UpdateStream(STREAM_PCM);
    if (b.m_multiPCM)
      b.m_multiPCM->Write(addr - 0xC000, data);   // (data, slot, register at 0-2; the rest ignored)
    else
      b.m_rf5c68.Write(addr - 0xC000, data);
  }
  else if (addr >= 0xE000)
    b.m_sharedRAM[addr & 0x1FFF] = data;
}

UINT8 CSystem32::CSoundBus::IORead8(UINT32 addr)
{
  CSystem32 &b = *board;
  addr &= 0xFF;
  if (addr >= 0x80 && addr < 0xA0 && b.m_ym[(addr >> 4) & 1])
  {
    b.YMSync();
    return b.m_ym[(addr >> 4) & 1]->Read(addr & 3);
  }
  if (addr == 0xF1)
    return b.m_soundDummy;
  return 0xFF;
}

void CSystem32::CSoundBus::IOWrite8(UINT32 addr, UINT8 data)
{
  CSystem32 &b = *board;
  addr &= 0xFF;
  if (addr >= 0x80 && addr < 0xA0)
  {
    if (b.m_ym[(addr >> 4) & 1])
    {
      b.YMSync();
      b.UpdateStream(STREAM_YM1 + ((addr >> 4) & 1));
      b.m_ym[(addr >> 4) & 1]->Write(addr & 3, data);
    }
  }
  else if (addr >= 0xA0 && addr < 0xB0)   // bank low
    b.m_soundBank = (b.m_soundBank & ~0x3Fu) | (data & 0x3F);
  else if (addr >= 0xB0 && addr < 0xC0)   // bank high; Multi 32: the MultiPCM's sample banks
  {
    if (b.m_multiPCM)
    {
      b.UpdateStream(STREAM_PCM);
      // Stadium Cross sets both banks from bits 0-2 (MAME's scross_bank_w)
      b.SetPCMBank(b.m_scross ? uint8_t((data & 7) | ((data & 7) << 3)) : data);
    }
    else
      b.m_soundBank = (b.m_soundBank & 0x3F) | ((data & 0x04) << 4) | ((data & 0x03) << 7);
  }
  else if (addr >= 0xC0 && addr < 0xD0)   // odd: interrupt acknowledge; bit 2: interrupt to the V60
  {
    const unsigned offset = addr & 0xF;
    if (BIT(offset, 0))
    {
      b.m_soundIRQInput &= data;
      b.UpdateSoundIRQState();
    }
    if (BIT(offset, 2))
      b.SignalV60IRQ(MAIN_IRQ_SOUND);
  }
  else if (addr >= 0xD0 && addr < 0xD8)   // interrupt routing
  {
    b.m_soundIRQControl[addr & 3] = data;
    b.UpdateSoundIRQState();
  }
  else if (addr == 0xF1)
    b.m_soundDummy = data;
}


/******************************************************************************
 Inputs
******************************************************************************/

void CSystem32::UpdateInputs()
{
  auto sw = [](const std::shared_ptr<CSwitchInput> &in) -> bool { return in && in->value; };
  auto analog = [](const auto &in, uint8_t rest) -> uint8_t { return in ? uint8_t(in->value) : rest; };
  // (reversed about the centre: a centred control reads 80 either way)
  auto reversed = [](uint8_t value) -> uint8_t { return uint8_t(std::min(0xFF, 0x100 - value)); };
  if (!m_inputs)
    return;

  // active low
  uint8_t p1 = 0, p2 = 0, service12 = 0, service34 = 0;
  service12 |= sw(m_inputs->service[0]) ? 0x01 : 0;
  service12 |= sw(m_inputs->test[0]) ? 0x02 : 0;
  service12 |= sw(m_inputs->coin[0]) ? 0x04 : 0;
  service12 |= sw(m_inputs->coin[1]) ? 0x08 : 0;
  service12 |= sw(m_inputs->start[0]) ? 0x10 : 0;
  service12 |= sw(m_inputs->start[1]) ? 0x20 : 0;
  if (m_arescue)
  {
    // Air Rescue (MAME's arescue ports): each board a flight stick, X
    // (reversed), Y and Z, and two buttons (P1_A bits 0 and 1); the main
    // board player 1's (coin 1), the sub board player 2's (coin 2, service
    // B, test B, the second analog joystick). Z is the height lever. No
    // start buttons
    service12 = 0;
    const bool p2 = m_dualRole == 1;
    const auto &ax = p2 ? m_inputs->analogJoy2X : m_inputs->analogJoyX;
    const auto &ay = p2 ? m_inputs->analogJoy2Y : m_inputs->analogJoyY;
    const auto &az = p2 ? m_inputs->heightLever2 : m_inputs->heightLever;
    p1 |= sw(p2 ? m_inputs->analogJoy2Trigger1 : m_inputs->analogJoyTrigger1) ? 0x01 : 0;
    p1 |= sw(p2 ? m_inputs->analogJoy2Trigger2 : m_inputs->analogJoyTrigger2) ? 0x02 : 0;
    m_analog[0] = reversed(analog(ax, 0x80));
    m_analog[1] = analog(ay, 0x80);
    m_analog[2] = analog(az, 0x80);
    service12 |= sw(m_inputs->service[m_dualRole]) ? 0x01 : 0;
    service12 |= sw(m_inputs->test[m_dualRole]) ? 0x02 : 0;
    service12 |= sw(m_inputs->coin[m_dualRole]) ? 0x04 : 0;
  }
  else if (m_dualRole >= 0)
  {
    // F1 Exhaust Note (MAME's f1en ports): each board a wheel, pedals and
    // gear up and down (P1_A bits 0 and 1); the main board player 1's (coin
    // 1, start 1), the sub board player 2's (coin 2, start 2, service B, test
    // B, on the same bits)
    service12 = 0;
    const bool p2 = m_dualRole == 1;
    p1 |= sw(p2 ? m_inputs->gearShiftUp2 : m_inputs->gearShiftUp) ? 0x01 : 0;
    p1 |= sw(p2 ? m_inputs->gearShiftDown2 : m_inputs->gearShiftDown) ? 0x02 : 0;
    m_analog[0] = analog(p2 ? m_inputs->steering2 : m_inputs->steering, 0x80);
    m_analog[1] = analog(p2 ? m_inputs->accelerator2 : m_inputs->accelerator, 0);
    m_analog[2] = analog(p2 ? m_inputs->brake2 : m_inputs->brake, 0);
    service12 |= sw(m_inputs->service[m_dualRole]) ? 0x01 : 0;
    service12 |= sw(m_inputs->test[m_dualRole]) ? 0x02 : 0;
    service12 |= sw(m_inputs->coin[m_dualRole]) ? 0x04 : 0;
    service12 |= sw(m_inputs->start[m_dualRole]) ? 0x10 : 0;
  }
  else if (m_game.inputs & (Game::INPUT_ANALOG_GUN1 | Game::INPUT_ANALOG_GUN2))
  {
    // Jurassic Park: the trigger on button 1 (either), the guns on the A/D
    // converter. Alien3 (MAME's alien3 ports): the trigger (left) on button 1
    // and the second button (right) on button 2; coin 1 on bit 3 and coin 2
    // on bit 2, no start buttons (bit 4: service 2); Y 01-FF
    for (int p = 0; p < 2; p++)
    {
      uint8_t &v = p == 0 ? p1 : p2;
      if (m_alien3)
      {
        v |= sw(m_inputs->analogTriggerLeft[p]) ? 0x01 : 0;
        v |= sw(m_inputs->analogTriggerRight[p]) ? 0x02 : 0;
      }
      else
        v |= (sw(m_inputs->analogTriggerLeft[p]) || sw(m_inputs->analogTriggerRight[p])) ? 0x01 : 0;
      if (m_inputs->analogGunX[p])
        m_analog[p * 2 + 0] = uint8_t(m_inputs->analogGunX[p]->value);
      if (m_inputs->analogGunY[p])
        m_analog[p * 2 + 1] = uint8_t(m_inputs->analogGunY[p]->value);
      if (m_alien3)
        m_analog[p * 2 + 1] = std::max<uint8_t>(m_analog[p * 2 + 1], 0x01);
    }
    if (m_alien3)
    {
      service12 &= 0x03;
      service12 |= sw(m_inputs->coin[0]) ? 0x08 : 0;
      service12 |= sw(m_inputs->coin[1]) ? 0x04 : 0;
    }
  }
  else if (m_f1lap)
  {
    // F1 Super Lap (MAME's f1lap ports): P1_A gear up, gear down and
    // overtake (bits 0-2; overtake on VR1); no start 2. The A/D converter:
    // the wheel, the accelerator and the brake
    p1 |= sw(m_inputs->gearShiftUp) ? 0x01 : 0;
    p1 |= sw(m_inputs->gearShiftDown) ? 0x02 : 0;
    p1 |= sw(m_inputs->vr[0]) ? 0x04 : 0;
    service12 &= ~0x20;
    m_analog[0] = m_inputs->steering ? uint8_t(m_inputs->steering->value) : 0x80;
    m_analog[1] = m_inputs->accelerator ? uint8_t(m_inputs->accelerator->value) : 0;
    m_analog[2] = m_inputs->brake ? uint8_t(m_inputs->brake->value) : 0;
  }
  else if (m_radr || m_slipstrm)
  {
    // Rad Rally and Slip Stream (MAME's radr and slipstrm ports): P1_A bit 0
    // the gear change, a toggle (on: high gear); no start 2. The A/D
    // converter: the wheel, the accelerator and the brake
    if (sw(m_inputs->gearShiftUp))
      m_highGear = true;
    if (sw(m_inputs->gearShiftDown))
      m_highGear = false;
    p1 |= m_highGear ? 0x01 : 0;
    service12 &= ~0x20;
    m_analog[0] = m_inputs->steering ? uint8_t(m_inputs->steering->value) : 0x80;
    m_analog[1] = m_inputs->accelerator ? uint8_t(m_inputs->accelerator->value) : 0;
    m_analog[2] = m_inputs->brake ? uint8_t(m_inputs->brake->value) : 0;
  }
  else if (!m_multi32 && (m_game.inputs & Game::INPUT_VEHICLE))
  {
    // Rad Mobile (MAME's radm ports): P1_A bit 1 the lights, bit 2 the
    // wiper (on VR1 and VR2); no start 2. The A/D converter: the wheel, the
    // accelerator and the brake
    p1 |= sw(m_inputs->vr[0]) ? 0x02 : 0;
    p1 |= sw(m_inputs->vr[1]) ? 0x04 : 0;
    service12 &= ~0x20;
    m_analog[0] = m_inputs->steering ? uint8_t(m_inputs->steering->value) : 0x80;
    m_analog[1] = m_inputs->accelerator ? uint8_t(m_inputs->accelerator->value) : 0;
    m_analog[2] = m_inputs->brake ? uint8_t(m_inputs->brake->value) : 0;
  }
  else if (m_hasTrackball)
  {
    // SegaSonic (MAME's sonic ports): one button each (P1_A bit 0, P2_A bit
    // 0). The trackballs follow the analog axes as MAME's uPD4701 follows
    // its ports: by how much they moved since the last frame, so a mouse
    // (an absolute position in Supermodel) turns them as a trackball; and the
    // digital directions turn them at MAME's key delta per frame. X counts
    // down to the right (PORT_REVERSE), Y up to the bottom
    constexpr int KEY_SPEED = 30, AXIS_SCALE = 4;
    for (int p = 0; p < 2; p++)
    {
      const auto &ax = p == 0 ? m_inputs->analogJoyX : m_inputs->analogJoy2X;
      const auto &ay = p == 0 ? m_inputs->analogJoyY : m_inputs->analogJoy2Y;
      const auto &jump = p == 0 ? m_inputs->analogJoyTrigger1 : m_inputs->analogJoy2Trigger1;
      const int x = ax ? int(ax->value) : 0x80, y = ay ? int(ay->value) : 0x80;
      int dx = 0, dy = 0;
      if (m_trackballAxisValid)
      {
        dx = (x - m_trackballAxis[p][0]) * AXIS_SCALE;
        dy = (y - m_trackballAxis[p][1]) * AXIS_SCALE;
      }
      m_trackballAxis[p][0] = x;
      m_trackballAxis[p][1] = y;
      dx += (sw(m_inputs->right[p]) ? KEY_SPEED : 0) - (sw(m_inputs->left[p]) ? KEY_SPEED : 0);
      dy += (sw(m_inputs->down[p]) ? KEY_SPEED : 0) - (sw(m_inputs->up[p]) ? KEY_SPEED : 0);
      m_trackball[p].x = int16_t(m_trackball[p].x - dx);
      m_trackball[p].y = int16_t(m_trackball[p].y + dy);
      (p == 0 ? p1 : p2) |= (sw(m_inputs->punch[p]) || sw(jump)) ? 0x01 : 0;
    }
    m_trackballAxisValid = true;
  }
  else
  {
    for (int p = 0; p < 2; p++)
    {
      uint8_t v = 0;
      v |= sw(m_inputs->up[p]) ? 0x20 : 0;
      v |= sw(m_inputs->down[p]) ? 0x10 : 0;
      v |= sw(m_inputs->left[p]) ? 0x80 : 0;
      v |= sw(m_inputs->right[p]) ? 0x40 : 0;
      v |= sw(m_inputs->punch[p]) ? 0x01 : 0;   // buttons 1-3 (Golden Axe 2: attack, jump, magic)
      v |= sw(m_inputs->kick[p]) ? 0x02 : 0;
      v |= sw(m_inputs->guard[p]) ? 0x04 : 0;
      (p == 0 ? p1 : p2) = v;
    }
    if (m_darkedgeProtection)
    {
      // Dark Edge (MAME's darkedge ports): buttons 1 and 2 on bits 1 and 2;
      // 3 and 4 on the 8255's port B (Guard, Escape); 5 has no input yet
      auto buttons = [&](int p) { return uint8_t((sw(m_inputs->punch[p]) ? 0x02 : 0) | (sw(m_inputs->kick[p]) ? 0x04 : 0)); };
      p1 = uint8_t((p1 & 0xF0) | buttons(0));
      p2 = uint8_t((p2 & 0xF0) | buttons(1));
      uint8_t extra2 = 0;
      extra2 |= sw(m_inputs->guard[0]) ? 0x20 : 0;
      extra2 |= sw(m_inputs->escape[0]) ? 0x10 : 0;
      extra2 |= sw(m_inputs->guard[1]) ? 0x01 : 0;
      extra2 |= sw(m_inputs->escape[1]) ? 0x02 : 0;
      m_extraPorts[1] = uint8_t(~extra2);
    }
    if (m_spidman)
    {
      // Spider-Man (MAME's spidman ports): buttons 1 and 2 only
      p1 &= ~0x0C;
      p2 &= ~0x0C;
    }
    if (m_brivalProtection)
    {
      // Burning Rival's buttons 4-6 on the 8255's port B (MAME's EXTRA2):
      // button 4 on Escape; Supermodel has no inputs for 5 and 6 yet
      uint8_t extra2 = 0;
      extra2 |= sw(m_inputs->escape[0]) ? 0x20 : 0;
      extra2 |= sw(m_inputs->escape[1]) ? 0x01 : 0;
      m_extraPorts[1] = uint8_t(~extra2);
    }
  }
  if (m_multi32)
  {
    service12 &= ~0x08;   // (coin 2 is on the second chip; start 2 on both)
    uint8_t p1B = 0;
    uint8_t p2B = 0;
    uint8_t service12B = 0;
    service12B |= sw(m_inputs->service[1]) ? 0x01 : 0;
    service12B |= sw(m_inputs->test[1]) ? 0x02 : 0;
    service12B |= sw(m_inputs->coin[1]) ? 0x04 : 0;
    service12B |= sw(m_inputs->start[1]) ? 0x10 : 0;
    p1 = p2 = 0;
    if (m_game.inputs & Game::INPUT_TWIN_JOYSTICKS)
    {
      // Title Fight (MAME's titlef ports): each player's two joysticks, the
      // left glove on P1_A, the right on P2_A (player 2's on the second chip,
      // who has no inputs yet); start 2 on the first chip only
      auto stick = [&](const std::shared_ptr<CSwitchInput> &down, const std::shared_ptr<CSwitchInput> &up,
                       const std::shared_ptr<CSwitchInput> &right, const std::shared_ptr<CSwitchInput> &left) -> uint8_t
      {
        return uint8_t((sw(down) ? 0x10 : 0) | (sw(up) ? 0x20 : 0) | (sw(right) ? 0x40 : 0) | (sw(left) ? 0x80 : 0));
      };
      p1 = stick(m_inputs->twinJoyDown1, m_inputs->twinJoyUp1, m_inputs->twinJoyRight1, m_inputs->twinJoyLeft1);
      p2 = stick(m_inputs->twinJoyDown2, m_inputs->twinJoyUp2, m_inputs->twinJoyRight2, m_inputs->twinJoyLeft2);
      service12B &= ~0x10;
    }
    else if (m_game.inputs & Game::INPUT_JOYSTICK1)
    {
      // Hard Dunk (MAME's harddunk ports): players 1 and 2 on the first chip,
      // a joystick and buttons 1-4 (Punch, Kick, Guard, Escape); start 2 on
      // the first chip only. Players 3-6 (the second chip, the 8255) have no
      // inputs yet
      for (int p = 0; p < 2; p++)
      {
        uint8_t v = 0;
        v |= sw(m_inputs->punch[p]) ? 0x01 : 0;
        v |= sw(m_inputs->kick[p]) ? 0x02 : 0;
        v |= sw(m_inputs->guard[p]) ? 0x04 : 0;
        v |= sw(m_inputs->escape[p]) ? 0x08 : 0;
        v |= sw(m_inputs->down[p]) ? 0x10 : 0;
        v |= sw(m_inputs->up[p]) ? 0x20 : 0;
        v |= sw(m_inputs->right[p]) ? 0x40 : 0;
        v |= sw(m_inputs->left[p]) ? 0x80 : 0;
        (p == 0 ? p1 : p2) = v;
      }
      service12B &= ~0x10;
    }
    else if (m_scross)
    {
      // Stadium Cross (MAME's scross ports): P1_A attack, wheelie (active
      // high: set when not pressed, as the port is inverted below) and brake,
      // on VR1, VR2 and the brake pedal; player 2's on the second chip. The
      // A/D converter below
      p1 |= sw(m_inputs->vr[0]) ? 0x01 : 0;
      p1 |= sw(m_inputs->vr[1]) ? 0 : 0x02;
      p1 |= analog(m_inputs->brake, 0) >= 0x40 ? 0x04 : 0;
      p1B |= sw(m_inputs->vehicle2Button[0]) ? 0x01 : 0;
      p1B |= sw(m_inputs->vehicle2Button[1]) ? 0 : 0x02;
      p1B |= analog(m_inputs->brake2, 0) >= 0x40 ? 0x04 : 0;
    }
    else
    {
      // OutRunners (MAME's orunners ports): P1_A shift up/down, P2_A
      // DJ/music, << and >>; player 2's on the second chip. The A/D
      // converter: wheel, accelerator, brake of each player (player 2's
      // pedals in the second bank)
      p1 |= sw(m_inputs->gearShiftUp) ? 0x01 : 0;
      p1 |= sw(m_inputs->gearShiftDown) ? 0x02 : 0;
      p2 |= sw(m_inputs->vr[0]) ? 0x01 : 0;
      p2 |= sw(m_inputs->vr[1]) ? 0x02 : 0;
      p2 |= sw(m_inputs->vr[2]) ? 0x04 : 0;
      p1B |= sw(m_inputs->gearShiftUp2) ? 0x01 : 0;
      p1B |= sw(m_inputs->gearShiftDown2) ? 0x02 : 0;
      p2B |= sw(m_inputs->vehicle2Button[0]) ? 0x01 : 0;
      p2B |= sw(m_inputs->vehicle2Button[1]) ? 0x02 : 0;
      p2B |= sw(m_inputs->vehicle2Button[2]) ? 0x04 : 0;
    }
    m_inputPorts[1][0] = uint8_t(~p1B);
    m_inputPorts[1][1] = uint8_t(~p2B);
    m_inputPorts[1][2] = 0xFF;
    m_inputPorts[1][4] = uint8_t(~service12B);
    m_inputPorts[1][5] = 0xFF;
    const uint8_t wheel1 = analog(m_inputs->steering, 0x80);
    const uint8_t wheel2 = analog(m_inputs->steering2, 0x80);
    m_analog[1] = analog(m_inputs->accelerator, 0);
    if (m_scross)
    {
      // each player's handlebar (reversed) and throttle
      m_analog[0] = reversed(wheel1);
      m_analog[2] = reversed(wheel2);
      m_analog[3] = analog(m_inputs->accelerator2, 0);
      m_analog[6] = 0;
      m_analog[7] = 0;
    }
    else
    {
      m_analog[0] = wheel1;
      m_analog[2] = analog(m_inputs->brake, 0);
      m_analog[3] = wheel2;
      m_analog[6] = analog(m_inputs->accelerator2, 0);
      m_analog[7] = analog(m_inputs->brake2, 0);
    }
  }
  if (m_usCoins)
  {
    // the US sets (MAME's ga2u, arabfgtu, spidmanu ports): coins 1 and 2 on
    // EXTRA3 bits 3 and 2; the service port's coin bits are coins 3 and 4
    service12 &= ~0x0C;
    uint8_t extra3 = 0;
    extra3 |= sw(m_inputs->coin[0]) ? 0x08 : 0;
    extra3 |= sw(m_inputs->coin[1]) ? 0x04 : 0;
    m_extraPorts[2] = uint8_t(~extra3);
  }
  m_inputPorts[0][0] = uint8_t(~p1);
  m_inputPorts[0][1] = uint8_t(~p2);
  m_inputPorts[0][2] = 0xFF;
  m_inputPorts[0][4] = uint8_t(~service12);
  m_inputPorts[0][5] = uint8_t(~service34);   // (bit 7: the EEPROM)
}


/******************************************************************************
 Frame
******************************************************************************/

// The cycles of each CPU in a slice, exactly: the credit (m_v60Frac etc.)
// counts in 1/SLICES_PER_SECOND of a cycle, so it holds whole numbers and
// doesn't drift (a frame is a whole number of cycles every 6 frames, and a
// double sum fell a cycle short, moving an interrupt by an instruction)
static int TakeCycles(double &credit, double hz)
{
  credit += hz;
  const double cycles = std::floor(credit / SLICES_PER_SECOND);
  credit -= cycles * SLICES_PER_SECOND;
  return int(cycles);
}

void CSystem32::RunSlice()
{
  // As MAME's scheduler: the V60 stops when a timer is due, a timeslice that
  // ended early (an IRQ line changed) goes on, and an overshoot is paid back
  // in the next slice
  int budget = TakeCycles(m_v60Frac, m_v60Hz);
  while (budget > 0)
  {
    int run = budget;
    for (int64_t t : m_timer)
      if (t > 0 && t < run)
        run = int(t);
    const int done = m_v60.Run(run);
    m_v60Cycles += done;
    RunTimers(done);
    budget -= done;
    if (done <= 0 || m_v60.IsFatalHalted())
      break;
  }
  m_v60Frac += double(budget) * SLICES_PER_SECOND;

  const int z80Run = TakeCycles(m_z80Frac, m_z80Hz);
  if (z80Run > 0)
  {
    YMSync();
    if (!m_soundResetHeld)
      m_z80.Run(z80Run);
    m_z80Cycles += z80Run;
  }

  if (m_hasV25)
  {
    const int v25Run = TakeCycles(m_v25Frac, V25_HZ);
    if (v25Run > 0)
      m_v25.Run(v25Run);
  }
}

// The frame is drawn at the start of vblank (as MAME's screen update); the
// Multi 32's two screens side by side
void CSystem32::BuildVideoFrame()
{
  const int screens = m_multi32 ? 2 : 1;
  m_video.screens = screens;
  m_video.flipY = m_game.name == "holo";   // seen through a mirror (MAME: ORIENTATION_FLIP_Y)
  int width = 320;
  if (m_softwareRender)
  {
    // mixed in software, shown as an image
    if (screens == 1)
      m_videoChip.DrawFrame(0, m_video.softwareImage, width, m_displayEnable[0] != 0, m_tilebankExternal);
    else
    {
      static std::vector<uint32_t> image[2];
      for (int i = 0; i < 2; i++)
        m_videoChip.DrawFrame(i, image[i], width, m_displayEnable[i] != 0, m_tilebankExternal);
      m_video.softwareImage.resize(size_t(width) * 2 * CSystem32Video::HEIGHT);
      for (int y = 0; y < CSystem32Video::HEIGHT; y++)
        for (int i = 0; i < 2; i++)
          std::copy_n(&image[i][size_t(y) * width], width, &m_video.softwareImage[(size_t(y) * 2 + i) * width]);
    }
    m_video.softwareWidth = unsigned(width * screens);
    m_video.softwareHeight = CSystem32Video::HEIGHT;
    m_video.gpu[0] = m_video.gpu[1] = nullptr;
  }
  else
  {
    // the layers and the sprite frame buffer, mixed by the renderer's shader
    for (int i = 0; i < screens; i++)
    {
      m_videoChip.DrawFrame(i, m_video.softwareImage, width, m_displayEnable[i] != 0, m_tilebankExternal, &m_gpuFrame[i]);
      m_video.gpu[i] = &m_gpuFrame[i];
    }
  }
  m_video.valid = true;
}

// The interrupts and the video at the start of line m_line
void CSystem32::LineEvents()
{
  m_videoChip.PollSpriteList();      // a sprite list waiting on a jump to itself
  if (m_line == 0)
  {
    if (m_frameNumber > 0)           // (MAME's timer for it is set at the start of vblank)
      SignalV60IRQ(MAIN_IRQ_VBSTOP); // end of vblank
  }
  else if (m_line == 1)
    UpdateSprites();                 // 50 us after the end of vblank
  else if (m_line == VBLANK_LINE)
  {
    BuildVideoFrame();
    SignalV60IRQ(MAIN_IRQ_VBSTART);  // start of vblank
    if (m_darkedgeProtection)
      DarkEdgeVblank();
    if (m_f1lapProtection)
      F1LapVblank();
    m_comm.Tick();                   // the communication board (MAME's check_vint_irq)
  }
}

// The dual-board games: the sub board's screen to the right of this one's
void CSystem32::AddSubScreen()
{
  const CSystem32Render::VideoFrame &sub = m_sub->m_video;
  if (!sub.valid)
    return;
  m_video.screens = 2;
  if (m_softwareRender)
  {
    const unsigned w0 = m_video.softwareWidth, w1 = sub.softwareWidth, h = CSystem32Video::HEIGHT;
    std::vector<uint32_t> image(size_t(w0 + w1) * h);
    for (unsigned y = 0; y < h; y++)
    {
      std::copy_n(&m_video.softwareImage[size_t(y) * w0], w0, &image[size_t(y) * (w0 + w1)]);
      std::copy_n(&sub.softwareImage[size_t(y) * w1], w1, &image[size_t(y) * (w0 + w1) + w0]);
    }
    m_video.softwareImage.swap(image);
    m_video.softwareWidth = w0 + w1;
  }
  else
    m_video.gpu[1] = sub.gpu[0];
}

double CSystem32::GetNativeRefreshRateHz(void) const
{
  return FRAME_HZ;
}

void CSystem32::RunFrame(void)
{
  UpdateInputs();
  if (m_sub)
    m_sub->UpdateInputs();

  // The frame runs from the start of vblank (line 224) round to the end of
  // line 223, as MAME's screen starts at the start of vblank at power on: the
  // start of vblank (the video frame, the interrupt) ends the frame, so the
  // first comes a frame after power on and the interrupts keep MAME's phase
  // to the CPU
  for (int i = 0; i < TOTAL_LINES; i++)
  {
    m_line = (VBLANK_LINE + i) % TOTAL_LINES;
    if (i > 0)
    {
      LineEvents();
      if (m_sub)
      {
        m_sub->m_line = m_line;
        m_sub->LineEvents();
      }
    }
    for (int s = 0; s < SLICES_PER_LINE; s++)
    {
      RunSlice();
      if (m_sub)
        m_sub->RunSlice();
    }
  }
  // Debugging aid: a file to which each frame writes its number, the V60's PC
  // and the byte sums of each KB of work RAM, at the start of vblank before
  // its interrupt (frame n is MAME's frame_done() n - 1), to compare with MAME
  if (const char *sums = getenv("SUPERMODEL_SYSTEM32_RAM_SUMS"))
  {
    static FILE *file = fopen(sums, "w");
    if (file)
    {
      fprintf(file, "%llu %06X", (unsigned long long) m_frameNumber + 1, m_v60.GetPC());
      for (size_t kb = 0; kb + 1024 <= m_workRAM.size(); kb += 1024)
      {
        unsigned sum = 0;
        for (size_t i = 0; i < 1024; i++)
          sum += m_workRAM[kb + i];
        fprintf(file, " %X", sum);
      }
      fprintf(file, "\n");
      fflush(file);
    }
  }

  m_line = VBLANK_LINE;
  LineEvents();
  if (m_sub)
  {
    m_sub->m_line = m_line;
    m_sub->LineEvents();
  }

  m_frameNumber++;
  if (m_sub)
  {
    m_sub->m_frameNumber++;
    AddSubScreen();
  }

  // Debugging aid: "n:prefix" writes every n-th frame to prefix_<frame>.bmp
  if (const char *every = getenv("SUPERMODEL_SYSTEM32_DUMP_EVERY"))
  {
    unsigned n = 0;
    char prefix[1000] = { 0 };
    if (m_render && sscanf(every, "%u:%999s", &n, prefix) == 2 && n && (m_frameNumber % n) == 0)
    {
      char file[1024];
      snprintf(file, sizeof(file), "%s_%05u.bmp", prefix, (unsigned) m_frameNumber);
      m_render->RequestDump(file);
    }
  }

  // Debugging aid: "frame:start:end" disassembles the V60 program from start to end at that frame
  if (const char *dis = getenv("SUPERMODEL_SYSTEM32_DISASM"))
  {
    unsigned frame = 0, start = 0, end = 0;
    if (sscanf(dis, "%u:%x:%x", &frame, &start, &end) == 3 && frame == m_frameNumber)
    {
      DebugLog("System 32 V60 PC=%06X PSW=%08X\n", m_v60.GetPC(), m_v60.GetPSW());
      for (unsigned r = 0; r < 32; r += 4)
        DebugLog("  R%-2u %08X  R%-2u %08X  R%-2u %08X  R%-2u %08X\n", r, m_v60.GetReg(r), r + 1, m_v60.GetReg(r + 1), r + 2, m_v60.GetReg(r + 2), r + 3, m_v60.GetReg(r + 3));
      for (uint32_t pc = start; pc < end; )
      {
        unsigned len = 1;
        std::string text = m_v60.Disassemble(pc, &len);
        DebugLog("  %06X  %s\n", pc, text.c_str());
        pc += std::max(len, 1u);
      }
    }
  }

  if (const char *log = getenv("SUPERMODEL_SYSTEM32_LOG"))
    if ((m_frameNumber % 60) == 0)
    {
      (void) log;
      DebugLog("System 32 frame %llu: V60 PC=%06X%s Z80 PC=%04X%s IRQ pend=%02X mask=%02X\n", (unsigned long long) m_frameNumber,
        m_v60.GetPC(), m_v60.IsFatalHalted() ? " (FATAL)" : "", m_z80.GetPC(), m_soundResetHeld ? " (reset)" : "",
        m_v60IRQControl[7], m_v60IRQControl[6]);
    }

  MixAudio();
  RenderFrame();
}

void CSystem32::RenderFrame(void)
{
  if (BeginFrameVideo() && m_render)
  {
    m_render->DrawFrame(m_video);
    if (m_superAA)
      m_superAA->Draw();
  }
  EndFrameVideo();
}

void CSystem32::Reset(void)
{
  // interrupt controller
  memset(m_v60IRQControl, 0xFF, sizeof(m_v60IRQControl));
  m_timer[0] = m_timer[1] = -1;
  m_v60.SetIRQLine(false);
  m_soundIRQVector = 0;
  m_soundIRQInput = 0;

  // I/O chips: all ports input, outputs cleared (CNT2 low: the Z80 held in reset)
  for (int chip = 0; chip < (m_multi32 ? 2 : 1); chip++)
  {
    m_io[chip] = IOChip();
    for (unsigned i = 0; i < 8; i++)
      IOPortOutput(chip, i, 0);
    IOCntOutput(chip, 0);
  }
  m_soundResetHeld = true;
  m_analogBank = 0;
  for (auto &t : m_trackball)
    t = Trackball();
  m_trackballAxisValid = false;
  m_highGear = false;

  m_spriteRenderCount = 0;
  m_videoChip.Reset();
  memset(m_spriteControl, 0, sizeof(m_spriteControl));
  memset(m_spriteControlLatched, 0, sizeof(m_spriteControlLatched));
  m_adcShift = 0;
  m_soundBank = 0;
  m_v60Frac = m_z80Frac = m_v25Frac = 0.0;
  m_ppiControl = 0x9B;
  m_ppiOutput[0] = m_ppiOutput[1] = m_ppiOutput[2] = 0;

  // the memory timing codes as the games write them (Golden Axe 2, Spider-Man)
  static const uint8_t timing[16] = { 0, 0, 3, 2, 2, 0, 0, 2, 0, 0, 0, 0, 3, 2, 0, 0 };
  for (unsigned i = 0; i < 16; i++)
    SetMemTiming(i, timing[i]);
  m_v60.Reset();
  m_z80.Reset();
  if (m_hasV25)
    m_v25.Reset();
  for (auto &ym : m_ym)
    if (ym)
      ym->Reset();
  m_rf5c68.Reset();
  if (m_multiPCM)
  {
    m_multiPCM->Reset();
    SetPCMBank(0);
  }
  ResetAudio();
  m_eeprom.Reset();
  m_comm.Reset();
  if (m_sub)
    m_sub->Reset();

  DebugLog("System 32 reset\n");
}


/******************************************************************************
 Save states, NVRAM
******************************************************************************/

void CSystem32::SaveState(CBlockFile *SaveState)
{
  SaveState->NewBlock(Block("System 32").c_str(), __FILE__);
  SaveState->Write(m_workRAM.data(), (uint32_t) m_workRAM.size());
  SaveState->Write(m_videoRAM.data(), (uint32_t) (m_videoRAM.size() * 2));
  SaveState->Write(m_spriteRAM.data(), (uint32_t) (m_spriteRAM.size() * 2));
  SaveState->Write(m_paletteRAM[0].data(), (uint32_t) (m_paletteRAM[0].size() * 2));
  SaveState->Write(m_sharedRAM.data(), (uint32_t) m_sharedRAM.size());
  SaveState->Write(m_mixerControl[0]);
  SaveState->Write(m_v60IRQControl);
  SaveState->Write(m_timer);
  SaveState->Write(m_spriteControl);
  SaveState->Write(m_spriteControlLatched);
  SaveState->Write(m_spriteRenderCount);
  SaveState->Write(m_soundIRQControl);
  SaveState->Write(m_soundIRQInput);
  SaveState->Write(m_soundIRQVector);
  SaveState->Write(m_soundDummy);
  SaveState->Write(m_soundBank);
  SaveState->Write(m_soundResetHeld);
  SaveState->Write(m_z80Cycles);
  SaveState->Write(m_io[0].outputLatch);
  SaveState->Write(m_io[0].dir);
  SaveState->Write(m_io[0].cnt);
  SaveState->Write(m_displayEnable[0]);
  SaveState->Write(m_tilebankExternal);
  SaveState->Write(m_adcShift);
  SaveState->Write(m_random);
  SaveState->Write(m_frameNumber);
  m_v60.SaveState(SaveState, Block("System 32 V60").c_str());
  SaveState->NewBlock(Block("System 32 memory timing").c_str(), __FILE__);
  SaveState->Write(m_memTiming, sizeof(m_memTiming));
  m_z80.SaveState(SaveState, Block("System 32 Z80").c_str());
  m_ym[0]->SaveState(SaveState, Block("System 32 YM3438 1").c_str());
  if (m_ym[1])
    m_ym[1]->SaveState(SaveState, Block("System 32 YM3438 2").c_str());
  m_rf5c68.SaveState(SaveState, Block("System 32 RF5C68").c_str());
  m_videoChip.SaveState(SaveState, m_blockPrefix);
  m_eeprom.SaveState(SaveState, Block("93C46").c_str());
  if (m_multi32)
  {
    SaveState->NewBlock(Block("System Multi 32").c_str(), __FILE__);
    SaveState->Write(m_paletteRAM[1].data(), (uint32_t) (m_paletteRAM[1].size() * 2));
    SaveState->Write(m_mixerControl[1]);
    SaveState->Write(m_io[1].outputLatch);
    SaveState->Write(m_io[1].dir);
    SaveState->Write(m_io[1].cnt);
    SaveState->Write(m_displayEnable[1]);
    SaveState->Write(m_analogBank);
    SaveState->Write(m_pcmBank);
    m_multiPCM->SaveState(SaveState, Block("System Multi 32 MultiPCM").c_str());
  }
  if (m_hasV25)
  {
    SaveState->NewBlock(Block("System 32 protection").c_str(), __FILE__);
    SaveState->Write(m_dualPortRAM);
    SaveState->Write(m_ppiControl);
    m_v25.SaveState(SaveState, Block("System 32 V25").c_str());
  }
  if (m_has4Player)
  {
    SaveState->NewBlock(Block("System 32 8255").c_str(), __FILE__);
    SaveState->Write(m_ppiControl);
    SaveState->Write(m_ppiOutput);
  }
  SaveState->NewBlock(Block("System 32 EEPROM timing").c_str(), __FILE__);
  SaveState->Write(m_v60Cycles);
  SaveState->Write(m_eeprom.GetReadyTime());
  if (m_hasTrackball)
  {
    SaveState->NewBlock(Block("System 32 trackball").c_str(), __FILE__);
    for (const auto &t : m_trackball)
    {
      SaveState->Write(t.x);
      SaveState->Write(t.y);
      SaveState->Write(t.startX);
      SaveState->Write(t.startY);
    }
  }
  m_comm.SaveState(SaveState, Block("System 32 comm"));
  if (m_sub)
  {
    SaveState->NewBlock("System 32 dual", __FILE__);
    SaveState->Write(m_dualCommsRAM.data(), uint32_t(m_dualCommsRAM.size() * 2));
    SaveState->Write(m_arescueDSPIO);
    // Unused (was the Air Rescue lever position, now an input). Always 0; keeps old save states loadable. Do not reuse.
    int32_t unused = 0;
    SaveState->Write(unused);
    m_sub->SaveState(SaveState);
  }
}

void CSystem32::LoadState(CBlockFile *SaveState)
{
  if (Result::OKAY != SaveState->FindBlock(Block("System 32").c_str()))
  {
    ErrorLog("Unable to load System 32 state. Save state file is corrupt.");
    return;
  }
  SaveState->Read(m_workRAM.data(), (uint32_t) m_workRAM.size());
  SaveState->Read(m_videoRAM.data(), (uint32_t) (m_videoRAM.size() * 2));
  SaveState->Read(m_spriteRAM.data(), (uint32_t) (m_spriteRAM.size() * 2));
  SaveState->Read(m_paletteRAM[0].data(), (uint32_t) (m_paletteRAM[0].size() * 2));
  SaveState->Read(m_sharedRAM.data(), (uint32_t) m_sharedRAM.size());
  SaveState->Read(m_mixerControl[0]);
  SaveState->Read(m_v60IRQControl);
  SaveState->Read(m_timer);
  SaveState->Read(m_spriteControl);
  SaveState->Read(m_spriteControlLatched);
  SaveState->Read(m_spriteRenderCount);
  SaveState->Read(m_soundIRQControl);
  SaveState->Read(m_soundIRQInput);
  SaveState->Read(m_soundIRQVector);
  SaveState->Read(m_soundDummy);
  SaveState->Read(m_soundBank);
  SaveState->Read(m_soundResetHeld);
  SaveState->Read(m_z80Cycles);
  SaveState->Read(m_io[0].outputLatch);
  SaveState->Read(m_io[0].dir);
  SaveState->Read(m_io[0].cnt);
  SaveState->Read(m_displayEnable[0]);
  SaveState->Read(m_tilebankExternal);
  SaveState->Read(m_adcShift);
  SaveState->Read(m_random);
  SaveState->Read(m_frameNumber);
  m_v60.LoadState(SaveState, Block("System 32 V60").c_str());
  if (Result::OKAY == SaveState->FindBlock(Block("System 32 memory timing").c_str()))
  {
    uint8_t timing[16];
    SaveState->Read(timing, sizeof(timing));
    for (unsigned i = 0; i < 16; i++)
      SetMemTiming(i, timing[i]);
  }
  m_z80.LoadState(SaveState, Block("System 32 Z80").c_str());
  m_ym[0]->LoadState(SaveState, Block("System 32 YM3438 1").c_str());
  if (m_ym[1])
    m_ym[1]->LoadState(SaveState, Block("System 32 YM3438 2").c_str());
  m_rf5c68.LoadState(SaveState, Block("System 32 RF5C68").c_str());
  m_videoChip.LoadState(SaveState, m_blockPrefix);
  m_eeprom.LoadState(SaveState, Block("93C46").c_str());
  if (m_multi32 && Result::OKAY == SaveState->FindBlock(Block("System Multi 32").c_str()))
  {
    SaveState->Read(m_paletteRAM[1].data(), (uint32_t) (m_paletteRAM[1].size() * 2));
    SaveState->Read(m_mixerControl[1]);
    SaveState->Read(m_io[1].outputLatch);
    SaveState->Read(m_io[1].dir);
    SaveState->Read(m_io[1].cnt);
    SaveState->Read(m_displayEnable[1]);
    SaveState->Read(m_analogBank);
    uint8_t pcmBank = 0;
    SaveState->Read(pcmBank);
    SetPCMBank(pcmBank);
    m_multiPCM->LoadState(SaveState, Block("System Multi 32 MultiPCM").c_str());
  }
  if (m_hasV25 && Result::OKAY == SaveState->FindBlock(Block("System 32 protection").c_str()))
  {
    SaveState->Read(m_dualPortRAM);
    SaveState->Read(m_ppiControl);
    m_v25.LoadState(SaveState, Block("System 32 V25").c_str());
  }
  if (m_has4Player && Result::OKAY == SaveState->FindBlock(Block("System 32 8255").c_str()))
  {
    SaveState->Read(m_ppiControl);
    SaveState->Read(m_ppiOutput);
  }
  uint64_t eepromReady = 0;   // (states saved before it had this block: not busy)
  if (Result::OKAY == SaveState->FindBlock(Block("System 32 EEPROM timing").c_str()))
  {
    SaveState->Read(m_v60Cycles);
    SaveState->Read(eepromReady);
  }
  else
    m_v60Cycles = 0;
  m_eeprom.SetReadyTime(eepromReady);
  if (m_hasTrackball && Result::OKAY == SaveState->FindBlock(Block("System 32 trackball").c_str()))
  {
    for (auto &t : m_trackball)
    {
      SaveState->Read(t.x);
      SaveState->Read(t.y);
      SaveState->Read(t.startX);
      SaveState->Read(t.startY);
    }
    m_trackballAxisValid = false;
  }
  m_comm.LoadState(SaveState, Block("System 32 comm"));
  if (m_sub && Result::OKAY == SaveState->FindBlock("System 32 dual"))
  {
    SaveState->Read(m_dualCommsRAM.data(), uint32_t(m_dualCommsRAM.size() * 2));
    SaveState->Read(m_arescueDSPIO);
    // Unused (see SaveState); do not reuse
    int32_t unused;
    SaveState->Read(unused);
    m_sub->LoadState(SaveState);
  }
  UpdateIRQState();
  UpdateSoundIRQState();
  ResetAudio();
}

void CSystem32::SaveNVRAM(CBlockFile *NVRAM)
{
  m_eeprom.SaveState(NVRAM, Block("93C46").c_str());
  if (m_sub)
    m_sub->SaveNVRAM(NVRAM);
}

void CSystem32::LoadNVRAM(CBlockFile *NVRAM)
{
  m_eeprom.LoadState(NVRAM, Block("93C46").c_str());
  if (m_sub)
    m_sub->LoadNVRAM(NVRAM);
}

void CSystem32::ClearNVRAM(void)
{
  m_eeprom.Clear();
  if (!m_eepromDefault.empty())
    m_eeprom.SetContents(m_eepromDefault.data(), unsigned(m_eepromDefault.size()));
  if (m_sub)
    m_sub->ClearNVRAM();
}


/******************************************************************************
 Initialization
******************************************************************************/

void CSystem32::AttachRenderers(IRender2D *Render2DPtr, IRender3D *Render3DPtr, SuperAA *superAA)
{
  (void) Render3DPtr;
  m_render = dynamic_cast<CSystem32Render *>(Render2DPtr);
  m_superAA = superAA;
  if (!m_render)
    ErrorLog("System 32: the 2D renderer is not the System 32 renderer. Nothing will be drawn.");
}

bool CSystem32::LoadROMs(const ROMSet &rom_set)
{
  auto load = [&](const char *region, std::vector<uint8_t> &dest, size_t size, bool required, bool mirror = false) -> bool
  {
    dest.assign(size, 0xFF);
    ROM rom = rom_set.GetROM(region);
    if (!rom.size)
    {
      if (required)
        ErrorLog("System 32: ROM region '%s' is missing.", region);
      return !required;
    }
    rom.CopyTo(dest.data(), std::min(rom.size, size));
    if (!mirror)
      return true;
    // a smaller graphics region repeats, as MAME masks the addresses with
    // its size (Rad Mobile's 8 MB of sprites)
    size_t regionSize = 1;
    while (regionSize < rom.size)
      regionSize <<= 1;
    for (size_t at = regionSize; at < size; at += regionSize)
      std::copy_n(dest.data(), std::min(regionSize, size - at), dest.data() + at);
    return true;
  };
  if (!load("maincpu", m_maincpu, 0x200000, true))
    return false;
  // the 16-bit data ROMs at 100000 (MAME's ROM_LOAD16_BYTE pairs)
  ROM data = rom_set.GetROM("maincpu_data");
  if (data.size)
    data.CopyTo(&m_maincpu[0x100000], std::min<size_t>(data.size, 0x100000));
  // the V25 protection CPU (Golden Axe 2), its ROM's address lines scrambled
  ROM mcu = rom_set.GetROM("mcu");
  m_hasV25 = mcu.size != 0;
  if (m_hasV25)
  {
    std::vector<uint8_t> raw(0x10000, 0xFF);
    mcu.CopyTo(raw.data(), std::min<size_t>(mcu.size, raw.size()));
    m_mcuROM.resize(0x10000);
    for (unsigned i = 0; i < 0x10000; i++)
      m_mcuROM[i] = raw[UnscrambleV25Address(i)];
  }
  // a default EEPROM image (MAME's ROM_REGION16_BE "eeprom": big-endian
  // words), used when there is no NVRAM file
  ROM eeprom = rom_set.GetROM("eeprom");
  m_eepromDefault.clear();
  if (eeprom.size >= 2)
  {
    std::vector<uint8_t> raw(eeprom.size);
    eeprom.CopyTo(raw.data(), raw.size());
    for (size_t i = 0; i + 1 < raw.size() && m_eepromDefault.size() < 64; i += 2)
      m_eepromDefault.push_back(uint16_t((raw[i] << 8) | raw[i + 1]));
  }
  // the Z80's ROM: its size (a power of 2) is where the banks wrap
  ROM sound = rom_set.GetROM("soundcpu");
  size_t soundSize = 0x2000;
  while (soundSize < sound.size && soundSize < 0x400000)
    soundSize <<= 1;
  // the Multi 32's MultiPCM samples
  if (m_multi32 && !load("pcm", m_pcmROM, 0x400000, true))
    return false;
  return load("soundcpu", m_soundROM, std::max<size_t>(soundSize, 0xA000), true)
      && load("tiles", m_tileROM, 0x400000, false, true)
      && load("sprites", m_spriteROM, 0x1000000, false, true);
}

Result CSystem32::Init(const Game &game, const ROMSet &rom_set)
{
  m_game = game;
  if (std::find(std::begin(s_boards), std::end(s_boards), this) == std::end(s_boards))
    for (CSystem32 *&board : s_boards)
      if (!board)
      {
        board = this;
        break;
      }
  m_multi32 = game.stepping == Game::Stepping::SYSTEM32_MULTI;
  m_v60Hz = m_multi32 ? MULTI32_CLOCK / 2 : MAIN_CLOCK / 2;
  m_z80Hz = m_multi32 ? MULTI32_MAIN_CLOCK / 4 : MAIN_CLOCK / 4;
  m_timer0Hz = m_multi32 ? MULTI32_MAIN_CLOCK / 2 : MAIN_CLOCK / 2;

  if (!LoadROMs(rom_set))
    return Result::FAIL;

  m_workRAM.assign(m_multi32 ? 0x20000 : 0x10000, 0);
  m_videoRAM.assign(0x20000 / 2, 0);
  m_videoRAM[0x1FF00 / 2] = 0x8000;
  m_spriteRAM.assign(0x20000 / 2, 0);
  for (auto &p : m_paletteRAM)
    p.assign(0x4000, 0);
  m_sharedRAM.assign(0x2000, 0);
  for (auto &mixer : m_mixerControl)
    for (auto &w : mixer)
      w = 0xFFFF;

  if (m_multi32)
    m_v60.SetV70();
  m_v60.AttachBus(this, nullptr);
  m_v60.SetIRQAckCallback([this]() { return IRQAcknowledge(); });
  m_v60.SetFetchRegion(0x000000, 0x200000, &m_maincpu[0]);
  m_v60.SetFetchRegion(0xF00000, 0x100000, &m_maincpu[0]);

  m_soundBus.board = this;
  // the 4-player board (8255 at C00060): with the V25 (Golden Axe 2, Arabian
  // Fight) or without (MAME's sega_system32_4p: Burning Rival, Spider-Man)
  const bool brival = game.name == "brival" || game.parent == "brival";
  const bool darkedge = game.name == "darkedge" || game.parent == "darkedge";
  // (and the Multi 32's 6-player board: Hard Dunk)
  const bool harddunk = game.name == "harddunk" || game.parent == "harddunk";
  m_scross = game.name == "scross" || game.parent == "scross";
  m_alien3 = game.name == "alien3" || game.parent == "alien3";
  m_radr = game.name == "radr" || game.parent == "radr";
  m_slipstrm = game.name == "slipstrm" || game.parent == "slipstrm";
  m_f1lap = game.name == "f1lap" || game.parent == "f1lap";
  m_f1lapProtection = m_f1lap && game.name != "f1lapt";   // (MAME's init_f1lapt: none)
  m_spidman = game.name == "spidman" || game.parent == "spidman";
  m_dbzvrvsProtection = game.name == "dbzvrvs" || game.parent == "dbzvrvs";
  m_jleagueProtection = game.name == "jleague" || game.name == "jleagueo";   // (MAME's init_jleague)
  // the communication board's EPROM (MAME's set_linktype); linked to the next
  // machine with the network on (the Network options, as the Model 1 and 2
  // boards), else to itself. The sub board of the dual-board games has none
  const bool orunners = game.name == "orunners" || game.parent == "orunners";
  CSystem32Comm::Link link = CSystem32Comm::Link::NONE;
  if (m_radr)
    link = CSystem32Comm::Link::EPR14084;
  else if (m_scross || orunners)
    link = CSystem32Comm::Link::EPR15033;
  else if (m_f1lap)
    link = CSystem32Comm::Link::EPR15612;
  m_comm.Init(link, link != CSystem32Comm::Link::NONE ? m_server : nullptr,
              m_config["AddressOut"].ValueAs<std::string>(), uint16_t(m_config["PortOut"].ValueAs<unsigned>()),
              m_config["NetFrameSync"].ValueAsDefault<bool>(true));
  m_usCoins = game.name == "ga2u" || game.name == "arabfgtu" || game.name == "spidmanu";
  m_radm = game.name == "radm" || game.parent == "radm";
  if (m_dbzvrvsProtection)   // the analog board, nothing on the A/D converter (MAME: FF)
    std::fill(std::begin(m_analog), std::end(m_analog), uint8_t(0xFF));
  m_has4Player = m_hasV25 || brival || darkedge || harddunk || m_spidman;
  m_brivalProtection = brival;
  m_darkedgeProtection = darkedge;
  // the trackball board (MAME's sega_system32_track) and SegaSonic's protection
  const bool sonic = game.name == "sonic" || game.parent == "sonic";
  m_hasTrackball = sonic;
  m_sonicProtection = game.name == "sonic";
  if (m_hasV25)
  {
    m_protectionBus.board = this;
    // the opcode decryption differs per game (MAME's sega_system32_arf)
    const bool arf = game.name == "arabfgt" || game.parent == "arabfgt";
    m_v25.Init(&m_protectionBus, arf ? s_arfOpcodeTable : s_ga2OpcodeTable);
  }
  m_z80.Init(&m_soundBus, &CSystem32::SoundIRQCallback);
  // the YM3438s at the Z80's clock: the Z80 cycle count is their time base
  for (int i = 0; i < (m_multi32 ? 1 : 2); i++)
    m_ym[i] = std::make_unique<CYM3438>(uint32_t(m_z80Hz), 1);
  // sample rates in samples per Z80 cycle: the YM3438s clock / 144; the
  // RF5C68 (12.5 MHz) clock / 384 = 12500000 / (384 * 8053975); the Multi
  // 32's MultiPCM (10 MHz) clock / 224 = 10000000 / (224 * 8000000)
  m_streams[STREAM_YM1].den = m_streams[STREAM_YM2].den = 144;
  if (m_multi32)
  {
    m_multiPCM = std::make_unique<CMultiPCM>(uint32_t(MULTI32_CLOCK / 4));
    m_pcmBanked.assign(0x100000, 0);
    SetPCMBank(0);
    m_streams[STREAM_PCM].num = 5;
    m_streams[STREAM_PCM].den = 896;
  }
  else
  {
    m_streams[STREAM_PCM].num = 15625;
    m_streams[STREAM_PCM].den = 3865908;
  }
  m_outL.assign(MAX_SAMPLES_PER_FRAME, 0.0f);
  m_outR.assign(MAX_SAMPLES_PER_FRAME, 0.0f);
  m_outRL.assign(MAX_SAMPLES_PER_FRAME, 0.0f);
  m_outRR.assign(MAX_SAMPLES_PER_FRAME, 0.0f);
  ResetAudio();
  m_ym[0]->OnIRQ = [this](bool state)
  {
    if (state)
      SignalSoundIRQ(SOUND_IRQ_YM3438);
    else
      ClearSoundIRQ(SOUND_IRQ_YM3438);
  };

  CSystem32Video::Memory memory;
  memory.multi32 = m_multi32;
  memory.videoRAM = m_videoRAM.data();
  memory.spriteRAM = m_spriteRAM.data();
  memory.paletteRAM[0] = m_paletteRAM[0].data();
  memory.paletteRAM[1] = m_paletteRAM[1].data();
  memory.mixerControl[0] = m_mixerControl[0];
  memory.mixerControl[1] = m_mixerControl[1];
  memory.spriteControlLatched = m_spriteControlLatched;
  memory.tileROM = m_tileROM.data();
  memory.tileROMSize = m_tileROM.size();
  if (m_mainBoard)
  {
    // the sub board: the main board's sprite ROM (the same), so that the
    // renderer has one copy
    m_spriteROM.clear();
    m_spriteROM.shrink_to_fit();
    memory.spriteROM = m_mainBoard->m_spriteROM.data();
    memory.spriteROMSize = m_mainBoard->m_spriteROM.size();
  }
  else
  {
    memory.spriteROM = m_spriteROM.data();
    memory.spriteROMSize = m_spriteROM.size();
  }
  m_videoChip.Attach(memory);
  m_videoChip.Reset();
  m_softwareRender = m_config["SoftwareRendering"].ValueAsDefault<bool>(false);
  m_videoChip.RecordSpriteCommands(!m_softwareRender);

  m_eeprom.Init();
  // busy after each write or erase for MAME's times (eeprom_base_device), on
  // the V60's clock at the access (as MAME's machine().time()): Spider-Man and
  // Dragon Ball Z write all 64 words when they first boot, which takes ~7 frames
  auto us = [this](double t) { return uint64_t(std::ceil(m_v60Hz * t / 1e6)); };   // (ready at or after the time)
  m_eeprom.SetProgrammingTimes([this]() { return m_v60Cycles + uint64_t(std::max(m_v60.GetRunCycles(), 0)); },
                               us(1750), us(8000), us(1000), us(8000));
  if (!m_eepromDefault.empty())
    m_eeprom.SetContents(m_eepromDefault.data(), unsigned(m_eepromDefault.size()));

  // the dual-board games (MAME's sega_system32_dual_direct): a second board
  // with the same ROMs and 4 KB of RAM shared by the two. Air Rescue's DSP
  // board is on the main board
  const bool f1en = game.name == "f1en" || game.parent == "f1en";
  m_arescue = game.name.rfind("arescue", 0) == 0 || game.parent == "arescue";
  if ((f1en || m_arescue) && m_dualRole < 0)
  {
    m_dualRole = 0;
    m_arescueDSP = m_arescue;
    // the shared RAM: its power-on contents are undefined (the games clear
    // what they use), zeros here
    m_dualCommsRAM.assign(0x800, 0x0000);
    m_dualComms = m_dualCommsRAM.data();
    m_sub = std::make_unique<CSystem32>(m_config, m_inputs, nullptr);
    m_sub->m_dualRole = 1;
    m_sub->m_mainBoard = this;
    m_sub->m_dualComms = m_dualComms;
    // its own generator, not in step with the main board's (the seed is
    // arbitrary: the real boards' generators start wherever power-on leaves them)
    m_sub->m_random = ~m_random;
    m_sub->m_blockPrefix = "Sub ";
    if (m_sub->Init(game, rom_set) != Result::OKAY)
      return Result::FAIL;
  }

  // Print game information (once: not for the sub board)
  if (!m_mainBoard)
  {
    std::set<std::string> extra_hw;
    if (m_sub)
      extra_hw.insert("Second Board");
    if (m_arescueDSP)
      extra_hw.insert("DSP Board");
    if (m_hasV25)
      extra_hw.insert("Protection (V25)");
    else if (m_darkedgeProtection || m_f1lapProtection)
      extra_hw.insert("Protection (FD1149)");
    else if (m_sonicProtection || m_brivalProtection || m_dbzvrvsProtection || m_jleagueProtection)
      extra_hw.insert("Protection");
    if (game.netboard_present)
      extra_hw.insert("Communication Board");
    if (!game.version.empty())
      std::cout << "    Title:          " << game.title << " (" << game.version << ")" << std::endl;
    else
      std::cout << "    Title:          " << game.title << std::endl;
    std::cout << "    ROM Set:        " << game.name << std::endl;
    std::cout << "    Developer:      " << game.manufacturer << std::endl;
    std::cout << "    Year:           " << game.year << std::endl;
    std::cout << "    Hardware:       " << Game::SteppingName(game.stepping) << std::endl;
    if (extra_hw.empty())
      extra_hw.insert("None");
    std::cout << "    Extra Hardware: " << Util::Format(", ").Join(extra_hw) << std::endl;
    std::cout << std::endl;

    InfoLog("System 32: %s initialized.", game.title.c_str());
  }
  return Result::OKAY;
}

CSystem32::CSystem32(Util::Config::Node &config, CInputs *inputs, COutputs *outputs, std::shared_ptr<CNetServer> server)
  : m_config(config),
    m_inputs(inputs),
    m_outputs(outputs),
    m_server(server)
{
}

CSystem32::~CSystem32(void)
{
  if (m_config["DumpMemory"].ValueAsDefault<bool>(false))
  {
    // The second board of a two-board game (m_sub) adds the prefix "sub_"
    const std::string prefix = m_dualRole == 1 ? "sub_" : "";
    auto dump = [&](const char *name, const char *file, const auto &buf)
    {
      std::string path = prefix + file;
      Util::DumpMemory(name, path.c_str(), buf);
    };
    dump("work RAM", "work_ram.bin", m_workRAM);
    dump("video RAM", "video_ram.bin", m_videoRAM);
    dump("sprite RAM", "sprite_ram.bin", m_spriteRAM);
    dump("palette RAM 0", "palette_ram_0.bin", m_paletteRAM[0]);
    dump("palette RAM 1", "palette_ram_1.bin", m_paletteRAM[1]);
    dump("shared RAM", "shared_ram.bin", m_sharedRAM);
    dump("dual comms RAM", "dual_comms_ram.bin", m_dualCommsRAM);
  }

  for (CSystem32 *&board : s_boards)
    if (board == this)
      board = nullptr;
}
