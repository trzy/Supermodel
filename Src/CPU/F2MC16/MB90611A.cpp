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
 * MB90611A.cpp
 *
 * The Fujitsu MB90611A. See MB90611A.h.
 */

#include "MB90611A.h"
#include "BlockFile.h"
#include <algorithm>
#include <cstring>
#include <string>

namespace
{
  // The interrupt vectors
  enum
  {
    VECTOR_TIMER0 = 0x1D,   // (and reload timer 1 on the next)
    VECTOR_ADC = 0x1F,
    VECTOR_TIMEBASE = 0x22,
    VECTOR_DELAYED = 0x2A
  };
  constexpr int kUARTReceiveVector[3] = { 0x27, 0x25, 0x23 };
  constexpr int kUARTTransmitVector[3] = { 0x18, 0x1A, 0x21 };

  // The bits that each port has
  constexpr uint8_t kPortMask[11] = { 0, 0xFF, 0xFF, 0xFF, 0xFF, 0x3F, 0xFF, 0x7F, 0x7F, 0x3F, 0xFE };
  constexpr int kAnalogPort = 6;

  enum : uint8_t   // UART: SMR, SCR, SSR
  {
    SMR_SOE = 0x01,
    SCR_PEN = 0x80,
    SCR_SBL = 0x20,
    SCR_CL = 0x10,
    SCR_REC = 0x04,
    SCR_RXE = 0x02,
    SCR_TXE = 0x01,
    SSR_ERRORS = 0xE0,
    SSR_ORE = 0x40,
    SSR_RDRF = 0x10,
    SSR_TDRE = 0x08,
    SSR_RIE = 0x02,
    SSR_TIE = 0x01
  };

  enum : uint16_t   // reload timer: TMCSR
  {
    TMCSR_MASK = 0x0FFF,
    TMCSR_RELD = 0x10,
    TMCSR_INTE = 0x08,
    TMCSR_UF = 0x04,
    TMCSR_CNTE = 0x02,
    TMCSR_TRG = 0x01
  };

  enum : uint16_t   // A/D converter: ADCS, ADCR
  {
    ADCS_BUSY = 0x8000,
    ADCS_INT = 0x4000,
    ADCS_INTE = 0x2000,
    ADCS_PAUS = 0x1000,
    ADCS_STS_TIMER = 0x0800,
    ADCS_STRT = 0x0200,
    ADCR_S10 = 0x8000
  };
  constexpr int kConversionCycles = 98;

  enum : uint8_t   // pulse generator: PPGC
  {
    PPGC_PEN = 0x80,
    PPGC_POE = 0x20,
    PPGC_PUF = 0x08
  };

  enum : uint8_t   // clock and timebase: CKSCR, LPMCR, TBTC, WDTC
  {
    CKSCR_MCM = 0x40,
    CKSCR_MCS = 0x04,
    LPMCR_STP = 0x80,
    LPMCR_SLP = 0x40,
    LPMCR_RST = 0x10,
    TBTC_TBIE = 0x10,
    TBTC_TBOF = 0x08,
    TBTC_TBR = 0x04,
    WDTC_PONR = 0x80,
    WDTC_WRST = 0x20,
    WDTC_SRST = 0x08,
    WDTC_WTE = 0x04
  };
  constexpr int kTimebaseBits[4] = { 12, 14, 16, 19 };
  constexpr int kWatchdogIntervals = 4;

  enum : uint8_t   // interrupt controller: ICR, the EI2OS descriptor's ISCS
  {
    ICR_IL = 0x07,
    ICR_ISE = 0x08,
    ICR_S = 0x30,
    ICR_S_COUNT = 0x10,
    ICR_S_REQUEST = 0x30,
    ISCS_IF = 0x10,
    ISCS_BW = 0x08,
    ISCS_BF = 0x04,
    ISCS_DIR = 0x02,
    ISCS_SE = 0x01
  };
}

void CMB90611A::Init(IMB90611AHost *host, const uint8_t *rom, size_t romSize)
{
  m_host = host;
  m_rom = rom;
  m_romBase = 0x1000000 - uint32_t(romSize);
  m_cpu.Init(this);
  std::memset(m_ram, 0, sizeof(m_ram));
  m_wdtc = WDTC_PONR;
}

