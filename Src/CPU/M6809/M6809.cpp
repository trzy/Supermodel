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
 * M6809.cpp
 *
 * See M6809.h. Based on MAME's cpu/m6809 (m6809.cpp, m6809.lst, base6x09.lst;
 * copyright Nathan Woods, after John Butler's core, BSD 3-Clause License: see
 * Docs/README.txt). The cycle counts are MAME's bus cycles: Idle(n) stands
 * for MAME's dummy_read_opcode_arg(), dummy_vma(), eat() and the dummy stack
 * reads, which are counted but not put on the bus.
 */

#include "CPU/M6809/M6809.h"

namespace
{
  constexpr uint8_t CC_C = 0x01;        // carry
  constexpr uint8_t CC_V = 0x02;        // overflow
  constexpr uint8_t CC_Z = 0x04;        // zero
  constexpr uint8_t CC_N = 0x08;        // negative
  constexpr uint8_t CC_I = 0x10;        // IRQ masked
  constexpr uint8_t CC_H = 0x20;        // half carry
  constexpr uint8_t CC_F = 0x40;        // FIRQ masked
  constexpr uint8_t CC_E = 0x80;        // entire state pushed
  constexpr uint8_t CC_NZ = CC_N | CC_Z;
  constexpr uint8_t CC_NZV = CC_N | CC_Z | CC_V;
  constexpr uint8_t CC_NZVC = CC_N | CC_Z | CC_V | CC_C;
  constexpr uint8_t CC_HNZVC = CC_H | CC_N | CC_Z | CC_V | CC_C;

  constexpr uint16_t VECTOR_SWI3 = 0xFFF2;
  constexpr uint16_t VECTOR_SWI2 = 0xFFF4;
  constexpr uint16_t VECTOR_FIRQ = 0xFFF6;
  constexpr uint16_t VECTOR_IRQ = 0xFFF8;
  constexpr uint16_t VECTOR_SWI = 0xFFFA;
  constexpr uint16_t VECTOR_NMI = 0xFFFC;
  constexpr uint16_t VECTOR_RESET = 0xFFFE;
}

/******************************************************************************
 Interface
******************************************************************************/

void CM6809::Init(IM6809Bus *bus)
{
  m_bus = bus;
  m_a = m_b = m_dp = m_cc = 0;
  m_x = m_y = m_u = m_s = m_pc = 0;
  m_ea = 0;
  m_mode = MODE_IMM;
  m_irqLine = m_firqLine = m_nmiLine = false;
  m_nmiAsserted = false;
  Reset();
}

void CM6809::Reset()
{
  // MAME's device_reset(): the other registers keep their values
  m_nmiAsserted = false;
  m_ldsEncountered = false;
  m_freeRun = false;
  m_dp = 0;
  m_cc |= CC_I | CC_F;
  m_wait = WAIT_NONE;
  m_resetPending = true;
}

void CM6809::SetInputLine(Line line, bool asserted)
{
  switch (line)
  {
  case NMI:
    // edge triggered, and only once S has been loaded
    m_nmiAsserted = m_nmiAsserted || (asserted && !m_nmiLine && m_ldsEncountered);
    m_nmiLine = asserted;
    break;
  case FIRQ:
    m_firqLine = asserted;
    break;
  case IRQ:
    m_irqLine = asserted;
    break;
  }
}

int CM6809::Run(int cycles)
{
  m_cycles = 0;
  while (m_cycles < cycles)
  {
    if (m_resetPending)
    {
      m_resetPending = false;
      Vector(VECTOR_RESET);             // 4
      continue;
    }

    if (m_wait == WAIT_SYNC)
    {
      // any interrupt line ends SYNC, masked or not
      if (!m_nmiAsserted && !m_firqLine && !m_irqLine)
      {
        m_cycles = cycles;
        break;
      }
      m_wait = WAIT_NONE;
      Idle(1);
      continue;
    }

    if (m_wait == WAIT_CWAI)
    {
      const uint16_t vector = PendingInterrupt();
      if (vector == 0)
      {
        m_cycles = cycles;
        break;
      }
      m_wait = WAIT_NONE;
      if (vector == VECTOR_NMI)
        m_nmiAsserted = false;
      m_cc |= CC_I | (vector != VECTOR_IRQ ? CC_F : 0);
      Vector(vector);                   // 4: the state is already on the stack
      continue;
    }

    const uint16_t vector = PendingInterrupt();
    if (vector != 0)
      TakeInterrupt(vector);
    else if (m_freeRun)
      Fetch();                          // the address bus counts up, one clock at a time
    else
      Execute();
  }
  return m_cycles;
}

