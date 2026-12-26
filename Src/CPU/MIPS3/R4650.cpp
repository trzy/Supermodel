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
 * R4650.cpp
 *
 * IDT R4650 (MIPS III) interpreter. See R4650.h.
 */

#include "CPU/MIPS3/R4650.h"
#include "BlockFile.h"
#include "OSD/Logger.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

#define RSREG ((op >> 21) & 31)
#define RTREG ((op >> 16) & 31)
#define RDREG ((op >> 11) & 31)
#define SHIFT ((op >> 6) & 31)
#define SIMM  int32_t(int16_t(op))
#define UIMM  (op & 0xFFFF)
#define RS64  m_r[RSREG]
#define RT64  m_r[RTREG]
#define RS32  uint32_t(m_r[RSREG])
#define RT32  uint32_t(m_r[RTREG])

static inline uint64_t SX32(uint32_t v) { return uint64_t(int64_t(int32_t(v))); }

// 64 x 64 -> 128 bit products
static void MulU64(uint64_t a, uint64_t b, uint64_t &hi, uint64_t &lo)
{
  const uint64_t a0 = uint32_t(a), a1 = a >> 32, b0 = uint32_t(b), b1 = b >> 32;
  const uint64_t p00 = a0 * b0, p01 = a0 * b1, p10 = a1 * b0, p11 = a1 * b1;
  const uint64_t mid = (p00 >> 32) + uint32_t(p01) + uint32_t(p10);
  lo = (mid << 32) | uint32_t(p00);
  hi = p11 + (p01 >> 32) + (p10 >> 32) + (mid >> 32);
}

static void MulS64(int64_t a, int64_t b, uint64_t &hi, uint64_t &lo)
{
  MulU64(uint64_t(a), uint64_t(b), hi, lo);
  if (a < 0) hi -= uint64_t(b);
  if (b < 0) hi -= uint64_t(a);
}

/******************************************************************************
 Memory
******************************************************************************/

void CR4650::MapFast(uint32_t start, uint32_t size, uint32_t *words, bool writable)
{
  for (uint32_t offs = 0; offs < size; offs += 1u << PAGE_SHIFT)
  {
    const uint32_t page = ((start + offs) & ADDR_MASK) >> PAGE_SHIFT;
    m_readPage[page] = words + (offs >> 2);
    m_writePage[page] = writable ? words + (offs >> 2) : nullptr;
  }
}

void CR4650::AddressError(uint32_t addr, bool store)
{
  m_cp0[C0_BADVADDR] = addr;
  Exception(store ? EXC_ADES : EXC_ADEL);
}

inline uint32_t CR4650::Fetch(uint32_t addr)
{
  const uint32_t a = addr & m_addrMask;
  if (const uint32_t *p = m_readPage[a >> PAGE_SHIFT])
    return p[(a & 0xFFFF) >> 2];
  return m_bus->Read32(a);
}

inline bool CR4650::Load8(uint32_t addr, uint8_t &v)
{
  const uint32_t a = addr & m_addrMask;
  if (const uint32_t *p = m_readPage[a >> PAGE_SHIFT])
    v = reinterpret_cast<const uint8_t *>(p)[(a & 0xFFFF) ^ 3];
  else
  {
    v = m_bus->Read8(a);
    if (m_idleWatch && !m_bus->IsSteady(a))
      SpoilIdle();
  }
  return true;
}

// The halfword of a word of memory at a: the first is the word's high half
static inline int HalfShift(uint32_t a)
{
  return (a & 2) ? 0 : 16;
}

inline bool CR4650::Load16(uint32_t addr, uint16_t &v)
{
  if (addr & 1) { AddressError(addr, false); return false; }
  const uint32_t a = addr & m_addrMask;
  if (const uint32_t *p = m_readPage[a >> PAGE_SHIFT])
    v = uint16_t(p[(a & 0xFFFF) >> 2] >> HalfShift(a));
  else
  {
    v = m_bus->Read16(a);
    if (m_idleWatch && !m_bus->IsSteady(a))
      SpoilIdle();
  }
  return true;
}

inline bool CR4650::Load32(uint32_t addr, uint32_t &v)
{
  if (addr & 3) { AddressError(addr, false); return false; }
  const uint32_t a = addr & m_addrMask;
  if (const uint32_t *p = m_readPage[a >> PAGE_SHIFT])
    v = p[(a & 0xFFFF) >> 2];
  else
  {
    v = m_bus->Read32(a);
    if (m_idleWatch && !m_bus->IsSteady(a))
      SpoilIdle();
  }
  return true;
}

inline bool CR4650::Load64(uint32_t addr, uint64_t &v)
{
  if (addr & 7) { AddressError(addr, false); return false; }
  const uint32_t a = addr & m_addrMask;
  if (const uint32_t *p = m_readPage[a >> PAGE_SHIFT])
  {
    const uint32_t i = (a & 0xFFFF) >> 2;
    v = (uint64_t(p[i]) << 32) | p[i + 1];
  }
  else
  {
    v = (uint64_t(m_bus->Read32(a)) << 32) | m_bus->Read32(a + 4);
    SpoilIdle();
  }
  return true;
}

inline bool CR4650::Store8(uint32_t addr, uint8_t v)
{
  const uint32_t a = addr & m_addrMask;
  if (uint32_t *p = m_writePage[a >> PAGE_SHIFT])
  {
    uint8_t &data = reinterpret_cast<uint8_t *>(p)[(a & 0xFFFF) ^ 3];
    m_idleSpoiled |= data != v;
    data = v;
  }
  else
  {
    m_bus->Write8(a, v);
    SpoilIdle();
  }
  return true;
}

inline bool CR4650::Store16(uint32_t addr, uint16_t v)
{
  if (addr & 1) { AddressError(addr, true); return false; }
  const uint32_t a = addr & m_addrMask;
  if (uint32_t *p = m_writePage[a >> PAGE_SHIFT])
  {
    const int shift = HalfShift(a);
    uint32_t &data = p[(a & 0xFFFF) >> 2];
    const uint32_t word = (data & ~(0xFFFFu << shift)) | (uint32_t(v) << shift);
    m_idleSpoiled |= data != word;
    data = word;
  }
  else
  {
    m_bus->Write16(a, v);
    SpoilIdle();
  }
  return true;
}

