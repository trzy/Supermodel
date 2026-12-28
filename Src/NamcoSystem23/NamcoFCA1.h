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
 * NamcoFCA1.h
 *
 * Namco's FCA-1 JVS I/O board (500 GP's and Angler King's FCA-10): switches, two coin slots,
 * seven analog inputs, two rotary encoders, outputs. Its MB90F574's program
 * isn't dumped, so the board is emulated at the JVS packet level, as MAME's
 * namco_fca10 (bus/jvs/jvshle.cpp and namcoio.cpp) does.
 *
 * Based on original work by smf in MAME. Portions Copyright (c) smf, used
 * under the BSD 3-Clause License: see Docs/README.txt.
 *
 * The JVS bus is RS-485 at 115200 bit/s, 10 bits a byte. A packet is E0,
 * the destination, the length (the data and the checksum), the data and the
 * checksum (the sum of the destination, the length and the data); an E0 or
 * a D0 in it is sent as D0 and the byte less 1.
 */

#ifndef INCLUDED_NAMCOFCA1_H
#define INCLUDED_NAMCOFCA1_H

#include "NamcoSystem23/NamcoTSSIO.h"   // INamcoTSSIOHost
#include <cstdint>

class CBlockFile;

class CNamcoFCA1
{
public:
  static constexpr int BIT_RATE = 115200;

  struct SInputs
  {
    uint8_t system = 0;       // the system byte (bit 7: test)
    uint32_t player = 0;      // player 1's switches, as MAME's JVS_PLAYER1
    bool coin[2] = {};
    uint16_t analog[7] = { 0x8000, 0x8000, 0x8000, 0x8000, 0x8000, 0x8000, 0x8000 };
    uint16_t rotary[2] = {};  // the encoders' counts
  };

  void Init(INamcoTSSIOHost *host) { m_host = host; }
  void Reset();
  void Run(int bits);                         // bit times at BIT_RATE
  void SetInputs(const SInputs &in);          // once a frame: counts the coins

  // the JVS bus
  void JVSToIO(uint8_t data);                 // a byte from the host
  bool Driving() const { return m_driving; }  // the board drives the bus
  bool SenseInitialized() const { return m_senseInit; }

  void SaveState(CBlockFile *file);
  void LoadState(CBlockFile *file);

private:
  void PacketReceived();
  void Execute();
  bool Consume(int size, const uint8_t *&params);
  bool Produce(int size, uint8_t *&response);

  INamcoTSSIOHost *m_host = nullptr;
  SInputs m_in;
  bool m_coinWas[2] = {};
  uint16_t m_coinCount[2] = {};
  uint8_t m_address = 0xFF;
  uint8_t m_output = 0;

  // receiving: the packet from the destination on, unescaped
  uint8_t m_rx[0x102] = {};
  int m_rxLength = 0, m_rxIndex = 0;
  bool m_rxSync = false, m_rxEscape = false;

  // the reply, and its retransmission
  uint8_t m_tx[0x102] = {};
  int m_txLength = 0, m_txSafeLength = 0;
  uint8_t m_retransmit[0x102] = {};
  int m_retransmitLength = 3;

  // sending: the bytes on the wire (E0, then the reply escaped)
  uint8_t m_wire[0x210] = {};
  int m_wireLength = 0, m_wireIndex = 0;
  int m_bitsToNext = 0;       // bit times until the next byte has gone
  bool m_driving = false, m_senseInit = false;
};

#endif  // INCLUDED_NAMCOFCA1_H
