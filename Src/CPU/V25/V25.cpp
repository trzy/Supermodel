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
 * V25.cpp
 *
 * NEC V25, from MAME's v25.cpp and v25sfr.cpp (license BSD-3-Clause,
 * copyright holders Bryan McPhail, Alex W. Jackson). See V25.h.
 */

#include "V25.h"
#include <algorithm>
#include <cstring>

namespace
{
  inline bool BIT(uint32_t v, unsigned n) { return ((v >> n) & 1) != 0; }
  inline uint32_t BIT(uint32_t v, unsigned n, unsigned w) { return (v >> n) & ((1u << w) - 1); }
}

#define LOG_BUSLOCK 0
#define LOGMASKED(...) do { } while (0)

typedef uint8_t BOOLEAN;
typedef uint8_t BYTE;
typedef uint16_t WORD;
typedef uint32_t DWORD;

#include "v25priv.ipp"

#define v25_common_device CV25
#define nec_common_device CV25


/******************************************************************************
 Prefetch, fetch
******************************************************************************/

void CV25::prefetch()
{
  m_prefetch_count--;
}

void CV25::do_prefetch()
{
  while (m_prefetch_count < 0)
  {
    m_prefetch_count++;
    if (m_cur_cycles > m_prefetch_cycles)
      m_cur_cycles -= m_prefetch_cycles;
    else
      m_icount -= m_prefetch_cycles;
  }

  if (m_prefetch_reset)
  {
    m_prefetch_count = 0;
    m_prefetch_reset = 0;
    return;
  }

  while (m_cur_cycles >= m_prefetch_cycles && m_prefetch_count < m_prefetch_size)
  {
    m_cur_cycles -= m_prefetch_cycles;
    m_prefetch_count++;
  }
}

uint8_t CV25::fetch()
{
  prefetch();
  return m_dr8((Sreg(PS) << 4) + m_ip++);
}

uint16_t CV25::fetchword()
{
  uint16_t r = fetch();
  r |= (fetch() << 8);
  return r;
}

#include "v25instr.h"
#include "necmacro.h"
#include "necea.h"
#include "necmodrm.h"

static uint8_t parity_table[256];

uint8_t CV25::fetchop()
{
  prefetch();
  uint8_t ret = m_dr8((Sreg(PS) << 4) + m_ip++);
  if (m_MF == 0 && m_v25v35_decryptiontable)
    ret = m_v25v35_decryptiontable[ret];
  return ret;
}


/******************************************************************************
 Timers
******************************************************************************/

void CV25::timer_adjust(int n, int64_t clocks, uint32_t param, int64_t period)
{
  Timer &t = m_timers[n];
  t.enabled = true;
  t.remaining = std::max<int64_t>(clocks, 1);
  t.period = period;
  t.elapsed = 0;
  t.param = param;
}

void CV25::run_timers(int64_t clocks)
{
  for (int n = 0; n < 4; n++)
  {
    Timer &t = m_timers[n];
    if (!t.enabled)
      continue;
    t.elapsed += clocks;
    t.remaining -= clocks;
    while (t.enabled && t.remaining <= 0)
    {
      const int64_t over = -t.remaining;
      if (t.period > 0)
      {
        t.remaining += t.period;
        t.elapsed = over;
      }
      else
        t.enabled = false;
      v25_timer_callback(t.param);
    }
  }
}

void CV25::v25_timer_callback(uint32_t param)
{
  if (param == INTTU2)
  {
    // Timer 1 reloads the current modulo at expiry. In timer 0's
    // one-shot mode, INTTU1 belongs to MD0 rather than TM1.
    tm1_w(m_MD1);
    if (!BIT(m_TMC0, 0))
      param |= INTTU1;
  }
  m_pending_irq |= param;
}

uint16_t CV25::tm1_r()
{
  if (BIT(m_TMC1, 7) && m_timers[2].enabled)
  {
    const int64_t ticks = m_timers[2].elapsed / (m_PCK * (BIT(m_TMC1, 6) ? 128 : 6));
    return uint16_t(m_TM1 - std::min<int64_t>(m_TM1, ticks));
  }
  return m_TM1;
}

void CV25::tm1_w(uint16_t d)
{
  m_TM1 = d;
  if (BIT(m_TMC1, 7))
    timer_adjust(2, int64_t(m_PCK) * (int64_t(d) + 1) * (BIT(m_TMC1, 6) ? 128 : 6), INTTU2);
}

