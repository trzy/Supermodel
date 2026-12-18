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
 * H8Periph.cpp
 *
 * The H8 chips' on-chip peripherals. See H8Periph.h.
 */

#include "H8Periph.h"
#include "BlockFile.h"

/******************************************************************************
 Serial port (SCI)

 Bit rate, internal clock (MAME's h8_sci.cpp and the manuals): phi / 4^CKS /
 (BRR + 1), then /32 per bit asynchronously and /8 per bit synchronously.
 An external clock in asynchronous mode runs at 16 times the bit rate.

 Transmitting starts when TDRE is written to 0 (after being read as 1) with
 TE set: TDR goes to the shift register and TDRE is set again at once. In
 clocked synchronous mode with RE set and TE clear, receiving runs on its own,
 one byte after the other (MAME's sync_rx_start()), until an error stops it.
******************************************************************************/

void CH8SCI::Reset()
{
  m_smr = 0;
  m_brr = 0xFF;
  m_scr = 0;
  m_tdr = 0xFF;
  m_ssr = SSR_TDRE | SSR_TEND;
  m_ssrRead = 0;
  m_rdr = 0;
  m_tsr = 0;
  m_txBusy = m_rxBusy = false;
  m_txLeft = m_rxLeft = 0;
}

double CH8SCI::BitStates() const
{
  const bool sync = (m_smr & SMR_CA) != 0;
  if (!sync && (m_scr & 2) && m_extStatesPerClock > 0)
    return 16 * m_extStatesPerClock;
  const double div = double(1 << (2 * (m_smr & 3))) * (m_brr + 1);
  return div * (sync ? 8 : 32);
}

int CH8SCI::FrameStates() const
{
  int bits;
  if (m_smr & SMR_CA)
    bits = 8;
  else
    bits = 1 + ((m_smr & SMR_CHR) ? 7 : 8) + ((m_smr & SMR_PE) ? 1 : 0) + ((m_smr & SMR_MP) ? 1 : 0) + ((m_smr & SMR_STOP) ? 2 : 1);
  return int(bits * BitStates() + 0.5);
}

uint8_t CH8SCI::Read(int reg)
{
  switch (reg)
  {
  case 0: return m_smr;
  case 1: return m_brr;
  case 2: return m_scr;
  case 3: return m_tdr;
  case 4: m_ssrRead = m_ssr; return m_ssr;
  default: return m_rdr;
  }
}

void CH8SCI::Write(int reg, uint8_t data)
{
  switch (reg)
  {
  case 0:
    m_smr = data;
    SyncRxStart();
    break;
  case 1:
    m_brr = data;
    break;
  case 2:
  {
    const uint8_t delta = m_scr ^ data;
    m_scr = data;
    if ((delta & SCR_RE) && !(m_scr & SCR_RE))
      m_rxBusy = false;
    if (delta & (SCR_RE | SCR_TE))
      SyncRxStart();
    break;
  }
  case 3:
    m_tdr = data;
    break;
  case 4:
    if ((m_scr & SCR_TE) && (m_ssr & m_ssrRead & SSR_TDRE) && !(data & SSR_TDRE))
      m_ssr &= ~(SSR_TDRE | SSR_TEND);
    m_ssr = uint8_t((m_ssr & (~m_ssrRead | data | SSR_TDRE | SSR_TEND | SSR_MPB) & ~SSR_MPBT) | (data & SSR_MPBT));
    m_ssrRead &= m_ssr;
    if (!m_txBusy && !(m_ssr & SSR_TDRE))
      TxStart();
    SyncRxStart();
    break;
  default:
    break;
  }
}

void CH8SCI::TxStart()
{
  m_ssr |= SSR_TDRE;
  m_tsr = m_tdr;
  m_txBusy = true;
  m_txLeft += FrameStates();
  if (m_txLeft < 1)
    m_txLeft = FrameStates();
  // in synchronous mode the receiver runs on the transmitter's clock
  if ((m_smr & SMR_CA) && (m_scr & SCR_RE) && !RecvError())
    m_rxBusy = false;
}

