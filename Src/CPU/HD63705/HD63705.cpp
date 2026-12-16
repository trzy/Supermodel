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
 * HD63705.cpp
 *
 * See HD63705.h. The instructions follow MAME's 6805ops.hxx.
 */

#include "CPU/HD63705/HD63705.h"
#include "BlockFile.h"
#include "OSD/Logger.h"

namespace
{
  constexpr uint8_t XX = 4;   // (MAME's: an illegal opcode's unknown count)

  // MAME's s_hd63705_cycles
  const uint8_t s_cycles[256] =
  {
    /*        0   1   2   3   4   5   6   7   8   9   A   B   C   D   E   F */
    /*0*/     5,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5,
    /*1*/     5,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5,
    /*2*/     3,  3,  3,  3,  3,  3,  3,  3,  3,  3,  3,  3,  3,  3,  3,  3,
    /*3*/     5, XX, XX,  5,  5, XX,  5,  5,  5,  5,  5, XX,  5,  4, XX,  5,
    /*4*/     2, XX, 11,  2,  2, XX,  2,  2,  2,  2,  2, XX,  2,  2, XX,  2,
    /*5*/     2, XX, XX,  2,  2, XX,  2,  2,  2,  2,  2, XX,  2,  2, XX,  2,
    /*6*/     6, XX, XX,  6,  6, XX,  6,  6,  6,  6,  6, XX,  6,  5, XX,  6,
    /*7*/     5, XX, XX,  5,  5, XX,  5,  5,  5,  5,  5, XX,  5,  4, XX,  5,
    /*8*/     9,  6, XX, 11, XX, XX, XX, XX, XX, XX, XX, XX, XX,  2,  4,  4,
    /*9*/    XX, XX, XX, XX, XX, XX, XX,  2,  1,  1,  2,  2,  2,  1, XX,  2,
    /*A*/     2,  2,  2,  2,  2,  2,  2, XX,  2,  2,  2,  2, XX,  6,  2, XX,
    /*B*/     3,  3,  3,  3,  3,  3,  3,  3,  3,  3,  3,  3,  2,  6,  3,  3,
    /*C*/     4,  4,  4,  4,  4,  4,  4,  4,  4,  4,  4,  4,  3,  7,  4,  4,
    /*D*/     5,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5,  4,  7,  5,  5,
    /*E*/     4,  4,  4,  4,  4,  4,  4,  4,  4,  4,  4,  4,  3,  6,  4,  4,
    /*F*/     3,  3,  3,  3,  3,  3,  3,  4,  3,  3,  3,  3,  2,  6,  3,  4
  };

  inline int8_t Signed(uint8_t b) { return int8_t(b); }
}

uint8_t CHD63705::Rd(uint16_t addr)
{
  if (addr >= 0x0040 && addr < 0x01C0)
    return m_ram[addr - 0x0040];
  if (addr >= 0x01C0 && addr < 0x2000)
    return m_rom ? m_rom[addr] : 0;
  return m_bus->Read(addr);
}

void CHD63705::Wr(uint16_t addr, uint8_t data)
{
  if (addr >= 0x0040 && addr < 0x01C0)
    m_ram[addr - 0x0040] = data;
  else if (addr >= 0x01C0 && addr < 0x2000)
    ;   // (ROM)
  else
    m_bus->Write(addr, data);
}

void CHD63705::Push(uint8_t v)
{
  Wr(m_s, v);
  if (--m_s < SP_FLOOR)
    m_s = SP_MASK;
}

uint8_t CHD63705::Pull()
{
  if (++m_s > SP_MASK)
    m_s = SP_FLOOR;
  return Rd(m_s);
}

void CHD63705::Init(IHD63705Bus *bus, const uint8_t *internalROM)
{
  m_bus = bus;
  m_rom = internalROM;
  for (auto &s : m_lineState)
    s = CLEAR;
}

void CHD63705::Reset()
{
  // (MAME's device_reset: the line states are kept)
  m_pc = 0;
  m_s = SP_MASK;
  m_a = m_x = 0;
  m_cc = IFLAG;
  m_pending = 0;
  m_lineState[NMI] = CLEAR;
  m_pc = Rd16(0x1FFE);    // (the vectors are in the internal ROM: MAME's vector mask, 0x1FFF)
}

