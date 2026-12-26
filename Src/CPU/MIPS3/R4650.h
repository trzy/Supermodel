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
 * R4650.h
 *
 * IDT R4650, a MIPS III CPU (64-bit integer unit, MIPS III FPU), big-endian,
 * as Namco's System 23 uses it. Based on MAME's cpu/mips/mips3.cpp and
 * mips3com.cpp (Aaron Giles and others; BSD-3-Clause).
 *
 * As MAME's r4650be_device:
 *  - The R4650 has no TLB. In kernel mode an address goes to the bus as it is:
 *    the bus sees the low 28 bits (System 23's map is masked to them, so
 *    kuseg, kseg0 and kseg1 fold onto one another). User mode, which would
 *    use the IBase/IBound/DBase/DBound registers, isn't emulated.
 *  - IDT's extra instructions MAD, MADU and MUL (SPECIAL2, opcode 0x1C).
 *  - PRId 0x2200; the Config register of an 8 KB / 8 KB cache.
 *  - CACHE and SYNC do nothing: the caches aren't emulated.
 *  - One cycle per instruction. Count rises every other cycle; Count reaching
 *    Compare sets the timer interrupt (Cause IP7).
 *
 * Exceptions: interrupts, address errors, overflow, SYSCALL, BREAK, traps,
 * reserved instructions and coprocessor unusable (COP1 with Status CU1 clear).
 * Vectors 0x80000180, or 0xBFC00380 with Status BEV set; reset at 0xBFC00000.
 *
 * The external interrupt lines 0-5 are Cause IP2-IP7, level-triggered: the
 * owner asserts and clears them.
 *
 * Memory: the owner may give the core host pointers for regions of the 28-bit
 * physical space (whole 64 KB pages), held as native 32-bit words, word i =
 * the big-endian word at byte address 4i (MAME's BYTE_XOR_BE layout). Reads
 * and, where allowed, writes there don't call the bus.
 *
 * Idle loops can be skipped (SetIdleSkip): see CheckIdle.
 */

#ifndef INCLUDED_R4650_H
#define INCLUDED_R4650_H

#include <cstdint>
#include <string>

class CBlockFile;

class IR4650Bus
{
public:
  // addr: the low 28 bits of the address (29, see SetAddrMask), aligned to the size
  virtual uint8_t Read8(uint32_t addr) = 0;
  virtual uint16_t Read16(uint32_t addr) = 0;
  virtual uint32_t Read32(uint32_t addr) = 0;
  virtual void Write8(uint32_t addr, uint8_t data) = 0;
  virtual void Write16(uint32_t addr, uint16_t data) = 0;
  virtual void Write32(uint32_t addr, uint32_t data) = 0;

  // for the idle skip: true if, during one Run(), reading addr again gives the
  // same value and changes nothing
  virtual bool IsSteady(uint32_t addr) { return false; }

  virtual ~IR4650Bus() {}
};

class CR4650
{
public:
  // the bus's addresses: 28 bits (System 23), or 29 (Super System 23
  // Evolution 2, SetAddrMask(0x1FFFFFFF))
  static constexpr uint32_t ADDR_MASK = 0x1FFFFFFF;
  static constexpr int PAGE_SHIFT = 16;
  static constexpr int NUM_PAGES = (ADDR_MASK >> PAGE_SHIFT) + 1;

  void Init(IR4650Bus *bus);
  // words: native 32-bit words (see above) for [start, start + size); start and
  // size multiples of 64 KB
  void MapFast(uint32_t start, uint32_t size, uint32_t *words, bool writable);
  void SetAddrMask(uint32_t mask) { m_addrMask = mask; }
  void Reset();
  int Run(int cycles);                // returns the cycles used
  void SetIRQLine(int line, bool asserted);   // line 0-5 = IP2-IP7
  uint32_t GetPC() const { return m_pc; }
  void SetIdleSkip(bool skip) { m_idleSkip = skip; }
  void SaveState(CBlockFile *file, const char *name);
  void LoadState(CBlockFile *file, const char *name);

private:
  enum Exc { EXC_INT = 0, EXC_ADEL = 4, EXC_ADES = 5, EXC_SYS = 8, EXC_BP = 9, EXC_RI = 10, EXC_CPU = 11, EXC_OV = 12, EXC_TR = 13, EXC_FPE = 15 };
  enum : uint32_t { SR_IE = 0x01, SR_EXL = 0x02, SR_ERL = 0x04, SR_KSU = 0x18, SR_FR = 0x04000000, SR_BEV = 0x00400000, SR_CU1 = 0x20000000 };
  enum Cop0 { C0_IBASE = 0, C0_IBOUND = 1, C0_DBASE = 2, C0_DBOUND = 3, C0_BADVADDR = 8, C0_COUNT = 9, C0_COMPARE = 11, C0_STATUS = 12, C0_CAUSE = 13, C0_EPC = 14, C0_PRID = 15, C0_CONFIG = 16, C0_ERROREPC = 30 };

  // memory
  bool Load8(uint32_t addr, uint8_t &v);
  bool Load16(uint32_t addr, uint16_t &v);
  bool Load32(uint32_t addr, uint32_t &v);
  bool Load64(uint32_t addr, uint64_t &v);
  bool Store8(uint32_t addr, uint8_t v);
  bool Store16(uint32_t addr, uint16_t v);
  bool Store32(uint32_t addr, uint32_t v);
  bool Store64(uint32_t addr, uint64_t v);
  uint32_t Fetch(uint32_t addr);
  void AddressError(uint32_t addr, bool store);

  void Exception(int code, int cop = 0);
  void CheckIRQs();
  void Execute(uint32_t op);
  void Special(uint32_t op);
  void RegImm(uint32_t op);
  void Cop0(uint32_t op);
  void Cop1(uint32_t op);
  void Idt(uint32_t op);
  void Branch(bool taken, uint32_t target, bool likely);
  void Jump(uint32_t target);
  void CheckIdle();
  void SpoilIdle() { m_idleSpoiled = true; }
  void SetCop0(int reg, uint32_t v);
  uint32_t GetCop0(int reg);
  void UpdateCompare();
  void Stall(int n) { m_cycles -= n; m_totalCycles += uint64_t(n); }

  // FPU registers in the FR mode of the moment
  float FS32(int n) const;
  double FD64(int n) const;
  uint32_t FW32(int n) const;
  uint64_t FL64(int n) const;
  void SetFS32(int n, float v);
  void SetFD64(int n, double v);
  void SetFW32(int n, uint32_t v);
  void SetFL64(int n, uint64_t v);
  bool FPUsable();
  int64_t RoundF(double v, int mode);

  IR4650Bus *m_bus = nullptr;
  uint32_t m_addrMask = 0x0FFFFFFF;
  uint32_t *m_readPage[NUM_PAGES] = {};
  uint32_t *m_writePage[NUM_PAGES] = {};

  uint64_t m_r[32] = {};
  uint64_t m_hi = 0, m_lo = 0;
  uint64_t m_f[32] = {};              // FPU registers (FR=0: register n is a half of m_f[n & ~1])
  uint32_t m_fcr31 = 0;
  uint32_t m_cp0[32] = {};
  uint32_t m_pc = 0;                  // the next instruction
  uint32_t m_npc = 0;                 // the one after it
  bool m_inDelay = false;             // m_pc is a branch delay slot
  uint32_t m_curPC = 0;               // the instruction executing
  bool m_curDelay = false;
  bool m_llBit = false;
  uint32_t m_irqLines = 0;            // Cause IP2-IP7 from the lines
  bool m_checkIRQ = false;

  uint64_t m_totalCycles = 0;
  uint64_t m_countBase = 0;           // m_totalCycles when Count was 0
  uint64_t m_compareCycle = ~0ull;    // m_totalCycles when Count reaches Compare
  int m_cycles = 0;

  // the idle skip (not in save states: it changes nothing that the program can see)
  struct IdleState
  {
    uint64_t r[32];
    uint64_t hi;
    uint64_t lo;
  };
  bool m_idleSkip = false;
  bool m_idleWatch = false;           // m_idleState is from this Run()
  bool m_idleSpoiled = false;         // since then, something was done that can make the next pass different
  bool m_idleFound = false;           // the last looks at the loop found it idle
  uint32_t m_idlePC = 0;              // the branch back of the loop being watched
  uint32_t m_idleWait = 0;            // the passes until it's looked at
  int m_idleTries = 0;                // looks in a row that found it not idle
  uint64_t m_idleCycle = 0;           // m_totalCycles at m_idleState
  IdleState m_idleState = {};
  bool m_warnedUser = false;
};

#endif  // INCLUDED_R4650_H
