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
 * Namco's C78 JVS I/O boards: an H8/3334 (the C78) running the board's own
 * program, with switches, lamps and analog inputs. Two kinds:
 *   - the TSS-I/O (Time Crisis II; tssioprog.ic3): a light gun's position
 *     counters, the pedal;
 *   - the ASCA-1 (Final Furlong; asc1_io-a.ic13), the ASCA-3A (Panic Park;
 *     asca-3a.ic14) and the ASCA-3 (Downhill Bikers;
 *     asc3_io-c.ic14): switches, the analog inputs
 *     (the H8's ADC), the outputs, two rotary encoders (not the ASCA-1's).
 * After MAME's bus/jvs/namcoio.cpp (namco_c78_jvs_io, namco_tss_io,
 * namco_asca_1 and namco_asca_3).
 *
 * Based on original work by smf in MAME. Portions Copyright (c) smf, used
 * under the BSD 3-Clause License: see Docs/README.txt.
 *
 * The JVS bus is RS-485 at 115200 bit/s: a byte goes from one end to the
 * other when the sender drives the bus (its RTS) and the receiver doesn't.
 */

#ifndef INCLUDED_NAMCOTSSIO_H
#define INCLUDED_NAMCOTSSIO_H

#include "CPU/H8/H83334.h"
#include <cstddef>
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

  enum class Board { TSSIO, ASCA1, ASCA3A, ASCA3 };

  struct SInputs
  {
    bool coin = false, coin2 = false, test = false, service = false;
    bool enter = false, up = false, down = false;
    bool start1 = false, start2 = false;              // (the ASCAs)
    bool start = false, brakeL = false, brakeR = false;   // (the ASCA-3: Downhill Bikers)
    uint8_t rotary[2] = { 0, 0 };   // (the ASCAs) the rotary encoders' counts
    bool trigger = false, pedal = false;              // (TSS-I/O)
    bool linkRight = false;
    bool motorSensor = false;       // (Crisis Zone) the gun's motor turns
    bool offscreen = true;
    uint16_t gunX = 0, gunY = 0;    // the position counters (MAME's tssio scale)
    uint16_t analog[8] = { 0x200, 0x200, 0x200, 0x200, 0x200, 0x200, 0x200, 0x200 };   // (ASCA-3A) the ADC's 10 bits
  };

  void Init(INamcoTSSIOHost *host, Board board, const uint8_t *rom, size_t romSize);
  void Reset();
  void Run(int states) { m_cpu.Run(states); }
  void SetInputs(const SInputs &in) { m_in = in; }
  void SetAnalog(int ch, uint16_t value) { m_in.analog[ch] = value; }
  uint16_t Output() const { return m_ascaOutput; }   // (the ASCAs) the outputs

  // the JVS bus
  void JVSToIO(uint8_t data);                 // a byte from the host
  bool Driving() const { return m_rts; }      // the board drives the bus
  bool SenseInitialized() const { return m_senseInit; }
  void SetDownstream(bool present, bool initialized)   // the next board on the bus: its sense line
  {
    m_downstream = present;
    m_downstreamInit = initialized;
  }

  void SaveState(CBlockFile *file);
  void LoadState(CBlockFile *file);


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
    uint16_t ADCInput(int ch) override { return (b.m_board != Board::TSSIO && ch >= 0 && ch < 8) ? b.m_in.analog[ch] : 0; }
  private:
    CNamcoTSSIO &b;
  };

  uint8_t Read8(uint16_t addr);
  void Write8(uint16_t addr, uint8_t data);
  uint8_t PortRead(int port);
  void PortWrite(int port, uint8_t data, uint8_t ddr);

  INamcoTSSIOHost *m_host = nullptr;
  Board m_board = Board::TSSIO;
  CChipHost m_chipHost{ *this };
  CH83334 m_cpu;
  const uint8_t *m_rom = nullptr;
  size_t m_romSize = 0;
  std::vector<uint8_t> m_ram;       // C000-FB7F
  SInputs m_in;
  bool m_rts = false, m_senseInit = false;
  bool m_downstream = false;
  bool m_downstreamInit = false;
  uint8_t m_output = 0;
  uint16_t m_ascaOutput = 0;
  uint8_t m_rotaryPrev[2] = { 0, 0 };   // (the ASCAs) the counts at the last read
};

#endif  // INCLUDED_NAMCOTSSIO_H