void CMB90611A::Reset()
{
  for (int i = 1; i <= NUM_PORTS; i++)
  {
    m_port[i].ddr = i == kAnalogPort ? 0xFF : 0;
    if (i == kAnalogPort)
      m_port[i].pdr = 0xFF;
  }
  for (SUART &u: m_uart)
  {
    u = SUART();
    u.scr = SCR_REC;
    u.ssr = SSR_TDRE;
    u.cdcr = 0x0F;
  }
  for (SReloadTimer &t: m_timer)
    t = SReloadTimer();
  m_adc = SADC();
  for (int i = 0; i < NUM_PPGS; i++)
    m_ppgc[i] = 0x01;
  m_ckscr = 0xFC;
  m_lpmcr = 0x19;
  m_tbtc = 0x80 | TBTC_TBR;
  m_wdtc |= WDTC_WTE | 0x03;
  m_watchdogOn = false;
  m_watchdogCount = 0;
  m_timebase = 0;
  m_cyclesOwed = 0;
  m_oscillationPart = 0;
  m_sleep = false;
  m_resetRequest = false;
  std::memset(m_icr, ICR_IL, sizeof(m_icr));
  std::memset(m_ics, 0, sizeof(m_ics));
  m_irqs = 0;
  m_activeIRQ = 0;
  m_dirr = 0;
  m_enir = 0;
  for (int i = 1; i <= NUM_PORTS; i++)
    PortChanged(i, true);
  PPGChanged();
  UpdateIRQ();
  m_cpu.Reset();
}

// The machine clock is the clock input, or 1 to 4 times it with the PLL on
void CMB90611A::Run(int oscillations)
{
  auto multiplier = [this]()
  {
    return (m_ckscr & CKSCR_MCS) ? 1 : (m_ckscr & 3) + 1;
  };

  int scale = multiplier();
  m_cyclesOwed += oscillations * scale;
  while (m_cyclesOwed > 0)
  {
    int cycles = 1;
    if (m_sleep)
      m_sleep = m_cpu.IRQLevel() == 7;
    else
      cycles = m_cpu.Step();
    m_cyclesOwed -= cycles;
    Advance(cycles);

    m_oscillationPart += cycles;
    if (m_oscillationPart >= scale)
    {
      AdvanceTimebase(m_oscillationPart / scale);
      m_oscillationPart %= scale;
    }

    if (m_resetRequest)
    {
      const int owed = m_cyclesOwed / scale;
      Reset();
      m_cyclesOwed = owed;
      scale = 1;
    }
    else if (const int now = multiplier(); now != scale)
    {
      m_cyclesOwed = m_cyclesOwed * now / scale;
      m_oscillationPart = 0;
      scale = now;
    }
  }
}

void CMB90611A::Advance(int cycles)
{
  for (int i = 0; i < NUM_UARTS; i++)
  {
    SUART &u = m_uart[i];
    if (!u.left)
      continue;
    u.left -= cycles;
    if (u.left <= 0)
    {
      const int over = -u.left;
      const uint8_t data = u.shift;
      u.left = 0;
      if (!(u.ssr & SSR_TDRE))
      {
        UARTStart(u);
        u.left = std::max(u.left - over, 1);
      }
      if (u.smr & SMR_SOE)
        m_host->UARTTransmit(i, data);
      UARTChanged(i);
    }
  }

  for (int i = 0; i < NUM_TIMERS; i++)
  {
    SReloadTimer &t = m_timer[i];
    const int divider = t.running ? TimerDivider(t) : 0;
    if (!divider)
      continue;
    t.prescale += cycles;
    while (t.prescale >= divider)
    {
      t.prescale -= divider;
      if (t.count-- == 0)
        TimerUnderflow(i);
      if (!t.running)
      {
        t.prescale = 0;
        break;
      }
    }
  }

  if (m_adc.left)
  {
    m_adc.left -= cycles;
    if (m_adc.left <= 0)
    {
      m_adc.left = 0;
      ADCConverted();
    }
  }
}

