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
 * NamcoGMEN.h
 *
 * The GMEN board of Gunmen Wars, Race On! and Final Furlong 2: an SH-2 with a
 * camera (the "NamCam", the player's photo) and a FireWire link that shares the
 * pictures between cabinets. It talks to the main CPU through 64 KB of RAM.
 *
 * Only the board's side of that conversation is here, as Race On! has it, for
 * one cabinet; there is no SH-2, and the pictures are a plain grey. In the RAM:
 *   00       (32 bits) counts, while the board waits for its program. Then (16
 *            bits) the frames, one for each FRAME command
 *   04       a new picture is ready: set by the board, cleared by the game
 *   06       which of the two pictures it is: 1 at 8000, 0 at C000
 *   08       1: the game has taken over the last one; cleared by the board.
 *            (32 bits, while loading) a block of the program is at 8000:
 *            1, or -1 for the last; 0 when the board has it. 04 is then 0
 *   10       (32 bits) a command's answer
 *   20       a command, 0 when it's done; 24, 28, 2C its parameters
 *   40-DF    each cabinet's state, 16 bytes each, copied to the others. The
 *            board has two of the words: 0 is a count of frames, which the game
 *            clears to start one (its select screens' music waits for 6), and 6
 *            the FireWire's clock, 8 kHz, which the game takes random numbers from
 *   8000     the blocks, then the pictures: 128 x 64, 15-bit colour
 * and a read of 0E400000 starts the board, one of 0E600000 a command.
 */

#ifndef INCLUDED_NAMCOGMEN_H
#define INCLUDED_NAMCOGMEN_H

#include <cstdint>

class CBlockFile;

class CNamcoGMEN
{
public:
  static constexpr uint32_t BASE = 0x0E400000;
  static constexpr uint32_t END = 0x0E800000;

  void Reset();
  void VBlank(double frameHz);
  uint16_t Read16(uint32_t addr);
  void Write16(uint32_t addr, uint16_t data, uint16_t mask);

  void SaveState(CBlockFile *file);
  void LoadState(CBlockFile *file);
  static bool IsInState(CBlockFile *file);

private:
  uint16_t &Word(uint32_t offset) { return m_ram[offset >> 1]; }
  void Command();

  uint16_t m_ram[0x8000] = {};
  bool m_loading = false;     // waiting for its program
  uint16_t m_mode = 0;        // the camera: 0 off, 3 sending pictures
  uint16_t m_cabinet = 0;     // which one of the linked cabinets this is
  double m_clock = 0.0;       // the FireWire's, since the program started
};

#endif  // INCLUDED_NAMCOGMEN_H