void CM6809::SaveState(CBlockFile *file, const char *name)
{
  file->NewBlock(name, __FILE__);
  file->Write(&m_a, sizeof(m_a));
  file->Write(&m_b, sizeof(m_b));
  file->Write(&m_dp, sizeof(m_dp));
  file->Write(&m_cc, sizeof(m_cc));
  file->Write(&m_x, sizeof(m_x));
  file->Write(&m_y, sizeof(m_y));
  file->Write(&m_u, sizeof(m_u));
  file->Write(&m_s, sizeof(m_s));
  file->Write(&m_pc, sizeof(m_pc));
  file->Write(&m_irqLine, sizeof(m_irqLine));
  file->Write(&m_firqLine, sizeof(m_firqLine));
  file->Write(&m_nmiLine, sizeof(m_nmiLine));
  file->Write(&m_nmiAsserted, sizeof(m_nmiAsserted));
  file->Write(&m_ldsEncountered, sizeof(m_ldsEncountered));
  file->Write(&m_freeRun, sizeof(m_freeRun));
  file->Write(&m_resetPending, sizeof(m_resetPending));
  file->Write(&m_wait, sizeof(m_wait));
}

void CM6809::LoadState(CBlockFile *file, const char *name)
{
  if (file->FindBlock(name) != Result::OKAY)
    return;
  file->Read(&m_a, sizeof(m_a));
  file->Read(&m_b, sizeof(m_b));
  file->Read(&m_dp, sizeof(m_dp));
  file->Read(&m_cc, sizeof(m_cc));
  file->Read(&m_x, sizeof(m_x));
  file->Read(&m_y, sizeof(m_y));
  file->Read(&m_u, sizeof(m_u));
  file->Read(&m_s, sizeof(m_s));
  file->Read(&m_pc, sizeof(m_pc));
  file->Read(&m_irqLine, sizeof(m_irqLine));
  file->Read(&m_firqLine, sizeof(m_firqLine));
  file->Read(&m_nmiLine, sizeof(m_nmiLine));
  file->Read(&m_nmiAsserted, sizeof(m_nmiAsserted));
  file->Read(&m_ldsEncountered, sizeof(m_ldsEncountered));
  file->Read(&m_freeRun, sizeof(m_freeRun));
  file->Read(&m_resetPending, sizeof(m_resetPending));
  file->Read(&m_wait, sizeof(m_wait));
}

/******************************************************************************
 Helpers
******************************************************************************/

uint16_t CM6809::Fetch16()
{
  const uint8_t hi = Fetch();
  const uint8_t lo = Fetch();
  return uint16_t((hi << 8) | lo);
}

uint16_t CM6809::Get16(Reg16 r) const
{
  switch (r)
  {
  case REG_D: return D();
  case REG_X: return m_x;
  case REG_Y: return m_y;
  case REG_U: return m_u;
  default:    return m_s;
  }
}

void CM6809::Set16(Reg16 r, uint16_t v)
{
  switch (r)
  {
  case REG_D: SetD(v); break;
  case REG_X: m_x = v; break;
  case REG_Y: m_y = v; break;
  case REG_U: m_u = v; break;
  default:    m_s = v; break;
  }
}

// MAME's set_flags(): r is the result before truncation (bit 8 or 16 is the
// carry or borrow)
template <class T> T CM6809::SetFlags(uint8_t mask, T a, T b, uint32_t r)
{
  const uint32_t hi = 1u << (sizeof(T) * 8 - 1);
  uint8_t cc = uint8_t(m_cc & ~mask);
  if (mask & CC_H)
    cc |= ((a ^ b ^ r) & 0x10) ? CC_H : 0;
  if (mask & CC_N)
    cc |= (r & hi) ? CC_N : 0;
  if (mask & CC_Z)
    cc |= (T(r) == 0) ? CC_Z : 0;
  if (mask & CC_V)
    cc |= ((a ^ b ^ r ^ (r >> 1)) & hi) ? CC_V : 0;
  if (mask & CC_C)
    cc |= (r & (hi << 1)) ? CC_C : 0;
  m_cc = cc;
  return T(r);
}

bool CM6809::Cond(unsigned n) const
{
  const bool nv = ((m_cc & CC_N) != 0) == ((m_cc & CC_V) != 0);
  bool c;
  switch (n >> 1)
  {
  case 0:  c = true; break;                         // BRA/BRN
  case 1:  c = !(m_cc & (CC_Z | CC_C)); break;      // BHI/BLS
  case 2:  c = !(m_cc & CC_C); break;               // BCC/BCS
  case 3:  c = !(m_cc & CC_Z); break;               // BNE/BEQ
  case 4:  c = !(m_cc & CC_V); break;               // BVC/BVS
  case 5:  c = !(m_cc & CC_N); break;               // BPL/BMI
  case 6:  c = nv; break;                           // BGE/BLT
  default: c = nv && !(m_cc & CC_Z); break;         // BGT/BLE
  }
  return (n & 1) ? !c : c;
}

