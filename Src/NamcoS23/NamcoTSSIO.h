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
 * NamcoTSSIO.h
 *
 * Namco's TSS-I/O board (Time Crisis II): a JVS I/O board with an H8/3334
 * running its own program (tssioprog.ic3), a light gun's position counters,
 * switches and lamps. After MAME's bus/jvs/namcoio.cpp (namco_c78_jvs_io and
 * namco_tss_io; BSD-3-Clause).
 *
 * The JVS bus is RS-485 at 115200 bit/s: a byte goes from one end to the
 * other when the sender drives the bus (its RTS) and the receiver doesn't.
 */

#ifndef INCLUDED_NAMCOTSSIO_H
#define INCLUDED_NAMCOTSSIO_H

#include "CPU/H8/H83334.h"
#include <cstdint>
#include <vector>

class CBlockFile;

class INamcoTSSIOHost
{
public:
  virtual void JVSFromIO(uint8_t data) = 0;    // a byte the board has sent
  virtual ~INamcoTSSIOHost() {}
};

class CNamcoTSSIO
{
public:
  static constexpr int CLOCK = 14745600;

  struct SInputs
  {
    bool coin = false, test = false, service = false;
    bool enter = false, up = false, down = false;
    bool trigger = false, pedal = false;
    bool linkRight = false;
    bool offscreen = true;
    uint16_t gunX = 0, gunY = 0;    // the position counters (MAME's tssio scale)
  };

  void Init(INamcoTSSIOHost *host, const uint8_t *rom, size_t romSize);
  void Reset();
  void Run(int states) { m_cpu.Run(states); }
  void SetInputs(const SInputs &in) { m_in = in; }

  // the JVS bus
  void JVSToIO(uint8_t data);                 // a byte from the host
  bool Driving() const { return m_rts; }      // the board drives the bus
  bool SenseInitialized() const { return m_senseInit; }

  void SaveState(CBlockFile *file);
  void LoadState(CBlockFile *file);

  CH83334 &Chip() { return m_cpu; }

private:
  class CChipHost: public IH83334Host
  {
  public:
    CChipHost(CNamcoTSSIO &board): b(board) {}
    uint8_t ExtRead8(uint16_t addr) override { return b.Read8(addr); }
    void ExtWrite8(uint16_t addr, uint8_t data) override { b.Write8(addr, data); }
    uint8_t PortRead(int port) override { return b.PortRead(port); }
    void PortWrite(int port, uint8_t data, uint8_t ddr) override { b.PortWrite(port, data, ddr); }
    void SCITransmit(int ch, uint8_t data) override { if (ch == 0 && b.m_rts) b.m_host->JVSFromIO(data); }
    uint8_t SCISync(int, int) override { return 0xFF; }
    uint16_t ADCInput(int) override { return 0; }
  private:
    CNamcoTSSIO &b;
  };

  uint8_t Read8(uint16_t addr);
  void Write8(uint16_t addr, uint8_t data);
  uint8_t PortRead(int port);
  void PortWrite(int port, uint8_t data, uint8_t ddr);

  INamcoTSSIOHost *m_host = nullptr;
  CChipHost m_chipHost{ *this };
  CH83334 m_cpu;
  const uint8_t *m_rom = nullptr;
  size_t m_romSize = 0;
  std::vector<uint8_t> m_ram;       // C000-FB7F
  SInputs m_in;
  bool m_rts = false, m_senseInit = false;
  uint8_t m_output = 0;
};

#endif  // INCLUDED_NAMCOTSSIO_H