//
// The I/O ports
//

// A pin that is an input reads its level, an output what is written. Port 6
// shares its pins with the A/D converter: an analog one reads 0
uint8_t CMB90611A::PortValue(int number)
{
  const SPort &p = m_port[number];
  if (number == kAnalogPort)
  {
    if (m_cpu.RMW())
      return p.pdr;
    const uint8_t inputs = uint8_t(~p.ddr & p.pdr);
    return inputs ? (m_host->PortRead(number) & inputs) : 0;
  }
  const uint8_t inputs = uint8_t(~p.ddr & kPortMask[number]);
  return inputs ? uint8_t((m_host->PortRead(number) & inputs) | (p.pdr & p.ddr)) : p.pdr;
}

void CMB90611A::PortChanged(int number, bool always)
{
  SPort &p = m_port[number];
  const uint8_t output = number == kAnalogPort ? p.pdr : uint8_t(p.pdr | (~p.ddr & kPortMask[number]));
  if (output != p.output || always)
  {
    p.output = output;
    m_host->PortWrite(number, output);
  }
}

//
// The UARTs, a byte at a time
//

int CMB90611A::UARTBitCycles(const SUART &u) const
{
  constexpr int kDividers[5] = { 13, 4, 26, 52, 104 };
  constexpr int kClocksPerBit = 16;
  constexpr int kInternalTimer = 6;
  const int select = (u.smr >> 3) & 7;
  if (select < 5)
    return (16 - u.cdcr) * kDividers[select] * kClocksPerBit;
  if (select == kInternalTimer)   // reload timer 0's output
    return TimerDivider(m_timer[0]) * (m_timer[0].tmrlr + 1) * 2 * kClocksPerBit;
  return 0;
}

void CMB90611A::UARTStart(SUART &u)
{
  const int bitCycles = UARTBitCycles(u);
  if (!bitCycles || !(u.scr & SCR_TXE))
    return;
  // the start bit, the data, the parity or address bit, the stop bits
  const bool multiprocessor = ((u.smr >> 6) & 3) == 1;
  const int dataBits = (multiprocessor || (u.scr & SCR_CL)) ? 8 : 7;
  const int extraBits = (multiprocessor || (u.scr & SCR_PEN)) ? 1 : 0;
  const int stopBits = (u.scr & SCR_SBL) ? 2 : 1;
  u.shift = uint8_t(u.sodr & ((1 << dataBits) - 1));
  u.left = (1 + dataBits + extraBits + stopBits) * bitCycles;
  u.ssr |= SSR_TDRE;
}

void CMB90611A::UARTChanged(int ch)
{
  SUART &u = m_uart[ch];
  if (!u.left && !(u.ssr & SSR_TDRE))
    UARTStart(u);
  SetIRQ(kUARTTransmitVector[ch], (u.ssr & SSR_TIE) && (u.ssr & SSR_TDRE));
  SetIRQ(kUARTReceiveVector[ch], (u.ssr & SSR_RIE) && (u.ssr & (SSR_RDRF | SSR_ERRORS)));
}

void CMB90611A::UARTReceive(int ch, uint8_t data)
{
  SUART &u = m_uart[ch];
  if (!(u.scr & SCR_RXE))
    return;
  if (u.ssr & SSR_RDRF)
    u.ssr |= SSR_ORE;
  else
  {
    u.ssr |= SSR_RDRF;
    u.sidr = data;
  }
  UARTChanged(ch);
}

//
// The reload timers
//

int CMB90611A::TimerDivider(const SReloadTimer &t) const
{
  constexpr int kDividers[4] = { 2, 8, 32, 0 };   // (3: the TIN pin)
  return kDividers[(t.tmcsr >> 10) & 3];
}

void CMB90611A::TimerUnderflow(int n)
{
  SReloadTimer &t = m_timer[n];
  t.tmcsr |= TMCSR_UF;
  if (t.tmcsr & TMCSR_RELD)
    t.count = t.tmrlr;
  else
    t.running = false;
  t.half = !t.half;
  // timer 1's output can start the A/D converter
  if (n == 1 && t.half && (t.tmcsr & TMCSR_RELD) && (m_adc.adcs & ADCS_STS_TIMER))
    ADCTrigger();
  TimerChanged(n);
}