uint16_t CM6809::PendingInterrupt() const
{
  if (m_nmiAsserted)
    return VECTOR_NMI;
  if (!(m_cc & CC_F) && m_firqLine)
    return VECTOR_FIRQ;
  if (!(m_cc & CC_I) && m_irqLine)
    return VECTOR_IRQ;
  return 0;
}

/******************************************************************************
 Addressing
******************************************************************************/

void CM6809::Direct()
{
  m_ea = uint16_t((m_dp << 8) | Fetch());
  Idle(1);
  m_mode = MODE_EA;
}

void CM6809::Extended()
{
  m_ea = Fetch16();
  Idle(1);
  m_mode = MODE_EA;
}

void CM6809::Indexed()
{
  const uint8_t pb = Fetch();
  uint16_t *regs[4] = { &m_x, &m_y, &m_u, &m_s };
  uint16_t &r = *regs[(pb >> 5) & 3];
  uint16_t ea;
  if (pb & 0x80)
  {
    switch (pb & 0x0F)
    {
    case 0x0: ea = r; r = uint16_t(r + 1); Idle(3); break;                    // ,R+
    case 0x1: ea = r; r = uint16_t(r + 2); Idle(4); break;                    // ,R++
    case 0x2: r = uint16_t(r - 1); ea = r; Idle(3); break;                    // ,-R
    case 0x3: r = uint16_t(r - 2); ea = r; Idle(4); break;                    // ,--R
    case 0x4: ea = r; Idle(1); break;                                         // ,R
    case 0x5: ea = uint16_t(r + int8_t(m_b)); Idle(2); break;                 // B,R
    case 0x6: ea = uint16_t(r + int8_t(m_a)); Idle(2); break;                 // A,R
    case 0x8: ea = uint16_t(r + int8_t(Fetch())); Idle(1); break;             // n8,R
    case 0x9: ea = uint16_t(r + Fetch16()); Idle(3); break;                   // n16,R
    case 0xB: ea = uint16_t(r + D()); Idle(5); break;                         // D,R
    case 0xC: { const int8_t off = int8_t(Fetch()); ea = uint16_t(m_pc + off); Idle(1); break; }  // n8,PC
    case 0xD: { const uint16_t off = Fetch16(); ea = uint16_t(m_pc + off); Idle(4); break; }      // n16,PC
    case 0xF: ea = Fetch16(); Idle(1); break;                                 // [n16] (and n16, as MAME)
    default:  ea = 0; break;                                                  // 7, A, E: MAME's 0000
    }
    if (pb & 0x10)
    {
      // indirect
      const uint8_t hi = Read(ea);
      const uint8_t lo = Read(uint16_t(ea + 1));
      ea = uint16_t((hi << 8) | lo);
      Idle(1);
    }
  }
  else
  {
    // 5-bit offset
    const int off = (pb & 0x10) ? int(pb & 0x0F) - 16 : int(pb & 0x0F);
    ea = uint16_t(r + off);
    Idle(2);
  }
  m_ea = ea;
  m_mode = MODE_EA;
}

void CM6809::SetMode(unsigned bits)
{
  switch (bits)
  {
  case 0:  m_mode = MODE_IMM; break;
  case 1:  Direct(); break;
  case 2:  Indexed(); break;
  default: Extended(); break;
  }
}

uint8_t CM6809::ReadOp8()
{
  switch (m_mode)
  {
  case MODE_EA:  return Read(m_ea);
  case MODE_IMM: return Fetch();
  case MODE_A:   return m_a;
  default:       return m_b;
  }
}

uint16_t CM6809::ReadOp16()
{
  if (m_mode == MODE_IMM)
    return Fetch16();
  const uint8_t hi = Read(m_ea);
  const uint8_t lo = Read(uint16_t(m_ea + 1));
  return uint16_t((hi << 8) | lo);
}

void CM6809::WriteOp8(uint8_t v)
{
  switch (m_mode)
  {
  case MODE_EA:  Write(m_ea, v); break;
  case MODE_A:   m_a = v; break;
  case MODE_B:   m_b = v; break;
  default:       break;
  }
}

/******************************************************************************
 Stack and interrupts
******************************************************************************/