void CH8SCI::RxStart()
{
  m_rxBusy = true;
  m_rxLeft = FrameStates();
}

void CH8SCI::SyncRxStart()
{
  if (!m_rxBusy && (m_smr & SMR_CA) && (m_scr & SCR_RE) && !(m_scr & SCR_TE) && !RecvError())
    RxStart();
}

void CH8SCI::RxDone(uint8_t data)
{
  if (m_ssr & SSR_RDRF)
    m_ssr |= SSR_ORER;
  else
  {
    m_ssr |= SSR_RDRF;
    m_rdr = data;
  }
}

void CH8SCI::Receive(uint8_t data)
{
  if ((m_scr & SCR_RE) && !(m_smr & SMR_CA))
    RxDone(data);
}

void CH8SCI::Advance(int states)
{
  if (m_txBusy)
  {
    m_txLeft -= states;
    while (m_txBusy && m_txLeft <= 0)
    {
      const uint8_t data = m_tsr;
      if (m_smr & SMR_CA)
      {
        const uint8_t in = m_host->SCISync(m_ch, data);
        if (m_scr & SCR_RE)
          RxDone(in);
      }
      else
        m_host->SCITransmit(m_ch, data);
      if (!(m_ssr & SSR_TDRE) && (m_scr & SCR_TE))
        TxStart();
      else
      {
        m_txBusy = false;
        m_txLeft = 0;
        m_ssr |= SSR_TEND;
      }
    }
  }
  if (m_rxBusy)
  {
    m_rxLeft -= states;
    if (m_rxLeft <= 0)
    {
      m_rxBusy = false;
      RxDone(m_host->SCISync(m_ch, -1));
      SyncRxStart();
    }
  }
}

void CH8SCI::SaveState(CBlockFile *file)
{
  file->Write(&m_smr, sizeof(m_smr));
  file->Write(&m_brr, sizeof(m_brr));
  file->Write(&m_scr, sizeof(m_scr));
  file->Write(&m_tdr, sizeof(m_tdr));
  file->Write(&m_ssr, sizeof(m_ssr));
  file->Write(&m_rdr, sizeof(m_rdr));
  file->Write(&m_ssrRead, sizeof(m_ssrRead));
  file->Write(&m_tsr, sizeof(m_tsr));
  file->Write(&m_txBusy, sizeof(m_txBusy));
  file->Write(&m_rxBusy, sizeof(m_rxBusy));
  file->Write(&m_txLeft, sizeof(m_txLeft));
  file->Write(&m_rxLeft, sizeof(m_rxLeft));
}

void CH8SCI::LoadState(CBlockFile *file)
{
  file->Read(&m_smr, sizeof(m_smr));
  file->Read(&m_brr, sizeof(m_brr));
  file->Read(&m_scr, sizeof(m_scr));
  file->Read(&m_tdr, sizeof(m_tdr));
  file->Read(&m_ssr, sizeof(m_ssr));
  file->Read(&m_rdr, sizeof(m_rdr));
  file->Read(&m_ssrRead, sizeof(m_ssrRead));
  file->Read(&m_tsr, sizeof(m_tsr));
  file->Read(&m_txBusy, sizeof(m_txBusy));
  file->Read(&m_rxBusy, sizeof(m_rxBusy));
  file->Read(&m_txLeft, sizeof(m_txLeft));
  file->Read(&m_rxLeft, sizeof(m_rxLeft));
}

/******************************************************************************
 16-bit timer channel (H8/300H ITU)

 TCR: bits 0-2 the clock (phi/1, /2, /4, /8; 4-7 external pins, not counted
 here), bits 5-6 clearing (on GRA, on GRB, by synchronisation). TIER: IMIEA,
 IMIEB, OVIE. TSR: IMFA, IMFB, OVF, cleared by writing 0 after reading 1.

 A compare match sets its flag when TCNT becomes equal to GR; with clearing,
 TCNT goes from GR to 0 on the next count, so the period is GR + 1 counts.
******************************************************************************/

