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
 * MB90611A.h
 *
 * The Fujitsu MB90611A: an F2MC-16F CPU with 1 KB of RAM, three UARTs, two
 * 16-bit reload timers, an A/D converter, two pulse generators, a timebase
 * timer with a watchdog, and I/O ports 1-10. Its program is outside the chip.
 * Register map and interrupt vectors from MAME's cpu/f2mc16/mb90610a.cpp and
 * the f2mc16_* devices (smf; BSD-3-Clause).
 *
 * A pulse generator is its duty cycle only: the host gets it when it changes.
 *
 * Not emulated: the pulse generators' counting and interrupts, the external
 * interrupt pins, the reload timers' TIN pins, and the UARTs' synchronous mode
 * and external clock. The registers for the external bus hold nothing.
 */

#ifndef INCLUDED_MB90611A_H
#define INCLUDED_MB90611A_H

#include "F2MC16.h"
#include <cstddef>

class IMB90611AHost
{
public:
  // memory outside the chip, but for the program
  virtual uint8_t ExtRead8(uint32_t addr) = 0;
  virtual void ExtWrite8(uint32_t addr, uint8_t data) = 0;
  // ports 1-10: the pins' levels, and what is driven (an input's bit is 1)
  virtual uint8_t PortRead(int port) = 0;
  virtual void PortWrite(int port, uint8_t data) = 0;
  virtual void UARTTransmit(int ch, uint8_t data) = 0;   // a byte has been sent
  virtual uint16_t ADCInput(int ch) = 0;                 // 10 bits
  virtual void PPGOutput(int ch, uint32_t duty) = 0;     // the time high, of 2^32
  virtual ~IMB90611AHost() {}
};

class CMB90611A : public IF2MC16Bus
{
public:
  // The program is at the top of the address space
  void Init(IMB90611AHost *host, const uint8_t *rom, size_t romSize);
  void Reset();
  void Run(int oscillations);               // cycles of the clock input
  void UARTReceive(int ch, uint8_t data);
  CF2MC16 &CPU() { return m_cpu; }

  void SaveState(CBlockFile *file, const char *name);
  void LoadState(CBlockFile *file, const char *name);

  // IF2MC16Bus
  uint8_t Read8(uint32_t addr) override;
  uint16_t Read16(uint32_t addr) override;
  void Write8(uint32_t addr, uint8_t data) override;
  void Write16(uint32_t addr, uint16_t data) override;
  uint8_t AcknowledgeIRQ() override;

private:
  struct SPort
  {
    uint8_t pdr = 0xFF;
    uint8_t ddr = 0;        // (port 6: which pins are analog)
    uint8_t output = 0;
  };

  struct SUART
  {
    uint8_t smr = 0;
    uint8_t scr = 0;
    uint8_t sidr = 0;
    uint8_t sodr = 0;
    uint8_t ssr = 0;
    uint8_t cdcr = 0;
    uint8_t shift = 0;      // the byte being sent
    int32_t left = 0;       // machine cycles until it has gone (0: none)
  };

  struct SReloadTimer
  {
    uint16_t tmcsr = 0;
    uint16_t tmrlr = 0;
    uint16_t count = 0;
    bool running = false;
    bool half = false;      // its output, turned over by each underflow
    int32_t prescale = 0;
  };

  struct SADC
  {
    uint16_t adcs = 0;
    uint16_t adcr = 0;
    int32_t channel = -1;
    int32_t left = 0;       // machine cycles until the conversion is done (0: none)
  };

  static constexpr int NUM_PORTS = 10;
  static constexpr int NUM_UARTS = 3;
  static constexpr int NUM_TIMERS = 2;
  static constexpr int NUM_PPGS = 2;

  uint8_t RegRead8(uint8_t r);
  void RegWrite8(uint8_t r, uint8_t data);
  uint8_t PortValue(int number);
  void PortChanged(int number, bool always = false);

  static int UARTAt(uint8_t r);
  uint8_t UARTRead(int ch, int reg);
  void UARTWrite(int ch, int reg, uint8_t data);
  int UARTBitCycles(const SUART &u) const;
  void UARTStart(SUART &u);
  void UARTChanged(int ch);

  void TimerChanged(int n);
  void TimerUnderflow(int n);
  int TimerDivider(const SReloadTimer &t) const;

  void ADCTrigger();
  void ADCConverted();
  void ADCChanged();

  void PPGChanged();

  void TimebaseChanged();
  void AdvanceTimebase(int oscillations);
  void Advance(int cycles);

  void SetIRQ(int vector, bool state);
  void UpdateIRQ();

  IMB90611AHost *m_host = nullptr;
  const uint8_t *m_rom = nullptr;
  uint32_t m_romBase = 0;
  CF2MC16 m_cpu;
  uint8_t m_ram[0x400] = {};                // 0100-04FF

  SPort m_port[NUM_PORTS + 1];              // 1-10 (0 unused)
  SUART m_uart[NUM_UARTS];
  SReloadTimer m_timer[NUM_TIMERS];
  SADC m_adc;

  // the pulse generators
  uint8_t m_ppgc[NUM_PPGS] = {};
  uint8_t m_prll[NUM_PPGS] = {};
  uint8_t m_prlh[NUM_PPGS] = {};
  uint32_t m_duty[NUM_PPGS] = {};

  // the clock, the timebase timer and the watchdog
  uint8_t m_ckscr = 0;
  uint8_t m_lpmcr = 0;
  uint8_t m_tbtc = 0;
  uint8_t m_wdtc = 0;
  bool m_watchdogOn = false;
  uint8_t m_watchdogInterval = 0;
  uint8_t m_watchdogCount = 0;
  uint32_t m_timebase = 0;                  // counts the clock input
  int32_t m_cyclesOwed = 0;                 // machine cycles, below 0 if the last instruction ran over
  int32_t m_oscillationPart = 0;            // machine cycles not yet a whole one of the clock input
  bool m_sleep = false;
  bool m_resetRequest = false;

  // the interrupt controller: a bit for each vector from FIRST_VECTOR
  static constexpr int FIRST_VECTOR = 0x0B;
  uint8_t m_icr[16] = {};
  uint8_t m_ics[16] = {};
  uint32_t m_irqs = 0;
  uint8_t m_activeIRQ = 0;
  uint8_t m_dirr = 0;
  uint8_t m_enir = 0;

  uint8_t m_cs[8] = {};                     // the chip select registers
};

#endif  // INCLUDED_MB90611A_H
