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
 * H8.cpp
 *
 * Hitachi H8/300H CPU core. See H8.h. The instructions, their flags and the
 * exception sequences follow MAME's cpu/h8/h8.lst and h8.cpp (Olivier
 * Galibert; BSD-3-Clause).
 */

#include "H8.h"
#include "BlockFile.h"
#include <cstdio>

void CH8::Init(IH8Bus *bus, bool advanced)
{
  m_bus = bus;
  m_advanced = advanced;
  m_addrMask = advanced ? 0xFFFFFF : 0xFFFF;
}

void CH8::Reset()
{
  for (auto &r : m_er)
    r = 0;
  m_ccr = F_I;
  m_sleeping = false;
  m_checkIRQ = true;
  m_states = 0;
  m_pc = 0;
  m_pc = LoadVector(0);
}

int CH8::LoadVector(int vector)
{
  if (m_advanced)
    return int(Rd32(uint32_t(4 * vector)) & 0xFFFFFF);
  return Rd16(uint32_t(2 * vector));
}

void CH8::PushPC(uint32_t pc)
{
  if (m_advanced)
  {
    m_er[7] -= 4;
    Wr16(m_er[7], uint16_t(pc >> 16));
    Wr16(m_er[7] + 2, uint16_t(pc));
  }
  else
  {
    m_er[7] -= 2;
    Wr16(m_er[7], uint16_t(pc));
  }
}

uint32_t CH8::PopPC()
{
  uint32_t pc;
  if (m_advanced)
  {
    pc = uint32_t(Rd16(m_er[7])) << 16;
    pc |= Rd16(m_er[7] + 2);
    m_er[7] += 4;
  }
  else
  {
    pc = Rd16(m_er[7]);
    m_er[7] += 2;
  }
  return Mask(pc);
}

// The exception sequence of MAME's "irq h" and "trapa": the PC's low word,
// then the CCR and the PC's high byte, then the vector.
void CH8::Interrupt(int vector)
{
  m_states += 2;
  Push16(uint16_t(m_pc));
  Push16(uint16_t((m_ccr << 8) | ((m_pc >> 16) & 0xFF)));
  m_ccr |= m_bus->ExceptionMask();
  m_pc = uint32_t(LoadVector(vector));
  m_states += 2;
}

bool CH8::Cond(int cc) const
{
  const bool c = (m_ccr & F_C) != 0, v = (m_ccr & F_V) != 0, z = (m_ccr & F_Z) != 0, n = (m_ccr & F_N) != 0;
  switch (cc & 15)
  {
  case 0x0: return true;
  case 0x1: return false;
  case 0x2: return !(c || z);
  case 0x3: return c || z;
  case 0x4: return !c;
  case 0x5: return c;
  case 0x6: return !z;
  case 0x7: return z;
  case 0x8: return !v;
  case 0x9: return v;
  case 0xA: return !n;
  case 0xB: return n;
  case 0xC: return n == v;
  case 0xD: return n != v;
  case 0xE: return !z && n == v;
  default:  return z || n != v;
  }
}

template <typename T> T CH8::Add(T a, T b)
{
  constexpr unsigned bits = sizeof(T) * 8;
  constexpr uint64_t msb = uint64_t(1) << (bits - 1);
  constexpr uint64_t hmask = (uint64_t(1) << (bits - 4)) - 1;
  const uint64_t res = uint64_t(a) + uint64_t(b);
  const T r = T(res);
  uint8_t f = uint8_t(m_ccr & ~(F_N | F_V | F_Z | F_C | F_H));
  if (((uint64_t(a) & hmask) + (uint64_t(b) & hmask)) & (hmask + 1)) f |= F_H;
  if (!r) f |= F_Z; else if (r & msb) f |= F_N;
  if (~(uint64_t(a) ^ uint64_t(b)) & (uint64_t(a) ^ uint64_t(r)) & msb) f |= F_V;
  if (res >> bits) f |= F_C;
  m_ccr = f;
  return r;
}

template <typename T> T CH8::Sub(T a, T b)
{
  constexpr unsigned bits = sizeof(T) * 8;
  constexpr uint64_t msb = uint64_t(1) << (bits - 1);
  constexpr uint64_t hmask = (uint64_t(1) << (bits - 4)) - 1;
  const T r = T(uint64_t(a) - uint64_t(b));
  uint8_t f = uint8_t(m_ccr & ~(F_N | F_V | F_Z | F_C | F_H));
  if (((uint64_t(a) & hmask) - (uint64_t(b) & hmask)) & (hmask + 1)) f |= F_H;
  if (!r) f |= F_Z; else if (r & msb) f |= F_N;
  if ((uint64_t(a) ^ uint64_t(b)) & (uint64_t(a) ^ uint64_t(r)) & msb) f |= F_V;
  if (a < b) f |= F_C;
  m_ccr = f;
  return r;
}