void CMB90611A::TimerChanged(int n)
{
  const SReloadTimer &t = m_timer[n];
  SetIRQ(VECTOR_TIMER0 + n, (t.tmcsr & TMCSR_INTE) && (t.tmcsr & TMCSR_UF));
}

//
// The A/D converter
//

void CMB90611A::ADCTrigger()
{
  const int mode = (m_adc.adcs >> 6) & 3;
  constexpr int kReactivation = 0;
  constexpr int kStop = 3;
  if (!(m_adc.adcs & ADCS_BUSY) || mode == kReactivation)
  {
    m_adc.channel = (m_adc.adcs >> 3) & 7;
    m_adc.adcs |= ADCS_BUSY;
    m_adc.left = kConversionCycles;
  }
  else if (mode == kStop)
    m_adc.left = kConversionCycles;
}

void CMB90611A::ADCConverted()
{
  const uint16_t data = m_host->ADCInput(m_adc.channel) & 0x3FF;
  m_adc.adcr = (m_adc.adcr & ADCR_S10) ? uint16_t(ADCR_S10 | (data >> 2)) : data;
  m_adc.adcs |= ADCS_PAUS | ADCS_INT;
  if (m_adc.channel == (m_adc.adcs & 7))
  {
    if (((m_adc.adcs >> 6) & 3) >= 2)   // continuous, stop
      m_adc.channel = (m_adc.adcs >> 3) & 7;
    else
      m_adc.adcs &= ~ADCS_BUSY;
  }
  else
    m_adc.channel = (m_adc.channel + 1) & 7;
  ADCChanged();
}

void CMB90611A::ADCChanged()
{
  if (!(m_adc.adcs & ADCS_BUSY))
  {
    m_adc.channel = -1;
    m_adc.left = 0;
  }
  SetIRQ(VECTOR_ADC, (m_adc.adcs & ADCS_INTE) && (m_adc.adcs & ADCS_INT));
}

//
// The pulse generators
//

void CMB90611A::PPGChanged()
{
  const int mode = (m_ppgc[1] >> 1) & 3;
  constexpr int kOne16Bit = 3;
  for (int i = 0; i < NUM_PPGS; i++)
  {
    uint32_t low = m_prll[i] + 1u;
    uint32_t high = m_prlh[i] + 1u;
    if (mode == kOne16Bit)
    {
      low = ((m_prll[1] << 8) | m_prll[0]) + 1u;
      high = ((m_prlh[1] << 8) | m_prlh[0]) + 1u;
    }
    const bool on = (m_ppgc[i] & PPGC_PEN) && (m_ppgc[i] & PPGC_POE);
    const uint32_t duty = on ? uint32_t((uint64_t(high) << 32) / (low + high)) : 0;
    if (duty != m_duty[i])
    {
      m_duty[i] = duty;
      m_host->PPGOutput(i, duty);
    }
  }
}

//
// The timebase timer and the watchdog
//

void CMB90611A::TimebaseChanged()
{
  SetIRQ(VECTOR_TIMEBASE, (m_tbtc & TBTC_TBIE) && (m_tbtc & TBTC_TBOF));
}

void CMB90611A::AdvanceTimebase(int oscillations)
{
  const uint32_t before = m_timebase;
  m_timebase += oscillations;
  const uint32_t changed = before ^ m_timebase;
  if (changed >> kTimebaseBits[m_tbtc & 3])
  {
    m_tbtc |= TBTC_TBOF;
    TimebaseChanged();
  }
  if (m_watchdogOn && (changed >> kTimebaseBits[m_watchdogInterval]))
  {
    m_watchdogCount++;
    if (m_watchdogCount == kWatchdogIntervals)
    {
      m_wdtc |= WDTC_WRST;
      m_resetRequest = true;
    }
  }
}

//
// The interrupt controller
//

