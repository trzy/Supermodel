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
 * HD63705.h
 *
 * Hitachi HD63705Z0, a 6805 family microcontroller with a 16-bit address bus,
 * as Namco uses it for the C65 I/O MCU (System 2, System 21's Winning Run).
 * Based on MAME's cpu/m6805/m6805.cpp, 6805ops.hxx and hd6305.cpp (Aaron
 * Giles, Vas Crabb, Olivier Galibert; BSD-3-Clause).
 *
 * As MAME's hd63705z0_device: the HMOS instruction set (MUL added: the chip
 * has it, MAME's table doesn't), MAME's HD63705 cycle counts, the stack at
 * 0100-017F, the vectors at the top of the internal ROM (reset at FFFE, from
 * the external ROM). An interrupt costs 11 cycles.
 *
 * The core owns the internal RAM (0040-01BF) and the internal ROM (01C0-1FFF);
 * everything else, the chip's registers at 0000-003F included, goes to the bus
 * (MAME doesn't emulate the HD63705's own ports, timers or serial port: the
 * owner's map serves those addresses).
 *
 * Run() counts the CPU's cycles: the input clock / 4 (MAME's
 * execute_clocks_to_cycles). The C65's input clock is 2.048 MHz (49.152 MHz /
 * 24), so give it 512,000 cycles per second.
 *
 * Interrupts are latched when a line is asserted and served, highest priority
 * first, when the I flag is clear: IRQ1 (FFF8), IRQ2 (1FEC), the A/D converter
 * (1FEA), timers 1-3 (1FF6, 1FF4, 1FF2), PCI (1FF0), SCI (1FEE). NMI (1FFC)
 * isn't masked. A line set with HOLD is released when an interrupt is taken
 * (MAME's HOLD_LINE).
 */

#ifndef INCLUDED_HD63705_H
#define INCLUDED_HD63705_H

#include <cstdint>

class CBlockFile;

class IHD63705Bus
{
public:
  virtual uint8_t Read(uint16_t addr) = 0;              // 0000-003F and 2000-FFFF
  virtual void Write(uint16_t addr, uint8_t data) = 0;
  virtual ~IHD63705Bus() {}
};

class CHD63705
{
public:
  // MAME's HD63705_INT_* line numbers
  enum Line { IRQ1 = 0, IRQ2 = 1, TIMER1 = 2, TIMER2 = 3, TIMER3 = 4, PCI = 5, SCI = 6, ADCONV = 7, NMI = 8 };
  enum LineState { CLEAR, ASSERT, HOLD };

  // internalROM: the 8 KB mask ROM (0000-1FFF; the part from 01C0 is used),
  // not copied
  void Init(IHD63705Bus *bus, const uint8_t *internalROM);
  void Reset();
  int Run(int cycles);                  // whole instructions; returns the cycles used
  void SetInputLine(int line, LineState state);
  void PulseInputLine(int line);        // asserted and released (MAME's pulse_input_line)
  uint16_t GetPC() const { return m_pc; }
  void SaveState(CBlockFile *file, const char *name);
  void LoadState(CBlockFile *file, const char *name);

private:
  enum : uint8_t { CFLAG = 0x01, ZFLAG = 0x02, NFLAG = 0x04, IFLAG = 0x08, HFLAG = 0x10 };
  static constexpr uint16_t SP_MASK = 0x017F, SP_FLOOR = 0x0100;

  uint8_t Rd(uint16_t addr);
  void Wr(uint16_t addr, uint8_t data);
  uint8_t Imm() { return Rd(m_pc++); }
  uint16_t Imm16() { const uint8_t h = Imm(); return uint16_t(h << 8 | Imm()); }
  uint16_t Rd16(uint16_t addr) { return uint16_t(Rd(addr) << 8 | Rd(uint16_t(addr + 1))); }
  void Push(uint8_t v);
  uint8_t Pull();
  void PushPC() { Push(uint8_t(m_pc)); Push(uint8_t(m_pc >> 8)); }
  void PullPC() { const uint8_t h = Pull(); m_pc = uint16_t(h << 8 | Pull()); }
  void SetNZ(uint8_t v) { m_cc = uint8_t((m_cc & ~(NFLAG | ZFLAG)) | ((v & 0x80) >> 5) | (v ? 0 : ZFLAG)); }
  void SetNZC(uint16_t r) { SetNZ(uint8_t(r)); m_cc = uint8_t((m_cc & ~CFLAG) | ((r >> 8) & 1)); }
  void Interrupt();
  void Step();

  IHD63705Bus *m_bus = nullptr;
  const uint8_t *m_rom = nullptr;
  int m_cycles = 0;

  uint16_t m_pc = 0, m_s = SP_MASK;
  uint8_t m_a = 0, m_x = 0, m_cc = 0;
  uint16_t m_pending = 0;
  uint8_t m_lineState[9] = {};
  uint8_t m_ram[0x180] = {};            // 0040-01BF
};

#endif  // INCLUDED_HD63705_H
