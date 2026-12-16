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
 * M740.cpp
 *
 * Mitsubishi M37450 (M740 family). Based on MAME's cpu/m6502/m740.cpp,
 * om740.lst, om6502.lst (Olivier Galibert) and m3745x.cpp (R. Belmont,
 * Olivier Galibert), BSD-3-Clause. See M740.h.
 *
 * Each instruction below makes the same accesses in the same order as its
 * micro-ops in MAME (om740.lst, or om6502.lst for the ones m740 takes from the
 * 6502 as they are), so the cycle counts and the dummy reads match. The
 * comments name MAME's micro-op routines.
 */

#include "M740.h"
#include <cstring>

namespace
{
  // MAME's addressing modes, numbered as the bbb field of the 6502's ALU group
  enum Mode { M_IDX = 0, M_ZPG = 1, M_IMM = 2, M_ABA = 3, M_IDY = 4, M_ZPX = 5, M_ABY = 6, M_ABX = 7, M_ZPY = 8 };

  // the request bits of the interrupt registers (m3745x.cpp)
  constexpr uint8_t IRQ2_ADC = 0x20;
  constexpr uint8_t ADCTRL_COMPLETE = 0x08;

  constexpr int MAX_INT_LINE = 14;    // m740's M740_MAX_INT_LINE

  inline uint16_t SetL(uint16_t base, unsigned val) { return uint16_t((base & 0xff00) | (val & 0xff)); }
  inline uint16_t SetH(uint16_t base, unsigned val) { return uint16_t((base & 0x00ff) | ((val & 0xff) << 8)); }
  inline bool PageChanging(uint16_t base, int delta) { return ((base + delta) ^ base) & 0xff00; }
}

/******************************************************************************
 Setup
******************************************************************************/

void CM740::Init(IM740Bus *bus)
{
  m_bus = bus;
  // m6502_device::device_start
  m_pc = 0;
  m_a = 0;
  m_x = 0x80;
  m_y = 0;
  m_p = 0x36;
  m_sp = 0x100;
  memset(m_ram, 0, sizeof(m_ram));
  Reset();
}

void CM740::Reset()
{
  // m6502/m740/m3745x device_reset: A, X, Y, P and the RAM are kept
  m_ir = 0;
  m_tMode = false;
  m_irqTaken = false;
  m_irqSampled = false;
  m_irqState = false;
  m_irqMultiplex = 0;
  m_irqVector = 0xfffc;
  m_sp = 0x01ff;
  m_resetPending = true;
  m_state = State::Running;
  m_jamPC = 0;
  memset(m_ports, 0, sizeof(m_ports));
  memset(m_ddrs, 0, sizeof(m_ddrs));
  m_intreq1 = m_intreq2 = m_intctrl1 = m_intctrl2 = 0;
  m_adctrl = 0;
  m_lastAllInts = 0;
  m_adcBusy = false;
  m_adcEnd = 0;
}

uint16_t CM740::GetPC() const
{
  if (m_resetPending || m_state != State::Running || m_irqTaken)
    return m_pc;
  return uint16_t(m_pc - 1);  // the prefetch has stepped over the opcode
}

/******************************************************************************
 Interrupts and the M37450's internal registers
******************************************************************************/

void CM740::SetIrqLine(int line, bool asserted)
{
  // m740_device::set_irq_line
  if (asserted)
    m_irqMultiplex |= 1u << line;
  else
    m_irqMultiplex &= ~(1u << line);
  m_irqState = m_irqMultiplex != 0;
  if (m_irqState)
  {
    for (int i = 0; i < MAX_INT_LINE; i++)
    {
      if (m_irqMultiplex & (1u << i))
      {
        m_irqVector = uint16_t(0xfffc - 2 * i);
        break;
      }
    }
  }
}

void CM740::RecalcIrqs()
{
  // m3745x_device::recalc_irqs: request 1 is bits 8-15, request 2 bits 0-7
  static const int irqLines[16] =
  {
    -1, -1, -1, 11, 12, 13, -1, -1,
    -1, -1,  2,  3,  4, -1, -1, -1
  };
  const uint16_t allInts = uint16_t(((m_intreq1 & m_intctrl1) << 8) | (m_intreq2 & m_intctrl2));
  for (int i = 0; i < 16; i++)
  {
    const uint16_t bit = uint16_t(1 << i);
    if ((allInts ^ m_lastAllInts) & bit)
    {
      if (irqLines[i] != -1)
        SetIrqLine(irqLines[i], (allInts & bit) != 0);
    }
  }
  m_lastAllInts = allInts;
}

void CM740::SetInputLine(int line, bool asserted)
{
  // m3745x_device::execute_set_input: INT1-3 are request 1 bits 2-4
  if (line < INT1 || line > INT3)
    return;
  const uint8_t bit = uint8_t(0x04 << line);
  if (asserted)
    m_intreq1 |= bit;
  else
    m_intreq1 &= uint8_t(~bit);
  RecalcIrqs();
}