template <typename T> T CH8::Inc(T a, T b)
{
  constexpr uint64_t msb = uint64_t(1) << (sizeof(T) * 8 - 1);
  const T r = T(a + b);
  uint8_t f = uint8_t(m_ccr & ~(F_N | F_V | F_Z));
  if (!r) f |= F_Z; else if (r & msb) f |= F_N;
  if (~(uint64_t(a) ^ uint64_t(b)) & (uint64_t(a) ^ uint64_t(r)) & msb) f |= F_V;
  m_ccr = f;
  return r;
}

template <typename T> T CH8::Dec(T a, T b)
{
  constexpr uint64_t msb = uint64_t(1) << (sizeof(T) * 8 - 1);
  const T r = T(a - b);
  uint8_t f = uint8_t(m_ccr & ~(F_N | F_V | F_Z));
  if (!r) f |= F_Z; else if (r & msb) f |= F_N;
  if ((uint64_t(a) ^ uint64_t(b)) & (uint64_t(a) ^ uint64_t(r)) & msb) f |= F_V;
  m_ccr = f;
  return r;
}

uint8_t CH8::AddX(uint8_t a, uint8_t b)
{
  const unsigned c = m_ccr & F_C ? 1 : 0;
  const unsigned res = unsigned(a) + b + c;
  uint8_t f = uint8_t(m_ccr & ~(F_N | F_V | F_C | F_H));
  if (((a & 0xF) + (b & 0xF) + c) & 0x10) f |= F_H;
  if (uint8_t(res)) f &= ~F_Z;
  if (res & 0x80) f |= F_N;
  if (~(a ^ b) & (a ^ res) & 0x80) f |= F_V;
  if (res & 0x100) f |= F_C;
  m_ccr = f;
  return uint8_t(res);
}

uint8_t CH8::SubX(uint8_t a, uint8_t b)
{
  const unsigned c = m_ccr & F_C ? 1 : 0;
  const unsigned res = unsigned(a) - b - c;
  uint8_t f = uint8_t(m_ccr & ~(F_N | F_V | F_C | F_H));
  if (((a & 0xF) - (b & 0xF) - c) & 0x10) f |= F_H;
  if (uint8_t(res)) f &= ~F_Z;
  if (res & 0x80) f |= F_N;
  if ((a ^ b) & (a ^ res) & 0x80) f |= F_V;
  if (res & 0x100) f |= F_C;
  m_ccr = f;
  return uint8_t(res);
}

// kind: 0 shll, 1 shal, 2 shlr, 3 shar, 4 rotxl, 5 rotl, 6 rotxr, 7 rotr
template <typename T> T CH8::Shift(int kind, T v)
{
  constexpr uint64_t msb = uint64_t(1) << (sizeof(T) * 8 - 1);
  bool c = false;
  T r = v;
  uint8_t vf = 0;
  switch (kind)
  {
  case 0: c = (v & msb) != 0; r = T(uint64_t(v) << 1); break;
  case 1: c = (v & msb) != 0; r = T(uint64_t(v) << 1); if ((uint64_t(v) ^ uint64_t(r)) & msb) vf = F_V; break;
  case 2: c = (v & 1) != 0; r = T(v >> 1); break;
  case 3: c = (v & 1) != 0; r = T((v >> 1) | (v & msb)); break;
  case 4: c = (v & msb) != 0; r = T((uint64_t(v) << 1) | (m_ccr & F_C ? 1 : 0)); break;
  case 5: c = (v & msb) != 0; r = T((uint64_t(v) << 1) | (c ? 1 : 0)); break;
  case 6: c = (v & 1) != 0; r = T((v >> 1) | (m_ccr & F_C ? msb : 0)); break;
  default: c = (v & 1) != 0; r = T((v >> 1) | (c ? msb : 0)); break;
  }
  m_ccr = uint8_t((m_ccr & ~(F_N | F_Z | F_V | F_C)) | (r & msb ? F_N : 0) | (r ? 0 : F_Z) | vf | (c ? F_C : 0));
  return r;
}

// The bit instructions. op is the instruction byte (0x60-0x63, 0x67, 0x70-0x77)
// and lo the byte after it; bitReg the register (for 0x60-0x63) whose low 3
// bits give the bit.
bool CH8::BitOp(int kind, int bit, uint8_t &value)
{
  const uint8_t m = uint8_t(1 << (bit & 7));
  const bool set = (value & m) != 0;
  switch (kind)
  {
  case 0: value |= m; return true;                                              // bset
  case 1: value ^= m; return true;                                              // bnot
  case 2: value &= ~m; return true;                                             // bclr
  case 3: if (set) m_ccr &= ~F_Z; else m_ccr |= F_Z; return false;              // btst
  case 4: if (set) m_ccr |= F_C; return false;                                  // bor
  case 5: if (!set) m_ccr |= F_C; return false;                                 // bior
  case 6: if (set) m_ccr ^= F_C; return false;                                  // bxor
  case 7: if (!set) m_ccr ^= F_C; return false;                                 // bixor
  case 8: if (!set) m_ccr &= ~F_C; return false;                                // band
  case 9: if (set) m_ccr &= ~F_C; return false;                                 // biand
  case 10: if (set) m_ccr |= F_C; else m_ccr &= ~F_C; return false;             // bld
  case 11: if (!set) m_ccr |= F_C; else m_ccr &= ~F_C; return false;            // bild
  case 12: if (m_ccr & F_C) value |= m; else value &= ~m; return true;          // bst
  default: if (!(m_ccr & F_C)) value |= m; else value &= ~m; return true;       // bist
  }
}