void CM6809::Push(bool userStack, uint8_t mask)
{
  uint16_t &sp = userStack ? m_u : m_s;
  const uint16_t other = userStack ? m_s : m_u;
  auto push = [&](uint8_t v) { sp = uint16_t(sp - 1); Write(sp, v); };
  if (mask & 0x80) { push(uint8_t(m_pc)); push(uint8_t(m_pc >> 8)); }
  if (mask & 0x40) { push(uint8_t(other)); push(uint8_t(other >> 8)); }
  if (mask & 0x20) { push(uint8_t(m_y)); push(uint8_t(m_y >> 8)); }
  if (mask & 0x10) { push(uint8_t(m_x)); push(uint8_t(m_x >> 8)); }
  if (mask & 0x08) push(m_dp);
  if (mask & 0x04) push(m_b);
  if (mask & 0x02) push(m_a);
  if (mask & 0x01) push(m_cc);
}

void CM6809::Pull(bool userStack, uint8_t mask)
{
  uint16_t &sp = userStack ? m_u : m_s;
  uint16_t &other = userStack ? m_s : m_u;
  auto pull = [&]() { const uint8_t v = Read(sp); sp = uint16_t(sp + 1); return v; };
  auto pull16 = [&]() { const uint8_t hi = pull(); const uint8_t lo = pull(); return uint16_t((hi << 8) | lo); };
  if (mask & 0x01) m_cc = pull();
  if (mask & 0x02) m_a = pull();
  if (mask & 0x04) m_b = pull();
  if (mask & 0x08) m_dp = pull();
  if (mask & 0x10) m_x = pull16();
  if (mask & 0x20) m_y = pull16();
  if (mask & 0x40) other = pull16();
  if (mask & 0x80) m_pc = pull16();
  Idle(1);                              // a read at the stack pointer
}

void CM6809::Vector(uint16_t vector)
{
  Idle(1);
  const uint8_t hi = Read(vector);
  const uint8_t lo = Read(uint16_t(vector + 1));
  Idle(1);
  m_pc = uint16_t((hi << 8) | lo);
}

// IRQ 19 clocks, FIRQ 10, NMI 19
void CM6809::TakeInterrupt(uint16_t vector)
{
  Idle(3);
  if (vector == VECTOR_FIRQ)
  {
    m_cc &= uint8_t(~CC_E);
    Push(false, 0x81);
    m_cc |= CC_I | CC_F;
  }
  else
  {
    if (vector == VECTOR_NMI)
      m_nmiAsserted = false;
    m_cc |= CC_E;
    Push(false, 0xFF);
    m_cc |= (vector == VECTOR_NMI) ? (CC_I | CC_F) : CC_I;
  }
  Vector(vector);
}

// SWI, SWI2, SWI3 and the undocumented RESET (3E), SWI2 (10 3E), FIRQ (11 3E)
void CM6809::SoftInterrupt(uint16_t vector, bool setE, uint8_t setMask)
{
  if (setE)
    m_cc |= CC_E;
  Idle(2);
  Push(false, 0xFF);
  m_cc |= setMask;
  Vector(vector);
}

/******************************************************************************
 Operations
******************************************************************************/

// the read-modify-write group (00-0F, 40-7F), on m_mode
void CM6809::Rmw(unsigned n)
{
  if (n == 0x2)                         // undocumented: COM if C, else NEG
    n = (m_cc & CC_C) ? 0x3 : 0x0;
  uint8_t t;
  switch (n)
  {
  case 0x0: case 0x1:                   // NEG
    t = ReadOp8();
    t = SetFlags<uint8_t>(CC_NZVC, 0, t, uint32_t(0 - t));
    Idle(1);
    WriteOp8(t);
    break;
  case 0x3:                             // COM
    t = ReadOp8();
    m_cc = uint8_t((m_cc & ~CC_V) | CC_C);
    t = SetFlags<uint8_t>(CC_NZ, uint8_t(~t));
    Idle(1);
    WriteOp8(t);
    break;
  case 0x4: case 0x5:                   // LSR
    t = ReadOp8();
    m_cc = uint8_t((m_cc & ~CC_C) | (t & 1));
    t = SetFlags<uint8_t>(CC_NZ, uint8_t(t >> 1));
    Idle(1);
    WriteOp8(t);
    break;
  case 0x6:                             // ROR
  {
    t = ReadOp8();
    const uint8_t r = uint8_t((t >> 1) | ((m_cc & CC_C) ? 0x80 : 0));
    m_cc = uint8_t((m_cc & ~CC_C) | (t & 1));
    t = SetFlags<uint8_t>(CC_NZ, r);
    Idle(1);
    WriteOp8(t);
    break;
  }
  case 0x7:                             // ASR
    t = ReadOp8();
    m_cc = uint8_t((m_cc & ~CC_C) | (t & 1));
    t = SetFlags<uint8_t>(CC_NZ, uint8_t(int8_t(t) >> 1));
    Idle(1);
    WriteOp8(t);
    break;
  case 0x8:                             // ASL
    t = ReadOp8();
    t = SetFlags<uint8_t>(CC_NZVC, t, t, uint32_t(t) << 1);
    Idle(1);
    WriteOp8(t);
    break;
  case 0x9:                             // ROL
  {
    t = ReadOp8();
    const uint32_t r = (uint32_t(t) << 1) | (m_cc & CC_C);
    m_cc = uint8_t((m_cc & ~CC_C) | (t >> 7));
    t = SetFlags<uint8_t>(CC_NZV, t, t, r);
    Idle(1);
    WriteOp8(t);
    break;
  }
  case 0xA: case 0xB:                   // DEC, and undocumented B: DEC that sets C if the operand wasn't 0
    t = ReadOp8();
    if (n == 0xB)
      m_cc = uint8_t((m_cc & ~CC_C) | (t ? CC_C : 0));
    t = SetFlags<uint8_t>(CC_NZV, t, 1, uint32_t(t - 1));
    Idle(1);
    WriteOp8(t);
    break;
  case 0xC:                             // INC
    t = ReadOp8();
    t = SetFlags<uint8_t>(CC_NZV, t, 1, uint32_t(t + 1));
    Idle(1);
    WriteOp8(t);
    break;
  case 0xD:                             // TST
    t = ReadOp8();
    SetFlags<uint8_t>(CC_NZV, t);
    Idle(m_mode == MODE_EA ? 2 : 1);
    break;
  case 0xE:
    if (m_mode == MODE_EA)              // JMP
      m_pc = m_ea;
    else
    {
      // undocumented 4E, 5E: CLR that keeps C
      ReadOp8();
      m_cc = uint8_t((m_cc & ~CC_NZV) | CC_Z);
      Idle(1);
      WriteOp8(0);
    }
    break;
  default:                              // CLR (the memory forms read first)
    ReadOp8();
    m_cc = uint8_t((m_cc & ~CC_NZVC) | CC_Z);
    Idle(1);
    WriteOp8(0);
    break;
  }
}