inline bool CR4650::Store32(uint32_t addr, uint32_t v)
{
  if (addr & 3) { AddressError(addr, true); return false; }
  const uint32_t a = addr & m_addrMask;
  if (uint32_t *p = m_writePage[a >> PAGE_SHIFT])
  {
    uint32_t &data = p[(a & 0xFFFF) >> 2];
    m_idleSpoiled |= data != v;
    data = v;
  }
  else
  {
    m_bus->Write32(a, v);
    SpoilIdle();
  }
  return true;
}

inline bool CR4650::Store64(uint32_t addr, uint64_t v)
{
  if (addr & 7) { AddressError(addr, true); return false; }
  const uint32_t a = addr & m_addrMask;
  if (uint32_t *p = m_writePage[a >> PAGE_SHIFT])
  {
    const uint32_t i = (a & 0xFFFF) >> 2;
    SpoilIdle();
    p[i] = uint32_t(v >> 32);
    p[i + 1] = uint32_t(v);
  }
  else
  {
    SpoilIdle();
    m_bus->Write32(a, uint32_t(v >> 32));
    m_bus->Write32(a + 4, uint32_t(v));
  }
  return true;
}

/******************************************************************************
 Exceptions and interrupts
******************************************************************************/

void CR4650::Exception(int code, int cop)
{
  SpoilIdle();
  uint32_t &cause = m_cp0[C0_CAUSE];
  uint32_t &sr = m_cp0[C0_STATUS];
  const uint32_t bd = cause & 0x80000000;
  cause = (cause & 0x0000FF00) | (uint32_t(code) << 2) | (uint32_t(cop) << 28);
  if (!(sr & SR_EXL))
  {
    if (m_curDelay)
    {
      m_cp0[C0_EPC] = m_curPC - 4;
      cause |= 0x80000000;
    }
    else
      m_cp0[C0_EPC] = m_curPC;
    sr |= SR_EXL;
  }
  else
    cause |= bd;
  m_pc = ((sr & SR_BEV) ? 0xBFC00200 : 0x80000000) + 0x180;
  m_npc = m_pc + 4;
  m_inDelay = false;
}

void CR4650::CheckIRQs()
{
  const uint32_t sr = m_cp0[C0_STATUS];
  const uint32_t ip = (m_cp0[C0_CAUSE] | (m_irqLines << 10)) & 0xFC00;
  if (!(ip & sr) || !(sr & SR_IE) || (sr & (SR_EXL | SR_ERL)))
  {
    m_checkIRQ = false;
    return;
  }
  if (m_inDelay)                      // taken after the delay slot
    return;
  m_checkIRQ = false;
  m_curPC = m_pc;
  m_curDelay = false;
  Exception(EXC_INT);
}

void CR4650::SetIRQLine(int line, bool asserted)
{
  if (line < 0 || line > 5)
    return;
  const uint32_t bit = 1u << line;
  m_irqLines = asserted ? (m_irqLines | bit) : (m_irqLines & ~bit);
  m_checkIRQ = true;
}

void CR4650::UpdateCompare()
{
  // Count = (cycles - m_countBase) / 2 reaches Compare
  const uint64_t now = m_totalCycles;
  const uint32_t count = uint32_t((now - m_countBase) / 2);
  const uint32_t delta = m_cp0[C0_COMPARE] - count;
  m_compareCycle = now + 2 * uint64_t(delta ? delta : 0x100000000ull) - ((now - m_countBase) & 1);
}

/******************************************************************************
 COP0
******************************************************************************/

uint32_t CR4650::GetCop0(int reg)
{
  switch (reg)
  {
  case C0_COUNT:
    return uint32_t((m_totalCycles - m_countBase) / 2);
  case C0_CAUSE:
    return m_cp0[C0_CAUSE] | (m_irqLines << 10);
  default:
    return m_cp0[reg];
  }
}

void CR4650::SetCop0(int reg, uint32_t v)
{
  switch (reg)
  {
  case C0_COUNT:
    m_countBase = m_totalCycles - 2 * uint64_t(v);
    UpdateCompare();
    break;
  case C0_COMPARE:
    m_cp0[C0_COMPARE] = v;
    m_cp0[C0_CAUSE] &= ~0x8000u;
    UpdateCompare();
    break;
  case C0_STATUS:
    m_cp0[C0_STATUS] = v;
    if ((v & SR_KSU) && !(v & (SR_EXL | SR_ERL)) && !m_warnedUser)
    {
      m_warnedUser = true;
      ErrorLog("R4650: user mode entered at %08X; base/bound mapping isn't emulated.", m_curPC);
    }
    m_checkIRQ = true;
    break;
  case C0_CAUSE:
    m_cp0[C0_CAUSE] = (m_cp0[C0_CAUSE] & ~0x0300u) | (v & 0x0300);    // IP0-1
    m_checkIRQ = true;
    break;
  case C0_PRID:
  case C0_BADVADDR:
    break;
  default:
    m_cp0[reg] = v;
    break;
  }
}

void CR4650::Cop0(uint32_t op)
{
  const uint32_t WAIT = 0x42000020;
  if (op != WAIT)
    SpoilIdle();   // (Count, or a change of state)

  switch (RSREG)
  {
  case 0x00:    // MFC0
  case 0x01:    // DMFC0
    if (RTREG) m_r[RTREG] = SX32(GetCop0(RDREG));
    break;
  case 0x04:    // MTC0
  case 0x05:    // DMTC0
    SetCop0(RDREG, RT32);
    break;
  case 0x10: case 0x11: case 0x12: case 0x13: case 0x14: case 0x15: case 0x16: case 0x17:
  case 0x18: case 0x19: case 0x1A: case 0x1B: case 0x1C: case 0x1D: case 0x1E: case 0x1F:
    switch (op & 0x3F)
    {
    case 0x18:  // ERET
      if (m_cp0[C0_STATUS] & SR_ERL)
      {
        m_pc = m_cp0[C0_ERROREPC];
        m_cp0[C0_STATUS] &= ~SR_ERL;
      }
      else
      {
        m_pc = m_cp0[C0_EPC];
        m_cp0[C0_STATUS] &= ~SR_EXL;
      }
      m_npc = m_pc + 4;
      m_inDelay = false;
      m_llBit = false;
      m_checkIRQ = true;
      break;
    case 0x01: case 0x02: case 0x06: case 0x08:   // TLBR, TLBWI, TLBWR, TLBP: no TLB
    case 0x20:                                    // WAIT
      break;
    default:
      Exception(EXC_RI);
      break;
    }
    break;
  default:
    Exception(EXC_RI);
    break;
  }
}