void CH8Timer16::Reset()
{
  m_tcr = 0x80;
  m_tior = 0x88;
  m_tier = 0xF8;
  m_tsr = 0xF8;
  m_tsrRead = 0;
  m_tcnt = 0;
  for (auto &g : m_gr)
    g = 0xFFFF;
  m_running = false;
  m_prescale = 0;
}

uint8_t CH8Timer16::Read8(int reg)
{
  switch (reg & 3)
  {
  case 0: return m_tcr;
  case 1: return m_tior;
  case 2: return m_tier;
  default: m_tsrRead = m_tsr; return m_tsr;
  }
}

void CH8Timer16::Write8(int reg, uint8_t data)
{
  switch (reg & 3)
  {
  case 0: m_tcr = data | 0x80; break;
  case 1: m_tior = data | 0x88; break;
  case 2: m_tier = data | 0xF8; break;
  default:
    m_tsr = uint8_t(m_tsr & (data | ~m_tsrRead | 0xF8));
    m_tsrRead &= m_tsr;
    break;
  }
}

uint16_t CH8Timer16::Read16(int reg)
{
  return reg == 0 ? m_tcnt : m_gr[(reg - 1) & 3];
}

void CH8Timer16::Write16(int reg, uint16_t data)
{
  if (reg == 0)
    m_tcnt = data;
  else
    m_gr[(reg - 1) & 3] = data;
}

void CH8Timer16::Advance(int states)
{
  if (!m_running || (m_tcr & 4))
    return;
  const int shift = m_tcr & 3;
  m_prescale += uint32_t(states);
  const uint32_t ticks = m_prescale >> shift;
  m_prescale &= (1u << shift) - 1;
  if (ticks)
    Tick(ticks);
}

void CH8Timer16::Tick(uint32_t ticks)
{
  const int clear = (m_tcr >> 5) & 3;   // 1: on GRA, 2: on GRB
  const uint32_t top = clear == 1 ? m_gr[0] : clear == 2 ? m_gr[1] : 0xFFFF;
  while (ticks)
  {
    // counts until the next event (a match, or the clear or overflow)
    uint32_t dist = (m_tcnt <= top) ? top - m_tcnt + 1 : 0x10000u - m_tcnt;
    if (m_gr[0] > m_tcnt && uint32_t(m_gr[0] - m_tcnt) < dist) dist = m_gr[0] - m_tcnt;
    if (m_gr[1] > m_tcnt && uint32_t(m_gr[1] - m_tcnt) < dist) dist = m_gr[1] - m_tcnt;
    if (ticks < dist)
    {
      m_tcnt = uint16_t(m_tcnt + ticks);
      return;
    }
    // the counts before the event, then the event itself
    m_tcnt = uint16_t(m_tcnt + dist - 1);
    ticks -= dist;
    if (clear && (clear == 1 || clear == 2) && m_tcnt == top)
      m_tcnt = 0;
    else if (m_tcnt == 0xFFFF)
    {
      m_tcnt = 0;
      m_tsr |= 4;
    }
    else
      ++m_tcnt;
    if (m_tcnt == m_gr[0]) m_tsr |= 1;
    if (m_tcnt == m_gr[1]) m_tsr |= 2;
  }
}

void CH8Timer16::SaveState(CBlockFile *file)
{
  file->Write(&m_tcr, sizeof(m_tcr));
  file->Write(&m_tior, sizeof(m_tior));
  file->Write(&m_tier, sizeof(m_tier));
  file->Write(&m_tsr, sizeof(m_tsr));
  file->Write(&m_tsrRead, sizeof(m_tsrRead));
  file->Write(&m_tcnt, sizeof(m_tcnt));
  file->Write(m_gr, sizeof(m_gr));
  file->Write(&m_running, sizeof(m_running));
  file->Write(&m_prescale, sizeof(m_prescale));
}