void CM740::AdcComplete()
{
  // m3745x_device::adc_complete
  m_adcBusy = false;
  m_adctrl |= ADCTRL_COMPLETE;
  m_intreq2 |= IRQ2_ADC;
  RecalcIrqs();
}

uint8_t CM740::ReadPort(int n)
{
  // m3745x_device::read_port: the pins where the port is an input, the latch where it is an output
  uint8_t incoming = m_bus->PortRead(n + 3);
  incoming &= uint8_t(m_ddrs[n] ^ 0xff);
  incoming |= uint8_t(m_ports[n] & m_ddrs[n]);
  return incoming;
}

uint8_t CM740::ReadSFR(uint8_t addr)
{
  switch (addr)
  {
  case 0xd6: return ReadPort(0);    // P3
  case 0xd7: return m_ddrs[0];
  case 0xd8: return ReadPort(1);    // P4
  case 0xd9: return 0xff;
  case 0xda: return ReadPort(2);    // P5
  case 0xdb: return m_ddrs[2];
  case 0xdc: return ReadPort(3);    // P6
  case 0xdd: return m_ddrs[3];
  case 0xe2:                        // A/D data
    m_intreq2 &= uint8_t(~IRQ2_ADC);
    RecalcIrqs();
    return m_bus->ADRead(m_adctrl & 7);
  case 0xe3: return m_adctrl;
  case 0xfc: return m_intreq1;
  case 0xfd: return m_intreq2;
  case 0xfe: return m_intctrl1;
  case 0xff: return m_intctrl2;
  default:   return 0;              // unmapped
  }
}

void CM740::WriteSFR(uint8_t addr, uint8_t data)
{
  switch (addr)
  {
  case 0xd6: m_bus->PortWrite(3, data & m_ddrs[0]); m_ports[0] = data; break;
  case 0xd7: m_bus->PortWrite(3, m_ports[0] & data); m_ddrs[0] = data; break;
  case 0xd8: m_bus->PortWrite(4, data & m_ddrs[1]); m_ports[1] = data; break;    // P4 has no direction register: always 0
  case 0xda: m_bus->PortWrite(5, data & m_ddrs[2]); m_ports[2] = data; break;
  case 0xdb: m_bus->PortWrite(5, m_ports[2] & data); m_ddrs[2] = data; break;
  case 0xdc: m_bus->PortWrite(6, data & m_ddrs[3]); m_ports[3] = data; break;
  case 0xdd: m_bus->PortWrite(6, m_ports[3] & data); m_ddrs[3] = data; break;
  case 0xe3:
    m_adctrl = data;
    // starting a conversion: MAME's timer ends it 50 cycles after this
    // access, so the access 50 cycles on is the first to see it
    if (!(m_adctrl & ADCTRL_COMPLETE))
    {
      m_adcBusy = true;
      m_adcEnd = m_totalCycles + m_cycles - 1 + 50;
    }
    break;
  case 0xfc: m_intreq1 = data; RecalcIrqs(); break;
  case 0xfd: m_intreq2 = data; RecalcIrqs(); break;
  case 0xfe: m_intctrl1 = data; RecalcIrqs(); break;
  case 0xff: m_intctrl2 = data; RecalcIrqs(); break;
  default: break;                   // the A/D data register and unmapped addresses
  }
}

uint8_t CM740::ReadMem(uint16_t addr)
{
  if (addr < 0x200)
  {
    if (addr >= 0xc0 && addr < 0x100)
      return ReadSFR(uint8_t(addr));
    return m_ram[addr];
  }
  return m_bus->Read(addr);
}

void CM740::WriteMem(uint16_t addr, uint8_t data)
{
  if (addr < 0x200)
  {
    if (addr >= 0xc0 && addr < 0x100)
      WriteSFR(uint8_t(addr), data);
    else
      m_ram[addr] = data;
    return;
  }
  m_bus->Write(addr, data);
}

/******************************************************************************
 Helpers
******************************************************************************/

void CM740::Prefetch()
{
  // prefetch_start/read_sync/prefetch_end: the next opcode, or an interrupt
  // sampled at the last access before it, if I is clear now
  if (m_adcBusy)
    Tick();
  else
    m_cycles++;
  m_ir = ReadMem(m_pc);
  if (m_irqSampled && !(m_p & F_I))
  {
    m_irqTaken = true;
    m_ir = 0x00;
  }
  else
    m_pc++;
}