void CMB90611A::SetIRQ(int vector, bool state)
{
  const uint32_t bit = 1u << (vector - FIRST_VECTOR);
  const uint32_t irqs = state ? (m_irqs | bit) : (m_irqs & ~bit);
  if (irqs != m_irqs)
  {
    m_irqs = irqs;
    UpdateIRQ();
  }
}

void CMB90611A::UpdateIRQ()
{
  int level = 7;
  for (int i = 0; i < 32; i++)
  {
    if (!((m_irqs >> i) & 1))
      continue;
    const int il = m_icr[i / 2] & ICR_IL;
    if (il < level)
    {
      level = il;
      m_activeIRQ = uint8_t(i);
    }
  }
  m_cpu.SetIRQLevel(uint8_t(level));
}

// With EI2OS on for the interrupt, the controller moves a byte or a word
// itself, by the descriptor in RAM; the CPU gets the interrupt when the count
// is done, or if a UART has an error
uint8_t CMB90611A::AcknowledgeIRQ()
{
  const int irq = m_activeIRQ;
  const int vector = irq + FIRST_VECTOR;
  uint8_t &icr = m_icr[irq / 2];
  if (!(icr & ICR_ISE))
    return uint8_t(vector);

  const uint32_t descriptor = 0x100 + m_ics[irq / 2] * 8;
  const uint8_t iscs = Read8(descriptor + 3);
  icr &= ~ICR_S;

  bool error = false;
  for (int i = 0; i < NUM_UARTS; i++)
    if (vector == kUARTReceiveVector[i])
      error = (m_uart[i].ssr & SSR_ERRORS) != 0;
  if ((iscs & ISCS_SE) && error)
  {
    icr = uint8_t((icr & ~ICR_ISE) | ICR_S_REQUEST);
    return uint8_t(vector);
  }

  const uint16_t buffer = Read16(descriptor);
  const uint32_t bank = uint32_t(Read8(descriptor + 2)) << 16;
  const uint16_t io = Read16(descriptor + 4);
  const uint16_t count = uint16_t(Read16(descriptor + 6) - 1);
  const uint32_t from = (iscs & ISCS_DIR) ? (bank | buffer) : io;
  const uint32_t to = (iscs & ISCS_DIR) ? io : (bank | buffer);
  const int size = (iscs & ISCS_BW) ? 2 : 1;
  if (size == 2)
    Write16(to, Read16(from));
  else
    Write8(to, Read8(from));
  if (!(iscs & ISCS_BF))
    Write16(descriptor, uint16_t(buffer + size));
  if (!(iscs & ISCS_IF))
    Write16(descriptor + 4, uint16_t(io + size));
  Write16(descriptor + 6, count);

  // it clears the request of a timer or the A/D converter
  if (vector == VECTOR_ADC)
  {
    m_adc.adcs &= ~ADCS_INT;
    ADCChanged();
  }
  else if (vector >= VECTOR_TIMER0 && vector < VECTOR_TIMER0 + NUM_TIMERS)
  {
    m_timer[vector - VECTOR_TIMER0].tmcsr &= ~TMCSR_UF;
    TimerChanged(vector - VECTOR_TIMER0);
  }

  if (count)
    return 0;
  icr = uint8_t((icr & ~ICR_ISE) | ICR_S_COUNT);
  return uint8_t(vector);
}

//
// Memory and registers
//

uint8_t CMB90611A::Read8(uint32_t addr)
{
  addr &= 0xFFFFFF;
  if (addr >= m_romBase)
    return m_rom[addr - m_romBase];
  if (addr >= 0x100 && addr < 0x500)
    return m_ram[addr - 0x100];
  if (addr < 0xC0)
    return RegRead8(uint8_t(addr));
  return m_host->ExtRead8(addr);
}

uint16_t CMB90611A::Read16(uint32_t addr)
{
  const uint8_t low = Read8(addr);
  return uint16_t(low | (Read8(addr + 1) << 8));
}

void CMB90611A::Write8(uint32_t addr, uint8_t data)
{
  addr &= 0xFFFFFF;
  if (addr >= 0x100 && addr < 0x500)
    m_ram[addr - 0x100] = data;
  else if (addr < 0xC0)
    RegWrite8(uint8_t(addr), data);
  else if (addr < m_romBase)
    m_host->ExtWrite8(addr, data);
}