// the 8-bit accumulator group (low nibbles 0-2, 4-B of 80-FF), on m_mode
void CM6809::Alu8(unsigned n, uint8_t &r)
{
  uint8_t t;
  switch (n)
  {
  case 0x0:                             // SUB
    t = ReadOp8();
    r = SetFlags<uint8_t>(CC_NZVC, r, t, uint32_t(r - t));
    break;
  case 0x1:                             // CMP
    t = ReadOp8();
    SetFlags<uint8_t>(CC_NZVC, r, t, uint32_t(r - t));
    break;
  case 0x2:                             // SBC
    t = ReadOp8();
    r = SetFlags<uint8_t>(CC_NZVC, r, t, uint32_t(r - t - (m_cc & CC_C)));
    break;
  case 0x4:                             // AND
    m_cc &= uint8_t(~CC_V);
    r = SetFlags<uint8_t>(CC_NZ, 0, r, uint32_t(r & ReadOp8()));
    break;
  case 0x5:                             // BIT
    m_cc &= uint8_t(~CC_V);
    SetFlags<uint8_t>(CC_NZ, 0, r, uint32_t(r & ReadOp8()));
    break;
  case 0x6:                             // LD
    r = ReadOp8();
    SetFlags<uint8_t>(CC_NZV, r);
    break;
  case 0x7:
    if (m_mode == MODE_IMM)
      XSt8(r);
    else                                // ST
      Write(m_ea, SetFlags<uint8_t>(CC_NZV, r));
    break;
  case 0x8:                             // EOR
    m_cc &= uint8_t(~CC_V);
    r = SetFlags<uint8_t>(CC_NZ, 0, r, uint32_t(r ^ ReadOp8()));
    break;
  case 0x9:                             // ADC
    t = ReadOp8();
    r = SetFlags<uint8_t>(CC_HNZVC, r, t, uint32_t(r + t + (m_cc & CC_C)));
    break;
  case 0xA:                             // OR
    m_cc &= uint8_t(~CC_V);
    r = SetFlags<uint8_t>(CC_NZ, 0, r, uint32_t(r | ReadOp8()));
    break;
  default:                              // ADD
    t = ReadOp8();
    r = SetFlags<uint8_t>(CC_HNZVC, r, t, uint32_t(r + t));
    break;
  }
}

// ADDD, and the undocumented ADD that only sets the flags (page 2/3 C3)
void CM6809::Add16(Reg16 r, bool store)
{
  const uint16_t t = ReadOp16();
  const uint16_t v = Get16(r);
  const uint16_t res = SetFlags<uint16_t>(CC_NZVC, v, t, uint32_t(v) + t);
  if (store)
    Set16(r, res);
  Idle(1);
}