/******************************************************************************
 COP1 (FPU)
******************************************************************************/

inline uint32_t CR4650::FW32(int n) const
{
  if (m_cp0[C0_STATUS] & SR_FR)
    return uint32_t(m_f[n]);
  return uint32_t(m_f[n & ~1] >> (32 * (n & 1)));
}

inline void CR4650::SetFW32(int n, uint32_t v)
{
  const bool fr = (m_cp0[C0_STATUS] & SR_FR) != 0;
  const int shift = fr ? 0 : 32 * (n & 1);
  uint64_t &reg = m_f[fr ? n : n & ~1];
  reg = (reg & ~(uint64_t(0xFFFFFFFF) << shift)) | (uint64_t(v) << shift);
}

inline uint64_t CR4650::FL64(int n) const
{
  return (m_cp0[C0_STATUS] & SR_FR) ? m_f[n] : m_f[n & ~1];
}

inline void CR4650::SetFL64(int n, uint64_t v)
{
  m_f[(m_cp0[C0_STATUS] & SR_FR) ? n : n & ~1] = v;
}

inline float CR4650::FS32(int n) const
{
  const uint32_t bits = FW32(n);
  float v;
  std::memcpy(&v, &bits, sizeof(v));
  return v;
}

inline void CR4650::SetFS32(int n, float v)
{
  uint32_t bits;
  std::memcpy(&bits, &v, sizeof(bits));
  SetFW32(n, bits);
}

inline double CR4650::FD64(int n) const
{
  const uint64_t bits = FL64(n);
  double v;
  std::memcpy(&v, &bits, sizeof(v));
  return v;
}

inline void CR4650::SetFD64(int n, double v)
{
  uint64_t bits;
  std::memcpy(&bits, &v, sizeof(bits));
  SetFL64(n, bits);
}

inline bool CR4650::FPUsable()
{
  if (m_cp0[C0_STATUS] & SR_CU1)
    return true;
  Exception(EXC_CPU, 1);
  return false;
}

int64_t CR4650::RoundF(double v, int mode)
{
  switch (mode)
  {
  case 0: v = std::nearbyint(v); break;     // the host's default: to nearest, ties to even
  case 1: v = std::trunc(v); break;
  case 2: v = std::ceil(v); break;
  default: v = std::floor(v); break;
  }
  return int64_t(v);
}