void CV25::tmc0_w(uint8_t d)
{
  m_TMC0 = d;
  if (BIT(d, 0))   // oneshot mode
  {
    if (BIT(d, 7) && m_TM0 != 0)
      timer_adjust(0, int64_t(m_PCK) * m_TM0 * (BIT(d, 6) ? 128 : 12), INTTU0);
    else
      timer_stop(0);

    if (BIT(d, 5) && m_MD0 != 0)
      timer_adjust(1, int64_t(m_PCK) * m_MD0 * (BIT(d, 4) ? 128 : 12), INTTU1);
    else
      timer_stop(1);
  }
  else    // interval mode
  {
    if (BIT(d, 7))
    {
      const int64_t clocks = int64_t(m_PCK) * (int64_t(m_MD0) + 1) * (BIT(d, 6) ? 128 : 6);
      timer_adjust(0, clocks, INTTU0, clocks);
      timer_stop(1);
      m_TM0 = m_MD0;
    }
    else
    {
      timer_stop(0);
      timer_stop(1);
    }
  }
}

void CV25::tmc1_w(uint8_t d)
{
  // Stopping retains the current count; writing TS1=1 reloads MD1 even
  // if the timer was already running (V25/V35 hardware manual, chapter 9).
  m_TM1 = tm1_r();
  m_TMC1 = d & 0xc0;
  if (BIT(d, 7))
    tm1_w(m_MD1);
  else
    timer_stop(2);
}


/******************************************************************************
 Special function registers
******************************************************************************/

uint8_t CV25::read_irqcontrol(int source, uint8_t priority)
{
  return  (((m_pending_irq & source)     ? 0x80 : 0x00)
      | ((m_unmasked_irq & source)   ? 0x00 : 0x40)
      | ((m_macro_service & source)  ? 0x20 : 0x00)
      | ((m_bankswitch_irq & source) ? 0x10 : 0x00)
      | priority);
}

void CV25::write_irqcontrol(int source, uint8_t d)
{
  if (BIT(d, 7))
    m_pending_irq |= source;
  else
    m_pending_irq &= ~source;

  if (BIT(d, 6))
    m_unmasked_irq &= ~source;
  else
    m_unmasked_irq |= source;

  if (BIT(d, 5))
    m_macro_service |= source;
  else
    m_macro_service &= ~source;

  if (BIT(d, 4))
    m_bankswitch_irq |= source;
  else
    m_bankswitch_irq &= ~source;
}

uint8_t CV25::prc_r()
{
  uint8_t ret = m_RAMEN ? 0x40 : 0;
  switch (m_TB)
  {
  case 13: ret |= 0x04; break;
  case 16: ret |= 0x08; break;
  case 20: ret |= 0x0C; break;
  default: break;
  }
  switch (m_PCK)
  {
  case 4: ret |= 0x01; break;
  case 8: ret |= 0x02; break;
  default: break;
  }
  return ret;
}

void CV25::prc_w(uint8_t d)
{
  static const int timebases[4] = { 10, 13, 16, 20 };
  static const int clocks[4] = { 2, 4, 8, 0 };

  m_RAMEN = ((d & 0x40) == 0x40);
  m_TB = timebases[(d & 0x0C) >> 2];
  m_PCK = clocks[d & 0x03];
  if (m_PCK == 0)
    m_PCK = 8;

  const int64_t tb = int64_t(m_PCK) << m_TB;
  timer_adjust(3, tb, INTTB, tb);
}

