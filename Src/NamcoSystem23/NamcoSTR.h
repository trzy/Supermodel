/**
 ** Supermodel
 ** A Sega Model 3 Arcade Emulator.
 ** Copyright 2003-2026 The Supermodel Team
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
 * NamcoSTR.h
 *
 * The V194 STR board of Race On!: the motor on the steering wheel. Its program
 * (ro1_str-0a.ic16, for an MB90242A) isn't run: this does the same sums, with the
 * tables in its ROM.
 *
 * The game sends it 10 bytes at a time, by the main CPU's RS-232 port:
 *
 *   FF FF
 *   HOME       2 bytes, the low one first: where the wheel's middle is (0-3FF)
 *   K, 0       a spring to there (0-7F)
 *   D, 0       a damper (0-7F)
 *   R, 0       a push (-7F to 7F), for 386 ticks (0.1 s) at most
 *
 * and gets 3 back, "H" and where the wheel is (the high byte first). One of the
 * game's outputs is the board's power line. The board tests itself when that is
 * first on, and says "E00" (no error); later it says "C01" each time the line
 * goes on and "C06" when it goes off, each of them twice.
 *
 * Every 256 us (the timebase timer: 32 MHz / 2^13) the board works out
 *
 *   K's table x the wheel's place from HOME, by a table
 *     + D's table x its speed, by a table
 *     + R's table x 0980
 *
 * in the chip's product-sum unit, which drops 12 bits. That, over 64 and 188 at
 * most either way, is the current it wants in the motor; the rest of the program
 * sees to it that the motor gets it, and watches for faults. The spring's sign
 * shows the way: a force above 0 turns the wheel right.
 *
 * Not certain: the 12 bits (the unit can drop 10 or 12, from the data sheet of the
 * MB90246A, which has the same one; with 10 the forces would be 4 times these) and
 * the speed of the line, taken for 9600 bit/s.
 */

#ifndef INCLUDED_NAMCOSTR_H
#define INCLUDED_NAMCOSTR_H

#include <cstddef>
#include <cstdint>
#include <deque>

class CBlockFile;

class CNamcoSTR
{
public:
  static constexpr double TICKS_PER_SECOND = 32000000.0 / 8192.0;
  static constexpr double CHARACTERS_PER_SECOND = 9600.0 / 10.0;
  static constexpr int MAX_FORCE = 0xBC;

  void Init(const uint8_t *rom, size_t romSize);
  void Reset();

  void SetPowerLine(bool on) { m_powerLine = on; }
  // Where the wheel will be in so many ticks (0-3FF, right up)
  void SetWheel(int position, int ticks);
  void Tick();
  // The motor's force since the last time, -MAX_FORCE (left) to MAX_FORCE
  int TakeForce();

  // The serial line
  void Receive(uint8_t data);
  bool HasReply() const { return !m_replies.empty(); }
  uint8_t TakeReply();

  void SaveState(CBlockFile *file) const;
  void LoadState(CBlockFile *file);

private:
  enum class EState : uint8_t { Waiting, Testing, Tested, Off, On };

  // The tables in the ROM
  static constexpr uint32_t TABLE_POSITION = 0x1816;
  static constexpr uint32_t TABLE_SPEED = 0x1C16;
  static constexpr uint32_t TABLE_K = 0x1E16;
  static constexpr uint32_t TABLE_D = 0x2016;
  static constexpr uint32_t TABLE_R = 0x2216;

  static constexpr int MESSAGE_SIZE = 8;
  static constexpr int PUSH_TICKS = 0x182;
  static constexpr int SPEED_TICKS = 15;
  static constexpr int TEST_TICKS = 3906;     // (a second: not measured)

  int Table(uint32_t table, int index) const;
  void Say(const char *code);
  void ClearCommand();
  void TakeMessage();
  void UpdateState();
  void UpdateSpeed(int position);
  int Force(int position);

  const uint8_t *m_rom = nullptr;
  size_t m_romSize = 0;

  EState m_state = EState::Waiting;
  bool m_powerLine = false;
  int32_t m_testLeft = 0;

  uint8_t m_message[MESSAGE_SIZE] = {};
  int32_t m_marks = 0;          // the FFs before a message
  int32_t m_messageBytes = 0;
  std::deque<uint8_t> m_replies;

  int32_t m_home = 0x1FF;
  uint8_t m_k = 0;
  uint8_t m_d = 0;
  int8_t m_r = 0;
  int8_t m_lastR = 0;
  int32_t m_pushTicks = 0;      // how long this push has been

  float m_wheel = 512.0f;
  float m_wheelStep = 0.0f;     // a tick
  int32_t m_wheelTicks = 0;     // left of the way there
  int32_t m_lastPosition = 512;
  int32_t m_moved = 0;          // since the last speed
  int32_t m_speedTicks = SPEED_TICKS;
  int32_t m_speed = 0;

  int32_t m_forceSum = 0;       // for TakeForce()
  int32_t m_forceTicks = 0;
};

#endif  // INCLUDED_NAMCOSTR_H