void CMB90611A::Write16(uint32_t addr, uint16_t data)
{
  Write8(addr, uint8_t(data));
  Write8(addr + 1, uint8_t(data >> 8));
}

// The UART whose registers are at r, or none (-1)
int CMB90611A::UARTAt(uint8_t r)
{
  switch (r & 0xFC)
  {
  case 0x20: return 0;
  case 0x24: return 1;
  case 0x44: return 2;
  default: return -1;
  }
}

uint8_t CMB90611A::UARTRead(int ch, int reg)
{
  SUART &u = m_uart[ch];
  switch (reg)
  {
  case 0: return u.smr;
  case 1: return u.scr;
  case 2:
    u.ssr &= ~SSR_RDRF;
    UARTChanged(ch);
    return u.sidr;
  default: return u.ssr;
  }
}

void CMB90611A::UARTWrite(int ch, int reg, uint8_t data)
{
  SUART &u = m_uart[ch];
  switch (reg)
  {
  case 0:
    u.smr = data;
    break;
  case 1:
    if (!(data & SCR_REC))
      u.ssr &= ~SSR_ERRORS;
    u.scr = data | SCR_REC;
    break;
  case 2:
    u.sodr = data;
    u.ssr &= ~SSR_TDRE;
    break;
  default:
    u.ssr = uint8_t((u.ssr & ~(SSR_TIE | SSR_RIE)) | (data & (SSR_TIE | SSR_RIE)));
    break;
  }
  UARTChanged(ch);
}

uint8_t CMB90611A::RegRead8(uint8_t r)
{
  if (r >= 0x01 && r <= NUM_PORTS)
    return PortValue(r);
  if (r >= 0x11 && r <= 0x10 + NUM_PORTS)
    return m_port[r - 0x10].ddr;
  if (const int ch = UARTAt(r); ch >= 0)
    return UARTRead(ch, r & 3);
  if (r >= 0x38 && r <= 0x3F)
  {
    const SReloadTimer &t = m_timer[(r - 0x38) >> 2];
    // (a read-modify-write instruction reads the flags as 1, so as not to
    // clear them)
    const uint16_t control = m_cpu.RMW() ? uint16_t(t.tmcsr | TMCSR_UF) : t.tmcsr;
    const uint16_t value = (r & 2) ? t.count : control;
    return uint8_t(value >> ((r & 1) * 8));
  }
  if (r >= 0x48 && r <= 0x4F)
    return m_cs[r - 0x48];
  if (r >= 0xB0)
    return m_icr[r - 0xB0];

  switch (r)
  {
  case 0x28: return m_enir;
  case 0x2C: return uint8_t(m_adc.adcs);
  case 0x2D: return uint8_t(m_adc.adcs >> 8);
  case 0x2E:
  {
    // the result has been read: the next conversion can start
    constexpr int kStop = 3;
    m_adc.adcs &= ~ADCS_PAUS;
    if ((m_adc.adcs & ADCS_BUSY) && ((m_adc.adcs >> 6) & 3) != kStop && !m_adc.left)
      m_adc.left = kConversionCycles;
    return uint8_t(m_adc.adcr);
  }
  case 0x2F: return uint8_t(m_adc.adcr >> 8);
  case 0x30: case 0x31: return m_cpu.RMW() ? uint8_t(m_ppgc[r - 0x30] | PPGC_PUF) : m_ppgc[r - 0x30];
  case 0x34: case 0x36: return m_prll[(r - 0x34) >> 1];
  case 0x35: case 0x37: return m_prlh[(r - 0x35) >> 1];
  case 0x9F: return m_dirr;
  case 0xA0: return m_lpmcr & 0x26;
  case 0xA1: return m_ckscr;
  case 0xA8:
  {
    // the causes of the last reset, cleared by reading them
    const uint8_t data = m_wdtc | WDTC_WTE | 0x03;
    m_wdtc &= 0x07;
    return data;
  }
  case 0xA9: return m_cpu.RMW() ? uint8_t(m_tbtc | TBTC_TBOF) : m_tbtc;
  default: return 0xFF;
  }
}

