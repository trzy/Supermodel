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
 * NamcoAMC.cpp
 *
 * Namco's AMC JVS I/O board. See NamcoAMC.h.
 *
 * Based on original work by smf in MAME. Portions Copyright (c) smf, used
 * under the BSD 3-Clause License: see Docs/README.txt.
 *
 * Ports (MAME's namco_amc): 2 the JVS sense lines (bit 4 out: this board's
 * sense, initialized; bits 5 and 6: a device further down the bus) and the
 * outputs, 3 switches (active low), 7 the DIP switches, 8 the motor's flags,
 * 9 the RS-485 driver (bit 2 out: RTS). UART 1 is the JVS bus; UART 0 is an
 * RS-232 port, for driving the board without JVS, that isn't connected.
 */

#include "NamcoAMC.h"
#include "BlockFile.h"
#include <algorithm>

void CNamcoAMC::Init(INamcoTSSIOHost *host, const uint8_t *rom, size_t romSize)
{
  m_host = host;
  m_ram.assign(0x10000, 0);
  m_cpu.Init(&m_chipHost, rom, romSize);
}

void CNamcoAMC::Reset()
{
  std::fill(m_ram.begin(), m_ram.end(), 0);
  m_rts = false;
  m_senseInit = false;
  m_motorDuty = 0;
  m_motorFlags = 0;
  m_motorOutput = 0;
  m_cpu.Reset();
}

void CNamcoAMC::JVSToIO(uint8_t data)
{
  if (!m_rts)
    m_cpu.UARTReceive(1, data);
}

int CNamcoAMC::MotorForce() const
{
  if (m_motorFlags & 1)
    return 0;
  return (m_motorFlags & 2) ? m_motorDuty : -int(m_motorDuty);
}

uint8_t CNamcoAMC::CChipHost::ExtRead8(uint32_t addr)
{
  if ((addr >> 16) == 0xFC)
    return b.m_ram[addr & 0xFFFF];
  return 0xFF;
}

void CNamcoAMC::CChipHost::ExtWrite8(uint32_t addr, uint8_t data)
{
  if ((addr >> 16) == 0xFC)
    b.m_ram[addr & 0xFFFF] = data;
  else if (addr == 0xC8)
    b.m_motorOutput = data;
}

uint8_t CNamcoAMC::CChipHost::PortRead(int port)
{
  switch (port)
  {
  case 2:
    // no "clear output" switch, no device further down the bus (its sense:
    // not initialized, none)
    return 0x80 | 0x40 | (0 << 5) | 0x10 | 0x0F;
  default:
    // (the DIP switches, on port 7, are all off: JVS)
    return 0xFF;
  }
}

void CNamcoAMC::CChipHost::PortWrite(int port, uint8_t data)
{
  if (port == 2)
    b.m_senseInit = (data >> 4) & 1;
  else if (port == 8)
    b.m_motorFlags = data & 3;
  else if (port == 9)
    b.m_rts = (data >> 2) & 1;
}

void CNamcoAMC::CChipHost::UARTTransmit(int ch, uint8_t data)
{
  if (ch == 1 && b.m_rts)
    b.m_host->JVSFromIO(data);
}

void CNamcoAMC::CChipHost::PPGOutput(int ch, uint32_t duty)
{
  if (ch == 1)
    b.m_motorDuty = uint8_t(duty >> 26);
}

void CNamcoAMC::SaveState(CBlockFile *file)
{
  m_cpu.SaveState(file, "Namco AMC");
  file->NewBlock("Namco AMC Board", __FILE__);
  file->Write(m_ram.data(), uint32_t(m_ram.size()));
  file->Write(m_rts);
  file->Write(m_senseInit);
  file->Write(m_motorDuty);
  file->Write(m_motorFlags);
  file->Write(m_motorOutput);
}

void CNamcoAMC::LoadState(CBlockFile *file)
{
  m_cpu.LoadState(file, "Namco AMC");
  if (file->FindBlock("Namco AMC Board") != Result::OKAY)
    return;
  file->Read(m_ram.data(), uint32_t(m_ram.size()));
  file->Read(m_rts);
  file->Read(m_senseInit);
  file->Read(m_motorDuty);
  file->Read(m_motorFlags);
  file->Read(m_motorOutput);
}