uint16_t CM740::EA(int mode, bool zpxReadsZp)
{
  // the effective address with the _m (M740) access patterns
  switch (mode)
  {
  case M_IDX:
  {
    uint8_t z = Arg();
    Rd(m_pc & 0xff);
    m_pc++;
    z = uint8_t(z + m_x);
    const uint8_t lo = Rd(z);
    const uint8_t hi = Rd(uint8_t(z + 1));
    return uint16_t(lo | (hi << 8));
  }
  case M_ZPG:
    return ArgInc();
  case M_ABA:
  {
    const uint8_t lo = ArgInc();
    const uint8_t hi = ArgInc();
    return uint16_t(lo | (hi << 8));
  }
  case M_IDY:
  {
    const uint8_t z = ArgInc();
    const uint8_t lo = Rd(z);
    const uint8_t hi = Rd(uint8_t(z + 1));
    const uint16_t t = uint16_t(lo | (hi << 8));
    Rd(SetL(t, t + m_y));
    return uint16_t(t + m_y);
  }
  case M_ZPX:
  case M_ZPY:
  {
    const uint8_t t = Arg();
    if (zpxReadsZp)
      Rd(t);                        // the 6502's sbc_zpx
    else
      Rd(m_pc & 0xff);
    m_pc++;
    return uint8_t(t + (mode == M_ZPX ? m_x : m_y));
  }
  case M_ABX:
  case M_ABY:
  {
    const uint8_t lo = ArgInc();
    const uint8_t hi = ArgInc();
    const uint16_t t = uint16_t(lo | (hi << 8));
    const uint8_t i = mode == M_ABX ? m_x : m_y;
    Rd(SetL(t, t + i));
    return uint16_t(t + i);
  }
  default:
    return 0;
  }
}

uint8_t CM740::Operand(int mode, bool zpxReadsZp)
{
  if (mode == M_IMM)
    return ArgInc();
  return Rd(EA(mode, zpxReadsZp));
}

void CM740::Branch(bool taken)
{
  // the _m_rel branches: 4 cycles taken (page crossing or not), 2 not
  if (taken)
  {
    const int8_t off = int8_t(Arg());
    Rd(SetL(m_pc, m_pc + 1));
    m_pc++;
    Rd(SetL(m_pc, m_pc + off));
    m_pc = uint16_t(m_pc + off);
  }
  else
  {
    Arg();
    m_pc++;
  }
}

void CM740::PushPC(uint16_t pc)
{
  Wr(m_sp, uint8_t(pc >> 8));
  m_sp = SetL(m_sp, m_sp - 1);
  Wr(m_sp, uint8_t(pc));
  m_sp = SetL(m_sp, m_sp - 1);
}

void CM740::SetNZ(uint8_t v)
{
  m_p &= uint8_t(~(F_Z | F_N));
  if (v & 0x80)
    m_p |= F_N;
  if (!v)
    m_p |= F_Z;
}

// do_adc_d/do_adc_nd (A) and do_adc_dt/do_adc_ndt (T mode, memory at X) are
// the same code on a different operand
void CM740::Adc(uint8_t &acc, uint8_t val)
{
  const unsigned a = acc;
  if (m_p & F_D)
  {
    const unsigned c = (m_p & F_C) ? 1 : 0;
    m_p &= uint8_t(~(F_N | F_V | F_Z | F_C));
    uint8_t al = uint8_t((a & 15) + (val & 15) + c);
    if (al > 9)
      al = uint8_t(al + 6);
    uint8_t ah = uint8_t((a >> 4) + (val >> 4) + (al > 15));
    if (!uint8_t(a + val + c))
      m_p |= F_Z;
    else if (ah & 8)
      m_p |= F_N;
    if (~(a ^ val) & (a ^ unsigned(ah << 4)) & 0x80)
      m_p |= F_V;
    if (ah > 9)
      ah = uint8_t(ah + 6);
    if (ah > 15)
      m_p |= F_C;
    acc = uint8_t((ah << 4) | (al & 15));
  }
  else
  {
    const unsigned sum = a + val + ((m_p & F_C) ? 1 : 0);
    m_p &= uint8_t(~(F_N | F_V | F_Z | F_C));
    if (!uint8_t(sum))
      m_p |= F_Z;
    else if (int8_t(uint8_t(sum)) < 0)
      m_p |= F_N;
    if (~(a ^ val) & (a ^ sum) & 0x80)
      m_p |= F_V;
    if (sum & 0xff00)
      m_p |= F_C;
    acc = uint8_t(sum);
  }
}

