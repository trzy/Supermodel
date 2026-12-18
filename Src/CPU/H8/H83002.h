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
 * H83002.h
 *
 * The Hitachi H8/3002: an H8/300H in advanced mode with 512 bytes of RAM, an
 * interrupt controller, a 5-channel 16-bit timer, 2 serial ports, an A/D
 * converter and I/O ports. Register map and interrupt vectors from MAME's
 * cpu/h8/h83002.cpp and h8_intc.cpp (Olivier Galibert; BSD-3-Clause).
 *
 * Not emulated: the DMA controller, the watchdog's counting and the refresh
 * controller (their registers only hold what is written).
 */

#ifndef INCLUDED_H83002_H
#define INCLUDED_H83002_H

#include "H8.h"
#include "H8Periph.h"

class IH83002Host : public IH8SCIHost, public IH8ADCHost
{
public:
  // external memory (24-bit addresses; 16-bit accesses are even)
  virtual uint8_t ExtRead8(uint32_t addr) = 0;
  virtual uint16_t ExtRead16(uint32_t addr) = 0;
  virtual void ExtWrite8(uint32_t addr, uint8_t data) = 0;
  virtual void ExtWrite16(uint32_t addr, uint16_t data) = 0;
  // ports 4, 6, 7, 8, 9, 0xA, 0xB: the pins' levels, and what is driven
  virtual uint8_t PortRead(int port) = 0;
  virtual void PortWrite(int port, uint8_t data, uint8_t ddr) = 0;
};

class CH83002 : public IH8Bus
{
public:
  static constexpr int NMI = 7;

  void Init(IH83002Host *host);
  void Reset();
  int Run(int states);
  void SetIRQ(int line, bool asserted);   // IRQ0-5 pins (asserted = low)
  void ADTrigger() { m_adc.Trigger(); m_cpu.RequestIRQ(); }
  void SCIReceive(int ch, uint8_t data) { m_sci[ch].Receive(data); m_cpu.RequestIRQ(); }
  void SetSCIExternalClock(int ch, double statesPerClock) { m_sci[ch].SetExternalClock(statesPerClock); }
  CH8 &CPU() { return m_cpu; }
  // during Run(): the states run so far by it (to the last 64-state slice)
  int Elapsed() const { return m_elapsed; }

  void SaveState(CBlockFile *file, const char *name);
  void LoadState(CBlockFile *file, const char *name);

  // IH8Bus
  uint8_t Read8(uint32_t addr) override;
  uint16_t Read16(uint32_t addr) override;
  void Write8(uint32_t addr, uint8_t data) override;
  void Write16(uint32_t addr, uint16_t data) override;
  int PendingIRQ(uint8_t ccr) override;
  void IRQTaken(int vector) override;
  uint8_t ExceptionMask() override { return (m_syscr & 0x08) ? CH8::F_I : uint8_t(CH8::F_I | CH8::F_UI); }

  // logging of the registers the program uses (tests)
  int m_logRegs = 0;

private:
  uint8_t RegRead8(uint32_t a);
  void RegWrite8(uint32_t a, uint8_t data);
  SH8Port *Port(uint32_t a, bool &isDDR);
  uint8_t PortValue(int index);
  void PortChanged(int index);
  bool Requested(int vector) const;
  int Priority(int vector) const;

  IH83002Host *m_host = nullptr;
  int m_elapsed = 0;
  CH8 m_cpu;
  uint8_t m_ram[0x200] = {};

  // interrupt controller
  uint8_t m_iscr = 0, m_ier = 0, m_isr = 0, m_icra = 0, m_icrb = 0, m_isrRead = 0;
  uint8_t m_irqPins = 0;    // asserted lines
  uint8_t m_syscr = 0x09;

  CH8SCI m_sci[2];
  CH8Timer16 m_timer[5];
  uint8_t m_tstr = 0xE0, m_tsnc = 0xE0, m_tmdr = 0x98, m_tfcr = 0xC0, m_toer = 0xFF, m_tocr = 0xFF;
  CH8ADC m_adc;

  // ports 4, 6, 7, 8, 9, A, B
  SH8Port m_port[7];
  uint8_t m_p4pcr = 0;
  uint16_t m_lastOut[7] = {};

  uint8_t m_other[0x100] = {};   // the registers that only hold what is written (DMA, watchdog, refresh, bus)
};

#endif  // INCLUDED_H83002_H