void CR4650::Cop1(uint32_t op)
{
  SpoilIdle();   // (its registers aren't in IdleState)

  if (!FPUsable())
    return;
  const int ft = RTREG, fs = RDREG, fd = SHIFT;
  const int fmt = RSREG;
  switch (fmt)
  {
  case 0x00:    // MFC1
    if (RTREG) m_r[RTREG] = SX32(FW32(fs));
    return;
  case 0x01:    // DMFC1
    if (RTREG) m_r[RTREG] = FL64(fs);
    return;
  case 0x02:    // CFC1
    if (RTREG) m_r[RTREG] = SX32(fs == 31 ? m_fcr31 : fs == 0 ? 0x2200 : 0);
    return;
  case 0x04:    // MTC1
    SetFW32(fs, RT32);
    return;
  case 0x05:    // DMTC1
    SetFL64(fs, RT64);
    return;
  case 0x06:    // CTC1
    if (fs == 31) m_fcr31 = RT32;
    return;
  case 0x08:    // BC1F, BC1T, BC1FL, BC1TL
  {
    const bool cond = (m_fcr31 >> 23) & 1;
    const bool taken = (RTREG & 1) ? cond : !cond;
    Branch(taken, m_curPC + 4 + (SIMM << 2), RTREG & 2);
    return;
  }
  default:
    break;
  }

  const int func = op & 0x3F;
  const int rm = m_fcr31 & 3;

  // compares
  if (func >= 0x30)
  {
    double a, b;
    if (fmt == 0x10) { a = FS32(fs); b = FS32(ft); }
    else if (fmt == 0x11) { a = FD64(fs); b = FD64(ft); }
    else { Exception(EXC_RI); return; }
    const bool unordered = std::isnan(a) || std::isnan(b);
    const bool result = ((func & 1) && unordered) || ((func & 2) && !unordered && a == b) || ((func & 4) && !unordered && a < b);
    m_fcr31 = result ? (m_fcr31 | 0x800000) : (m_fcr31 & ~0x800000u);
    return;
  }

  if (fmt == 0x10)        // S
  {
    const float a = FS32(fs), b = FS32(ft);
    switch (func)
    {
    case 0x00: SetFS32(fd, a + b); break;
    case 0x01: SetFS32(fd, a - b); break;
    case 0x02: SetFS32(fd, a * b); break;
    case 0x03: SetFS32(fd, a / b); break;
    case 0x04: SetFS32(fd, std::sqrt(a)); break;
    case 0x05: SetFS32(fd, std::fabs(a)); break;
    case 0x06: SetFW32(fd, FW32(fs)); break;
    case 0x07: SetFS32(fd, -a); break;
    case 0x08: SetFL64(fd, uint64_t(RoundF(a, 0))); break;
    case 0x09: SetFL64(fd, uint64_t(RoundF(a, 1))); break;
    case 0x0A: SetFL64(fd, uint64_t(RoundF(a, 2))); break;
    case 0x0B: SetFL64(fd, uint64_t(RoundF(a, 3))); break;
    case 0x0C: SetFW32(fd, uint32_t(int32_t(RoundF(a, 0)))); break;
    case 0x0D: SetFW32(fd, uint32_t(int32_t(RoundF(a, 1)))); break;
    case 0x0E: SetFW32(fd, uint32_t(int32_t(RoundF(a, 2)))); break;
    case 0x0F: SetFW32(fd, uint32_t(int32_t(RoundF(a, 3)))); break;
    case 0x21: SetFD64(fd, double(a)); break;
    case 0x24: SetFW32(fd, uint32_t(int32_t(RoundF(a, rm)))); break;
    case 0x25: SetFL64(fd, uint64_t(RoundF(a, rm))); break;
    default: Exception(EXC_RI); break;
    }
  }
  else if (fmt == 0x11)   // D
  {
    const double a = FD64(fs), b = FD64(ft);
    switch (func)
    {
    case 0x00: SetFD64(fd, a + b); break;
    case 0x01: SetFD64(fd, a - b); break;
    case 0x02: SetFD64(fd, a * b); break;
    case 0x03: SetFD64(fd, a / b); break;
    case 0x04: SetFD64(fd, std::sqrt(a)); break;
    case 0x05: SetFD64(fd, std::fabs(a)); break;
    case 0x06: SetFL64(fd, FL64(fs)); break;
    case 0x07: SetFD64(fd, -a); break;
    case 0x08: SetFL64(fd, uint64_t(RoundF(a, 0))); break;
    case 0x09: SetFL64(fd, uint64_t(RoundF(a, 1))); break;
    case 0x0A: SetFL64(fd, uint64_t(RoundF(a, 2))); break;
    case 0x0B: SetFL64(fd, uint64_t(RoundF(a, 3))); break;
    case 0x0C: SetFW32(fd, uint32_t(int32_t(RoundF(a, 0)))); break;
    case 0x0D: SetFW32(fd, uint32_t(int32_t(RoundF(a, 1)))); break;
    case 0x0E: SetFW32(fd, uint32_t(int32_t(RoundF(a, 2)))); break;
    case 0x0F: SetFW32(fd, uint32_t(int32_t(RoundF(a, 3)))); break;
    case 0x20: SetFS32(fd, float(a)); break;
    case 0x24: SetFW32(fd, uint32_t(int32_t(RoundF(a, rm)))); break;
    case 0x25: SetFL64(fd, uint64_t(RoundF(a, rm))); break;
    default: Exception(EXC_RI); break;
    }
  }
  else if (fmt == 0x14)   // W
  {
    const int32_t a = int32_t(FW32(fs));
    switch (func)
    {
    case 0x20: SetFS32(fd, float(a)); break;
    case 0x21: SetFD64(fd, double(a)); break;
    default: Exception(EXC_RI); break;
    }
  }
  else if (fmt == 0x15)   // L
  {
    const int64_t a = int64_t(FL64(fs));
    switch (func)
    {
    case 0x20: SetFS32(fd, float(a)); break;
    case 0x21: SetFD64(fd, double(a)); break;
    default: Exception(EXC_RI); break;
    }
  }
  else
    Exception(EXC_RI);
}

/******************************************************************************
 Integer instructions
******************************************************************************/

/*
 * The idle skip. Much of a frame, a game waits for the next in a loop: for a word
 * in RAM that an interrupt will change, or for a line of the screen. Nothing but
 * this CPU runs during Run(), so such a loop can't end before the next Run()
 * or the timer's interrupt, and its passes until then needn't be executed.
 *
 * It isn't looked for by its instructions, but by what a pass does. If the
 * registers are the same after it as before it, and nothing was done on the way
 * that could make the next one different (memory changed, a register of the
 * board read that isn't steady, Count read, an exception), then the next
 * pass does the same, and so do all after it. This takes in calls, writes of
 * what's there already, and the WAIT instruction.
 *
 * Whole passes are skipped, with their cycles, so everything is as if they had
 * been executed. An idle loop's first pass or two in a Run() can still differ (it
 * reads the new line), so it gets a few tries; one that isn't idle is then
 * looked at less and less.
 *
 * A debugger must turn it off while it's attached, as the PowerPC's does.
 */
void CR4650::CheckIdle()
{
  if (m_curPC != m_idlePC)
  {
    m_idlePC = m_curPC;
    m_idleWait = 4;
    m_idleTries = 0;
    m_idleWatch = false;
    m_idleFound = false;
    return;
  }

  if (m_idleWait > 0)
  {
    m_idleWait--;
    return;
  }

  if (m_idleWatch)
  {
    const bool same = !m_idleSpoiled && !m_checkIRQ && !std::memcmp(m_idleState.r, m_r, sizeof(m_r)) &&
      m_idleState.hi == m_hi && m_idleState.lo == m_lo;
    if (same)
    {
      m_idleFound = true;
      m_idleTries = 0;

      // (this branch's own cycle isn't counted yet)
      const uint64_t length = m_totalCycles - m_idleCycle;
      const uint64_t toSliceEnd = uint64_t(std::max(m_cycles - 1, 0));
      const uint64_t toTimer = m_compareCycle > m_totalCycles ? m_compareCycle - m_totalCycles - 1 : 0;
      Stall(int(std::min(toSliceEnd, toTimer) / length * length));
    }
    else if (++m_idleTries >= 3)
    {
      m_idleFound = false;
      m_idleWatch = false;
      m_idleWait = 1u << std::min(2 * m_idleTries, 24);
      return;
    }
  }

  // from here to the next time
  m_idleWatch = true;
  m_idleSpoiled = false;
  m_idleCycle = m_totalCycles;
  std::memcpy(m_idleState.r, m_r, sizeof(m_r));
  m_idleState.hi = m_hi;
  m_idleState.lo = m_lo;
}

inline void CR4650::Jump(uint32_t target)
{
  m_npc = target;
  m_inDelay = true;
}

inline void CR4650::Branch(bool taken, uint32_t target, bool likely)
{
  if (taken)
  {
    m_npc = target;
    m_inDelay = true;
    if (m_idleSkip && target <= m_curPC)
      CheckIdle();
  }
  else if (likely)                    // the delay slot is skipped
  {
    m_pc = m_npc;
    m_npc += 4;
  }
  else
    m_inDelay = true;
}