// do_sbc_d/do_sbc_nd and do_sbc_dt/do_sbc_ndt (do_sbc_dt applies the low digit's
// -6 before the high digit takes its borrow, which gives the same borrow)
void CM740::Sbc(uint8_t &acc, uint8_t val)
{
  const unsigned a = acc;
  if (m_p & F_D)
  {
    const unsigned c = (m_p & F_C) ? 0 : 1;
    m_p &= uint8_t(~(F_N | F_V | F_Z | F_C));
    const uint16_t diff = uint16_t(a - val - c);
    uint8_t al = uint8_t((a & 15) - (val & 15) - c);
    uint8_t ah = uint8_t((a >> 4) - (val >> 4) - (int8_t(al) < 0));
    if (!uint8_t(diff))
      m_p |= F_Z;
    else if (diff & 0x80)
      m_p |= F_N;
    if ((a ^ val) & (a ^ diff) & 0x80)
      m_p |= F_V;
    if (!(diff & 0xff00))
      m_p |= F_C;
    if (int8_t(al) < 0)
      al = uint8_t(al - 6);
    if (int8_t(ah) < 0)
      ah = uint8_t(ah - 6);
    acc = uint8_t((ah << 4) | (al & 15));
  }
  else
  {
    const uint16_t diff = uint16_t(a - val - ((m_p & F_C) ? 0 : 1));
    m_p &= uint8_t(~(F_N | F_V | F_Z | F_C));
    if (!uint8_t(diff))
      m_p |= F_Z;
    else if (int8_t(uint8_t(diff)) < 0)
      m_p |= F_N;
    if ((a ^ val) & (a ^ diff) & 0x80)
      m_p |= F_V;
    if (!(diff & 0xff00))
      m_p |= F_C;
    acc = uint8_t(diff);
  }
}

void CM740::Cmp(uint8_t a, uint8_t b)
{
  m_p &= uint8_t(~(F_N | F_Z | F_C));
  const uint16_t r = uint16_t(a - b);
  if (!r)
    m_p |= F_Z;
  else if (int8_t(uint8_t(r)) < 0)
    m_p |= F_N;
  if (!(r & 0xff00))
    m_p |= F_C;
}

uint8_t CM740::Asl(uint8_t v)
{
  m_p &= uint8_t(~(F_N | F_Z | F_C));
  const uint8_t r = uint8_t(v << 1);
  if (!r)
    m_p |= F_Z;
  else if (r & 0x80)
    m_p |= F_N;
  if (v & 0x80)
    m_p |= F_C;
  return r;
}

uint8_t CM740::Lsr(uint8_t v)
{
  m_p &= uint8_t(~(F_N | F_Z | F_C));
  if (v & 1)
    m_p |= F_C;
  v >>= 1;
  if (!v)
    m_p |= F_Z;
  return v;
}

uint8_t CM740::Rol(uint8_t v)
{
  const bool c = (m_p & F_C) != 0;
  m_p &= uint8_t(~(F_N | F_Z | F_C));
  if (v & 0x80)
    m_p |= F_C;
  v = uint8_t(v << 1);
  if (c)
    v |= 0x01;
  if (!v)
    m_p |= F_Z;
  else if (v & 0x80)
    m_p |= F_N;
  return v;
}

uint8_t CM740::Ror(uint8_t v)
{
  const bool c = (m_p & F_C) != 0;
  m_p &= uint8_t(~(F_N | F_Z | F_C));
  if (v & 1)
    m_p |= F_C;
  v >>= 1;
  if (c)
    v |= 0x80;
  if (!v)
    m_p |= F_Z;
  else if (v & 0x80)
    m_p |= F_N;
  return v;
}

/******************************************************************************
 Execution
******************************************************************************/

void CM740::ResetSequence()
{
  // reset_m
  m_resetPending = false;
  m_p |= F_I;
  for (int i = 0; i < 3; i++)
  {
    Rd(m_sp);
    m_sp = SetL(m_sp, m_sp - 1);
  }
  const uint8_t lo = Rd(0xfffe);
  const uint8_t hi = Rd(0xffff);
  m_pc = uint16_t(lo | (hi << 8));
  Prefetch();
}

void CM740::Interrupt(bool hardware)
{
  // brk_m_imp: BRK, or an interrupt taken at the prefetch
  Arg();
  if (!hardware)
    m_pc++;
  PushPC(m_pc);
  Wr(m_sp, hardware ? uint8_t(m_p & ~F_B) : m_p);
  m_sp = SetL(m_sp, m_sp - 1);
  const uint16_t v = m_irqVector;
  const uint8_t lo = Rd(v);
  const uint8_t hi = Rd(uint16_t(v + 1));
  m_pc = uint16_t(lo | (hi << 8));
  m_irqTaken = false;
  m_p |= F_I;
  Prefetch();
}

