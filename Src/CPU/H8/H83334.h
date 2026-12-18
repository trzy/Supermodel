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
 * H83334.h
 *
 * The Hitachi H8/3334: an H8/300 (16-bit addresses) with 1 KB of RAM, two
 * 8-bit timers, two serial ports, an A/D converter and I/O ports 1-9.
 * Register map and interrupt vectors from MAME's cpu/h8/h83337.cpp (Olivier
 * Galibert; BSD-3-Clause).
 *
 * The H8/300's instructions are a subset of the H8/300H's, with the same
 * encodings, so the CH8 core runs it in normal mode.
 *
 * The 16-bit free-running timer counts (FRC, with the compare match flags)
 * but has no interrupts, captures or outputs.
 *
 * Not emulated: the watchdog's counting and the IRQ0-7 pins (their
 * registers only hold what is written).
 */

#ifndef INCLUDED_H83334_H
#define INCLUDED_H83334_H

#include "H8.h"
#include "H8Periph.h"

class IH83334Host : public IH8SCIHost, public IH8ADCHost
{
public:
  // memory outside the chip's RAM and registers (the program ROM as well)
  virtual uint8_t ExtRead8(uint16_t addr) = 0;
  virtual void ExtWrite8(uint16_t addr, uint8_t data) = 0;
  // ports 1-9: the pins' levels, and what is driven
  virtual uint8_t PortRead(int port) = 0;
  virtual void PortWrite(int port, uint8_t data, uint8_t ddr) = 0;
};

class CH83334 : public IH8Bus
{
public:
  void Init(IH83334Host *host);
  void Reset();
  int Run(int states);
  void SCIReceive(int ch, uint8_t data) { m_sci[ch].Receive(data); m_cpu.RequestIRQ(); }
  CH8 &CPU() { return m_cpu; }

  void SaveState(CBlockFile *file, const char *name);
  void LoadState(CBlockFile *file, const char *name);

  // IH8Bus
  uint8_t Read8(uint32_t addr) override;
  uint16_t Read16(uint32_t addr) override;
  void Write8(uint32_t addr, uint8_t data) override;
  void Write16(uint32_t addr, uint16_t data) override;
  int PendingIRQ(uint8_t ccr) override;
  void IRQTaken(int vector) override {}

  int m_logRegs = 0;

private:
  uint8_t RegRead8(uint8_t r);
  void RegWrite8(uint8_t r, uint8_t data);
  SH8Port *Port(uint8_t r, bool &isDDR, int &number);
  uint8_t PortValue(int number);
  void PortChanged(int number);
  bool Requested(int vector) const;

  IH83334Host *m_host = nullptr;
  CH8 m_cpu;
  uint8_t m_ram[0x400] = {};          // FB80-FF7F

  CH8SCI m_sci[2];
  CH8Timer8 m_timer8[2];
  CH8ADC m_adc;
  SH8Port m_port[10];                 // 1-9 (0 unused)
  uint16_t m_lastOut[10] = {};
  uint8_t m_stcr = 0, m_syscr = 0x09, m_iscr = 0, m_ier = 0;
  // the free-running timer: FRC, OCRA/B, the byte latch, TCSR, TCR, TOCR
  uint16_t m_frc = 0, m_ocr[2] = { 0xFFFF, 0xFFFF };
  uint8_t m_frtTemp = 0, m_frtTCSR = 0, m_frtTCSRRead = 0, m_frtTCR = 0, m_frtTOCR = 0xE0;
  uint32_t m_frtPrescale = 0;
  void AdvanceFRT(int states);

  uint8_t m_other[0x80] = {};         // FF80-FFFF: the registers that only hold what is written
};

#endif  // INCLUDED_H83334_H