uint8_t CV25::sfr_read(unsigned a)
{
  if (a < 0x100)
    return reinterpret_cast<const uint8_t *>(m_internal_ram)[a];

  switch (a)
  {
  case 0x100: return 0xFF;    // P0 (not connected)
  case 0x108:                 // P1 is combined with the interrupt lines
    return uint8_t(0xF0
        | (m_nmi_state     ? 0x00 : 0x01)
        | (m_intp_state[0] ? 0x00 : 0x02)
        | (m_intp_state[1] ? 0x00 : 0x04)
        | (m_intp_state[2] ? 0x00 : 0x08));
  case 0x110: return 0xFF;    // P2
  case 0x138: return 0xFF;    // PT
  case 0x140: return m_intm;
  case 0x144: case 0x145: case 0x146: return m_ems[a - 0x144];
  case 0x14C: return read_irqcontrol(INTP0, m_priority_intp);
  case 0x14D: return read_irqcontrol(INTP1, 7);
  case 0x14E: return read_irqcontrol(INTP2, 7);
  case 0x160: return m_rxb[0];
  case 0x165: return m_srms[0];
  case 0x166: return m_stms[0];
  case 0x168: return m_scm[0];
  case 0x169: return m_scc[0];
  case 0x16A: return m_brg[0];
  case 0x16B: return m_sce[0] | 0x80;
  case 0x16C: return read_irqcontrol(INTSER0, m_priority_ints0);
  case 0x16D: return read_irqcontrol(INTSR0, 7);
  case 0x16E: return read_irqcontrol(INTST0, 7);
  case 0x170: return m_rxb[1];
  case 0x175: return m_srms[1];
  case 0x176: return m_stms[1];
  case 0x178: return m_scm[1];
  case 0x179: return m_scc[1];
  case 0x17A: return m_brg[1];
  case 0x17B: return m_sce[1] | 0x80;
  case 0x17C: return read_irqcontrol(INTSER1, m_priority_ints1);
  case 0x17D: return read_irqcontrol(INTSR1, 7);
  case 0x17E: return read_irqcontrol(INTST1, 7);
  case 0x180: return uint8_t(m_TM0);
  case 0x181: return uint8_t(m_TM0 >> 8);
  case 0x182: return uint8_t(m_MD0);
  case 0x183: return uint8_t(m_MD0 >> 8);
  case 0x188: return uint8_t(tm1_r());
  case 0x189: return uint8_t(tm1_r() >> 8);
  case 0x18A: return uint8_t(m_MD1);
  case 0x18B: return uint8_t(m_MD1 >> 8);
  case 0x190: return m_TMC0;
  case 0x191: return m_TMC1;
  case 0x194: case 0x195: case 0x196: return m_tmms[a - 0x194];
  case 0x19C: return read_irqcontrol(INTTU0, m_priority_inttu);
  case 0x19D: return read_irqcontrol(INTTU1, 7);
  case 0x19E: return read_irqcontrol(INTTU2, 7);
  case 0x1A0: return m_dmac[0];
  case 0x1A1: return m_dmam[0];
  case 0x1A2: return m_dmac[1];
  case 0x1A3: return m_dmam[1];
  case 0x1AC: return read_irqcontrol(INTD0, m_priority_intd);
  case 0x1AD: return read_irqcontrol(INTD1, 7);
  case 0x1E1: return m_RFM;
  case 0x1E8: return uint8_t(m_WTC);
  case 0x1E9: return uint8_t(m_WTC >> 8);
  case 0x1EA: return uint8_t((m_F0 << 3) | (m_F1 << 5));
  case 0x1EB: return prc_r();
  case 0x1EC: return read_irqcontrol(INTTB, 7);
  case 0x1EF: return m_IRQS;
  case 0x1FC: return m_ISPR;
  case 0x1FF: return uint8_t(m_IDB >> 12);
  default:    return 0x00;
  }
}