void CR4650::Idt(uint32_t op)
{
  switch (op & 0x1F)
  {
  case 0x00:    // MAD
  {
    const int64_t acc = int64_t((uint64_t(uint32_t(m_hi)) << 32) | uint32_t(m_lo)) + int64_t(int32_t(RS32)) * int32_t(RT32);
    m_lo = SX32(uint32_t(acc));
    m_hi = SX32(uint32_t(uint64_t(acc) >> 32));
    Stall(3);
    break;
  }
  case 0x01:    // MADU
  {
    const uint64_t acc = ((uint64_t(uint32_t(m_hi)) << 32) | uint32_t(m_lo)) + uint64_t(RS32) * RT32;
    m_lo = SX32(uint32_t(acc));
    m_hi = SX32(uint32_t(acc >> 32));
    Stall(3);
    break;
  }
  case 0x02:    // MUL
    if (RDREG) m_r[RDREG] = SX32(RS32 * RT32);
    Stall(3);
    break;
  default:
    Exception(EXC_RI);
    break;
  }
}

void CR4650::Special(uint32_t op)
{
  const int rd = RDREG;
  switch (op & 0x3F)
  {
  case 0x00: if (rd) m_r[rd] = SX32(RT32 << SHIFT); break;                            // SLL
  case 0x02: if (rd) m_r[rd] = SX32(RT32 >> SHIFT); break;                            // SRL
  case 0x03: if (rd) m_r[rd] = SX32(uint32_t(int32_t(RT32) >> SHIFT)); break;         // SRA
  case 0x04: if (rd) m_r[rd] = SX32(RT32 << (RS32 & 31)); break;                      // SLLV
  case 0x06: if (rd) m_r[rd] = SX32(RT32 >> (RS32 & 31)); break;                      // SRLV
  case 0x07: if (rd) m_r[rd] = SX32(uint32_t(int32_t(RT32) >> (RS32 & 31))); break;   // SRAV
  case 0x08: Jump(RS32); break;                                        // JR
  case 0x09:                                                                          // JALR
  {
    const uint32_t target = RS32;
    if (rd) m_r[rd] = SX32(m_curPC + 8);
    Jump(target);
    break;
  }
  case 0x0C: Exception(EXC_SYS); break;                                               // SYSCALL
  case 0x0D: Exception(EXC_BP); break;                                                // BREAK
  case 0x0F: break;                                                                   // SYNC
  case 0x10: if (rd) m_r[rd] = m_hi; break;                                           // MFHI
  case 0x11: m_hi = RS64; break;                                                      // MTHI
  case 0x12: if (rd) m_r[rd] = m_lo; break;                                           // MFLO
  case 0x13: m_lo = RS64; break;                                                      // MTLO
  case 0x14: if (rd) m_r[rd] = RT64 << (RS32 & 63); break;                            // DSLLV
  case 0x16: if (rd) m_r[rd] = RT64 >> (RS32 & 63); break;                            // DSRLV
  case 0x17: if (rd) m_r[rd] = uint64_t(int64_t(RT64) >> (RS32 & 63)); break;         // DSRAV
  case 0x18:                                                                          // MULT
  {
    const int64_t p = int64_t(int32_t(RS32)) * int32_t(RT32);
    m_lo = SX32(uint32_t(p));
    m_hi = SX32(uint32_t(uint64_t(p) >> 32));
    Stall(3);
    break;
  }
  case 0x19:                                                                          // MULTU
  {
    const uint64_t p = uint64_t(RS32) * RT32;
    m_lo = SX32(uint32_t(p));
    m_hi = SX32(uint32_t(p >> 32));
    Stall(3);
    break;
  }
  case 0x1A:                                                                          // DIV
    if (RT32)
    {
      const int32_t a = int32_t(RS32), b = int32_t(RT32);
      if (a == INT32_MIN && b == -1) { m_lo = SX32(uint32_t(a)); m_hi = 0; }
      else { m_lo = SX32(uint32_t(a / b)); m_hi = SX32(uint32_t(a % b)); }
    }
    Stall(35);
    break;
  case 0x1B:                                                                          // DIVU
    if (RT32)
    {
      m_lo = SX32(RS32 / RT32);
      m_hi = SX32(RS32 % RT32);
    }
    Stall(35);
    break;
  case 0x1C:                                                                          // DMULT
    MulS64(int64_t(RS64), int64_t(RT64), m_hi, m_lo);
    Stall(7);
    break;
  case 0x1D:                                                                          // DMULTU
    MulU64(RS64, RT64, m_hi, m_lo);
    Stall(7);
    break;
  case 0x1E:                                                                          // DDIV
    if (RT64)
    {
      const int64_t a = int64_t(RS64), b = int64_t(RT64);
      if (a == INT64_MIN && b == -1) { m_lo = uint64_t(a); m_hi = 0; }
      else { m_lo = uint64_t(a / b); m_hi = uint64_t(a % b); }
    }
    Stall(67);
    break;
  case 0x1F:                                                                          // DDIVU
    if (RT64)
    {
      m_lo = RS64 / RT64;
      m_hi = RS64 % RT64;
    }
    Stall(67);
    break;
  case 0x20:                                                                          // ADD
  {
    const uint32_t a = RS32, b = RT32, r = a + b;
    if (~(a ^ b) & (a ^ r) & 0x80000000) { Exception(EXC_OV); break; }
    if (rd) m_r[rd] = SX32(r);
    break;
  }
  case 0x21: if (rd) m_r[rd] = SX32(RS32 + RT32); break;                              // ADDU
  case 0x22:                                                                          // SUB
  {
    const uint32_t a = RS32, b = RT32, r = a - b;
    if ((a ^ b) & (a ^ r) & 0x80000000) { Exception(EXC_OV); break; }
    if (rd) m_r[rd] = SX32(r);
    break;
  }
  case 0x23: if (rd) m_r[rd] = SX32(RS32 - RT32); break;                              // SUBU
  case 0x24: if (rd) m_r[rd] = RS64 & RT64; break;                                    // AND
  case 0x25: if (rd) m_r[rd] = RS64 | RT64; break;                                    // OR
  case 0x26: if (rd) m_r[rd] = RS64 ^ RT64; break;                                    // XOR
  case 0x27: if (rd) m_r[rd] = ~(RS64 | RT64); break;                                 // NOR
  case 0x2A: if (rd) m_r[rd] = int64_t(RS64) < int64_t(RT64); break;                  // SLT
  case 0x2B: if (rd) m_r[rd] = RS64 < RT64; break;                                    // SLTU
  case 0x2C:                                                                          // DADD
  {
    const uint64_t a = RS64, b = RT64, r = a + b;
    if (~(a ^ b) & (a ^ r) & 0x8000000000000000ull) { Exception(EXC_OV); break; }
    if (rd) m_r[rd] = r;
    break;
  }
  case 0x2D: if (rd) m_r[rd] = RS64 + RT64; break;                                    // DADDU
  case 0x2E:                                                                          // DSUB
  {
    const uint64_t a = RS64, b = RT64, r = a - b;
    if ((a ^ b) & (a ^ r) & 0x8000000000000000ull) { Exception(EXC_OV); break; }
    if (rd) m_r[rd] = r;
    break;
  }
  case 0x2F: if (rd) m_r[rd] = RS64 - RT64; break;                                    // DSUBU
  case 0x30: if (int64_t(RS64) >= int64_t(RT64)) Exception(EXC_TR); break;            // TGE
  case 0x31: if (RS64 >= RT64) Exception(EXC_TR); break;                              // TGEU
  case 0x32: if (int64_t(RS64) < int64_t(RT64)) Exception(EXC_TR); break;             // TLT
  case 0x33: if (RS64 < RT64) Exception(EXC_TR); break;                               // TLTU
  case 0x34: if (RS64 == RT64) Exception(EXC_TR); break;                              // TEQ
  case 0x36: if (RS64 != RT64) Exception(EXC_TR); break;                              // TNE
  case 0x38: if (rd) m_r[rd] = RT64 << SHIFT; break;                                  // DSLL
  case 0x3A: if (rd) m_r[rd] = RT64 >> SHIFT; break;                                  // DSRL
  case 0x3B: if (rd) m_r[rd] = uint64_t(int64_t(RT64) >> SHIFT); break;               // DSRA
  case 0x3C: if (rd) m_r[rd] = RT64 << (SHIFT + 32); break;                           // DSLL32
  case 0x3E: if (rd) m_r[rd] = RT64 >> (SHIFT + 32); break;                           // DSRL32
  case 0x3F: if (rd) m_r[rd] = uint64_t(int64_t(RT64) >> (SHIFT + 32)); break;        // DSRA32
  default: Exception(EXC_RI); break;
  }
}

