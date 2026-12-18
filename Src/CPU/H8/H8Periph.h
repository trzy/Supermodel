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
 * H8Periph.h
 *
 * On-chip peripherals shared by the H8 chips: the serial port (SCI), a
 * channel of the H8/300H's 16-bit timer (ITU), the A/D converter and an I/O
 * port. Their registers follow Hitachi's manuals and MAME's cpu/h8 devices
 * (Olivier Galibert; BSD-3-Clause).
 *
 * Time is counted in states (cycles of the chip's clock, phi). The chip calls
 * Advance() with the states its CPU has used. Interrupt requests are levels:
 * a flag and its enable bit, as in the hardware.
 *
 * The SCI works a byte at a time: a byte leaves the transmitter, whole, when
 * its last bit has been sent, and a byte comes in, whole, when the other end
 * has sent its last bit.
 */

#ifndef INCLUDED_H8PERIPH_H
#define INCLUDED_H8PERIPH_H

#include <cstdint>

class CBlockFile;

class IH8SCIHost
{
public:
  // asynchronous mode: a byte has left the transmitter
  virtual void SCITransmit(int ch, uint8_t data) = 0;
  // clocked synchronous mode: 8 clocks have gone out, with data tx (or -1
  // when the transmitter is off); returns the 8 bits read on them
  virtual uint8_t SCISync(int ch, int tx) = 0;
  virtual ~IH8SCIHost() {}
};

class CH8SCI
{
public:
  enum : uint8_t { SMR_CA = 0x80, SMR_CHR = 0x40, SMR_PE = 0x20, SMR_OE = 0x10, SMR_STOP = 0x08, SMR_MP = 0x04 };
  enum : uint8_t { SCR_TIE = 0x80, SCR_RIE = 0x40, SCR_TE = 0x20, SCR_RE = 0x10, SCR_MPIE = 0x08, SCR_TEIE = 0x04 };
  enum : uint8_t { SSR_TDRE = 0x80, SSR_RDRF = 0x40, SSR_ORER = 0x20, SSR_FER = 0x10, SSR_PER = 0x08, SSR_TEND = 0x04, SSR_MPB = 0x02, SSR_MPBT = 0x01 };

  void Init(IH8SCIHost *host, int ch) { m_host = host; m_ch = ch; }
  // an external clock (on SCK) at 16 times the bit rate, in asynchronous mode:
  // its period in states
  void SetExternalClock(double statesPerClock) { m_extStatesPerClock = statesPerClock; }
  void Reset();
  uint8_t Read(int reg);              // 0 SMR, 1 BRR, 2 SCR, 3 TDR, 4 SSR, 5 RDR
  void Write(int reg, uint8_t data);
  void Advance(int states);
  void Receive(uint8_t data);         // asynchronous mode: a byte has arrived

  bool ERI() const { return (m_scr & SCR_RIE) && (m_ssr & (SSR_ORER | SSR_FER | SSR_PER)); }
  bool RXI() const { return (m_scr & SCR_RIE) && (m_ssr & SSR_RDRF); }
  bool TXI() const { return (m_scr & SCR_TIE) && (m_ssr & SSR_TDRE); }
  bool TEI() const { return (m_scr & SCR_TEIE) && (m_ssr & SSR_TEND); }

  void SaveState(CBlockFile *file);
  void LoadState(CBlockFile *file);

private:
  double BitStates() const;
  int FrameStates() const;
  void TxStart();
  void RxStart();
  void RxDone(uint8_t data);
  void SyncRxStart();
  bool RecvError() const { return (m_ssr & (SSR_ORER | SSR_FER | SSR_PER)) != 0; }

  IH8SCIHost *m_host = nullptr;
  int m_ch = 0;
  double m_extStatesPerClock = 0;

  uint8_t m_smr = 0, m_brr = 0xFF, m_scr = 0, m_tdr = 0xFF, m_ssr = 0x84, m_rdr = 0, m_ssrRead = 0;
  uint8_t m_tsr = 0;
  bool m_txBusy = false, m_rxBusy = false;
  double m_txLeft = 0, m_rxLeft = 0;
};

// A channel of the H8/300H's 16-bit integrated timer unit
class CH8Timer16
{
public:
  void Reset();
  uint8_t Read8(int reg);             // 0 TCR, 1 TIOR, 2 TIER, 3 TSR
  void Write8(int reg, uint8_t data);
  uint16_t Read16(int reg);           // 0 TCNT, 1 GRA, 2 GRB, 3 BRA, 4 BRB
  void Write16(int reg, uint16_t data);
  void SetRunning(bool run) { m_running = run; }
  void Advance(int states);

  bool IMIA() const { return (m_tier & 1) && (m_tsr & 1); }
  bool IMIB() const { return (m_tier & 2) && (m_tsr & 2); }
  bool OVI() const { return (m_tier & 4) && (m_tsr & 4); }

  void SaveState(CBlockFile *file);
  void LoadState(CBlockFile *file);

private:
  void Tick(uint32_t ticks);

  uint8_t m_tcr = 0x80, m_tior = 0x88, m_tier = 0xF8, m_tsr = 0xF8, m_tsrRead = 0;
  uint16_t m_tcnt = 0, m_gr[4] = { 0xFFFF, 0xFFFF, 0xFFFF, 0xFFFF };
  bool m_running = false;
  uint32_t m_prescale = 0;
};

// A channel of the H8/300's 8-bit timer (H8/3337 family). The clock is
// chosen by TCR's CKS bits and STCR's ICKS bit (SetExtraClockBit) from the
// channel's table of 6 dividers (MAME's h8_timer8 div_tab).
class CH8Timer8
{
public:
  void Init(const int *dividers) { m_div = dividers; }
  void Reset();
  uint8_t Read(int reg);              // 0 TCR, 1 TCSR, 2 TCORA, 3 TCORB, 4 TCNT
  void Write(int reg, uint8_t data);
  void SetExtraClockBit(bool bit) { m_extra = bit; }
  void Advance(int states);

  bool CMIA() const { return (m_tcr & 0x40) && (m_tcsr & 0x40); }
  bool CMIB() const { return (m_tcr & 0x80) && (m_tcsr & 0x80); }
  bool OVI() const { return (m_tcr & 0x20) && (m_tcsr & 0x20); }

  void SaveState(CBlockFile *file);
  void LoadState(CBlockFile *file);

private:
  void Tick();

  const int *m_div = nullptr;
  uint8_t m_tcr = 0, m_tcsr = 0x10, m_tcor[2] = { 0xFF, 0xFF }, m_tcnt = 0, m_tcsrRead = 0;
  bool m_extra = false;
  uint32_t m_prescale = 0;
};

// The A/D converter: 4 or 8 channels of 10 bits
class IH8ADCHost
{
public:
  virtual uint16_t ADCInput(int ch) = 0;  // 10 bits
  virtual ~IH8ADCHost() {}
};

class CH8ADC
{
public:
  void Init(IH8ADCHost *host) { m_host = host; }
  void Reset();
  uint8_t Read(int reg);              // 0-7 ADDRAH..ADDRDL, 8 ADCSR, 9 ADCR
  void Write(int reg, uint8_t data);
  void Trigger();                     // the ADTRG pin
  void Advance(int states);
  bool ADI() const { return (m_adcsr & 0xC0) == 0xC0; }

  void SaveState(CBlockFile *file);
  void LoadState(CBlockFile *file);

private:
  void Start();
  void Convert();

  IH8ADCHost *m_host = nullptr;
  uint16_t m_addr[4] = {};
  uint8_t m_adcsr = 0, m_adcr = 0x7F, m_adcsrRead = 0;
  bool m_busy = false;
  int m_left = 0;
  int m_scanCh = 0;
  uint8_t m_latch = 0;
};

// An 8-bit I/O port
struct SH8Port
{
  uint8_t ddr = 0;
  uint8_t dr = 0;
  uint8_t mask = 0;   // bits that don't exist (they read 1)
};

#endif  // INCLUDED_H8PERIPH_H