// SUBD, and CMPD/X/Y/U/S without storing
void CM6809::Sub16(Reg16 r, bool store)
{
  const uint16_t t = ReadOp16();
  const uint16_t v = Get16(r);
  const uint16_t res = SetFlags<uint16_t>(CC_NZVC, v, t, uint32_t(v) - t);
  if (store)
    Set16(r, res);
  Idle(1);
}

void CM6809::Ld16(Reg16 r)
{
  const uint16_t v = ReadOp16();
  Set16(r, v);
  SetFlags<uint16_t>(CC_NZV, v);
  if (r == REG_S)
    m_ldsEncountered = true;
}

void CM6809::St16(Reg16 r)
{
  const uint16_t v = Get16(r);
  Write(m_ea, uint8_t(v >> 8));
  Write(uint16_t(m_ea + 1), uint8_t(v));
  SetFlags<uint16_t>(CC_NZV, v);
}

// undocumented store immediate (87, C7): reads the operand byte, stores nothing
void CM6809::XSt8(uint8_t r)
{
  ReadOp8();
  SetFlags<uint8_t>(CC_NZV, r);
}

// undocumented store immediate (8F, CF): MAME reads the first operand byte and
// writes the register's low byte over the second
void CM6809::XSt16(Reg16 r)
{
  const uint16_t v = Get16(r);
  Fetch();
  Write(m_pc, uint8_t(v));
  m_pc = uint16_t(m_pc + 1);
  SetFlags<uint16_t>(CC_NZV, v);
}

void CM6809::Branch(bool taken)
{
  const int8_t off = int8_t(Fetch());
  Idle(1);
  if (taken)
    m_pc = uint16_t(m_pc + off);
}

void CM6809::LBranch(bool taken)
{
  const uint16_t off = Fetch16();
  Idle(1);
  if (taken)
  {
    m_pc = uint16_t(m_pc + off);
    Idle(1);
  }
}

// the end of BSR, LBSR and JSR: push PC and go to m_ea
void CM6809::Subroutine()
{
  m_s = uint16_t(m_s - 1);
  Write(m_s, uint8_t(m_pc));
  m_s = uint16_t(m_s - 1);
  Write(m_s, uint8_t(m_pc >> 8));
  m_pc = m_ea;
}

uint16_t CM6809::ReadTfr816(unsigned r) const
{
  switch (r & 0x0F)
  {
  case 0:  return D();
  case 1:  return m_x;
  case 2:  return m_y;
  case 3:  return m_u;
  case 4:  return m_s;
  case 5:  return m_pc;
  case 8:  return uint16_t(0xFF00 | m_a);
  case 9:  return uint16_t(0xFF00 | m_b);
  case 10: return uint16_t((m_cc << 8) | m_cc);
  case 11: return uint16_t((m_dp << 8) | m_dp);
  default: return 0xFFFF;
  }
}

uint16_t CM6809::ReadExg168(unsigned r) const
{
  switch (r & 0x0F)
  {
  case 10: return uint16_t(0xFF00 | m_cc);
  case 11: return uint16_t(0xFF00 | m_dp);
  default: return ReadTfr816(r);
  }
}

void CM6809::WriteExgTfr(unsigned r, uint16_t v)
{
  switch (r & 0x0F)
  {
  case 0:  SetD(v); break;
  case 1:  m_x = v; break;
  case 2:  m_y = v; break;
  case 3:  m_u = v; break;
  case 4:  m_s = v; break;
  case 5:  m_pc = v; break;
  case 8:  m_a = uint8_t(v); break;
  case 9:  m_b = uint8_t(v); break;
  case 10: m_cc = uint8_t(v); break;
  case 11: m_dp = uint8_t(v); break;
  default: break;
  }
}

void CM6809::Daa()
{
  unsigned cf = 0;
  const unsigned msn = m_a & 0xF0u;
  const unsigned lsn = m_a & 0x0Fu;
  if (lsn > 0x09 || (m_cc & CC_H))
    cf |= 0x06;
  if (msn > 0x80 && lsn > 0x09)
    cf |= 0x60;
  if (msn > 0x90 || (m_cc & CC_C))
    cf |= 0x60;
  const unsigned t = m_a + cf;
  m_cc &= uint8_t(~CC_V);
  if (t & 0x100)                        // keeps a carry from before
    m_cc |= CC_C;
  m_a = SetFlags<uint8_t>(CC_NZ, uint8_t(t));
}

/******************************************************************************
 Decoding
******************************************************************************/

void CM6809::Execute()
{
  uint8_t op = Fetch();
  if (op == 0x10 || op == 0x11)
  {
    // further 10s and 11s keep the first prefix's page
    const uint8_t page = op;
    do
      op = Fetch();
    while (op == 0x10 || op == 0x11);
    if (page == 0x10 ? ExecPage2(op) : ExecPage3(op))
      return;
    // undefined page 2/3 opcodes run as page 1, the prefix ignored
  }
  ExecPage1(op);
}

