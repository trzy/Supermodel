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
 * NamcoAMC.h
 *
 * Namco's AMC JVS I/O board (V183; Motocross Go!): the motor of the bike's
 * handlebar. An MB90611A running the board's own program (mg1prog0a.3a), at
 * the end of the JVS bus, after the ASCA-3A. The game takes no controls
 * without it. After MAME's namco_amc (bus/jvs/namcoio.cpp).
 *
 * Based on original work by smf in MAME. Portions Copyright (c) smf, used
 * under the BSD 3-Clause License: see Docs/README.txt.
 *
 * The switch and analog inputs aren't connected in the game's cabinet: they are
 * at rest here. Nothing uses the second output (address C8): what it drives isn't
 * known.
 */

#ifndef INCLUDED_NAMCOAMC_H
#define INCLUDED_NAMCOAMC_H

#include "CPU/F2MC16/MB90611A.h"
#include "NamcoSystem23/NamcoTSSIO.h"   // INamcoTSSIOHost
#include <cstdint>
#include <vector>

class CBlockFile;

class CNamcoAMC
{
public:
  static constexpr int CLOCK = 4915200;

  void Init(INamcoTSSIOHost *host, const uint8_t *rom, size_t romSize);
  void Reset();
  void Run(int oscillations) { m_cpu.Run(oscillations); }

  // the JVS bus
  void JVSToIO(uint8_t data);                 // a byte from the host or another board
  bool Driving() const { return m_rts; }      // the board drives the bus
  bool SenseInitialized() const { return m_senseInit; }

  // The handlebar's motor: -63 (turning it left) to 63 (right)
  int MotorForce() const;

  void SaveState(CBlockFile *file);
  void LoadState(CBlockFile *file);

private:
  class CChipHost: public IMB90611AHost
  {
  public:
    CChipHost(CNamcoAMC &board): b(board) {}
    uint8_t ExtRead8(uint32_t addr) override;
    void ExtWrite8(uint32_t addr, uint8_t data) override;
    uint8_t PortRead(int port) override;
    void PortWrite(int port, uint8_t data) override;
    void UARTTransmit(int ch, uint8_t data) override;
    uint16_t ADCInput(int) override { return 0; }
    void PPGOutput(int ch, uint32_t duty) override;
  private:
    CNamcoAMC &b;
  };

  INamcoTSSIOHost *m_host = nullptr;
  CChipHost m_chipHost{ *this };
  CMB90611A m_cpu;
  std::vector<uint8_t> m_ram;       // FC0000-FCFFFF
  bool m_rts = false;
  bool m_senseInit = false;
  uint8_t m_motorDuty = 0;          // the motor: how hard (6 bits),
  uint8_t m_motorFlags = 0;         // off (bit 0) and which way (bit 1: right; port 8),
  uint8_t m_motorOutput = 0;        // and the second output (address C8)
};

#endif  // INCLUDED_NAMCOAMC_H