void CHD63705::SetInputLine(int line, LineState state)
{
  if (line < 0 || line > NMI)
    return;
  if (m_lineState[line] != state)
  {
    m_lineState[line] = uint8_t(state);
    if (state != CLEAR)
      m_pending |= uint16_t(1u << line);
  }
}

void CHD63705::PulseInputLine(int line)
{
  SetInputLine(line, ASSERT);
  SetInputLine(line, CLEAR);
}

void CHD63705::Interrupt()
{
  if (m_pending & (1u << NMI))
  {
    PushPC();
    Push(m_x);
    Push(m_a);
    Push(m_cc);
    m_cc |= IFLAG;
    if (m_lineState[0] == HOLD)
      m_lineState[0] = CLEAR;
    m_pc = Rd16(0x1FFC);
    m_pending &= uint16_t(~(1u << NMI));
    m_cycles += 11;
    return;
  }
  if ((m_pending & 0x1FF) == 0 || (m_cc & IFLAG))
    return;
  PushPC();
  Push(m_x);
  Push(m_a);
  Push(m_cc);
  m_cc |= IFLAG;
  // (MAME's standard_irq_callback(0): a held line 0 is released)
  if (m_lineState[0] == HOLD)
    m_lineState[0] = CLEAR;
  static const struct { int line; uint16_t vector; } order[] =
  {
    { IRQ1, 0x1FF8 }, { IRQ2, 0x1FEC }, { ADCONV, 0x1FEA }, { TIMER1, 0x1FF6 },
    { TIMER2, 0x1FF4 }, { TIMER3, 0x1FF2 }, { PCI, 0x1FF0 }, { SCI, 0x1FEE }
  };
  for (const auto &o : order)
    if (m_pending & (1u << o.line))
    {
      m_pending &= uint16_t(~(1u << o.line));
      m_pc = Rd16(o.vector);
      break;
    }
  m_cycles += 11;
}

int CHD63705::Run(int cycles)
{
  m_cycles = 0;
  while (m_cycles < cycles)
  {
    if (m_pending)
      Interrupt();
    Step();
  }
  return m_cycles;
}