void CM740::Step()
{
  const uint8_t op = m_ir;

  // ALU group (columns 1, 5, 9, D): ORA AND EOR ADC STA LDA CMP SBC; with T set
  // all but STA work on the zero page byte at X instead of A
  if ((op & 3) == 1)
  {
    const int aaa = op >> 5;
    const int mode = (op >> 2) & 7;
    if (aaa == 4)
    {
      if (mode == M_IMM)            // 89: nop_imm
      {
        ArgInc();
      }
      else                          // sta_m_*: a dummy read of the target, then the write
      {
        const uint16_t ea = EA(mode);
        Rd(ea);
        Wr(ea, m_a);
      }
    }
    else
    {
      const uint8_t v = Operand(mode, op == 0xf5 && !m_tMode);
      if (!m_tMode)
      {
        switch (aaa)
        {
        case 0: m_a |= v; SetNZ(m_a); break;
        case 1: m_a &= v; SetNZ(m_a); break;
        case 2: m_a ^= v; SetNZ(m_a); break;
        case 3: Adc(m_a, v); break;
        case 5: m_a = v; SetNZ(m_a); break;
        case 6: Cmp(m_a, v); break;
        case 7: Sbc(m_a, v); break;
        }
      }
      else if (aaa == 6)            // cmpt_*: read (X), no write
      {
        const uint8_t t = Rd(m_x);
        Cmp(t, v);
      }
      else if (aaa == 5)            // ldt_*
      {
        Rd(m_x);
        SetNZ(v);
        Wr(m_x, v);
      }
      else                          // ort/andt/eort/adct/sbct_*
      {
        uint8_t t = Rd(m_x);
        Rd(m_x);
        switch (aaa)
        {
        case 0: t |= v; SetNZ(t); break;
        case 1: t &= v; SetNZ(t); break;
        case 2: t ^= v; SetNZ(t); break;
        case 3: Adc(t, v); break;
        case 7: Sbc(t, v); break;
        }
        Wr(m_x, t);
      }
    }
    Prefetch();
    return;
  }

  // bit group (columns 3, 7, B, F): BBS/BBC and SEB/CLB on A or zero page
  if ((op & 3) == 3)
  {
    const uint8_t mask = uint8_t(1 << (op >> 5));
    const bool set = !(op & 0x10);  // even rows: BBS, SEB
    switch (op & 0x0c)
    {
    case 0x00:                      // bbs_bar/bbc_bar
      Arg();
      Arg();
      Branch(((m_a & mask) != 0) == set);
      break;
    case 0x04:                      // bbs_bzr/bbc_bzr
    {
      const uint8_t z = ArgInc();
      const uint8_t v = Rd(z);
      Arg();
      Branch(((v & mask) != 0) == set);
      break;
    }
    case 0x08:                      // seb_bac/clb_bac
      Arg();
      m_a = set ? uint8_t(m_a | mask) : uint8_t(m_a & ~mask);
      break;
    case 0x0c:                      // seb_biz/clb_biz
    {
      const uint8_t z = ArgInc();
      uint8_t v = Rd(z);
      Rd(z);
      v = set ? uint8_t(v | mask) : uint8_t(v & ~mask);
      Wr(z, v);
      break;
    }
    }
    Prefetch();
    return;
  }

  switch (op)
  {
  // column 0
  case 0x00: Interrupt(m_irqTaken); return;   // brk_m_imp (Interrupt() prefetches)
  case 0x10: Branch(!(m_p & F_N)); break;
  case 0x30: Branch((m_p & F_N) != 0); break;
  case 0x50: Branch(!(m_p & F_V)); break;
  case 0x70: Branch((m_p & F_V) != 0); break;
  case 0x80: Branch(true); break;             // bra_rel
  case 0x90: Branch(!(m_p & F_C)); break;
  case 0xb0: Branch((m_p & F_C) != 0); break;
  case 0xd0: Branch(!(m_p & F_Z)); break;
  case 0xf0: Branch((m_p & F_Z) != 0); break;
  case 0x20:                                  // jsr_m_adr
  {
    const uint8_t lo = ArgInc();
    Rd(m_sp);
    PushPC(m_pc);
    const uint8_t hi = ArgInc();
    m_pc = uint16_t(lo | (hi << 8));
    break;
  }
  case 0x40:                                  // rti_m_imp
  {
    Arg();
    Rd(m_sp);
    m_sp = SetL(m_sp, m_sp + 1);
    m_p = uint8_t(Rd(m_sp) | F_B);
    m_tMode = (m_p & F_T) != 0;
    m_sp = SetL(m_sp, m_sp + 1);
    const uint8_t lo = Rd(m_sp);
    m_sp = SetL(m_sp, m_sp + 1);
    const uint8_t hi = Rd(m_sp);
    m_pc = uint16_t(lo | (hi << 8));
    break;
  }
  case 0x60:                                  // rts_m_imp
  {
    Arg();
    Rd(m_sp);
    m_sp = SetL(m_sp, m_sp + 1);
    const uint8_t lo = Rd(m_sp);
    m_sp = SetL(m_sp, m_sp + 1);
    const uint8_t hi = Rd(m_sp);
    m_pc = uint16_t(lo | (hi << 8));
    Rd(m_pc);
    m_pc++;
    break;
  }
  case 0xa0: m_y = ArgInc(); SetNZ(m_y); break;
  case 0xc0: Cmp(m_y, ArgInc()); break;
  case 0xe0: Cmp(m_x, ArgInc()); break;

  // column 2
  case 0x02:                                  // jsr_zpi: pushes the address of the operand
  {
    const uint8_t z = Arg();
    Rd(m_sp);
    PushPC(m_pc);
    const uint8_t lo = Rd(z);
    const uint8_t hi = Rd(uint8_t(z + 1));
    m_pc = uint16_t(lo | (hi << 8));
    break;
  }
  case 0x12:                                  // clt_imp
    Arg();
    m_p &= uint8_t(~F_T);
    m_tMode = false;
    break;
  case 0x22:                                  // jsr_spg: JSR to the special page, FFnn
  {
    const uint8_t t = Arg();
    Rd(m_sp);
    PushPC(m_pc);
    m_pc = uint16_t(0xff00 | t);
    break;
  }
  case 0x32:                                  // set_imp
    Arg();
    m_p |= F_T;
    m_tMode = true;
    break;
  case 0x42:                                  // stp_imp
  case 0xc2:                                  // wit_imp
    Arg();
    if (!m_irqState)
    {
      m_state = State::Waiting;               // Run() prefetches when a line is asserted
      return;
    }
    break;
  case 0x52: case 0x62: case 0x72: case 0x92: case 0xd2: case 0xf2:   // kil_non
    m_jamPC = uint16_t(m_pc - 1);
    Arg();
    Rd(0xffff);
    Rd(0xfffe);
    Rd(0xfffe);
    m_state = State::Jammed;
    return;
  case 0x82:                                  // rrf_zpg
  {
    const uint8_t z = ArgInc();
    uint8_t v = Rd(z);
    Rd(z);
    Rd(z);
    Rd(z);
    Rd(z);
    v = uint8_t((v << 4) | (v >> 4));
    Wr(z, v);
    break;
  }
  case 0xa2: m_x = ArgInc(); SetNZ(m_x); break;
  case 0xb2:                                  // jmp_zpi
  {
    const uint8_t z = Arg();
    const uint8_t lo = Rd(z);
    const uint8_t hi = Rd(uint8_t(z + 1));
    m_pc = uint16_t(lo | (hi << 8));
    break;
  }
  case 0xe2: ArgInc(); break;                 // nop_imm

  // column 4
  case 0x04: Rd(ArgInc()); break;             // nop_zpg
  case 0x14: case 0x34: case 0x54: case 0x74: case 0xd4: case 0xf4:   // nop_zpx
  {
    const uint8_t t = ArgInc();
    Rd(t);
    Rd(uint8_t(t + m_x));
    break;
  }
  case 0x24:                                  // bit_zpg
  case 0x2c:                                  // bit_aba
  {
    const uint8_t v = Rd(EA(op == 0x24 ? M_ZPG : M_ABA));
    m_p &= uint8_t(~(F_N | F_Z | F_V));
    if (!(m_a & v))
      m_p |= F_Z;
    m_p |= uint8_t(v & (F_N | F_V));
    break;
  }
  case 0x44:                                  // com_zpg
  {
    const uint8_t z = ArgInc();
    uint8_t v = Rd(z);
    Rd(z);
    v ^= 0xff;
    SetNZ(v);
    Wr(z, v);
    break;
  }
  case 0x64: SetNZ(Rd(ArgInc())); break;      // tst_zpg
  case 0x84: case 0x8c: case 0x94:            // sty_m_*
  {
    const uint16_t ea = EA(op == 0x84 ? M_ZPG : op == 0x8c ? M_ABA : M_ZPX);
    Rd(ea);
    Wr(ea, m_y);
    break;
  }
  case 0x86: case 0x8e: case 0x96:            // stx_m_*
  {
    const uint16_t ea = EA(op == 0x86 ? M_ZPG : op == 0x8e ? M_ABA : M_ZPY);
    Rd(ea);
    Wr(ea, m_x);
    break;
  }
  case 0xa4: m_y = Rd(EA(M_ZPG)); SetNZ(m_y); break;
  case 0xac: m_y = Rd(EA(M_ABA)); SetNZ(m_y); break;
  case 0xb4: m_y = Rd(EA(M_ZPX)); SetNZ(m_y); break;
  case 0xbc: m_y = Rd(EA(M_ABX)); SetNZ(m_y); break;
  case 0xa6: m_x = Rd(EA(M_ZPG)); SetNZ(m_x); break;
  case 0xae: m_x = Rd(EA(M_ABA)); SetNZ(m_x); break;
  case 0xb6: m_x = Rd(EA(M_ZPY)); SetNZ(m_x); break;
  case 0xbe: m_x = Rd(EA(M_ABY)); SetNZ(m_x); break;
  case 0xc4: Cmp(m_y, Rd(EA(M_ZPG))); break;
  case 0xcc: Cmp(m_y, Rd(EA(M_ABA))); break;
  case 0xe4: Cmp(m_x, Rd(EA(M_ZPG))); break;
  case 0xec: Cmp(m_x, Rd(EA(M_ABA))); break;

  // read-modify-write: a dummy read of the target between the read and the write
  case 0x06: case 0x0e: case 0x16: case 0x1e:   // asl
  case 0x26: case 0x2e: case 0x36: case 0x3e:   // rol
  case 0x46: case 0x4e: case 0x56: case 0x5e:   // lsr
  case 0x66: case 0x6e: case 0x76: case 0x7e:   // ror
  case 0xc6: case 0xce: case 0xd6: case 0xde:   // dec
  case 0xe6: case 0xee: case 0xf6: case 0xfe:   // inc
  {
    const uint16_t ea = EA((op >> 2) & 7);
    uint8_t v = Rd(ea);
    Rd(ea);
    switch (op >> 5)
    {
    case 0: v = Asl(v); break;
    case 1: v = Rol(v); break;
    case 2: v = Lsr(v); break;
    case 3: v = Ror(v); break;
    case 6: v--; SetNZ(v); break;
    case 7: v++; SetNZ(v); break;
    }
    Wr(ea, v);
    break;
  }

  // column 8
  case 0x08: Arg(); Wr(m_sp, m_p); m_sp = SetL(m_sp, m_sp - 1); break;    // php_imp
  case 0x48: Arg(); Wr(m_sp, m_a); m_sp = SetL(m_sp, m_sp - 1); break;    // pha_imp
  case 0x28:                                  // plp_m_imp: P changes after the prefetch
  {
    Arg();
    Rd(m_sp);
    m_sp = SetL(m_sp, m_sp + 1);
    const uint8_t t = uint8_t(Rd(m_sp) | F_B);
    m_tMode = (t & F_T) != 0;
    Prefetch();
    m_p = t;
    return;
  }
  case 0x68:                                  // pla_m_imp
    Arg();
    Rd(m_sp);
    m_sp = SetL(m_sp, m_sp + 1);
    m_a = Rd(m_sp);
    SetNZ(m_a);
    break;
  case 0x18: Arg(); m_p &= uint8_t(~F_C); break;
  case 0x38: Arg(); m_p |= F_C; break;
  case 0x58: Arg(); Prefetch(); m_p &= uint8_t(~F_I); return;   // cli_imp: I changes after the prefetch
  case 0x78: Arg(); Prefetch(); m_p |= F_I; return;             // sei_imp
  case 0xb8: Arg(); m_p &= uint8_t(~F_V); break;
  case 0xd8: Arg(); m_p &= uint8_t(~F_D); break;
  case 0xf8: Arg(); m_p |= F_D; break;
  case 0x88: Arg(); m_y--; SetNZ(m_y); break;
  case 0xc8: Arg(); m_y++; SetNZ(m_y); break;
  case 0xca: Arg(); m_x--; SetNZ(m_x); break;
  case 0xe8: Arg(); m_x++; SetNZ(m_x); break;
  case 0x98: Arg(); m_a = m_y; SetNZ(m_a); break;
  case 0xa8: Arg(); m_y = m_a; SetNZ(m_y); break;

  // column A
  case 0x0a: Arg(); m_a = Asl(m_a); break;
  case 0x2a: Arg(); m_a = Rol(m_a); break;
  case 0x4a: Arg(); m_a = Lsr(m_a); break;
  case 0x6a: Arg(); m_a = Ror(m_a); break;
  case 0x1a: Arg(); m_a--; SetNZ(m_a); break;  // dec_acc
  case 0x3a: Arg(); m_a++; SetNZ(m_a); break;  // inc_acc
  case 0x8a: Arg(); m_a = m_x; SetNZ(m_a); break;
  case 0x9a: Arg(); m_sp = SetL(m_sp, m_x); break;
  case 0xaa: Arg(); m_x = m_a; SetNZ(m_x); break;
  case 0xba: Arg(); m_x = uint8_t(m_sp); SetNZ(m_x); break;
  case 0x5a: case 0x7a: case 0xda: case 0xea: case 0xfa: Arg(); break;  // nop_imp

  // column C
  case 0x0c: Rd(EA(M_ABA)); break;            // nop_aba
  case 0x1c: case 0x5c: case 0x7c: case 0xdc: case 0xfc:   // nop_abx: 5 cycles on a page crossing, else 4
  {
    const uint16_t t = EA(M_ABA);
    if (PageChanging(t, m_x))
      Rd(SetL(t, t + m_x));
    Rd(uint16_t(t + m_x));
    break;
  }
  case 0x3c:                                  // ldm_imz
  {
    const uint8_t v = ArgInc();
    const uint8_t z = ArgInc();
    Wr(z, v);
    break;
  }
  case 0x4c:                                  // jmp_adr
    m_pc = EA(M_ABA);
    break;
  case 0x6c:                                  // jmp_ind (the 6502's page wrap)
  {
    const uint16_t t = EA(M_ABA);
    const uint8_t lo = Rd(t);
    const uint8_t hi = Rd(SetL(t, t + 1));
    m_pc = uint16_t(lo | (hi << 8));
    break;
  }
  case 0x9c:                                  // shy_abx
  case 0x9e:                                  // shx_aby
  {
    uint16_t t = EA(M_ABA);
    const uint8_t i = op == 0x9c ? m_x : m_y;
    Rd(SetL(t, t + i));
    const uint8_t v = uint8_t((op == 0x9c ? m_y : m_x) & ((t >> 8) + 1));
    if (PageChanging(t, i))
      t = SetH(uint16_t(t + i), v);
    else
      t = uint16_t(t + i);
    Wr(t, v);
    break;
  }
  }
  Prefetch();
}

