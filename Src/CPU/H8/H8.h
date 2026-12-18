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
 * H8.h
 *
 * Hitachi H8/300H CPU core (the H8/3002 on Namco System 23's sub board) and,
 * in normal mode, the H8/300 (the H8/3334 on the I/O boards). Based on MAME's
 * cpu/h8/h8.cpp and h8.lst (Olivier Galibert; BSD-3-Clause).
 *
 * Only the CPU: the chips' on-chip RAM, registers and peripherals are the
 * owner's, through IH8Bus (see H83002.h and H83334.h).
 *
 * Advanced mode: 24-bit addresses, 4-byte vectors, 32-bit return addresses on
 * the stack. Normal mode: 16-bit addresses, 2-byte vectors and return
 * addresses. The H8/300 is run as an H8/300H in normal mode: its programs use
 * the subset that the two share, and they behave the same there.
 *
 * Interrupts: the owner calls RequestIRQ() when its interrupt controller's
 * state changes; before each instruction the core then asks the owner, with
 * PendingIRQ(), for the vector to take (the owner applies the CCR's masks).
 *
 * Timing: 2 states per word of instruction fetched, 2 per data access (byte
 * or word), and MAME's internal states for the multiplies and divides.
 */

#ifndef INCLUDED_H8_H
#define INCLUDED_H8_H

#include <cstdint>
#include <string>

class CBlockFile;

class IH8Bus
{
public:
  virtual uint8_t Read8(uint32_t addr) = 0;
  virtual uint16_t Read16(uint32_t addr) = 0;     // addr even
  virtual void Write8(uint32_t addr, uint8_t data) = 0;
  virtual void Write16(uint32_t addr, uint16_t data) = 0;
  // The vector of the interrupt to take now (with the CCR given), or -1.
  // Taking it is acknowledged with IRQTaken().
  virtual int PendingIRQ(uint8_t ccr) = 0;
  virtual void IRQTaken(int vector) = 0;
  // the CCR bits an exception sets (I, or I and UI)
  virtual uint8_t ExceptionMask() { return 0x80; }
  virtual ~IH8Bus() {}
};

class CH8
{
public:
  enum : uint8_t { F_C = 0x01, F_V = 0x02, F_Z = 0x04, F_N = 0x08, F_U = 0x10, F_H = 0x20, F_UI = 0x40, F_I = 0x80 };

  void Init(IH8Bus *bus, bool advanced);
  void Reset();
  int Run(int states);                  // whole instructions; returns the states used
  void RequestIRQ() { m_checkIRQ = true; }
  uint32_t GetPC() const { return m_pc; }
  uint8_t GetCCR() const { return m_ccr; }
  uint32_t GetER(int n) const { return m_er[n]; }
  bool IsSleeping() const { return m_sleeping; }
  void SaveState(CBlockFile *file, const char *name);
  void LoadState(CBlockFile *file, const char *name);

  // tests: an instruction trace to stderr while > 0 (counts down)
  int m_trace = 0;

private:
  // registers: r8 0-7 = R0H-R7H, 8-15 = R0L-R7L; r16 0-7 = R0-R7, 8-15 = E0-E7
  uint8_t R8(int n) const { return n < 8 ? uint8_t(m_er[n] >> 8) : uint8_t(m_er[n - 8]); }
  void W8(int n, uint8_t v) { if (n < 8) m_er[n] = (m_er[n] & 0xFFFF00FFu) | (uint32_t(v) << 8); else m_er[n - 8] = (m_er[n - 8] & 0xFFFFFF00u) | v; }
  uint16_t R16(int n) const { return n < 8 ? uint16_t(m_er[n]) : uint16_t(m_er[n - 8] >> 16); }
  void W16(int n, uint16_t v) { if (n < 8) m_er[n] = (m_er[n] & 0xFFFF0000u) | v; else m_er[n - 8] = (m_er[n - 8] & 0x0000FFFFu) | (uint32_t(v) << 16); }

  uint32_t Mask(uint32_t a) const { return a & m_addrMask; }
  uint8_t Rd8(uint32_t a) { m_states += 2; return m_bus->Read8(Mask(a)); }
  uint16_t Rd16(uint32_t a) { m_states += 2; return m_bus->Read16(Mask(a) & ~1u); }
  uint32_t Rd32(uint32_t a) { const uint32_t h = Rd16(a); return (h << 16) | Rd16(a + 2); }
  void Wr8(uint32_t a, uint8_t v) { m_states += 2; m_bus->Write8(Mask(a), v); }
  void Wr16(uint32_t a, uint16_t v) { m_states += 2; m_bus->Write16(Mask(a) & ~1u, v); }
  void Wr32(uint32_t a, uint32_t v) { Wr16(a, uint16_t(v >> 16)); Wr16(a + 2, uint16_t(v)); }
  uint16_t Fetch() { const uint16_t w = Rd16(m_pc); m_pc = Mask(m_pc + 2); return w; }
  uint32_t Fetch32() { const uint32_t h = Fetch(); return (h << 16) | Fetch(); }
  uint32_t Abs8(uint8_t a) const { return m_addrMask & (0xFFFFFF00u | a); }
  uint32_t Abs16(uint16_t a) const { return m_advanced ? (uint32_t(int32_t(int16_t(a))) & 0xFFFFFF) : a; }

  void Push16(uint16_t v) { m_er[7] = m_er[7] - 2; Wr16(m_er[7], v); }
  void PushPC(uint32_t pc);
  uint32_t PopPC();
  void Interrupt(int vector);
  void Execute(uint16_t op);
  void Execute01(uint16_t op);
  void Execute6A6B(uint16_t op);
  void Execute7C7F(uint16_t op);
  bool BitOp(int kind, int bit, uint8_t &value);   // returns true if value was changed (a write is due)
  bool Cond(int cc) const;
  int LoadVector(int vector);

  // flags (MAME's do_*)
  void NZV8(uint8_t v) { m_ccr = uint8_t((m_ccr & ~(F_N | F_Z | F_V)) | (v & 0x80 ? F_N : 0) | (v ? 0 : F_Z)); }
  void NZV16(uint16_t v) { m_ccr = uint8_t((m_ccr & ~(F_N | F_Z | F_V)) | (v & 0x8000 ? F_N : 0) | (v ? 0 : F_Z)); }
  void NZV32(uint32_t v) { m_ccr = uint8_t((m_ccr & ~(F_N | F_Z | F_V)) | (v & 0x80000000 ? F_N : 0) | (v ? 0 : F_Z)); }
  template <typename T> T Add(T a, T b);
  template <typename T> T Sub(T a, T b);
  template <typename T> T Inc(T a, T b);
  template <typename T> T Dec(T a, T b);
  uint8_t AddX(uint8_t a, uint8_t b);
  uint8_t SubX(uint8_t a, uint8_t b);
  template <typename T> T Shift(int kind, T v);

  IH8Bus *m_bus = nullptr;
  bool m_advanced = true;
  uint32_t m_addrMask = 0xFFFFFF;

  uint32_t m_er[8] = {};
  uint32_t m_pc = 0;
  uint8_t m_ccr = F_I;
  bool m_sleeping = false;
  bool m_checkIRQ = false;
  int m_states = 0;
  uint32_t m_curPC = 0;
};

#endif  // INCLUDED_H8_H