// Decodes a bit instruction's opcode byte and the byte after it into a kind
// for BitOp() and a bit number. Returns false if it isn't one.
static bool DecodeBit(uint8_t op, uint8_t lo, uint8_t bitRegValue, int &kind, int &bit)
{
  const bool inv = (lo & 0x80) != 0;
  switch (op)
  {
  case 0x60: kind = 0; bit = bitRegValue; return true;
  case 0x61: kind = 1; bit = bitRegValue; return true;
  case 0x62: kind = 2; bit = bitRegValue; return true;
  case 0x63: kind = 3; bit = bitRegValue; return true;
  case 0x67: kind = inv ? 13 : 12; break;
  case 0x70: kind = 0; break;
  case 0x71: kind = 1; break;
  case 0x72: kind = 2; break;
  case 0x73: kind = 3; break;
  case 0x74: kind = inv ? 5 : 4; break;
  case 0x75: kind = inv ? 7 : 6; break;
  case 0x76: kind = inv ? 9 : 8; break;
  case 0x77: kind = inv ? 11 : 10; break;
  default: return false;
  }
  bit = (lo >> 4) & 7;
  return true;
}

int CH8::Run(int states)
{
  m_states = 0;
  while (m_states < states)
  {
    if (m_checkIRQ)
    {
      const int vector = m_bus->PendingIRQ(m_ccr);
      if (vector >= 0)
      {
        m_sleeping = false;
        m_bus->IRQTaken(vector);
        Interrupt(vector);
      }
      else
        m_checkIRQ = false;
    }
    if (m_sleeping)
    {
      m_states = states;
      break;
    }
    m_curPC = m_pc;
    const uint16_t op = Fetch();
    if (m_trace > 0)
    {
      --m_trace;
      fprintf(stderr, "H8 %06X: %04X ccr=%02X er0=%08X er1=%08X er2=%08X er3=%08X er4=%08X er5=%08X er6=%08X sp=%08X\n",
        m_curPC, op, m_ccr, m_er[0], m_er[1], m_er[2], m_er[3], m_er[4], m_er[5], m_er[6], m_er[7]);
    }
    Execute(op);
  }
  return m_states;
}