void CV25::sfr_write(unsigned a, uint8_t d)
{
  if (a < 0x100)
  {
    reinterpret_cast<uint8_t *>(m_internal_ram)[a] = d;
    return;
  }

  auto lo = [](uint16_t w, uint8_t d) { return uint16_t((w & 0xFF00) | d); };
  auto hi = [](uint16_t w, uint8_t d) { return uint16_t((w & 0x00FF) | (d << 8)); };
  switch (a)
  {
  case 0x140: m_intm = d & 0x55; break;
  case 0x144: case 0x145: case 0x146: m_ems[a - 0x144] = d & 0xF7; break;
  case 0x14C: write_irqcontrol(INTP0, d); m_priority_intp = d & 7; break;
  case 0x14D: write_irqcontrol(INTP1, d); break;
  case 0x14E: write_irqcontrol(INTP2, d); break;
  case 0x162: m_txb[0] = d; break;
  case 0x165: m_srms[0] = d & 0xF7; break;
  case 0x166: m_stms[0] = d & 0xF7; break;
  case 0x168: m_scm[0] = d; break;
  case 0x169: m_scc[0] = d & 0x0F; break;
  case 0x16A: m_brg[0] = d; break;
  case 0x16C: write_irqcontrol(INTSER0, d & 0xD0); m_priority_ints0 = d & 7; break;
  case 0x16D: write_irqcontrol(INTSR0, d); break;
  case 0x16E: write_irqcontrol(INTST0, d); break;
  case 0x172: m_txb[1] = d; break;
  case 0x175: m_srms[1] = d & 0xF7; break;
  case 0x176: m_stms[1] = d & 0xF7; break;
  case 0x178: m_scm[1] = d; break;
  case 0x179: m_scc[1] = d & 0x0F; break;
  case 0x17A: m_brg[1] = d; break;
  case 0x17C: write_irqcontrol(INTSER1, d & 0xD0); m_priority_ints1 = d & 7; break;
  case 0x17D: write_irqcontrol(INTSR1, d); break;
  case 0x17E: write_irqcontrol(INTST1, d); break;
  case 0x180: m_TM0 = lo(m_TM0, d); break;
  case 0x181: m_TM0 = hi(m_TM0, d); break;
  case 0x182: m_MD0 = lo(m_MD0, d); break;
  case 0x183: m_MD0 = hi(m_MD0, d); break;
  case 0x188: tm1_w(lo(m_TM1, d)); break;
  case 0x189: tm1_w(hi(m_TM1, d)); break;
  case 0x18A: m_MD1 = lo(m_MD1, d); break;   // (takes effect at the next reload)
  case 0x18B: m_MD1 = hi(m_MD1, d); break;
  case 0x190: tmc0_w(d); break;
  case 0x191: tmc1_w(d); break;
  case 0x194: case 0x195: case 0x196: m_tmms[a - 0x194] = d & 0xF7; break;
  case 0x19C: write_irqcontrol(INTTU0, d); m_priority_inttu = d & 7; break;
  case 0x19D: write_irqcontrol(INTTU1, d); break;
  case 0x19E: write_irqcontrol(INTTU2, d); break;
  case 0x1A0: m_dmac[0] = d & 0x33; break;
  case 0x1A1: m_dmam[0] = d & 0xFC; break;
  case 0x1A2: m_dmac[1] = d & 0x33; break;
  case 0x1A3: m_dmam[1] = d & 0xFC; break;
  case 0x1AC: write_irqcontrol(INTD0, d); m_priority_intd = d & 7; break;
  case 0x1AD: write_irqcontrol(INTD1, d); break;
  case 0x1E1: m_RFM = d; break;
  case 0x1E8: m_WTC = lo(m_WTC, d); break;
  case 0x1E9: m_WTC = hi(m_WTC, d); break;
  case 0x1EA: m_F0 = BIT(d, 3); m_F1 = BIT(d, 5); break;
  case 0x1EB: prc_w(d); break;
  case 0x1EC: write_irqcontrol(INTTB, d & 0xC0); break;   // no macro service, bank switching or priority
  case 0x1FF: m_IDB = (uint32_t(d) << 12) | 0xE00; break;
  default:    break;   // (ports and their mode registers: not connected)
  }
}

uint16_t CV25::sfr_read_word(unsigned a)
{
  a &= ~1u;
  if (a == 0x188)
    return tm1_r();
  return uint16_t(sfr_read(a) | (sfr_read(a + 1) << 8));
}

void CV25::sfr_write_word(unsigned a, uint16_t d)
{
  a &= ~1u;
  switch (a)
  {
  case 0x180: m_TM0 = d; break;
  case 0x182: m_MD0 = d; break;
  case 0x188: tm1_w(d); break;
  case 0x18A: m_MD1 = d; break;
  case 0x1E8: m_WTC = d; break;
  default:
    sfr_write(a, uint8_t(d));
    sfr_write(a + 1, uint8_t(d >> 8));
    break;
  }
}

uint8_t CV25::v25_read_byte(unsigned a)
{
  if (((a & 0xffe00) == m_IDB && (m_RAMEN || BIT(a, 8))) || a == 0xfffff)
    return m_data.read_byte(a & 0x1ff);
  else
    return m_program->read_byte(a);
}

uint16_t CV25::v25_read_word(unsigned a)
{
  if (BIT(a, 0))
    return uint16_t(v25_read_byte(a) | (v25_read_byte(a + 1) << 8));

  // not sure about this - manual says FFFFC-FFFFE are "reserved"
  if (a == 0xffffe)
    return uint16_t(m_program->read_byte(a) | (m_data.read_byte(0x1ff) << 8));
  else if ((a & 0xffe00) == m_IDB && (m_RAMEN || BIT(a, 8)))
    return m_data.read_word(a & 0x1ff);
  else
    return m_program->read_word(a);
}

void CV25::v25_write_byte(unsigned a, uint8_t d)
{
  if (((a & 0xffe00) == m_IDB && (m_RAMEN || BIT(a, 8))) || a == 0xfffff)
    m_data.write_byte(a & 0x1ff, d);
  else
    m_program->write_byte(a, d);
}

void CV25::v25_write_word(unsigned a, uint16_t d)
{
  if (BIT(a, 0))
  {
    v25_write_byte(a, uint8_t(d));
    v25_write_byte(a + 1, uint8_t(d >> 8));
    return;
  }

  // not sure about this - manual says FFFFC-FFFFE are "reserved"
  if (a == 0xffffe)
  {
    m_program->write_byte(a, uint8_t(d));
    m_data.write_byte(0x1ff, uint8_t(d >> 8));
  }
  else if ((a & 0xffe00) == m_IDB && (m_RAMEN || BIT(a, 8)))
    m_data.write_word(a & 0x1ff, d);
  else
    m_program->write_word(a, d);
}