void CMB90611A::RegWrite8(uint8_t r, uint8_t data)
{
  if (r >= 0x01 && r <= NUM_PORTS)
  {
    m_port[r].pdr = data & kPortMask[r];
    PortChanged(r);
    return;
  }
  if (r >= 0x11 && r <= 0x10 + NUM_PORTS)
  {
    const int n = r - 0x10;
    m_port[n].ddr = data & kPortMask[n];
    PortChanged(n);
    return;
  }
  if (const int ch = UARTAt(r); ch >= 0)
  {
    UARTWrite(ch, r & 3, data);
    return;
  }
  if (r >= 0x38 && r <= 0x3F)
  {
    const int n = (r - 0x38) >> 2;
    const int shift = (r & 1) * 8;
    SReloadTimer &t = m_timer[n];
    if (r & 2)
    {
      t.tmrlr = uint16_t((t.tmrlr & ~(0xFF << shift)) | (data << shift));
      return;
    }
    const bool underflow = (t.tmcsr & TMCSR_UF) && (shift || (data & TMCSR_UF));
    t.tmcsr = uint16_t(((t.tmcsr & ~(0xFF << shift)) | (data << shift)) & TMCSR_MASK);
    t.tmcsr = uint16_t((t.tmcsr & ~TMCSR_UF) | (underflow ? TMCSR_UF : 0));
    if (!(t.tmcsr & TMCSR_CNTE))
      t.running = false;
    else if (t.tmcsr & TMCSR_TRG)
    {
      t.count = t.tmrlr;
      t.prescale = 0;
      t.running = true;
    }
    t.tmcsr &= ~TMCSR_TRG;
    TimerChanged(n);
    return;
  }
  if (r >= 0x48 && r <= 0x4F)
  {
    m_cs[r - 0x48] = data;
    return;
  }
  if (r >= 0xB0)
  {
    // the top 4 bits are the EI2OS descriptor's number; read, 2 are its status
    const int n = r - 0xB0;
    m_ics[n] = data >> 4;
    m_icr[n] = uint8_t((m_icr[n] & 0xF0) | (data & 0x0F));
    UpdateIRQ();
    return;
  }

  switch (r)
  {
  case 0x28: m_enir = data; break;
  case 0x2C:
    m_adc.adcs = uint16_t((m_adc.adcs & 0xFF00) | data);
    break;
  case 0x2D:
  {
    // the flags can only be cleared
    constexpr uint16_t flags = ADCS_BUSY | ADCS_INT | ADCS_PAUS;
    const uint16_t kept = uint16_t(m_adc.adcs & flags & (data << 8));
    m_adc.adcs = uint16_t((m_adc.adcs & 0x00FF) | ((data << 8) & ~(flags | ADCS_STRT)) | kept);
    if (data & (ADCS_STRT >> 8))
      ADCTrigger();
    ADCChanged();
    break;
  }
  case 0x2F: m_adc.adcr = uint16_t((m_adc.adcr & ~ADCR_S10) | ((data << 8) & ADCR_S10)); break;
  case 0x30: case 0x31:
    m_ppgc[r - 0x30] = data & uint8_t(~PPGC_PUF);
    PPGChanged();
    break;
  case 0x34: case 0x36:
    m_prll[(r - 0x34) >> 1] = data;
    PPGChanged();
    break;
  case 0x35: case 0x37:
    m_prlh[(r - 0x35) >> 1] = data;
    PPGChanged();
    break;
  case 0x51: m_uart[0].cdcr = data & 0x0F; break;
  case 0x53: m_uart[1].cdcr = data & 0x0F; break;
  case 0x55: m_uart[2].cdcr = data & 0x0F; break;
  case 0x9F:
    m_dirr = data & 1;
    SetIRQ(VECTOR_DELAYED, m_dirr != 0);
    break;
  case 0xA0:
    m_lpmcr = data;
    if (!(data & LPMCR_RST))
    {
      m_wdtc |= WDTC_SRST;
      m_resetRequest = true;
    }
    else if (data & (LPMCR_SLP | LPMCR_STP))
      m_sleep = true;
    break;
  case 0xA1:
  {
    // the PLL is ready at once; MCM says that it is in use, when 0
    constexpr uint8_t writable = 0x37;
    m_ckscr = uint8_t((m_ckscr & ~(writable | CKSCR_MCM)) | (data & writable) | ((data & CKSCR_MCS) ? CKSCR_MCM : 0));
    break;
  }
  case 0xA8:
    if (!(data & WDTC_WTE))
    {
      if (!m_watchdogOn)
        m_watchdogInterval = data & 3;
      m_watchdogOn = true;
      m_watchdogCount = 0;
    }
    break;
  case 0xA9:
  {
    // resetting the counter (TBR, 0) clears the overflow flag as well: the AMC
    // board's program counts on it
    const bool overflow = (m_tbtc & TBTC_TBOF) && (data & TBTC_TBOF) && (data & TBTC_TBR);
    m_tbtc = uint8_t((data & ~TBTC_TBOF) | (overflow ? TBTC_TBOF : 0) | TBTC_TBR);
    if (!(data & TBTC_TBR))
      m_timebase = 0;
    TimebaseChanged();
    break;
  }
  default: break;
  }
}