void CH8::Execute(uint16_t op)
{
  const uint8_t hi = uint8_t(op >> 8), lo = uint8_t(op);
  const int rs = (lo >> 4) & 15, rd = lo & 15;
  const int ers = (lo >> 4) & 7, erd = lo & 7;

  switch (hi)
  {
  case 0x00: return;   // nop
  case 0x01: Execute01(op); return;
  case 0x02: if ((lo & 0xF0) == 0) W8(rd, m_ccr); return;                   // stc ccr,rd
  case 0x03: if ((lo & 0xF0) == 0) { m_ccr = R8(rd); m_checkIRQ = true; } return;  // ldc rs,ccr
  case 0x04: m_ccr |= lo; m_checkIRQ = true; return;                         // orc
  case 0x05: m_ccr ^= lo; m_checkIRQ = true; return;                         // xorc
  case 0x06: m_ccr &= lo; m_checkIRQ = true; return;                         // andc
  case 0x07: m_ccr = lo; m_checkIRQ = true; return;                          // ldc #,ccr
  case 0x08: W8(rd, Add<uint8_t>(R8(rd), R8(rs))); return;
  case 0x09: W16(rd, Add<uint16_t>(R16(rd), R16(rs))); return;
  case 0x0A:
    if ((lo & 0xF0) == 0x00) W8(rd, Inc<uint8_t>(R8(rd), 1));
    else if ((lo & 0x88) == 0x80) m_er[erd] = Add<uint32_t>(m_er[erd], m_er[ers]);
    return;
  case 0x0B:
    switch (lo & 0xF0)
    {
    case 0x00: m_er[erd] += 1; break;                                        // adds #1
    case 0x50: W16(rd, Inc<uint16_t>(R16(rd), 1)); break;
    case 0x70: m_er[erd] = Inc<uint32_t>(m_er[erd], 1); break;
    case 0x80: m_er[erd] += 2; break;
    case 0x90: m_er[erd] += 4; break;
    case 0xD0: W16(rd, Inc<uint16_t>(R16(rd), 2)); break;
    case 0xF0: m_er[erd] = Inc<uint32_t>(m_er[erd], 2); break;
    }
    return;
  case 0x0C: { const uint8_t v = R8(rs); NZV8(v); W8(rd, v); return; }
  case 0x0D: { const uint16_t v = R16(rs); NZV16(v); W16(rd, v); return; }
  case 0x0E: W8(rd, AddX(R8(rd), R8(rs))); return;
  case 0x0F:
    if ((lo & 0xF0) == 0x00)                                                 // daa
    {
      const uint8_t v = R8(rd);
      uint8_t adj = 0;
      if (m_ccr & F_C)
      {
        if (m_ccr & F_H) { if ((v & 0xF0) <= 0x30 && (v & 0x0F) <= 3) adj = 0x66; }
        else if ((v & 0xF0) <= 0x20) adj = (v & 0x0F) <= 9 ? 0x60 : 0x66;
      }
      else
      {
        if (m_ccr & F_H) { if ((v & 0x0F) <= 3) adj = (v & 0xF0) <= 0x90 ? 0x06 : 0x66; }
        else if ((v & 0x0F) <= 9) adj = (v & 0xF0) <= 0x90 ? 0x00 : 0x60;
        else adj = (v & 0xF0) <= 0x80 ? 0x06 : 0x66;
      }
      W8(rd, Add<uint8_t>(v, adj));
    }
    else if ((lo & 0x88) == 0x80) { const uint32_t v = m_er[ers]; NZV32(v); m_er[erd] = v; }
    return;
  case 0x10: case 0x11: case 0x12: case 0x13:
  {
    const int kind = (hi - 0x10) * 2 + ((lo >> 7) & 1);
    switch ((lo >> 4) & 7)
    {
    case 0: W8(rd, Shift<uint8_t>(kind, R8(rd))); break;
    case 1: W16(rd, Shift<uint16_t>(kind, R16(rd))); break;
    case 3: m_er[erd] = Shift<uint32_t>(kind, m_er[erd]); break;
    }
    return;
  }
  case 0x14: { const uint8_t v = R8(rd) | R8(rs); NZV8(v); W8(rd, v); return; }
  case 0x15: { const uint8_t v = R8(rd) ^ R8(rs); NZV8(v); W8(rd, v); return; }
  case 0x16: { const uint8_t v = R8(rd) & R8(rs); NZV8(v); W8(rd, v); return; }
  case 0x17:
    switch (lo & 0xF0)
    {
    case 0x00: { const uint8_t v = uint8_t(~R8(rd)); NZV8(v); W8(rd, v); break; }
    case 0x10: { const uint16_t v = uint16_t(~R16(rd)); NZV16(v); W16(rd, v); break; }
    case 0x30: { const uint32_t v = ~m_er[erd]; NZV32(v); m_er[erd] = v; break; }
    case 0x50: { const uint16_t v = uint8_t(R16(rd)); NZV16(v); W16(rd, v); break; }
    case 0x70: { const uint32_t v = uint16_t(m_er[erd]); NZV32(v); m_er[erd] = v; break; }
    case 0x80: W8(rd, Sub<uint8_t>(0, R8(rd))); break;
    case 0x90: W16(rd, Sub<uint16_t>(0, R16(rd))); break;
    case 0xB0: m_er[erd] = Sub<uint32_t>(0, m_er[erd]); break;
    case 0xD0: { const uint16_t v = uint16_t(int16_t(int8_t(R16(rd)))); NZV16(v); W16(rd, v); break; }
    case 0xF0: { const uint32_t v = uint32_t(int32_t(int16_t(m_er[erd]))); NZV32(v); m_er[erd] = v; break; }
    }
    return;
  case 0x18: W8(rd, Sub<uint8_t>(R8(rd), R8(rs))); return;
  case 0x19: W16(rd, Sub<uint16_t>(R16(rd), R16(rs))); return;
  case 0x1A:
    if ((lo & 0xF0) == 0x00) W8(rd, Dec<uint8_t>(R8(rd), 1));
    else if ((lo & 0x88) == 0x80) m_er[erd] = Sub<uint32_t>(m_er[erd], m_er[ers]);
    return;
  case 0x1B:
    switch (lo & 0xF0)
    {
    case 0x00: m_er[erd] -= 1; break;
    case 0x50: W16(rd, Dec<uint16_t>(R16(rd), 1)); break;
    case 0x70: m_er[erd] = Dec<uint32_t>(m_er[erd], 1); break;
    case 0x80: m_er[erd] -= 2; break;
    case 0x90: m_er[erd] -= 4; break;
    case 0xD0: W16(rd, Dec<uint16_t>(R16(rd), 2)); break;
    case 0xF0: m_er[erd] = Dec<uint32_t>(m_er[erd], 2); break;
    }
    return;
  case 0x1C: Sub<uint8_t>(R8(rd), R8(rs)); return;
  case 0x1D: Sub<uint16_t>(R16(rd), R16(rs)); return;
  case 0x1E: W8(rd, SubX(R8(rd), R8(rs))); return;
  case 0x1F:
    if ((lo & 0xF0) == 0x00)                                                 // das
    {
      const uint8_t v = R8(rd);
      uint8_t adj = 0;
      if (m_ccr & F_C)
      {
        if (m_ccr & F_H) { if ((v & 0xF0) >= 0x60 && (v & 0x0F) >= 6) adj = 0x9A; }
        else if ((v & 0xF0) >= 0x70 && (v & 0x0F) <= 9) adj = 0xA0;
      }
      else if ((m_ccr & F_H) && (v & 0xF0) <= 0x80 && (v & 0x0F) >= 6)
        adj = 0xFA;
      W8(rd, Add<uint8_t>(v, adj));
    }
    else if ((lo & 0x88) == 0x80) Sub<uint32_t>(m_er[erd], m_er[ers]);
    return;
  case 0x40: case 0x41: case 0x42: case 0x43: case 0x44: case 0x45: case 0x46: case 0x47:
  case 0x48: case 0x49: case 0x4A: case 0x4B: case 0x4C: case 0x4D: case 0x4E: case 0x4F:
    if (Cond(hi & 15))
      m_pc = Mask(m_pc + uint32_t(int32_t(int8_t(lo))));
    m_states += 2;
    return;
  case 0x50: W16(rd, uint16_t(uint8_t(R16(rd)) * R8(rs))); m_states += 22; return;   // mulxu.b
  case 0x51:                                                                 // divxu.b
  {
    m_states += 22;
    const uint16_t p = R16(rd);
    const uint8_t d = R8(rs);
    m_ccr &= ~(F_Z | F_N);
    if (d & 0x80) m_ccr |= F_N;
    if (!d) m_ccr |= F_Z;
    else W16(rd, uint16_t(((p / d) & 0xFF) | (((p % d) & 0xFF) << 8)));
    return;
  }
  case 0x52: m_er[erd] = uint32_t(uint16_t(m_er[erd])) * R16(rs); m_states += 38; return;   // mulxu.w
  case 0x53:                                                                 // divxu.w
  {
    m_states += 38;
    const uint32_t p = m_er[erd];
    const uint16_t d = R16(rs);
    m_ccr &= ~(F_Z | F_N);
    if (d & 0x8000) m_ccr |= F_N;
    if (!d) m_ccr |= F_Z;
    else m_er[erd] = ((p / d) & 0xFFFF) | (((p % d) & 0xFFFF) << 16);
    return;
  }
  case 0x54: m_pc = PopPC(); m_states += 2; return;                          // rts
  case 0x55: PushPC(m_pc); m_pc = Mask(m_pc + uint32_t(int32_t(int8_t(lo)))); return;   // bsr
  case 0x56:                                                                 // rte
  {
    const uint16_t w = Rd16(m_er[7]);
    m_ccr = uint8_t(w >> 8);
    uint32_t pc = Rd16(m_er[7] + 2);
    if (m_advanced)
      pc |= uint32_t(w & 0xFF) << 16;
    m_er[7] += 4;
    m_pc = Mask(pc);
    m_states += 2;
    m_checkIRQ = true;
    return;
  }
  case 0x57: Interrupt(8 + ((lo >> 4) & 3)); return;                        // trapa
  case 0x58:
  {
    const uint16_t disp = Fetch();
    if (Cond(lo >> 4))
      m_pc = Mask(m_pc + uint32_t(int32_t(int16_t(disp))));
    m_states += 2;
    return;
  }
  case 0x59: m_pc = Mask(m_er[ers]); m_states += 2; return;                 // jmp @ern
  case 0x5A: { const uint16_t w = Fetch(); m_pc = Mask((uint32_t(lo) << 16) | w); m_states += 2; return; }
  case 0x5B: m_pc = m_advanced ? (Rd32(lo) & 0xFFFFFF) : Rd16(lo); m_states += 2; return;
  case 0x5C: { const uint16_t disp = Fetch(); PushPC(m_pc); m_pc = Mask(m_pc + uint32_t(int32_t(int16_t(disp)))); m_states += 2; return; }
  case 0x5D: PushPC(m_pc); m_pc = Mask(m_er[ers]); return;                  // jsr @ern
  case 0x5E: { const uint16_t w = Fetch(); PushPC(m_pc); m_pc = Mask((uint32_t(lo) << 16) | w); return; }
  case 0x5F: { const uint32_t t = m_advanced ? (Rd32(lo) & 0xFFFFFF) : Rd16(lo); PushPC(m_pc); m_pc = t; return; }
  case 0x60: case 0x61: case 0x62: case 0x63: case 0x67:
  case 0x70: case 0x71: case 0x72: case 0x73: case 0x74: case 0x75: case 0x76: case 0x77:
  {
    int kind, bit;
    if (DecodeBit(hi, lo, R8(rs), kind, bit))
    {
      uint8_t v = R8(rd);
      if (BitOp(kind, bit, v))
        W8(rd, v);
    }
    return;
  }
  case 0x64: { const uint16_t v = R16(rd) | R16(rs); NZV16(v); W16(rd, v); return; }
  case 0x65: { const uint16_t v = R16(rd) ^ R16(rs); NZV16(v); W16(rd, v); return; }
  case 0x66: { const uint16_t v = R16(rd) & R16(rs); NZV16(v); W16(rd, v); return; }
  case 0x68:
    if (lo & 0x80) { const uint8_t v = R8(rd); NZV8(v); Wr8(m_er[ers], v); }
    else { const uint8_t v = Rd8(m_er[ers]); NZV8(v); W8(rd, v); }
    return;
  case 0x69:
    if (lo & 0x80) { const uint16_t v = R16(rd); NZV16(v); Wr16(m_er[ers], v); }
    else { const uint16_t v = Rd16(m_er[ers]); NZV16(v); W16(rd, v); }
    return;
  case 0x6A: case 0x6B:
    Execute6A6B(op);
    return;
  case 0x6C:
    if (lo & 0x80) { const uint8_t v = R8(rd); NZV8(v); m_er[ers] -= 1; Wr8(m_er[ers], v); }
    else { const uint8_t v = Rd8(m_er[ers]); m_er[ers] += 1; NZV8(v); W8(rd, v); }
    m_states += 2;
    return;
  case 0x6D:
    if (lo & 0x80) { const uint16_t v = R16(rd); NZV16(v); m_er[ers] -= 2; Wr16(m_er[ers], v); }
    else { const uint16_t v = Rd16(m_er[ers]); m_er[ers] += 2; NZV16(v); W16(rd, v); }
    m_states += 2;
    return;
  case 0x6E:
  {
    const uint32_t a = m_er[ers] + uint32_t(int32_t(int16_t(Fetch())));
    if (lo & 0x80) { const uint8_t v = R8(rd); NZV8(v); Wr8(a, v); }
    else { const uint8_t v = Rd8(a); NZV8(v); W8(rd, v); }
    return;
  }
  case 0x6F:
  {
    const uint32_t a = m_er[ers] + uint32_t(int32_t(int16_t(Fetch())));
    if (lo & 0x80) { const uint16_t v = R16(rd); NZV16(v); Wr16(a, v); }
    else { const uint16_t v = Rd16(a); NZV16(v); W16(rd, v); }
    return;
  }
  case 0x78:                                                                 // @(d:24,ers)
  {
    const uint16_t op2 = Fetch();
    const uint32_t d = Rd32(m_pc);
    m_pc = Mask(m_pc + 4);
    const uint32_t a = m_er[ers] + d;
    const int r = op2 & 15;
    switch (op2 & 0xFFF0)
    {
    case 0x6A20: { const uint8_t v = Rd8(a); NZV8(v); W8(r, v); break; }
    case 0x6AA0: { const uint8_t v = R8(r); NZV8(v); Wr8(a, v); break; }
    case 0x6B20: { const uint16_t v = Rd16(a); NZV16(v); W16(r, v); break; }
    case 0x6BA0: { const uint16_t v = R16(r); NZV16(v); Wr16(a, v); break; }
    }
    return;
  }
  case 0x79:
  {
    const uint16_t imm = Fetch();
    switch (lo & 0xF0)
    {
    case 0x00: NZV16(imm); W16(rd, imm); break;
    case 0x10: W16(rd, Add<uint16_t>(R16(rd), imm)); break;
    case 0x20: Sub<uint16_t>(R16(rd), imm); break;
    case 0x30: W16(rd, Sub<uint16_t>(R16(rd), imm)); break;
    case 0x40: { const uint16_t v = R16(rd) | imm; NZV16(v); W16(rd, v); break; }
    case 0x50: { const uint16_t v = R16(rd) ^ imm; NZV16(v); W16(rd, v); break; }
    case 0x60: { const uint16_t v = R16(rd) & imm; NZV16(v); W16(rd, v); break; }
    }
    return;
  }
  case 0x7A:
  {
    const uint32_t imm = Fetch32();
    switch (lo & 0xF0)
    {
    case 0x00: NZV32(imm); m_er[erd] = imm; break;
    case 0x10: m_er[erd] = Add<uint32_t>(m_er[erd], imm); break;
    case 0x20: Sub<uint32_t>(m_er[erd], imm); break;
    case 0x30: m_er[erd] = Sub<uint32_t>(m_er[erd], imm); break;
    case 0x40: { const uint32_t v = m_er[erd] | imm; NZV32(v); m_er[erd] = v; break; }
    case 0x50: { const uint32_t v = m_er[erd] ^ imm; NZV32(v); m_er[erd] = v; break; }
    case 0x60: { const uint32_t v = m_er[erd] & imm; NZV32(v); m_er[erd] = v; break; }
    }
    return;
  }
  case 0x7B:                                                                 // eepmov
  {
    Fetch();   // 598F
    if (lo == 0x5C)
    {
      while (R8(12))
      {
        Wr8(m_er[6], Rd8(m_er[5]));
        m_er[5] += 1; m_er[6] += 1;
        W8(12, uint8_t(R8(12) - 1));
      }
    }
    else
    {
      while (R16(4))
      {
        Wr8(m_er[6], Rd8(m_er[5]));
        m_er[5] += 1; m_er[6] += 1;
        W16(4, uint16_t(R16(4) - 1));
      }
    }
    return;
  }
  case 0x7C: case 0x7D: case 0x7E: case 0x7F:
    Execute7C7F(op);
    return;
  default:
    break;
  }

  // the 8-bit immediate and @aa:8 forms
  const int r = hi & 15;
  switch (hi >> 4)
  {
  case 0x2: { const uint8_t v = Rd8(Abs8(lo)); NZV8(v); W8(r, v); return; }
  case 0x3: { const uint8_t v = R8(r); NZV8(v); Wr8(Abs8(lo), v); return; }
  case 0x8: W8(r, Add<uint8_t>(R8(r), lo)); return;
  case 0x9: W8(r, AddX(R8(r), lo)); return;
  case 0xA: Sub<uint8_t>(R8(r), lo); return;
  case 0xB: W8(r, SubX(R8(r), lo)); return;
  case 0xC: { const uint8_t v = R8(r) | lo; NZV8(v); W8(r, v); return; }
  case 0xD: { const uint8_t v = R8(r) ^ lo; NZV8(v); W8(r, v); return; }
  case 0xE: { const uint8_t v = R8(r) & lo; NZV8(v); W8(r, v); return; }
  case 0xF: NZV8(lo); W8(r, lo); return;
  }
  fprintf(stderr, "H8: unknown opcode %04X at %06X\n", op, m_curPC);
}