uint16_t CV25::io_read_word(offs_t a)
{
  return uint16_t(m_io->read_byte(a) | (m_io->read_byte((a + 1) & 0xffff) << 8));
}

void CV25::io_write_word(offs_t a, uint16_t v)
{
  m_io->write_byte(a, uint8_t(v));
  m_io->write_byte((a + 1) & 0xffff, uint8_t(v >> 8));
}


/******************************************************************************
 Interrupts, DMA
******************************************************************************/

void CV25::nec_interrupt(unsigned int_num, int source)
{
  uint32_t dest_seg, dest_off;

  m_rep_params = 0;
  i_pushf();
  m_TF = m_IF = 0;
  m_MF = m_mode_state;

  switch (source)
  {
  case BRKN:  /* force native mode */
    m_MF = 1;
    break;
  case BRKS:  /* force secure mode */
    if (m_v25v35_decryptiontable)
      m_MF = 0;
    break;
  case INT_IRQ:   /* get vector */
    int_num = standard_irq_callback(0, PC());
    break;
  default:
    break;
  }

  dest_off = read_mem_word(int_num * 4);
  dest_seg = read_mem_word(int_num * 4 + 2);

  PUSH(Sreg(PS));
  PUSH(m_ip);
  m_prev_ip = m_ip = (WORD)dest_off;
  Sreg(PS) = (WORD)dest_seg;
  CHANGE_PC;
}

void CV25::nec_bankswitch(unsigned bank_num)
{
  int tmp = CompressFlags();

  m_rep_params = 0;
  m_TF = m_IF = 0;
  m_MF = m_mode_state;

  SetRB(bank_num);

  Wreg(PSW_SAVE) = tmp;
  Wreg(PC_SAVE) = m_ip;
  m_prev_ip = m_ip = Wreg(VECTOR_PC);
  CHANGE_PC;
}

void CV25::nec_trap()
{
  (this->*s_nec_instruction[fetchop()])();
  nec_interrupt(NEC_TRAP_VECTOR, BRK);
}

void CV25::external_int()
{
  // interrupt sources subject to priority control
  constexpr uint32_t SOURCES = INTTU0 | INTTU1 | INTTU2 | INTD0 | INTD1 | INTP0 | INTP1 | INTP2
        | INTSER0 | INTSR0 | INTST0 | INTSER1 | INTSR1 | INTST1 | INTTB;

  int pending = m_pending_irq & m_unmasked_irq;

  if (pending & NMI_IRQ)
  {
    nec_interrupt(NEC_NMI_VECTOR, NMI_IRQ);
    m_pending_irq &= ~NMI_IRQ;
  }
  else if (pending & SOURCES)
  {
    int i = -1;
    uint32_t source = 0;
    uint8_t vector = 0;
    while (++i < 8)
    {
      if (m_ISPR & (1 << i)) break;

      if (m_priority_inttu == i)
      {
        if (pending & INTTU0) { source = INTTU0; vector = NEC_INTTU0_VECTOR; break; }
        if (pending & INTTU1) { source = INTTU1; vector = NEC_INTTU1_VECTOR; break; }
        if (pending & INTTU2) { source = INTTU2; vector = NEC_INTTU2_VECTOR; break; }
      }
      if (m_priority_intd == i)
      {
        if (pending & INTD0) { source = INTD0; vector = NEC_INTD0_VECTOR; break; }
        if (pending & INTD1) { source = INTD1; vector = NEC_INTD1_VECTOR; break; }
      }
      if (m_priority_intp == i)
      {
        if (pending & INTP0) { source = INTP0; vector = NEC_INTP0_VECTOR; break; }
        if (pending & INTP1) { source = INTP1; vector = NEC_INTP1_VECTOR; break; }
        if (pending & INTP2) { source = INTP2; vector = NEC_INTP2_VECTOR; break; }
      }
      if (m_priority_ints0 == i)
      {
        if (pending & INTSER0) { source = INTSER0; vector = NEC_INTSER0_VECTOR; break; }
        if (pending & INTSR0)  { source = INTSR0;  vector = NEC_INTSR0_VECTOR;  break; }
        if (pending & INTST0)  { source = INTST0;  vector = NEC_INTST0_VECTOR;  break; }
      }
      if (m_priority_ints1 == i)
      {
        if (pending & INTSER1) { source = INTSER1; vector = NEC_INTSER1_VECTOR; break; }
        if (pending & INTSR1)  { source = INTSR1;  vector = NEC_INTSR1_VECTOR;  break; }
        if (pending & INTST1)  { source = INTST1;  vector = NEC_INTST1_VECTOR;  break; }
      }
      if (i == 7 && (pending & INTTB))
      {
        source = INTTB;
        vector = NEC_INTTB_VECTOR;
        break;
      }
    }

    if (source != 0)
    {
      m_pending_irq &= ~source;
      if (!(m_macro_service & source))   // (macro service is not implemented)
      {
        m_IRQS = vector;
        m_ISPR |= (1 << i);
        if (m_bankswitch_irq & source)
          nec_bankswitch(i);
        else
          nec_interrupt(vector, source);
      }
    }
  }
  else if (pending & INT_IRQ)
  {
    /* the actual vector is retrieved after pushing flags */
    /* and clearing the IF */
    nec_interrupt((uint32_t)-1, INT_IRQ);
    m_irq_state = CLEAR_LINE;
    m_pending_irq &= ~INT_IRQ;
  }
}