void CHD63705::Step()
{
  const uint8_t op = Imm();
  m_cycles += s_cycles[op];

  // the operand's address by the mode (the high nibble for A0-FF, 30-7F)
  auto ea = [this](int mode) -> uint16_t
  {
    switch (mode)
    {
    case 0xB: return Imm();                                   // direct
    case 0xC: return Imm16();                                 // extended
    case 0xD: return uint16_t(Imm16() + m_x);                 // indexed, 2 byte offset
    case 0xE: return uint16_t(Imm() + m_x);                   // indexed, 1 byte offset
    case 0xF: return m_x;                                     // indexed
    case 0x3: return Imm();
    case 0x6: return uint16_t(Imm() + m_x);
    case 0x7: return m_x;
    default:  return 0;
    }
  };

  const int hi = op >> 4, lo = op & 0xF;
  switch (hi)
  {
  case 0x0:
  {
    // BRSET/BRCLR n,direct,relative
    const unsigned bit = unsigned(lo >> 1);
    const uint8_t r = Rd(Imm());
    const uint8_t t = Imm();
    const bool set = (r >> bit) & 1;
    if (lo & 1)
    {
      m_cc |= CFLAG;
      if (!set) { m_cc &= ~CFLAG; m_pc = uint16_t(m_pc + Signed(t)); }
    }
    else
    {
      m_cc &= ~CFLAG;
      if (set) { m_cc |= CFLAG; m_pc = uint16_t(m_pc + Signed(t)); }
    }
    return;
  }
  case 0x1:
  {
    // BSET/BCLR n,direct
    const unsigned bit = unsigned(lo >> 1);
    const uint16_t a = Imm();
    const uint8_t t = Rd(a);
    Wr(a, (lo & 1) ? uint8_t(t & ~(1u << bit)) : uint8_t(t | (1u << bit)));
    return;
  }
  case 0x2:
  {
    bool f;
    switch (lo >> 1)
    {
    case 0: f = true; break;                                  // BRA/BRN
    case 1: f = !(m_cc & (CFLAG | ZFLAG)); break;             // BHI/BLS
    case 2: f = !(m_cc & CFLAG); break;                       // BCC/BCS
    case 3: f = !(m_cc & ZFLAG); break;                       // BNE/BEQ
    case 4: f = !(m_cc & HFLAG); break;                       // BHCC/BHCS
    case 5: f = !(m_cc & NFLAG); break;                       // BPL/BMI
    case 6: f = !(m_cc & IFLAG); break;                       // BMC/BMS
    default: f = m_lineState[NMI] != CLEAR; break;            // BIL/BIH (MAME's hd6305 test_il)
    }
    const uint8_t t = Imm();
    if (f == !(lo & 1))
      m_pc = uint16_t(m_pc + Signed(t));
    return;
  }
  case 0x3: case 0x4: case 0x5: case 0x6: case 0x7:
  {
    // the read-modify-write group: memory (3, 6, 7), A (4), X (5)
    if (op == 0x42)
    {
      // MUL (MAME's table hasn't it for the HD63705; the chip has)
      const uint16_t r = uint16_t(m_a * m_x);
      m_cc &= ~(HFLAG | CFLAG);
      m_x = uint8_t(r >> 8);
      m_a = uint8_t(r);
      return;
    }
    uint16_t addr = 0;
    uint8_t t;
    if (hi == 0x4)
      t = m_a;
    else if (hi == 0x5)
      t = m_x;
    else
    {
      addr = ea(hi);
      t = lo == 0xF ? 0 : Rd(addr);    // (CLR doesn't read)
    }
    uint8_t r;
    switch (lo)
    {
    case 0x0: { const uint16_t v = uint16_t(-t); m_cc &= ~(NFLAG | ZFLAG | CFLAG); SetNZC(v); r = uint8_t(v); break; }     // NEG
    case 0x3: r = uint8_t(~t); SetNZ(r); m_cc |= CFLAG; break;                                                           // COM
    case 0x4: m_cc = uint8_t((m_cc & ~(NFLAG | ZFLAG | CFLAG)) | (t & 1)); r = uint8_t(t >> 1); if (!r) m_cc |= ZFLAG; break;   // LSR
    case 0x6: { const uint8_t c = m_cc & CFLAG; m_cc = uint8_t((m_cc & ~CFLAG) | (t & 1)); r = uint8_t((c << 7) | (t >> 1)); SetNZ(r); break; }   // ROR
    case 0x7: m_cc = uint8_t((m_cc & ~CFLAG) | (t & 1)); r = uint8_t((t >> 1) | (t & 0x80)); SetNZ(r); break;           // ASR
    case 0x8: { const uint16_t v = uint16_t(t << 1); SetNZC(v); r = uint8_t(v); break; }                                 // LSL
    case 0x9: { const uint16_t v = uint16_t((m_cc & CFLAG) | (t << 1)); SetNZC(v); r = uint8_t(v); break; }             // ROL
    case 0xA: r = uint8_t(t - 1); SetNZ(r); break;                                                                       // DEC
    case 0xC: r = uint8_t(t + 1); SetNZ(r); break;                                                                       // INC
    case 0xD: SetNZ(t); return;                                                                                          // TST
    case 0xF: r = 0; m_cc = uint8_t((m_cc & ~NFLAG) | ZFLAG); break;                                                     // CLR
    default:
      DebugLog("HD63705: illegal opcode %02X at %04X\n", op, uint16_t(m_pc - 1));
      return;
    }
    if (hi == 0x4)
      m_a = r;
    else if (hi == 0x5)
      m_x = r;
    else
      Wr(addr, r);
    return;
  }
  case 0x8: case 0x9:
    switch (op)
    {
    case 0x80: m_cc = Pull(); m_a = Pull(); m_x = Pull(); PullPC(); return;    // RTI
    case 0x81: PullPC(); return;                                               // RTS
    case 0x83:                                                                 // SWI
      PushPC(); Push(m_x); Push(m_a); Push(m_cc);
      m_cc |= IFLAG;
      m_pc = Rd16(0x1FFA);
      return;
    case 0x97: m_x = m_a; return;                                              // TAX
    case 0x98: m_cc &= ~CFLAG; return;                                         // CLC
    case 0x99: m_cc |= CFLAG; return;                                          // SEC
    case 0x9A: m_cc &= ~IFLAG; return;                                         // CLI
    case 0x9B: m_cc |= IFLAG; return;                                          // SEI
    case 0x9C: m_s = SP_MASK; return;                                          // RSP
    case 0x9D: return;                                                         // NOP
    case 0x9F: m_a = m_x; return;                                              // TXA
    default:
      DebugLog("HD63705: illegal opcode %02X at %04X\n", op, uint16_t(m_pc - 1));
      return;
    }
  default:
    break;
  }

  // A0-FF: the register/memory group
  if (op == 0xAD)
  {
    // BSR
    const uint8_t t = Imm();
    PushPC();
    m_pc = uint16_t(m_pc + Signed(t));
    return;
  }
  if (hi == 0xA && (lo == 0x7 || lo == 0xC || lo == 0xF))
  {
    DebugLog("HD63705: illegal opcode %02X at %04X\n", op, uint16_t(m_pc - 1));
    return;
  }
  auto operand = [&]() -> uint8_t
  {
    if (hi == 0xA)
      return Imm();
    return Rd(ea(hi));
  };
  switch (lo)
  {
  case 0x0: { const uint16_t r = uint16_t(m_a - operand()); SetNZC(r); m_a = uint8_t(r); break; }                        // SUB
  case 0x1: { const uint16_t r = uint16_t(m_a - operand()); SetNZC(r); break; }                                          // CMP
  case 0x2: { const uint16_t t = operand(); const uint16_t r = uint16_t(m_a - t - (m_cc & CFLAG)); SetNZC(r); m_a = uint8_t(r); break; }   // SBC
  case 0x3: { const uint16_t r = uint16_t(m_x - operand()); SetNZC(r); break; }                                          // CPX
  case 0x4: m_a &= operand(); SetNZ(m_a); break;                                                                         // AND
  case 0x5: SetNZ(uint8_t(m_a & operand())); break;                                                                      // BIT
  case 0x6: m_a = operand(); SetNZ(m_a); break;                                                                          // LDA
  case 0x7: SetNZ(m_a); Wr(ea(hi), m_a); break;                                                                          // STA
  case 0x8: m_a ^= operand(); SetNZ(m_a); break;                                                                         // EOR
  case 0x9: case 0xB:                                                                                                    // ADC, ADD
  {
    const uint16_t t = operand();
    const uint16_t r = uint16_t(m_a + t + (lo == 0x9 ? (m_cc & CFLAG) : 0));
    m_cc &= ~(HFLAG | NFLAG | ZFLAG | CFLAG);
    m_cc |= uint8_t((m_a ^ t ^ r) & 0x10);
    SetNZC(r);
    m_a = uint8_t(r);
    break;
  }
  case 0xA: m_a |= operand(); SetNZ(m_a); break;                                                                         // ORA
  case 0xC: m_pc = ea(hi); break;                                                                                        // JMP
  case 0xD: { const uint16_t a = ea(hi); PushPC(); m_pc = a; break; }                                                    // JSR
  case 0xE: m_x = operand(); SetNZ(m_x); break;                                                                          // LDX
  case 0xF: SetNZ(m_x); Wr(ea(hi), m_x); break;                                                                          // STX
  default: break;
  }
}

void CHD63705::SaveState(CBlockFile *file, const char *name)
{
  file->NewBlock(name, __FILE__);
  file->Write(&m_pc, sizeof(m_pc));
  file->Write(&m_s, sizeof(m_s));
  file->Write(&m_a, sizeof(m_a));
  file->Write(&m_x, sizeof(m_x));
  file->Write(&m_cc, sizeof(m_cc));
  file->Write(&m_pending, sizeof(m_pending));
  file->Write(m_lineState, sizeof(m_lineState));
  file->Write(m_ram, sizeof(m_ram));
}

void CHD63705::LoadState(CBlockFile *file, const char *name)
{
  if (file->FindBlock(name) != Result::OKAY)
  {
    ErrorLog("Unable to load %s state. Save state file is corrupt.", name);
    return;
  }
  file->Read(&m_pc, sizeof(m_pc));
  file->Read(&m_s, sizeof(m_s));
  file->Read(&m_a, sizeof(m_a));
  file->Read(&m_x, sizeof(m_x));
  file->Read(&m_cc, sizeof(m_cc));
  file->Read(&m_pending, sizeof(m_pending));
  file->Read(m_lineState, sizeof(m_lineState));
  file->Read(m_ram, sizeof(m_ram));
}
