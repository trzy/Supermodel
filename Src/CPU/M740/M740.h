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
 * M740.h
 *
 * Mitsubishi M37450, an M740 family (6502 relative) microcontroller, as Namco
 * uses it for the C68 I/O MCU. Based on MAME's cpu/m6502/m740.cpp and
 * om740.lst (Olivier Galibert) and m3745x.cpp (R. Belmont, Olivier Galibert),
 * BSD-3-Clause.
 *
 * A hand-written interpreter that follows MAME's micro-ops access by access:
 * every memory access (dummy reads included, which are real reads as in
 * MAME) is one cycle, and the opcode fetch of the next instruction (MAME's
 * prefetch) ends each instruction. Interrupts are sampled before each access
 * but the prefetch, and are taken at the prefetch if the I flag is clear then
 * (CLI, SEI and PLP change I after it, as on the 6502).
 *
 * Clock: MAME's m3745x divides its input clock by 4 (execute_clocks_to_cycles
 * is clocks / 4), and a cycle is one memory access. Run() counts these
 * cycles. The C68 on Namco System 21 has an 8.192 MHz input clock (49.152
 * MHz / 6), so give Run() 2,048,000 cycles per second.
 *
 * The core owns what m3745x maps inside the chip: RAM at 0000-00BF and
 * 0100-01FF, the ports (P3 D6, P3 direction D7, P4 D8, P5 DA, P5 direction DB,
 * P6 DC, P6 direction DD; P4 has no direction register and reads as input),
 * the A/D converter (data E2, control E3; a conversion takes 50 cycles) and
 * the interrupt registers (request 1 FC, request 2 FD, control 1 FE, control 2
 * FF). The rest of 00C0-00FF reads 0 and ignores writes, as MAME's unmapped
 * space. Everything from 0200 up goes to the bus. Timers 1-3 and the serial
 * port are not emulated (MAME doesn't either).
 *
 * Interrupts, as m3745x maps them on m740's lines (a lower vector address is
 * served first): INT1 (request 1 bit 2) vector FFF8, INT2 (bit 3) FFF6, INT3
 * (bit 4) FFF4, serial receive (request 2 bit 3) FFE6, serial transmit (bit 4)
 * FFE4, A/D done (bit 5) FFE2. The input lines set and clear the request bits
 * directly; taking an interrupt does not clear them (as in MAME). BRK uses the
 * vector of the last interrupt that was pending (FFFC after reset).
 */

#ifndef INCLUDED_M740_H
#define INCLUDED_M740_H

#include "BlockFile.h"
#include <cstdint>

class IM740Bus
{
public:
  virtual uint8_t Read(uint16_t addr) = 0;               // everything that isn't the chip's internal RAM or its special function registers (the C68's map: 2000 DSW, 3000-3003 DI0-3, 5000-57ff the DPRAM, 6000-6fff VBL acknowledge on read, 8000-ffff the internal ROM, which the owner serves)
  virtual void Write(uint16_t addr, uint8_t data) = 0;
  virtual uint8_t PortRead(int port) = 0;               // the M37450's ports (MAME's read_p<N>: 3..6), what the pins read
  virtual void PortWrite(int port, uint8_t data) = 0;   // MAME's write_p<N>
  virtual uint8_t ADRead(int channel) = 0;              // MAME's read_ad<N>, 0..7
  virtual ~IM740Bus() {}
};

class CM740
{
public:
  // Input lines, as MAME's M3745X_INT1_LINE..M3745X_INT3_LINE
  enum Line { INT1 = 0, INT2 = 1, INT3 = 2 };

  void Init(IM740Bus *bus);
  void Reset();
  int Run(int cycles);                  // runs at least `cycles` CPU cycles (whole instructions); returns the cycles used
                                        // (all of them when it waits in WIT/STP with nothing to wake it, or is jammed)
  void SetInputLine(int line, bool asserted);
  uint16_t GetPC() const;               // the address of the next instruction
  bool IsJammed() const { return m_state == State::Jammed; }   // ran an undefined opcode (MAME's kil_non): only Reset() gets out
  uint16_t GetJamPC() const { return m_jamPC; }               // where that opcode was
  bool IsWaiting() const { return m_state == State::Waiting; } // in WIT or STP
  void SaveState(CBlockFile *file, const char *name);
  void LoadState(CBlockFile *file, const char *name);

private:
  enum class State : uint8_t { Running, Waiting, Jammed };