int CM740::Run(int cycles)
{
  m_cycles = 0;
  while (m_cycles < cycles)
  {
    if (m_state == State::Running)
    {
      if (m_resetPending)
        ResetSequence();
      else
        Step();
    }
    else if (m_state == State::Waiting && m_irqState)
    {
      // wit_imp/stp_imp: woken by any asserted line, whatever I is; the
      // interrupt was sampled before (at WIT's own access)
      m_state = State::Running;
      Prefetch();
    }
    else
    {
      // waiting with nothing to wake it, or jammed: the cycles go by, and an A/D
      // conversion can still end (and wake a WIT)
      const int64_t now = m_totalCycles + m_cycles;
      if (m_adcBusy && m_adcEnd < now + (cycles - m_cycles))
      {
        if (m_adcEnd > now)
          m_cycles += int(m_adcEnd - now);
        AdcComplete();
        continue;
      }
      m_cycles = cycles;
      break;
    }
  }
  m_totalCycles += m_cycles;
  return m_cycles;
}

/******************************************************************************
 Save states
******************************************************************************/

void CM740::SaveState(CBlockFile *file, const char *name)
{
  file->NewBlock(name, __FILE__);
  file->Write(&m_pc, sizeof(m_pc));
  file->Write(&m_sp, sizeof(m_sp));
  file->Write(&m_a, sizeof(m_a));
  file->Write(&m_x, sizeof(m_x));
  file->Write(&m_y, sizeof(m_y));
  file->Write(&m_p, sizeof(m_p));
  file->Write(&m_ir, sizeof(m_ir));
  file->Write(m_tMode);
  file->Write(m_irqTaken);
  file->Write(m_irqSampled);
  file->Write(m_irqState);
  file->Write(m_resetPending);
  const uint8_t state = uint8_t(m_state);
  file->Write(&state, sizeof(state));
  file->Write(&m_jamPC, sizeof(m_jamPC));
  file->Write(&m_irqMultiplex, sizeof(m_irqMultiplex));
  file->Write(&m_irqVector, sizeof(m_irqVector));
  file->Write(m_ram, sizeof(m_ram));
  file->Write(m_ports, sizeof(m_ports));
  file->Write(m_ddrs, sizeof(m_ddrs));
  file->Write(&m_intreq1, sizeof(m_intreq1));
  file->Write(&m_intreq2, sizeof(m_intreq2));
  file->Write(&m_intctrl1, sizeof(m_intctrl1));
  file->Write(&m_intctrl2, sizeof(m_intctrl2));
  file->Write(&m_adctrl, sizeof(m_adctrl));
  file->Write(&m_lastAllInts, sizeof(m_lastAllInts));
  file->Write(&m_totalCycles, sizeof(m_totalCycles));
  file->Write(m_adcBusy);
  file->Write(&m_adcEnd, sizeof(m_adcEnd));
}