void CH8::Execute6A6B(uint16_t op)
{
  const int r = op & 15;
  const bool word = (op & 0x0100) != 0;
  uint32_t a;
  switch (op & 0xF0)
  {
  case 0x00: case 0x80: a = Abs16(Fetch()); break;
  case 0x20: case 0xA0: a = Mask(Fetch32()); break;
  default:
    fprintf(stderr, "H8: unknown opcode %04X at %06X\n", op, m_curPC);
    return;
  }
  if (op & 0x80)
  {
    if (word) { const uint16_t v = R16(r); NZV16(v); Wr16(a, v); }
    else { const uint8_t v = R8(r); NZV8(v); Wr8(a, v); }
  }
  else
  {
    if (word) { const uint16_t v = Rd16(a); NZV16(v); W16(r, v); }
    else { const uint8_t v = Rd8(a); NZV8(v); W8(r, v); }
  }
}

// 7C/7D: bit instructions on @erd; 7E/7F: on @aa:8. 7C and 7E only test.
void CH8::Execute7C7F(uint16_t op)
{
  const uint16_t op2 = Fetch();
  const uint8_t hi = uint8_t(op >> 8);
  const uint32_t a = hi <= 0x7D ? m_er[(op >> 4) & 7] : Abs8(uint8_t(op));
  int kind, bit;
  if (!DecodeBit(uint8_t(op2 >> 8), uint8_t(op2), R8((op2 >> 4) & 15), kind, bit))
  {
    fprintf(stderr, "H8: unknown opcode %04X %04X at %06X\n", op, op2, m_curPC);
    return;
  }
  uint8_t v = Rd8(a);
  if (BitOp(kind, bit, v) && (hi & 1))
    Wr8(a, v);
}