// Single step and burst mode start from the TDMA bit; the modes driven by the
// DMARQ pin are not connected
bool CV25::dma_requested(unsigned n) const
{
  if (!BIT(m_dmam[n], 3))
    return false;
  switch (BIT(m_dmam[n], 5, 3))
  {
  case 0: case 4:
    return BIT(m_dmam[n], 2);
  default:
    return false;
  }
}

void CV25::dma_process()
{
  uint16_t sar = m_internal_ram[m_dma_channel * 4];
  uint16_t dar = m_internal_ram[m_dma_channel * 4 + 1];
  uint16_t sarh_darh = m_internal_ram[m_dma_channel * 4 + 2];
  uint8_t dmamode = uint8_t(BIT(m_dmam[m_dma_channel], 5, 3));
  bool w = BIT(m_dmam[m_dma_channel], 4);

  uint32_t saddr = ((uint32_t(sarh_darh) & 0xff00) << 4) + sar;
  uint32_t daddr = ((uint32_t(sarh_darh) & 0x00ff) << 12) + dar;

  // memory to memory (the only modes that reach here)
  if (w)
    v25_write_word(daddr, v25_read_word(saddr));
  else
    v25_write_byte(daddr, v25_read_byte(saddr));
  CLK(w ? 8 : 4);

  // Update source and destination based on address control
  uint8_t dmac = m_dmac[m_dma_channel];
  if (BIT(dmac, 0, 2) == 1)
    m_internal_ram[m_dma_channel * 4] = sar + (w ? 2 : 1);
  else if (BIT(dmac, 0, 2) == 2)
    m_internal_ram[m_dma_channel * 4] = sar - (w ? 2 : 1);
  if (BIT(dmac, 4, 2) == 1)
    m_internal_ram[m_dma_channel * 4 + 1] = dar + (w ? 2 : 1);
  else if (BIT(dmac, 4, 2) == 2)
    m_internal_ram[m_dma_channel * 4 + 1] = dar - (w ? 2 : 1);

  // Update TC
  uint16_t tc = --m_internal_ram[m_dma_channel * 4 + 3];
  if (tc == 0)
  {
    m_dmam[m_dma_channel] &= 0xf0; // disable channel
    m_pending_irq |= m_dma_channel ? INTD1 : INTD0; // request interrupt
  }

  if (dmamode == 0 || dmamode > 4 || tc == 0)
  {
    // Single step/single transfer modes (or end of burst)
    m_last_dma_channel = m_dma_channel;
    m_dma_channel = -1;
  }
}


/******************************************************************************
 Opcodes
******************************************************************************/

#include "necinstr.hxx"
#include "v25instr.hxx"


/******************************************************************************
 Execution
******************************************************************************/

void CV25::SetIRQLine(int irqline, int state)
{
  switch (irqline)
  {
  case 0:
    m_irq_state = state;
    if (state == CLEAR_LINE)
      m_pending_irq &= ~INT_IRQ;
    else
    {
      m_pending_irq |= INT_IRQ;
      m_halted = 0;
    }
    break;
  case INPUT_LINE_NMI:
    if (m_nmi_state == uint32_t(state)) return;
    m_nmi_state = state;
    if (state != CLEAR_LINE)
    {
      m_pending_irq |= NMI_IRQ;
      m_halted = 0;
    }
    break;
  case 10: case 11: case 12:   // INTP0..2, edge triggered
    irqline -= 10;
    if (m_intp_state[irqline] == uint32_t(state)) return;
    m_intp_state[irqline] = state;
    if (state != CLEAR_LINE)
      m_pending_irq |= (INTP0 << irqline);
    break;
  case 20:   // POLL
    m_poll_state = state;
    break;
  }
}