  enum : uint8_t
  {
    F_N = 0x80, F_V = 0x40, F_T = 0x20, F_B = 0x10, F_D = 0x08, F_I = 0x04, F_Z = 0x02, F_C = 0x01
  };

  // memory
  uint8_t ReadMem(uint16_t addr);
  void WriteMem(uint16_t addr, uint8_t data);
  uint8_t ReadSFR(uint8_t addr);
  void WriteSFR(uint8_t addr, uint8_t data);
  // one cycle: an A/D conversion that has ended by now is seen by this access
  void Tick() { if (m_adcBusy && m_totalCycles + m_cycles >= m_adcEnd) AdcComplete(); m_cycles++; }
  uint8_t Rd(uint16_t addr) { if (m_adcBusy) Tick(); else m_cycles++; m_irqSampled = m_irqState; return ReadMem(addr); }
  void Wr(uint16_t addr, uint8_t data) { if (m_adcBusy) Tick(); else m_cycles++; m_irqSampled = m_irqState; WriteMem(addr, data); }
  uint8_t Arg() { return Rd(m_pc); }    // MAME's read_pc()
  uint8_t ArgInc() { return Rd(m_pc++); }
  void Prefetch();

  // addressing (MAME's access patterns)
  uint16_t EA(int mode, bool zpxReadsZp = false);
  uint8_t Operand(int mode, bool zpxReadsZp = false);
  void Branch(bool taken);
  void PushPC(uint16_t pc);

  // ALU
  void SetNZ(uint8_t v);
  void Adc(uint8_t &acc, uint8_t val);
  void Sbc(uint8_t &acc, uint8_t val);
  void Cmp(uint8_t a, uint8_t b);
  uint8_t Asl(uint8_t v);
  uint8_t Lsr(uint8_t v);
  uint8_t Rol(uint8_t v);
  uint8_t Ror(uint8_t v);

  void Step();
  void ResetSequence();
  void Interrupt(bool hardware);
  void AdcComplete();
  void RecalcIrqs();
  void SetIrqLine(int line, bool asserted);
  uint8_t ReadPort(int n);

  IM740Bus *m_bus = nullptr;
  int m_cycles = 0;                     // cycles used in this Run()
  int64_t m_totalCycles = 0;            // cycles before this Run()

  // CPU
  uint16_t m_pc = 0, m_sp = 0x100;
  uint8_t m_a = 0, m_x = 0x80, m_y = 0, m_p = 0x36;
  uint8_t m_ir = 0;                     // the prefetched opcode
  bool m_tMode = false;                 // MAME's m_inst_state_base: the T flag as the decoder sees it
  bool m_irqTaken = false;
  bool m_irqSampled = false;
  bool m_irqState = false;              // m740's m_irq_state: any interrupt line asserted
  bool m_resetPending = true;
  State m_state = State::Running;
  uint16_t m_jamPC = 0;
  uint32_t m_irqMultiplex = 0;          // m740's lines
  uint16_t m_irqVector = 0xfffc;

  // M37450 internals
  uint8_t m_ram[0x200] = {};
  uint8_t m_ports[4] = {}, m_ddrs[4] = {};
  uint8_t m_intreq1 = 0, m_intreq2 = 0, m_intctrl1 = 0, m_intctrl2 = 0;
  uint8_t m_adctrl = 0;
  uint16_t m_lastAllInts = 0;
  bool m_adcBusy = false;               // a conversion is running
  int64_t m_adcEnd = 0;                 // the cycle (counted as m_totalCycles) whose access first sees it done
};

#endif // INCLUDED_M740_H