void CH8::Execute01(uint16_t op)
{
  switch (op)
  {
  case 0x0100:                                                               // mov.l
  {
    const uint16_t op2 = Fetch();
    const int r = op2 & 7, er = (op2 >> 4) & 7;
    uint32_t a = 0;
    switch (op2 & 0xFF00)
    {
    case 0x6900: a = m_er[er]; break;
    case 0x6B00:
      a = (op2 & 0x20) ? Mask(Fetch32()) : Abs16(Fetch());
      break;
    case 0x6D00:
      if (op2 & 0x80) { m_er[er] -= 4; a = m_er[er]; }
      else { a = m_er[er]; }
      m_states += 2;
      break;
    case 0x6F00: a = m_er[er] + uint32_t(int32_t(int16_t(Fetch()))); break;
    case 0x7800:
    {
      const uint16_t op3 = Fetch();
      const uint32_t d = Fetch32();
      a = m_er[er] + d;
      const int r3 = op3 & 7;
      if (op3 & 0x80) { const uint32_t v = m_er[r3]; NZV32(v); Wr32(a, v); }
      else { const uint32_t v = Rd32(a); NZV32(v); m_er[r3] = v; }
      return;
    }
    default:
      fprintf(stderr, "H8: unknown opcode %04X %04X at %06X\n", op, op2, m_curPC);
      return;
    }
    if (op2 & 0x80) { const uint32_t v = m_er[r]; NZV32(v); Wr32(a, v); }
    else
    {
      const uint32_t v = Rd32(a);
      if ((op2 & 0xFF00) == 0x6D00) m_er[er] += 4;
      NZV32(v);
      m_er[r] = v;
    }
    return;
  }
  case 0x0140:                                                               // ldc/stc.w ccr
  {
    const uint16_t op2 = Fetch();
    const int er = (op2 >> 4) & 7;
    uint32_t a = 0;
    bool postinc = false;
    switch (op2 & 0xFF00)
    {
    case 0x6900: a = m_er[er]; break;
    case 0x6B00: a = (op2 & 0x20) ? Mask(Fetch32()) : Abs16(Fetch()); break;
    case 0x6D00:
      if (op2 & 0x80) { m_er[er] -= 2; a = m_er[er]; }
      else { a = m_er[er]; postinc = true; }
      break;
    case 0x6F00: a = m_er[er] + uint32_t(int32_t(int16_t(Fetch()))); break;
    case 0x7800:
    {
      const uint16_t op3 = Fetch();
      a = m_er[er] + (Fetch32());
      if (op3 & 0x80) Wr16(a, uint16_t(m_ccr << 8));
      else { m_ccr = uint8_t(Rd16(a) >> 8); m_checkIRQ = true; }
      return;
    }
    default:
      fprintf(stderr, "H8: unknown opcode %04X %04X at %06X\n", op, op2, m_curPC);
      return;
    }
    if (op2 & 0x80) Wr16(a, uint16_t(m_ccr << 8));
    else
    {
      m_ccr = uint8_t(Rd16(a) >> 8);
      m_checkIRQ = true;
      if (postinc) m_er[er] += 2;
    }
    return;
  }
  case 0x0180:                                                               // sleep
    m_sleeping = true;
    m_checkIRQ = true;
    return;
  case 0x01C0:                                                               // mulxs
  {
    const uint16_t op2 = Fetch();
    const int rs = (op2 >> 4) & 15, rd = op2 & 15;
    if ((op2 & 0xFF00) == 0x5000)
    {
      const uint16_t v = uint16_t(int16_t(int8_t(R16(rd))) * int16_t(int8_t(R8(rs))));
      m_ccr = uint8_t((m_ccr & ~(F_N | F_Z)) | (v & 0x8000 ? F_N : 0) | (v ? 0 : F_Z));
      W16(rd, v);
      m_states += 22;
    }
    else if ((op2 & 0xFF00) == 0x5200)
    {
      const uint32_t v = uint32_t(int32_t(int16_t(m_er[rd & 7])) * int32_t(int16_t(R16(rs))));
      m_ccr = uint8_t((m_ccr & ~(F_N | F_Z)) | (v & 0x80000000 ? F_N : 0) | (v ? 0 : F_Z));
      m_er[rd & 7] = v;
      m_states += 38;
    }
    return;
  }
  case 0x01D0:                                                               // divxs
  {
    const uint16_t op2 = Fetch();
    const int rs = (op2 >> 4) & 15, rd = op2 & 15;
    m_ccr &= ~(F_Z | F_N);
    if ((op2 & 0xFF00) == 0x5100)
    {
      m_states += 22;
      const int32_t p = int16_t(R16(rd)), d = int8_t(R8(rs));
      if (!d) m_ccr |= F_Z;
      else
      {
        const int32_t q = p / d, r = p % d;
        if (q < 0) m_ccr |= F_N;
        W16(rd, uint16_t((q & 0xFF) | ((r & 0xFF) << 8)));
      }
    }
    else if ((op2 & 0xFF00) == 0x5300)
    {
      m_states += 38;
      const int64_t p = int32_t(m_er[rd & 7]), d = int16_t(R16(rs));
      if (!d) m_ccr |= F_Z;
      else
      {
        const int64_t q = p / d, r = p % d;
        if (q < 0) m_ccr |= F_N;
        m_er[rd & 7] = uint32_t((q & 0xFFFF) | ((r & 0xFFFF) << 16));
      }
    }
    return;
  }
  case 0x01F0:                                                               // or/xor/and.l ers,erd
  {
    const uint16_t op2 = Fetch();
    const int ers = (op2 >> 4) & 7, erd = op2 & 7;
    uint32_t v;
    switch (op2 & 0xFF00)
    {
    case 0x6400: v = m_er[erd] | m_er[ers]; break;
    case 0x6500: v = m_er[erd] ^ m_er[ers]; break;
    case 0x6600: v = m_er[erd] & m_er[ers]; break;
    default:
      fprintf(stderr, "H8: unknown opcode %04X %04X at %06X\n", op, op2, m_curPC);
      return;
    }
    NZV32(v);
    m_er[erd] = v;
    return;
  }
  default:
    fprintf(stderr, "H8: unknown opcode %04X at %06X\n", op, m_curPC);
    return;
  }
}

void CH8::SaveState(CBlockFile *file, const char *name)
{
  file->NewBlock(name, __FILE__);
  file->Write(m_er, sizeof(m_er));
  file->Write(&m_pc, sizeof(m_pc));
  file->Write(&m_ccr, sizeof(m_ccr));
  file->Write(&m_sleeping, sizeof(m_sleeping));
}

void CH8::LoadState(CBlockFile *file, const char *name)
{
  if (file->FindBlock(name) != Result::OKAY)
  {
    fprintf(stderr, "Unable to load %s state. Save state file is corrupt.\n", name);
    return;
  }
  file->Read(m_er, sizeof(m_er));
  file->Read(&m_pc, sizeof(m_pc));
  file->Read(&m_ccr, sizeof(m_ccr));
  file->Read(&m_sleeping, sizeof(m_sleeping));
  m_checkIRQ = true;
}