void CM740::LoadState(CBlockFile *file, const char *name)
{
  if (file->FindBlock(name) != Result::OKAY)
    return;
  file->Read(&m_pc, sizeof(m_pc));
  file->Read(&m_sp, sizeof(m_sp));
  file->Read(&m_a, sizeof(m_a));
  file->Read(&m_x, sizeof(m_x));
  file->Read(&m_y, sizeof(m_y));
  file->Read(&m_p, sizeof(m_p));
  file->Read(&m_ir, sizeof(m_ir));
  file->Read(m_tMode);
  file->Read(m_irqTaken);
  file->Read(m_irqSampled);
  file->Read(m_irqState);
  file->Read(m_resetPending);
  uint8_t state = 0;
  file->Read(&state, sizeof(state));
  m_state = state <= uint8_t(State::Jammed) ? State(state) : State::Running;
  file->Read(&m_jamPC, sizeof(m_jamPC));
  file->Read(&m_irqMultiplex, sizeof(m_irqMultiplex));
  file->Read(&m_irqVector, sizeof(m_irqVector));
  file->Read(m_ram, sizeof(m_ram));
  file->Read(m_ports, sizeof(m_ports));
  file->Read(m_ddrs, sizeof(m_ddrs));
  file->Read(&m_intreq1, sizeof(m_intreq1));
  file->Read(&m_intreq2, sizeof(m_intreq2));
  file->Read(&m_intctrl1, sizeof(m_intctrl1));
  file->Read(&m_intctrl2, sizeof(m_intctrl2));
  file->Read(&m_adctrl, sizeof(m_adctrl));
  file->Read(&m_lastAllInts, sizeof(m_lastAllInts));
  file->Read(&m_totalCycles, sizeof(m_totalCycles));
  file->Read(m_adcBusy);
  file->Read(&m_adcEnd, sizeof(m_adcEnd));
}