void CR4650::RegImm(uint32_t op)
{
  const int64_t rs = int64_t(RS64);
  const uint32_t target = m_curPC + 4 + (SIMM << 2);
  const int64_t imm = SIMM;
  switch (RTREG)
  {
  case 0x00: Branch(rs < 0, target, false); break;      // BLTZ
  case 0x01: Branch(rs >= 0, target, false); break;     // BGEZ
  case 0x02: Branch(rs < 0, target, true); break;       // BLTZL
  case 0x03: Branch(rs >= 0, target, true); break;      // BGEZL
  case 0x08: if (rs >= imm) Exception(EXC_TR); break;                       // TGEI
  case 0x09: if (uint64_t(rs) >= uint64_t(imm)) Exception(EXC_TR); break;   // TGEIU
  case 0x0A: if (rs < imm) Exception(EXC_TR); break;                        // TLTI
  case 0x0B: if (uint64_t(rs) < uint64_t(imm)) Exception(EXC_TR); break;    // TLTIU
  case 0x0C: if (rs == imm) Exception(EXC_TR); break;                       // TEQI
  case 0x0E: if (rs != imm) Exception(EXC_TR); break;                       // TNEI
  case 0x10: m_r[31] = SX32(m_curPC + 8); Branch(rs < 0, target, false); break;    // BLTZAL
  case 0x11: m_r[31] = SX32(m_curPC + 8); Branch(rs >= 0, target, false); break;   // BGEZAL
  case 0x12: m_r[31] = SX32(m_curPC + 8); Branch(rs < 0, target, true); break;     // BLTZALL
  case 0x13: m_r[31] = SX32(m_curPC + 8); Branch(rs >= 0, target, true); break;    // BGEZALL
  default: Exception(EXC_RI); break;
  }
}