void CM6809::ExecPage1(uint8_t op)
{
  if (op < 0x10 || (op >= 0x40 && op < 0x80))
  {
    switch (op >> 4)
    {
    case 0x0: Direct(); break;
    case 0x4: m_mode = MODE_A; break;
    case 0x5: m_mode = MODE_B; break;
    case 0x6: Indexed(); break;
    default:  Extended(); break;
    }
    Rmw(op & 0x0Fu);
    return;
  }

  if (op >= 0x80)
  {
    if (op == 0x8D)                     // BSR
    {
      const int8_t off = int8_t(Fetch());
      m_ea = uint16_t(m_pc + off);
      Idle(3);
      Subroutine();
      return;
    }
    if (op == 0xCD)                     // undocumented
    {
      m_freeRun = true;
      return;
    }
    const bool bSide = (op & 0x40) != 0;
    SetMode((op >> 4) & 3u);
    const unsigned n = op & 0x0Fu;
    switch (n)
    {
    case 0x3:                           // SUBD, ADDD
      if (bSide)
        Add16(REG_D, true);
      else
        Sub16(REG_D, true);
      break;
    case 0xC:                           // CMPX, LDD
      if (bSide)
        Ld16(REG_D);
      else
        Sub16(REG_X, false);
      break;
    case 0xD:                           // JSR, STD
      if (bSide)
        St16(REG_D);
      else
      {
        Idle(2);
        Subroutine();
      }
      break;
    case 0xE:                           // LDX, LDU
      Ld16(bSide ? REG_U : REG_X);
      break;
    case 0xF:                           // STX, STU
      if (m_mode == MODE_IMM)
        XSt16(bSide ? REG_U : REG_X);
      else
        St16(bSide ? REG_U : REG_X);
      break;
    default:
      Alu8(n, bSide ? m_b : m_a);
      break;
    }
    return;
  }

  switch (op)
  {
  case 0x12: case 0x1B:                 // NOP (1B undocumented)
    Idle(1);
    break;
  case 0x13:                            // SYNC
    Idle(1);
    m_wait = WAIT_SYNC;
    break;
  case 0x14: case 0x15:                 // undocumented
    m_freeRun = true;
    break;
  case 0x16:                            // LBRA
    LBranch(true);
    break;
  case 0x17:                            // LBSR
  {
    const uint16_t off = Fetch16();
    m_ea = uint16_t(m_pc + off);
    Idle(4);
    Subroutine();
    break;
  }
  case 0x18:                            // undocumented: reads the next byte without taking it
  {
    const uint8_t t = uint8_t((m_cc & Read(m_pc)) << 1);
    m_cc = uint8_t(t | ((m_cc & CC_Z) >> 1));
    break;
  }
  case 0x19:                            // DAA
    Daa();
    Idle(1);
    break;
  case 0x1A:                            // ORCC
    m_cc |= Fetch();
    Idle(1);
    break;
  case 0x38:                            // undocumented ANDCC, a clock longer
    Idle(1);
    // fall through
  case 0x1C:                            // ANDCC
    m_cc &= Fetch();
    Idle(1);
    break;
  case 0x1D:                            // SEX (V unchanged, as MAME)
    SetD(SetFlags<uint16_t>(CC_NZ, uint16_t(int16_t(int8_t(m_b)))));
    Idle(1);
    break;
  case 0x1E:                            // EXG
  {
    const uint8_t p = Fetch();
    uint16_t r1, r2;
    if (p & 0x80)
    {
      r1 = ReadTfr816(p >> 4u);
      r2 = ReadTfr816(p);
    }
    else
    {
      r1 = ReadExg168(p >> 4u);
      r2 = ReadExg168(p);
    }
    WriteExgTfr(p, r1);
    WriteExgTfr(p >> 4u, r2);
    Idle(6);
    break;
  }
  case 0x1F:                            // TFR
  {
    const uint8_t p = Fetch();
    WriteExgTfr(p, ReadTfr816(p >> 4u));
    if ((p & 0x0F) == 4)
      m_ldsEncountered = true;
    Idle(4);
    break;
  }
  case 0x30:                            // LEAX
    Indexed();
    m_x = SetFlags<uint16_t>(CC_Z, m_ea);
    Idle(1);
    break;
  case 0x31:                            // LEAY
    Indexed();
    m_y = SetFlags<uint16_t>(CC_Z, m_ea);
    Idle(1);
    break;
  case 0x32:                            // LEAS
    Indexed();
    m_ldsEncountered = true;
    m_s = m_ea;
    Idle(1);
    break;
  case 0x33:                            // LEAU
    Indexed();
    m_u = m_ea;
    Idle(1);
    break;
  case 0x34: case 0x36:                 // PSHS, PSHU
  {
    const uint8_t mask = Fetch();
    Idle(3);
    Push(op == 0x36, mask);
    break;
  }
  case 0x35: case 0x37:                 // PULS, PULU
  {
    const uint8_t mask = Fetch();
    Idle(2);
    Pull(op == 0x37, mask);
    break;
  }
  case 0x39:                            // RTS
    Idle(1);
    Pull(false, 0x80);
    break;
  case 0x3A:                            // ABX
    m_x = uint16_t(m_x + m_b);
    Idle(2);
    break;
  case 0x3B:                            // RTI
    Idle(1);
    m_cc = Read(m_s);
    m_s = uint16_t(m_s + 1);
    Pull(false, (m_cc & CC_E) ? 0xFE : 0x80);
    break;
  case 0x3C:                            // CWAI: 16 clocks here, 4 more when an interrupt comes
    m_cc &= Fetch();
    Idle(2);
    m_cc |= CC_E;
    Push(false, 0xFF);
    m_wait = WAIT_CWAI;
    break;
  case 0x3D:                            // MUL
  {
    const uint16_t r = SetFlags<uint16_t>(CC_Z, uint16_t(m_a * m_b));
    SetD(r);
    m_cc = uint8_t((m_cc & ~CC_C) | ((r & 0x80) ? CC_C : 0));
    Idle(10);
    break;
  }
  case 0x3E:                            // undocumented: through the reset vector
    SoftInterrupt(VECTOR_RESET, false, 0);
    break;
  case 0x3F:                            // SWI
    SoftInterrupt(VECTOR_SWI, true, CC_I | CC_F);
    break;
  default:                              // 20-2F: branches
    Branch(Cond(op & 0x0Fu));
    break;
  }
}

