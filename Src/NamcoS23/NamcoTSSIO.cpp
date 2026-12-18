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
 * Namco's TSS-I/O board. See NamcoTSSIO.h.
 *
 * Memory: 0000-3FFF the program, 6000-6001 the switches (active low), 6002
 * the lamps, 7000-7005 the gun's position counters (X, Y start, Y end: low
 * bytes, then high bytes), 7007 the counters' acknowledge, C000-FB7F RAM.
 *
 * Ports (MAME's namco_c78_jvs_io and namco_tss_io): 4 the DIP switches and
 * the JVS sense lines (bit 2 out: this board's sense, initialized), 5 the
 * RS-485 driver (bit 2 out: RTS), 6 switches and lamps (bit 4: service, low),
 * 8 and 9 unused inputs. The DIP switches are all off (1).
 */

#include "NamcoTSSIO.h"
#include "BlockFile.h"
#include <cstring>

void CNamcoTSSIO::Init(INamcoTSSIOHost *host, const uint8_t *rom, size_t romSize)
{
  m_host = host;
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
  switch (addr)
  {
  case 0x6000:
    // bit 2: the coin counter is connected
    return uint8_t(~((m_in.enter << 7) | (m_in.up << 6) | (m_in.down << 5) | (m_in.test << 4) | (1 << 2) | (m_in.coin << 0)));
  case 0x6001:
    return uint8_t(~((m_in.linkRight << 2) | (m_in.pedal << 1) | (m_in.trigger << 0)));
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
  else if (addr == 0x6002)
    m_output = data;
}

uint8_t CNamcoTSSIO::PortRead(int port)
{
  switch (port)
  {
  case 4:
    // J6:4, DIP SW2:3/4, no device further down the bus (its sense: none,
    // not initialized), TR1, J6:10, NC
    return 0x80 | 0x60 | (0 << 4) | (1 << 3) | 0x04 | 0x02 | 0x01;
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
  file->Write(&m_rts, sizeof(m_rts));
  file->Write(&m_senseInit, sizeof(m_senseInit));
  file->Write(&m_output, sizeof(m_output));
}

void CNamcoTSSIO::LoadState(CBlockFile *file)
{
  m_cpu.LoadState(file, "Namco TSS-I/O");
  if (file->FindBlock("Namco TSS-I/O Board") != Result::OKAY)
    return;
  file->Read(m_ram.data(), uint32_t(m_ram.size()));
  file->Read(&m_rts, sizeof(m_rts));
  file->Read(&m_senseInit, sizeof(m_senseInit));
  file->Read(&m_output, sizeof(m_output));
}