void CR4650::Execute(uint32_t op)
{
  const int rt = RTREG;
  const uint32_t ea = RS32 + uint32_t(SIMM);
  switch (op >> 26)
  {
  case 0x00: Special(op); break;
  case 0x01: RegImm(op); break;
  case 0x02: Branch(true, (m_curPC & 0xF0000000) | ((op & 0x03FFFFFF) << 2), false); break;   // J
  case 0x03:                                                                                  // JAL
    m_r[31] = SX32(m_curPC + 8);
    Jump((m_curPC & 0xF0000000) | ((op & 0x03FFFFFF) << 2));
    break;
  case 0x04: Branch(RS64 == RT64, m_curPC + 4 + (SIMM << 2), false); break;                  // BEQ
  case 0x05: Branch(RS64 != RT64, m_curPC + 4 + (SIMM << 2), false); break;                  // BNE
  case 0x06: Branch(int64_t(RS64) <= 0, m_curPC + 4 + (SIMM << 2), false); break;            // BLEZ
  case 0x07: Branch(int64_t(RS64) > 0, m_curPC + 4 + (SIMM << 2), false); break;             // BGTZ
  case 0x08:                                                                                  // ADDI
  {
    const uint32_t a = RS32, b = uint32_t(SIMM), r = a + b;
    if (~(a ^ b) & (a ^ r) & 0x80000000) { Exception(EXC_OV); break; }
    if (rt) m_r[rt] = SX32(r);
    break;
  }
  case 0x09: if (rt) m_r[rt] = SX32(RS32 + uint32_t(SIMM)); break;                            // ADDIU
  case 0x0A: if (rt) m_r[rt] = int64_t(RS64) < int64_t(SIMM); break;                          // SLTI
  case 0x0B: if (rt) m_r[rt] = RS64 < uint64_t(int64_t(SIMM)); break;                         // SLTIU
  case 0x0C: if (rt) m_r[rt] = RS64 & UIMM; break;                                            // ANDI
  case 0x0D: if (rt) m_r[rt] = RS64 | UIMM; break;                                            // ORI
  case 0x0E: if (rt) m_r[rt] = RS64 ^ UIMM; break;                                            // XORI
  case 0x0F: if (rt) m_r[rt] = SX32(UIMM << 16); break;                                       // LUI
  case 0x10: Cop0(op); break;
  case 0x11: Cop1(op); break;
  case 0x12: Exception(EXC_CPU, 2); break;                                                    // COP2
  case 0x14: Branch(RS64 == RT64, m_curPC + 4 + (SIMM << 2), true); break;                   // BEQL
  case 0x15: Branch(RS64 != RT64, m_curPC + 4 + (SIMM << 2), true); break;                   // BNEL
  case 0x16: Branch(int64_t(RS64) <= 0, m_curPC + 4 + (SIMM << 2), true); break;             // BLEZL
  case 0x17: Branch(int64_t(RS64) > 0, m_curPC + 4 + (SIMM << 2), true); break;              // BGTZL
  case 0x18:                                                                                  // DADDI
  {
    const uint64_t a = RS64, b = uint64_t(int64_t(SIMM)), r = a + b;
    if (~(a ^ b) & (a ^ r) & 0x8000000000000000ull) { Exception(EXC_OV); break; }
    if (rt) m_r[rt] = r;
    break;
  }
  case 0x19: if (rt) m_r[rt] = RS64 + uint64_t(int64_t(SIMM)); break;                         // DADDIU
  case 0x1A:                                                                                  // LDL
  {
    uint64_t v;
    const int shift = 8 * (ea & 7);
    if (Load64(ea & ~7u, v) && rt)
    {
      const uint64_t mask = ~0ull << shift;
      m_r[rt] = (m_r[rt] & ~mask) | (v << shift);
    }
    break;
  }
  case 0x1B:                                                                                  // LDR
  {
    uint64_t v;
    const int shift = 8 * (~ea & 7);
    if (Load64(ea & ~7u, v) && rt)
    {
      const uint64_t mask = ~0ull >> shift;
      m_r[rt] = (m_r[rt] & ~mask) | (v >> shift);
    }
    break;
  }
  case 0x1C: Idt(op); break;
  case 0x20: { uint8_t v; if (Load8(ea, v) && rt) m_r[rt] = uint64_t(int64_t(int8_t(v))); break; }       // LB
  case 0x21: { uint16_t v; if (Load16(ea, v) && rt) m_r[rt] = uint64_t(int64_t(int16_t(v))); break; }    // LH
  case 0x22:                                                                                  // LWL
  {
    uint32_t v;
    const int shift = 8 * (ea & 3);
    if (Load32(ea & ~3u, v) && rt)
    {
      const uint32_t mask = 0xFFFFFFFFu << shift;
      m_r[rt] = SX32((RT32 & ~mask) | (v << shift));
    }
    break;
  }
  case 0x23: { uint32_t v; if (Load32(ea, v) && rt) m_r[rt] = SX32(v); break; }               // LW
  case 0x24: { uint8_t v; if (Load8(ea, v) && rt) m_r[rt] = v; break; }                       // LBU
  case 0x25: { uint16_t v; if (Load16(ea, v) && rt) m_r[rt] = v; break; }                     // LHU
  case 0x26:                                                                                  // LWR
  {
    uint32_t v;
    const int shift = 8 * (~ea & 3);
    if (Load32(ea & ~3u, v) && rt)
    {
      const uint32_t mask = 0xFFFFFFFFu >> shift;
      m_r[rt] = SX32((RT32 & ~mask) | (v >> shift));
    }
    break;
  }
  case 0x27: { uint32_t v; if (Load32(ea, v) && rt) m_r[rt] = v; break; }                     // LWU
  case 0x28: Store8(ea, uint8_t(RT32)); break;                                                // SB
  case 0x29: Store16(ea, uint16_t(RT32)); break;                                              // SH
  case 0x2A:                                                                                  // SWL
  {
    uint32_t v;
    const int shift = 8 * (ea & 3);
    if (shift == 0) { Store32(ea, RT32); break; }
    if (Load32(ea & ~3u, v))
    {
      const uint32_t mask = 0xFFFFFFFFu >> shift;
      Store32(ea & ~3u, (v & ~mask) | ((RT32 >> shift) & mask));
    }
    break;
  }
  case 0x2B: Store32(ea, RT32); break;                                                        // SW
  case 0x2C:                                                                                  // SDL
  {
    uint64_t v;
    const int shift = 8 * (ea & 7);
    if (shift == 0) { Store64(ea, RT64); break; }
    if (Load64(ea & ~7u, v))
    {
      const uint64_t mask = ~0ull >> shift;
      Store64(ea & ~7u, (v & ~mask) | ((RT64 >> shift) & mask));
    }
    break;
  }
  case 0x2D:                                                                                  // SDR
  {
    uint64_t v;
    const int shift = 8 * (~ea & 7);
    if (shift == 0) { Store64(ea & ~7u, RT64); break; }
    if (Load64(ea & ~7u, v))
    {
      const uint64_t mask = ~0ull << shift;
      Store64(ea & ~7u, (v & ~mask) | ((RT64 << shift) & mask));
    }
    break;
  }
  case 0x2E:                                                                                  // SWR
  {
    uint32_t v;
    const int shift = 8 * (~ea & 3);
    if (shift == 0) { Store32(ea & ~3u, RT32); break; }
    if (Load32(ea & ~3u, v))
    {
      const uint32_t mask = 0xFFFFFFFFu << shift;
      Store32(ea & ~3u, (v & ~mask) | ((RT32 << shift) & mask));
    }
    break;
  }
  case 0x2F: break;                                                                           // CACHE
  case 0x30: { uint32_t v; if (Load32(ea, v)) { if (rt) m_r[rt] = SX32(v); m_llBit = true; SpoilIdle(); } break; }   // LL
  case 0x31: { uint32_t v; if (FPUsable() && Load32(ea, v)) SetFW32(rt, v); break; }           // LWC1
  case 0x33: break;                                                                           // PREF
  case 0x34: { uint64_t v; if (Load64(ea, v)) { if (rt) m_r[rt] = v; m_llBit = true; SpoilIdle(); } break; }         // LLD
  case 0x35: { uint64_t v; if (FPUsable() && Load64(ea, v)) SetFL64(rt, v); break; }           // LDC1
  case 0x37: { uint64_t v; if (Load64(ea, v) && rt) m_r[rt] = v; break; }                     // LD
  case 0x38:                                                                                  // SC
    if (m_llBit) { if (Store32(ea, RT32) && rt) m_r[rt] = 1; }
    else if (rt) m_r[rt] = 0;
    break;
  case 0x39: if (FPUsable()) Store32(ea, FW32(rt)); break;                                    // SWC1
  case 0x3C:                                                                                  // SCD
    if (m_llBit) { if (Store64(ea, RT64) && rt) m_r[rt] = 1; }
    else if (rt) m_r[rt] = 0;
    break;
  case 0x3D: if (FPUsable()) Store64(ea, FL64(rt)); break;                                    // SDC1
  case 0x3F: Store64(ea, RT64); break;                                                        // SD
  case 0x32: case 0x36: case 0x3A: case 0x3E:                                                 // LWC2, LDC2, SWC2, SDC2
    Exception(EXC_CPU, 2);
    break;
  default:
    Exception(EXC_RI);
    break;
  }
}