void CH8Timer16::LoadState(CBlockFile *file)
{
  file->Read(&m_tcr, sizeof(m_tcr));
  file->Read(&m_tior, sizeof(m_tior));
  file->Read(&m_tier, sizeof(m_tier));
  file->Read(&m_tsr, sizeof(m_tsr));
  file->Read(&m_tsrRead, sizeof(m_tsrRead));
  file->Read(&m_tcnt, sizeof(m_tcnt));
  file->Read(m_gr, sizeof(m_gr));
  file->Read(&m_running, sizeof(m_running));
  file->Read(&m_prescale, sizeof(m_prescale));
}

/******************************************************************************
 A/D converter (H8/3002 and H8/3337 style)

 ADCSR: ADF, ADIE, ADST, SCAN, CKS, CH. A conversion takes 266 states (CKS
 clear) or 134 (CKS set) a channel. Single mode converts CH once; scan mode
 converts channels 0..CH (within their group of 4) over and over while ADST is
 set, setting ADF after each round. ADCR bit 7 (TRGE) lets ADTRG start it.
 Results are 10 bits, left-justified in ADDRxH:ADDRxL.
******************************************************************************/

void CH8ADC::Reset()
{
  for (auto &a : m_addr)
    a = 0;
  m_adcsr = 0;
  m_adcsrRead = 0;
  m_adcr = 0x7F;
  m_busy = false;
  m_left = 0;
  m_scanCh = 0;
  m_latch = 0;
}

uint8_t CH8ADC::Read(int reg)
{
  if (reg < 8)
  {
    const uint16_t v = uint16_t(m_addr[(reg >> 1) & 3] << 6);
    return (reg & 1) ? uint8_t(v & 0xC0) : uint8_t(v >> 8);
  }
  if (reg == 8)
  {
    m_adcsrRead = m_adcsr;
    return m_adcsr;
  }
  return m_adcr;
}

void CH8ADC::Write(int reg, uint8_t data)
{
  if (reg == 8)
  {
    const uint8_t keepF = (data & 0x80) ? 0x80 : uint8_t(~m_adcsrRead & 0x80);
    m_adcsr = uint8_t((data & 0x7F) | (m_adcsr & keepF));
    m_adcsrRead &= m_adcsr;
    if (m_adcsr & 0x20)
    {
      if (!m_busy)
        Start();
    }
    else
      m_busy = false;
  }
  else if (reg == 9)
    m_adcr = data | 0x7F;
}

void CH8ADC::Trigger()
{
  if ((m_adcr & 0x80) && !m_busy)
  {
    m_adcsr |= 0x20;
    Start();
  }
}

void CH8ADC::Start()
{
  m_busy = true;
  m_scanCh = (m_adcsr & 0x10) ? (m_adcsr & 4) : (m_adcsr & 7);
  m_left = (m_adcsr & 8) ? 134 : 266;
}

void CH8ADC::Convert()
{
  const int ch = m_scanCh;
  m_addr[ch & 3] = uint16_t(m_host ? (m_host->ADCInput(ch) & 0x3FF) : 0);
  const bool scan = (m_adcsr & 0x10) != 0;
  const int last = m_adcsr & 7;
  if (!scan)
  {
    m_adcsr = uint8_t((m_adcsr | 0x80) & ~0x20);
    m_busy = false;
    return;
  }
  if (ch == last)
  {
    m_adcsr |= 0x80;
    m_scanCh = last & 4;
  }
  else
    ++m_scanCh;
  m_left += (m_adcsr & 8) ? 134 : 266;
}

void CH8ADC::Advance(int states)
{
  if (!m_busy)
    return;
  m_left -= states;
  while (m_busy && m_left <= 0)
    Convert();
}

void CH8ADC::SaveState(CBlockFile *file)
{
  file->Write(m_addr, sizeof(m_addr));
  file->Write(&m_adcsr, sizeof(m_adcsr));
  file->Write(&m_adcr, sizeof(m_adcr));
  file->Write(&m_adcsrRead, sizeof(m_adcsrRead));
  file->Write(&m_busy, sizeof(m_busy));
  file->Write(&m_left, sizeof(m_left));
  file->Write(&m_scanCh, sizeof(m_scanCh));
}