bool CM6809::ExecPage2(uint8_t op)
{
  if (op >= 0x20 && op < 0x30)
  {
    LBranch(Cond(op & 0x0Fu));
    return true;
  }
  if (op == 0x3E)                       // undocumented SWI2 that leaves E
  {
    SoftInterrupt(VECTOR_SWI2, false, 0);
    return true;
  }
  if (op == 0x3F)                       // SWI2
  {
    SoftInterrupt(VECTOR_SWI2, true, 0);
    return true;
  }
  if (op < 0x80)
    return false;

  const bool bSide = (op & 0x40) != 0;
  const unsigned bits = (op >> 4) & 3u;
  const unsigned n = op & 0x0Fu;
  const bool known = (n == 0x3 || n == 0xE || n == 0xF || (n == 0xC && !bSide) || (n == 0x7 && bits == 0));
  if (!known)
    return false;
  SetMode(bits);
  switch (n)
  {
  case 0x3:                             // CMPD; C3: undocumented ADDD that stores nothing
    if (bSide)
      Add16(REG_D, false);
    else
      Sub16(REG_D, false);
    break;
  case 0x7:                             // undocumented
    XSt8(bSide ? m_b : m_a);
    break;
  case 0xC:                             // CMPY
    Sub16(REG_Y, false);
    break;
  case 0xE:                             // LDY, LDS
    Ld16(bSide ? REG_S : REG_Y);
    break;
  default:                              // STY, STS
    if (m_mode == MODE_IMM)
      XSt16(bSide ? REG_S : REG_Y);
    else
      St16(bSide ? REG_S : REG_Y);
    break;
  }
  return true;
}

bool CM6809::ExecPage3(uint8_t op)
{
  if (op == 0x3E)                       // undocumented: through the FIRQ vector, E and the masks left
  {
    SoftInterrupt(VECTOR_FIRQ, false, 0);
    return true;
  }
  if (op == 0x3F)                       // SWI3
  {
    SoftInterrupt(VECTOR_SWI3, true, 0);
    return true;
  }
  if (op < 0x80)
    return false;

  const bool bSide = (op & 0x40) != 0;
  const unsigned bits = (op >> 4) & 3u;
  const unsigned n = op & 0x0Fu;
  const bool known = (n == 0x3 || (n == 0xC && !bSide) || ((n == 0x7 || n == 0xF) && bits == 0));
  if (!known)
    return false;
  SetMode(bits);
  switch (n)
  {
  case 0x3:                             // CMPU; C3: undocumented ADDU that stores nothing
    if (bSide)
      Add16(REG_U, false);
    else
      Sub16(REG_U, false);
    break;
  case 0x7:                             // undocumented
    XSt8(bSide ? m_b : m_a);
    break;
  case 0xC:                             // CMPS
    Sub16(REG_S, false);
    break;
  default:                              // undocumented 8F (X), CF (U)
    XSt16(bSide ? REG_U : REG_X);
    break;
  }
  return true;
}