/******************************************************************************
 Running
******************************************************************************/

int CR4650::Run(int cycles)
{
  // The others have run since the last time: what a pass read then may have changed
  m_idleWatch = false;
  if (m_idleFound)
    m_idleTries = 0;

  m_cycles = cycles;
  while (m_cycles > 0)
  {
    if (m_totalCycles >= m_compareCycle)
    {
      m_cp0[C0_CAUSE] |= 0x8000;
      m_compareCycle += 2 * 0x100000000ull;
      m_checkIRQ = true;
    }
    if (m_checkIRQ)
      CheckIRQs();
    m_curPC = m_pc;
    m_curDelay = m_inDelay;
    m_inDelay = false;
    if (m_curPC & 3)
    {
      m_pc = m_npc;
      m_npc += 4;
      AddressError(m_curPC, false);
    }
    else
    {
      const uint32_t op = Fetch(m_curPC);
      m_pc = m_npc;
      m_npc += 4;
      Execute(op);
    }
    m_r[0] = 0;
    --m_cycles;
    ++m_totalCycles;
  }
  return cycles - m_cycles;
}

void CR4650::Init(IR4650Bus *bus)
{
  m_bus = bus;
}

void CR4650::Reset()
{
  std::memset(m_r, 0, sizeof(m_r));
  m_hi = m_lo = 0;
  std::memset(m_f, 0, sizeof(m_f));
  m_fcr31 = 0;
  std::memset(m_cp0, 0, sizeof(m_cp0));
  m_cp0[C0_STATUS] = SR_BEV | SR_ERL;
  m_cp0[C0_COMPARE] = 0xFFFFFFFF;
  m_cp0[C0_PRID] = 0x2200;
  m_cp0[C0_CONFIG] = 0x0002E270;      // 8 KB caches, 32-byte lines, big-endian (MAME's value)
  m_pc = 0xBFC00000;
  m_npc = m_pc + 4;
  m_inDelay = m_curDelay = false;
  m_llBit = false;
  m_irqLines = 0;
  m_checkIRQ = false;
  m_countBase = m_totalCycles;
  UpdateCompare();
}

/******************************************************************************
 Save states
******************************************************************************/

void CR4650::SaveState(CBlockFile *file, const char *name)
{
  file->NewBlock(name, __FILE__);
  file->Write(m_r, sizeof(m_r));
  file->Write(&m_hi, sizeof(m_hi));
  file->Write(&m_lo, sizeof(m_lo));
  file->Write(m_f, sizeof(m_f));
  file->Write(&m_fcr31, sizeof(m_fcr31));
  file->Write(m_cp0, sizeof(m_cp0));
  file->Write(&m_pc, sizeof(m_pc));
  file->Write(&m_npc, sizeof(m_npc));
  file->Write(&m_inDelay, sizeof(m_inDelay));
  file->Write(&m_llBit, sizeof(m_llBit));
  file->Write(&m_irqLines, sizeof(m_irqLines));
  file->Write(&m_totalCycles, sizeof(m_totalCycles));
  file->Write(&m_countBase, sizeof(m_countBase));
  file->Write(&m_compareCycle, sizeof(m_compareCycle));
}

void CR4650::LoadState(CBlockFile *file, const char *name)
{
  if (file->FindBlock(name) != Result::OKAY)
  {
    ErrorLog("Unable to load %s state. Save state file is corrupt.", name);
    return;
  }
  file->Read(m_r, sizeof(m_r));
  file->Read(&m_hi, sizeof(m_hi));
  file->Read(&m_lo, sizeof(m_lo));
  file->Read(m_f, sizeof(m_f));
  file->Read(&m_fcr31, sizeof(m_fcr31));
  file->Read(m_cp0, sizeof(m_cp0));
  file->Read(&m_pc, sizeof(m_pc));
  file->Read(&m_npc, sizeof(m_npc));
  file->Read(&m_inDelay, sizeof(m_inDelay));
  file->Read(&m_llBit, sizeof(m_llBit));
  file->Read(&m_irqLines, sizeof(m_irqLines));
  file->Read(&m_totalCycles, sizeof(m_totalCycles));
  file->Read(&m_countBase, sizeof(m_countBase));
  file->Read(&m_compareCycle, sizeof(m_compareCycle));
  m_checkIRQ = true;
}