// HALT ends with an interrupt request the priority controller would take
bool CV25::halt_wake()
{
  int pending = m_pending_irq & m_unmasked_irq;
  if (!pending)
    return false;
  for (int i = 0; i < 8; i++)
  {
    if (m_ISPR & (1 << i)) break;
    if (m_priority_inttu == i && (pending & (INTTU0|INTTU1|INTTU2))) return true;
    if (m_priority_intd == i && (pending & (INTD0|INTD1))) return true;
    if (m_priority_intp == i && (pending & (INTP0|INTP1|INTP2))) return true;
    if (m_priority_ints0 == i && (pending & (INTSER0|INTSR0|INTST0))) return true;
    if (m_priority_ints1 == i && (pending & (INTSER1|INTSR1|INTST1))) return true;
    if (i == 7 && (pending & INTTB)) return true;
  }
  return false;
}

int CV25::Run(int clocks)
{
  const int total = clocks + m_clockCarry;
  m_icount = total / m_PCK;
  m_clockCarry = total % m_PCK;
  const int pck = m_PCK;
  const int start = m_icount;

  while (m_icount > 0)
  {
    if (m_halted)
    {
      if (halt_wake())
        m_halted = 0;
      else
      {
        // wait for the timers, a few cycles at a time
        const int step = std::min(m_icount, 16);
        m_icount -= step;
        run_timers(int64_t(step) * pck);
        continue;
      }
    }

    const int before = m_icount;
    if (m_dma_channel != -1)
      dma_process();
    else
    {
      // Dispatch IRQ
      m_prev_ip = m_ip;
      if (m_no_interrupt == 0 && (m_pending_irq & m_unmasked_irq))
      {
        if (m_pending_irq & NMI_IRQ)
          external_int();
        else if (m_IF)
          external_int();
      }

      // No interrupt allowed between last instruction and this one
      if (m_no_interrupt)
        m_no_interrupt--;

      m_cur_cycles = 0;

      if (m_rep_params)
        cont_rep();
      else
        (this->*s_nec_instruction[fetchop()])();

      do_prefetch();

      if (dma_requested(0) || dma_requested(1))
      {
        if (dma_requested(1 - m_last_dma_channel))
          m_dma_channel = int8_t(1 - m_last_dma_channel);
        else
          m_dma_channel = m_last_dma_channel;
      }
    }
    run_timers(int64_t(before - m_icount) * pck);
  }

  return (start - m_icount) * pck;
}

void CV25::Reset()
{
  m_ip = 0;
  m_prev_ip = 0;
  m_rep_ip = 0;
  m_IBRK = 1;
  m_F0 = 0;
  m_F1 = 0;
  m_TF = 0;
  m_IF = 0;
  m_DF = 0;
  m_SignVal = 0;
  m_AuxVal = 0;
  m_OverVal = 0;
  m_ZeroVal = 1;
  m_CarryVal = 0;
  m_ParityVal = 1;
  m_pending_irq = 0;
  m_unmasked_irq = INT_IRQ | NMI_IRQ;
  m_macro_service = 0;
  m_bankswitch_irq = 0;
  m_priority_inttu = 7;
  m_priority_intd = 7;
  m_priority_intp = 7;
  m_priority_ints0 = 7;
  m_priority_ints1 = 7;
  m_IRQS = m_ISPR = 0;
  m_nmi_state = 0;
  m_irq_state = 0;
  m_poll_state = 1;
  m_mode_state = m_MF = (m_v25v35_decryptiontable) ? 0 : 1;
  m_intm = 0;
  m_halted = 0;
  m_rep_params = 0;
  m_io_retry = false;
  m_no_interrupt = 0;
  m_prefetch_count = 0;
  m_prefetch_reset = 0;
  m_seg_prefix = 0;
  m_clockCarry = 0;

  m_TMC0 = m_TMC1 = 0;
  for (int i = 0; i < 2; i++)
  {
    m_scm[i] = m_scc[i] = m_brg[i] = m_sce[i] = m_txb[i] = m_rxb[i] = 0;
    m_dmam[i] = 0;
  }
  m_dma_channel = -1;
  m_last_dma_channel = 0;

  m_RAMEN = 1;
  m_TB = 20;
  m_PCK = 8;
  m_RFM = 0xfc;
  m_WTC = 0xffff;
  m_IDB = 0xffe00;

  for (auto &t : m_timers)
    t = Timer();
  const int64_t tb = int64_t(m_PCK) << m_TB;
  timer_adjust(3, tb, INTTB, tb);

  SetRB(7);
  Sreg(PS) = 0xffff;
  Sreg(SS) = 0;
  Sreg(DS0) = 0;
  Sreg(DS1) = 0;

  CHANGE_PC;
}