void CMB90611A::SaveState(CBlockFile *file, const char *name)
{
  m_cpu.SaveState(file, name);
  file->NewBlock(std::string(name) + " MB90611A", __FILE__);
  file->Write(m_ram, sizeof(m_ram));
  file->Write(m_port, sizeof(m_port));
  file->Write(m_uart, sizeof(m_uart));
  file->Write(m_timer, sizeof(m_timer));
  file->Write(&m_adc, sizeof(m_adc));
  file->Write(m_ppgc, sizeof(m_ppgc));
  file->Write(m_prll, sizeof(m_prll));
  file->Write(m_prlh, sizeof(m_prlh));
  file->Write(m_duty, sizeof(m_duty));
  file->Write(m_ckscr);
  file->Write(m_lpmcr);
  file->Write(m_tbtc);
  file->Write(m_wdtc);
  file->Write(m_watchdogOn);
  file->Write(m_watchdogInterval);
  file->Write(m_watchdogCount);
  file->Write(m_timebase);
  file->Write(m_cyclesOwed);
  file->Write(m_oscillationPart);
  file->Write(m_sleep);
  file->Write(m_resetRequest);
  file->Write(m_icr, sizeof(m_icr));
  file->Write(m_ics, sizeof(m_ics));
  file->Write(m_irqs);
  file->Write(m_activeIRQ);
  file->Write(m_dirr);
  file->Write(m_enir);
  file->Write(m_cs, sizeof(m_cs));
}

void CMB90611A::LoadState(CBlockFile *file, const char *name)
{
  m_cpu.LoadState(file, name);
  if (file->FindBlock(std::string(name) + " MB90611A") != Result::OKAY)
    return;
  file->Read(m_ram, sizeof(m_ram));
  file->Read(m_port, sizeof(m_port));
  file->Read(m_uart, sizeof(m_uart));
  file->Read(m_timer, sizeof(m_timer));
  file->Read(&m_adc, sizeof(m_adc));
  file->Read(m_ppgc, sizeof(m_ppgc));
  file->Read(m_prll, sizeof(m_prll));
  file->Read(m_prlh, sizeof(m_prlh));
  file->Read(m_duty, sizeof(m_duty));
  file->Read(m_ckscr);
  file->Read(m_lpmcr);
  file->Read(m_tbtc);
  file->Read(m_wdtc);
  file->Read(m_watchdogOn);
  file->Read(m_watchdogInterval);
  file->Read(m_watchdogCount);
  file->Read(m_timebase);
  file->Read(m_cyclesOwed);
  file->Read(m_oscillationPart);
  file->Read(m_sleep);
  file->Read(m_resetRequest);
  file->Read(m_icr, sizeof(m_icr));
  file->Read(m_ics, sizeof(m_ics));
  file->Read(m_irqs);
  file->Read(m_activeIRQ);
  file->Read(m_dirr);
  file->Read(m_enir);
  file->Read(m_cs, sizeof(m_cs));
}