void CH8ADC::LoadState(CBlockFile *file)
{
  file->Read(m_addr, sizeof(m_addr));
  file->Read(&m_adcsr, sizeof(m_adcsr));
  file->Read(&m_adcr, sizeof(m_adcr));
  file->Read(&m_adcsrRead, sizeof(m_adcsrRead));
  file->Read(&m_busy, sizeof(m_busy));
  file->Read(&m_left, sizeof(m_left));
  file->Read(&m_scanCh, sizeof(m_scanCh));
}


/******************************************************************************
 8-bit timer (H8/3337 family)
******************************************************************************/

void CH8Timer8::Reset()
{
  m_tcr = 0;
  m_tcsr = 0x10;
  m_tcor[0] = m_tcor[1] = 0xFF;
  m_tcnt = 0;
  m_tcsrRead = 0;
  m_extra = false;
  m_prescale = 0;
}

uint8_t CH8Timer8::Read(int reg)
{
  switch (reg)
  {
  case 0: return m_tcr;
  case 1: m_tcsrRead = m_tcsr & 0xE0; return m_tcsr;
  case 2: return m_tcor[0];
  case 3: return m_tcor[1];
  default: return m_tcnt;
  }
}

void CH8Timer8::Write(int reg, uint8_t data)
{
  switch (reg)
  {
  case 0: m_tcr = data; break;
  case 1:
    // the flags are cleared by writing 0 after reading 1; the outputs are written
    m_tcsr = uint8_t((m_tcsr & 0xE0 & (data | ~m_tcsrRead)) | 0x10 | (data & 0x0F));
    m_tcsrRead = 0;
    break;
  case 2: m_tcor[0] = data; break;
  case 3: m_tcor[1] = data; break;
  default: m_tcnt = data; break;
  }
}

void CH8Timer8::Tick()
{
  const int clear = (m_tcr >> 3) & 3;   // 1: on TCORA, 2: on TCORB
  if (m_tcnt == m_tcor[0])
  {
    m_tcsr |= 0x40;
    if (clear == 1) { m_tcnt = 0; return; }
  }
  if (m_tcnt == m_tcor[1])
  {
    m_tcsr |= 0x80;
    if (clear == 2) { m_tcnt = 0; return; }
  }
  if (++m_tcnt == 0)
    m_tcsr |= 0x20;
}

void CH8Timer8::Advance(int states)
{
  const int cks = m_tcr & 7;
  if (cks < 1 || cks > 3 || !m_div)
    return;     // stopped, or chained or external clocks (not emulated)
  const uint32_t div = uint32_t(m_div[(cks - 1) * 2 + (m_extra ? 1 : 0)]);
  m_prescale += uint32_t(states);
  while (m_prescale >= div)
  {
    m_prescale -= div;
    Tick();
  }
}

void CH8Timer8::SaveState(CBlockFile *file)
{
  file->Write(&m_tcr, sizeof(m_tcr));
  file->Write(&m_tcsr, sizeof(m_tcsr));
  file->Write(m_tcor, sizeof(m_tcor));
  file->Write(&m_tcnt, sizeof(m_tcnt));
  file->Write(&m_tcsrRead, sizeof(m_tcsrRead));
  file->Write(&m_extra, sizeof(m_extra));
  file->Write(&m_prescale, sizeof(m_prescale));
}

void CH8Timer8::LoadState(CBlockFile *file)
{
  file->Read(&m_tcr, sizeof(m_tcr));
  file->Read(&m_tcsr, sizeof(m_tcsr));
  file->Read(m_tcor, sizeof(m_tcor));
  file->Read(&m_tcnt, sizeof(m_tcnt));
  file->Read(&m_tcsrRead, sizeof(m_tcsrRead));
  file->Read(&m_extra, sizeof(m_extra));
  file->Read(&m_prescale, sizeof(m_prescale));
}
