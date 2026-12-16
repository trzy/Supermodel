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
 * M6809.h
 *
 * Motorola MC6809E CPU core. A hand-written interpreter based on MAME's
 * cpu/m6809 (copyright Nathan Woods, after John Butler's core; BSD 3-Clause
 * License: see Docs/README.txt): the same results, flags and cycle counts,
 * including the undocumented opcodes MAME emulates.
 *
 * Timing: one E clock per bus cycle, as MAME counts them (every read, write
 * and dead cycle). IRQ and FIRQ are level triggered and checked before each
 * instruction; NMI is edge triggered and armed only after S is first loaded
 * (LDS, LEAS or TFR to S, as in MAME).
 *
 * The dead cycles (MAME's dummy reads at PC, FFFF and the stack) are counted
 * but not put on the bus.
 */

#ifndef INCLUDED_M6809_H
#define INCLUDED_M6809_H

#include "BlockFile.h"
#include <cstdint>

class IM6809Bus
{
public:
  virtual uint8_t Read(uint16_t addr) = 0;
  virtual void Write(uint16_t addr, uint8_t data) = 0;
  virtual ~IM6809Bus() {}
};

class CM6809
{
public:
  enum Line { IRQ = 0, FIRQ = 1, NMI = 2 };

  void Init(IM6809Bus *bus);
  // the reset sequence: the vector at FFFE is fetched (4 clocks) at the start
  // of the next Run(); I and F set, DP cleared, NMI disarmed
  void Reset();
  // runs whole steps (an instruction or an interrupt entry) until at least
  // `cycles` E clocks are used, and returns the clocks used (it can go over by
  // part of an instruction). In SYNC or CWAI with nothing to wake the CPU, the
  // rest of the clocks are idle: it returns `cycles` at once.
  int Run(int cycles);
  void SetInputLine(Line line, bool asserted);
  uint16_t GetPC() const { return m_pc; }
  void SaveState(CBlockFile *file, const char *name);
  void LoadState(CBlockFile *file, const char *name);

private:
  enum Mode : uint8_t { MODE_IMM, MODE_EA, MODE_A, MODE_B };
  enum Wait : uint8_t { WAIT_NONE, WAIT_SYNC, WAIT_CWAI };
  enum Reg16 : uint8_t { REG_D, REG_X, REG_Y, REG_U, REG_S };

  // bus access, one clock each
  uint8_t Read(uint16_t addr) { m_cycles++; return m_bus->Read(addr); }
  void Write(uint16_t addr, uint8_t data) { m_cycles++; m_bus->Write(addr, data); }
  uint8_t Fetch() { m_cycles++; return m_bus->Read(m_pc++); }
  uint16_t Fetch16();
  void Idle(int n) { m_cycles += n; }

  uint16_t D() const { return uint16_t((m_a << 8) | m_b); }
  void SetD(uint16_t v) { m_a = uint8_t(v >> 8); m_b = uint8_t(v); }
  uint16_t Get16(Reg16 r) const;
  void Set16(Reg16 r, uint16_t v);

  template <class T> T SetFlags(uint8_t mask, T a, T b, uint32_t r);
  template <class T> T SetFlags(uint8_t mask, T r) { return SetFlags<T>(mask, 0, r, r); }
  bool Cond(unsigned n) const;

  // addressing: set m_ea and m_mode
  void Direct();
  void Extended();
  void Indexed();
  void SetMode(unsigned bits);          // 0 immediate, 1 direct, 2 indexed, 3 extended
  uint8_t ReadOp8();
  uint16_t ReadOp16();
  void WriteOp8(uint8_t v);

  void Execute();
  void ExecPage1(uint8_t op);
  bool ExecPage2(uint8_t op);           // false: not a page 2 opcode, run it as page 1
  bool ExecPage3(uint8_t op);
  void Rmw(unsigned n);
  void Alu8(unsigned n, uint8_t &r);
  void Add16(Reg16 r, bool store);
  void Sub16(Reg16 r, bool store);
  void Ld16(Reg16 r);
  void St16(Reg16 r);
  void XSt8(uint8_t r);
  void XSt16(Reg16 r);
  void Branch(bool taken);
  void LBranch(bool taken);
  void Subroutine();
  void Push(bool userStack, uint8_t mask);
  void Pull(bool userStack, uint8_t mask);
  void SoftInterrupt(uint16_t vector, bool setE, uint8_t setMask);
  void TakeInterrupt(uint16_t vector);
  void Vector(uint16_t vector);
  uint16_t PendingInterrupt() const;
  uint16_t ReadTfr816(unsigned r) const;
  uint16_t ReadExg168(unsigned r) const;
  void WriteExgTfr(unsigned r, uint16_t v);
  void Daa();

  IM6809Bus *m_bus = nullptr;
  int m_cycles = 0;                     // clocks used in this Run()
  uint16_t m_ea = 0;
  Mode m_mode = MODE_IMM;

  // saved state
  uint8_t m_a = 0, m_b = 0, m_dp = 0, m_cc = 0;
  uint16_t m_x = 0, m_y = 0, m_u = 0, m_s = 0, m_pc = 0;
  bool m_irqLine = false, m_firqLine = false, m_nmiLine = false;
  bool m_nmiAsserted = false;           // a latched NMI edge
  bool m_ldsEncountered = false;        // NMI armed
  bool m_freeRun = false;               // opcodes 14, 15, CD: the address bus counts until reset
  bool m_resetPending = false;
  uint8_t m_wait = WAIT_NONE;
};

#endif  // INCLUDED_M6809_H