void CV25::Init(IBus *bus, const uint8_t *decryptionTable)
{
  static const WREGS wreg_name[8] = { AW, CW, DW, BW, SP, BP, IX, IY };
  static const BREGS breg_name[8] = { AL, CL, DL, BL, AH, CH, DH, BH };

  m_bus = bus;
  m_v25v35_decryptiontable = decryptionTable;

  for (unsigned i = 0; i < 256; i++)
  {
    unsigned c = 0;
    for (unsigned j = i; j > 0; j >>= 1)
      if (j & 1) c++;
    parity_table[i] = !(c & 1);
  }
  for (unsigned i = 0; i < 256; i++)
  {
    Mod_RM.reg.b[i] = breg_name[(i & 0x38) >> 3];
    Mod_RM.reg.w[i] = wreg_name[(i & 0x38) >> 3];
  }
  for (unsigned i = 0xc0; i < 0x100; i++)
  {
    Mod_RM.RM.w[i] = wreg_name[i & 7];
    Mod_RM.RM.b[i] = breg_name[i & 7];
  }

  memset(m_internal_ram, 0, sizeof(m_internal_ram));
  m_TM0 = m_MD0 = m_TM1 = m_MD1 = 0;
  m_dmac[0] = m_dmac[1] = 0;
  std::fill_n(m_intp_state, 3, 0);
  std::fill_n(m_ems, 3, 0);
  std::fill_n(m_srms, 2, 0);
  std::fill_n(m_stms, 2, 0);
  std::fill_n(m_tmms, 3, 0);
  m_cur_cycles = 0;
  m_prefix_base = 0;
  m_EA = 0;
  m_EO = 0;
  m_E16 = 0;
  Reset();
}

CV25::CV25()
{
  m_programSpace.cpu = this;
  m_ioSpace.cpu = this;
  m_data.cpu = this;
  m_program = &m_programSpace;
  m_io = &m_ioSpace;
  m_prefetch_size = 6;
  m_prefetch_cycles = 2;
  m_chip_type = V25_TYPE;
  m_has_div_quirk = true;   // (MAME: unconfirmed for the V25, assumed)
  m_v25v35_decryptiontable = nullptr;
}


/******************************************************************************
 Save states
******************************************************************************/

#define V25_STATE(X) \
  X(m_internal_ram) X(m_ip) X(m_prev_ip) X(m_rep_ip) \
  X(m_SignVal) X(m_AuxVal) X(m_OverVal) X(m_ZeroVal) X(m_CarryVal) X(m_ParityVal) \
  X(m_IBRK) X(m_F0) X(m_F1) X(m_TF) X(m_IF) X(m_DF) X(m_MF) X(m_RBW) X(m_RBB) \
  X(m_pending_irq) X(m_unmasked_irq) X(m_macro_service) X(m_bankswitch_irq) \
  X(m_priority_inttu) X(m_priority_intd) X(m_priority_intp) X(m_priority_ints0) X(m_priority_ints1) \
  X(m_ems) X(m_srms) X(m_stms) X(m_tmms) X(m_IRQS) X(m_ISPR) \
  X(m_nmi_state) X(m_irq_state) X(m_poll_state) X(m_mode_state) X(m_intp_state) \
  X(m_intm) X(m_no_interrupt) X(m_halted) X(m_rep_params) \
  X(m_TM0) X(m_MD0) X(m_TM1) X(m_MD1) X(m_TMC0) X(m_TMC1) X(m_timers) \
  X(m_scm) X(m_scc) X(m_brg) X(m_sce) X(m_txb) X(m_rxb) \
  X(m_dmac) X(m_dmam) X(m_dma_channel) X(m_last_dma_channel) \
  X(m_RAMEN) X(m_TB) X(m_PCK) X(m_RFM) X(m_WTC) X(m_IDB) \
  X(m_prefetch_count) X(m_prefetch_reset) X(m_prefix_base) X(m_seg_prefix) X(m_clockCarry)

void CV25::SaveState(CBlockFile *state, const char *name)
{
  state->NewBlock(name, __FILE__);
#define V25_WRITE(m) state->Write(m);
  V25_STATE(V25_WRITE)
#undef V25_WRITE
}

void CV25::LoadState(CBlockFile *state, const char *name)
{
  if (Result::OKAY != state->FindBlock(name))
    return;
#define V25_READ(m) state->Read(m);
  V25_STATE(V25_READ)
#undef V25_READ
}
