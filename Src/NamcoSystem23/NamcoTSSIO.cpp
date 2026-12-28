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
 * NamcoTSSIO.cpp
 *
 * Namco's C78 JVS I/O boards. See NamcoTSSIO.h.
 *
 * Based on original work by smf in MAME. Portions Copyright (c) smf, used
 * under the BSD 3-Clause License: see Docs/README.txt.
 *
 * Memory: 0000-3FFF the program, C000-FB7F RAM, and
 *   - TSS-I/O: 6000-6001 the switches (active low), 6002 the lamps,
 *     7000-7005 the gun's position counters (X, Y start, Y end: low bytes,
 *     then high bytes), 7007 the counters' acknowledge;
 *   - ASCA-3A and ASCA-3: 6000-6003 the switches (active low), 6004-6005 the
 *     outputs, 6006-6007 the rotary encoders' counts since the last read.
 *
 * Ports (MAME's namco_c78_jvs_io and namco_tss_io): 4 the DIP switches and
 * the JVS sense lines (bit 2 out: this board's sense, initialized), 5 the
 * RS-485 driver (bit 2 out: RTS), 6 switches and lamps (bit 4: service, low),
 * 8 and 9 unused inputs. The DIP switches are all off (1).
 */

#include "NamcoTSSIO.h"
#include "BlockFile.h"
#include <algorithm>
#include <cstring>

void CNamcoTSSIO::Init(INamcoTSSIOHost *host, Board board, const uint8_t *rom, size_t romSize)
{
  m_host = host;
  m_board = board;
  m_rom = rom;
  m_romSize = romSize;
  m_ram.assign(0xFB80 - 0xC000, 0);
  m_cpu.Init(&m_chipHost);
}

void CNamcoTSSIO::Reset()
{
  std::fill(m_ram.begin(), m_ram.end(), 0);
  m_rts = false;
  m_senseInit = false;
  m_output = 0;
  m_ascaOutput = 0;
  m_rotaryPrev[0] = m_rotaryPrev[1] = 0;
  m_cpu.Reset();
}

void CNamcoTSSIO::JVSToIO(uint8_t data)
{
  if (!m_rts)
    m_cpu.SCIReceive(0, data);
}

uint8_t CNamcoTSSIO::Read8(uint16_t addr)
{
  if (addr < 0x4000)
    return addr < m_romSize ? m_rom[addr] : 0xFF;
  if (addr >= 0xC000 && addr < 0xFB80)
    return m_ram[addr - 0xC000];
  if (m_board != Board::TSSIO)
  {
    // MAME's namco_asca_1_device::in_r, from the JVS player 1 bits that the
    // program reports: Panic Park's 0 Start 1, 1 Enter, 4 Down, 5 Up, 15
    // Start 2; Downhill Bikers' 1 Enter (the confirm button), 4 and 5 the
    // same, 8 Start, 9 the left brake, 10 the right brake. The coin counters
    // are connected.
    const uint32_t p1 = (uint32_t(m_in.start1) << 0) | (uint32_t(m_in.enter) << 1) | (uint32_t(m_in.down) << 4) | (uint32_t(m_in.up) << 5)
      | (uint32_t(m_in.start) << 8) | (uint32_t(m_in.brakeL) << 9) | (uint32_t(m_in.brakeR) << 10) | (uint32_t(m_in.start2) << 15);
    auto bit = [p1](int n) { return int((p1 >> n) & 1); };
    switch (addr)
    {
    case 0x6000:
      return uint8_t(~((bit(13) << 7) | (bit(14) << 6) | (bit(15) << 5) | (bit(0) << 4) | (bit(1) << 3) | (bit(4) << 2) | (bit(5) << 1) | (m_in.test << 0)));
    case 0x6001:
      return uint8_t(~((bit(21) << 4) | (bit(22) << 3) | (bit(23) << 2) | (bit(8) << 1) | (bit(9) << 0)));
    case 0x6002:
      return uint8_t(~((m_in.coin << 3) | (bit(10) << 2) | (bit(11) << 1) | (bit(12) << 0)));
    case 0x6003:
      return uint8_t(~((m_in.coin2 << 3) | 0x03));
    case 0x6006: case 0x6007:
    {
      // the rotary encoders: the count since the last read (MAME's
      // namco_asca_3_device::rotary_diff_r)
      const int n = addr - 0x6006;
      const uint8_t d = uint8_t(m_in.rotary[n] - m_rotaryPrev[n]);
      m_rotaryPrev[n] = uint8_t(m_rotaryPrev[n] + d);
      return d;
    }
    default:
      return 0xFF;
    }
  }
  switch (addr)
  {
  case 0x6000:
    // bit 2: the coin counter is connected
    return uint8_t(~((m_in.enter << 7) | (m_in.up << 6) | (m_in.down << 5) | (m_in.test << 4) | (1 << 2) | (m_in.coin << 0)));
  case 0x6001:
    return uint8_t(~((m_in.motorSensor << 3) | (m_in.linkRight << 2) | (m_in.pedal << 1) | (m_in.trigger << 0)));
  case 0x7000: case 0x7001: case 0x7002: case 0x7003: case 0x7004: case 0x7005:
  {
    const int o = addr - 0x7000;
    uint16_t v = 0;
    if (!m_in.offscreen)
      v = (o % 3) == 0 ? m_in.gunX : (o % 3) == 1 ? m_in.gunY : uint16_t(m_in.gunY + 1);
    return o < 3 ? uint8_t(v) : uint8_t(v >> 8);
  }
  case 0x7007:
    return 0;
  default:
    return 0xFF;
  }
}

void CNamcoTSSIO::Write8(uint16_t addr, uint8_t data)
{
  if (addr >= 0xC000 && addr < 0xFB80)
    m_ram[addr - 0xC000] = data;
  else if (m_board != Board::TSSIO)
  {
    if (addr == 0x6004 || addr == 0x6005)
    {
      const int shift = (addr - 0x6004) * 8;
      uint8_t r = 0;   // (the bits reversed, as MAME's)
      for (int i = 0; i < 8; i++)
        r |= uint8_t(((data >> i) & 1) << (7 - i));
      m_ascaOutput = uint16_t(((m_ascaOutput & ~(0xFF << shift)) | (r << shift)) & 0xF8FF);
    }
  }
  else if (addr == 0x6002)
    m_output = data;
}

uint8_t CNamcoTSSIO::PortRead(int port)
{
  switch (port)
  {
  case 4:
    // J6:4, DIP SW2:3/4, the sense of a device further down the bus (there is
    // one, not initialized), TR1, J6:10, NC
    return uint8_t(0x80 | 0x60 | (m_downstream << 4) | (!m_downstreamInit << 3) | 0x04 | 0x02 | 0x01);
  case 5:
    return 0xFF;
  case 6:
    return uint8_t(0x80 | 0x60 | ((m_in.service ? 0 : 1) << 4) | 0x0C | 0x02 | 0x01);
  default:
    return 0xFF;
  }
}

void CNamcoTSSIO::PortWrite(int port, uint8_t data, uint8_t ddr)
{
  (void) ddr;
  if (port == 4)
    m_senseInit = (data >> 2) & 1;
  else if (port == 5)
    m_rts = (data >> 2) & 1;
}

void CNamcoTSSIO::SaveState(CBlockFile *file)
{
  m_cpu.SaveState(file, "Namco TSS-I/O");
  file->NewBlock("Namco TSS-I/O Board", __FILE__);
  file->Write(m_ram.data(), uint32_t(m_ram.size()));
  file->Write(m_rts);
  file->Write(m_senseInit);
  file->Write(m_output);
  if (m_board != Board::TSSIO)   // (the TSS-I/O's block as before)
    file->Write(m_ascaOutput);
  if (m_board == Board::ASCA3)   // (the ASCA-3A's as before)
    file->Write(m_rotaryPrev);
}

void CNamcoTSSIO::LoadState(CBlockFile *file)
{
  m_cpu.LoadState(file, "Namco TSS-I/O");
  if (file->FindBlock("Namco TSS-I/O Board") != Result::OKAY)
    return;
  file->Read(m_ram.data(), uint32_t(m_ram.size()));
  file->Read(m_rts);
  file->Read(m_senseInit);
  file->Read(m_output);
  if (m_board != Board::TSSIO)
    file->Read(m_ascaOutput);
  if (m_board == Board::ASCA3)
    file->Read(m_rotaryPrev);
}
