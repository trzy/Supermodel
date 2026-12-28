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
 * M37710.cpp
 *
 * Based on original work by R. Belmont and Karl Stenerud in MAME. Portions
 * Copyright (c) R. Belmont and Karl Stenerud, used under the BSD 3-Clause
 * License: see Docs/README.txt.
 *
 * Ported to Supermodel from MAME (src/devices/cpu/m37710/m37710.cpp). See
 * M37710.h for the port notes.
 */

/*
    Mitsubishi M37702/37710/37720 CPU Emulator

    The 7700 series is based on the WDC 65C816 core, with the following
    notable changes:

    - Second 16-bit accumulator called "B" (on the 65816, "A" and "B" were the
      two 8-bit halves of the 16-bit "C" accumulator).
    - 6502 emulation mode and XCE instruction are not present.
    - No NMI line.  BRK and the watchdog interrupt are non-maskable, but there
      is no provision for the traditional 6502/65816 NMI line.
    - 3-bit interrupt priority levels like the 68000.  Interrupts in general
      are very different from the 65816.
    - New single-instruction immediate-to-memory move instructions (LDM)
      replaces STZ.
    - CLM and SEM (clear and set "M" status bit) replace CLD/SED.  Decimal
      mode is still available via REP/SEP instructions.
    - INC and DEC (0x1A and 0x3A) switch places for no particular reason.
    - The microcode bug that caused MVN/NVP to take 2 extra cycles per byte
      on the 65816 seems to have been fixed.
    - The WDM (0x42) and BIT immediate (0x89) instructions are now prefixes.
      0x42 when used before an instruction involving the A accumulator makes
      it use the B accumulator instead.  0x89 adds multiply and divide
      opcodes, which the real 65816 doesn't have.
    - The 65C816 preserves the upper 8 bits of A when in 8-bit M mode, but
      not the upper 8 bits of X or Y when in 8-bit X.  The 7700 preserves
      the top bits of all registers in all modes (code in the C74 BIOS
      starting at d881 requires this!).
    - Unlike the 65C816, the program bank register (known here as PG) is
      incremented when PC overflows from 0xFFFF, and may be incremented or
      decremented when the address for a relative branch is calculated.
    - The external bus, if used, allows for 16-bit transfers, and can be
      dynamically reduced to 8 bits by asserting the BYTE input. (The
      65C816 has an 8-bit data bus.) Internal memory is also 16 bits wide,
      but parallel port registers must be accessed as individual bytes.

    The various 7700 series models differ primarily by their on board
    peripherals.  The 7750 and later models do include some additional
    instructions, vs. the 770x/1x/2x, notably signed multiply/divide and
    sign extension opcodes.

    Peripherals common across the 7700 series include: programmable timers,
    digital I/O ports, and analog to digital converters.

    Reference: 7700 Family Software User's Manual (instruction set)
               7702/7703 Family User's Manual (on-board peripherals)
           7720 Family User's Manual

    Emulator by R. Belmont.
    Based on G65816 Emulator by Karl Stenrud.

    History:
    - v1.0  RB  First version, basic operation OK, timers not complete
    - v1.1  RB  Data bus is 16-bit, dozens of bugfixes to IRQs, opcodes,
                    and opcode mapping.  New opcodes added, internal timers added.
    - v1.2  RB  Fixed execution outside of bank 0, fixed LDM outside of bank 0,
                fixed so top 8 bits of X & Y are preserved while in 8-bit mode,
        added save state support.
*/

#include "M37710.h"
#include "M37710Disasm.h"
#include "BlockFile.h"
#include "OSD/Logger.h"

#include <algorithm>
#include <climits>
#include <cstring>

#include "m37710cm.hxx"
#include "m37710il.hxx"

namespace
{
	// lib/util/coretmpl.h
	template <typename T> constexpr int BIT(T x, int n) { return int((x >> n) & 1); }

	constexpr uint32_t ADDR_MASK = 0xffffff;
}


// ---------------------------------------------------------------------------
// Supermodel port: memory (MAME's internal maps + the external bus)
// ---------------------------------------------------------------------------

// Internal special function registers: 0x00-0x7F, except 0x02-0x09 on the
// M37710S4 (MAME's m37710s4_device::map leaves P0-P3 to the external bus).
bool CM37710::IsSFR(uint32_t a) const
{
	if (a >= 0x80)
		return false;
	if (m_variant == M37710S4 && a >= 0x02 && a <= 0x09)
		return false;
	return true;
}

uint8_t CM37710::ReadByte(uint32_t a)
{
	a &= ADDR_MASK;
	if (a < 0x80)
	{
		if (IsSFR(a))
			return SFRRead(a);
	}
	else if (a < m_ramEnd)
		return m_ram[a - 0x80];
	else if (m_hasROM && a >= 0xc000 && a <= 0xffff)
		return m_rom[a - 0xc000];
	return m_bus ? m_bus->Read8(a) : 0xff;
}

void CM37710::WriteByte(uint32_t a, uint8_t d)
{
	a &= ADDR_MASK;
	if (a < 0x80)
	{
		if (IsSFR(a))
		{
			SFRWrite(a, d);
			return;
		}
	}
	else if (a < m_ramEnd)
	{
		m_ram[a - 0x80] = d;
		return;
	}
	else if (m_hasROM && a >= 0xc000 && a <= 0xffff)
		return;   // internal mask ROM
	if (m_bus)
		m_bus->Write8(a, d);
}

// MAME's read_word()/m_cache.read_word(): aligned, bit 0 ignored. Every internal
// region (SFRs, RAM, ROM) starts and ends on an even address, so a word is
// either all internal or all external.
uint16_t CM37710::ReadWord(uint32_t a)
{
	a &= ADDR_MASK & ~1u;
	if ((a < 0x80 && IsSFR(a)) || (a >= 0x80 && a < m_ramEnd) || (m_hasROM && a >= 0xc000 && a <= 0xffff))
		return uint16_t(ReadByte(a) | (ReadByte(a + 1) << 8));
	return m_bus ? m_bus->Read16(a) : 0xffff;
}

void CM37710::WriteWord(uint32_t a, uint16_t d)
{
	a &= ADDR_MASK & ~1u;
	if ((a < 0x80 && IsSFR(a)) || (a >= 0x80 && a < m_ramEnd) || (m_hasROM && a >= 0xc000 && a <= 0xffff))
	{
		WriteByte(a, uint8_t(d));
		WriteByte(a + 1, uint8_t(d >> 8));
		return;
	}
	if (m_bus)
		m_bus->Write16(a, d);
}

// MAME's read_word_unaligned()/write_word_unaligned() on a 16-bit LE bus
uint16_t CM37710::ReadWordUnaligned(uint32_t a)
{
	a &= ADDR_MASK;
	if (a & 1)
		return uint16_t(ReadByte(a) | (ReadByte((a + 1) & ADDR_MASK) << 8));
	return ReadWord(a);
}

void CM37710::WriteWordUnaligned(uint32_t a, uint16_t d)
{
	a &= ADDR_MASK;
	if (a & 1)
	{
		WriteByte(a, uint8_t(d));
		WriteByte((a + 1) & ADDR_MASK, uint8_t(d >> 8));
		return;
	}
	WriteWord(a, d);
}

uint8_t CM37710::PeekByte(uint32_t a)
{
	a &= ADDR_MASK;
	if (a < 0x80)
	{
		if (IsSFR(a))
			return 0;
	}
	else if (a < m_ramEnd)
		return m_ram[a - 0x80];
	else if (m_hasROM && a >= 0xc000 && a <= 0xffff)
		return m_rom[a - 0xc000];
	if (m_disasmRead)
		return m_disasmRead(a);
	return m_bus ? m_bus->Read8(a) : 0xff;
}


// ---------------------------------------------------------------------------
// Special function registers (MAME's internal maps, byte by byte)
// ---------------------------------------------------------------------------

namespace
{
	// interrupt control registers 0x70-0x7F -> MAME line/level
	const int s_intControlLevel[16] =
	{
		4,  // 0x70 A-D converter        (M37710_LINE_ADC)
		7,  // 0x71 UART0 transmit       (M37710_LINE_UART0XMIT)
		8,  // 0x72 UART0 receive        (M37710_LINE_UART0RECV)
		5,  // 0x73 UART1 transmit       (M37710_LINE_UART1XMIT)
		6,  // 0x74 UART1 receive        (M37710_LINE_UART1RECV)
		16, // 0x75 timer A0
		15, // 0x76 timer A1
		14, // 0x77 timer A2
		13, // 0x78 timer A3
		12, // 0x79 timer A4
		11, // 0x7A timer B0
		10, // 0x7B timer B1
		9,  // 0x7C timer B2
		19, // 0x7D INT0
		18, // 0x7E INT1
		17  // 0x7F INT2
	};
}

uint8_t CM37710::SFRRead(uint32_t a)
{
	// Ports. MAME: port_r<0> on 0x02-0x15 (even bytes) and port_r<1> on
	// 0x02-0x11 (odd bytes) on the M37702M2; port_r<4> on 0x0A-0x15 and
	// port_r<5> on 0x0A-0x11 on the M37710S4. With offset counted in words
	// from 0x02, port = (offset & ~1) + (odd byte), and bit 0 of the offset
	// selects the direction register.
	if (a >= 0x02 && a <= 0x15)
	{
		bool odd = (a & 1) != 0;
		if (!odd || a <= 0x11)
		{
			int k = int(a - 2) >> 1;
			int p = (k & ~1) + (odd ? 1 : 0);
			return BIT(k, 0) ? get_port_dir(p) : get_port_reg(p);
		}
		return 0;
	}

	switch (a)
	{
	case 0x1e: return m_ad_control;     // ad_control_r
	case 0x1f: return m_ad_sweep;       // ad_sweep_r
	case 0x30: return uart_mode_r(0);
	case 0x34: return m_uart_ctrl_reg0[0];
	case 0x35: return m_uart_ctrl_reg1[0];
	case 0x38: return uart_mode_r(1);
	case 0x3c: return m_uart_ctrl_reg0[1];
	case 0x3d: return m_uart_ctrl_reg1[1];
	case 0x36: case 0x37: case 0x3e: case 0x3f:
		return 0;                       // uart0/1_rbuf_r: always 0
	case 0x40: return m_count_start;    // count_start_r
	case 0x44: return m_up_down_reg & 0x1f;   // up_down_r: bits 7-5 read back as 0
	case 0x5e: return proc_mode_r();
	case 0x61: return m_watchdog_freq;  // watchdog_freq_r
	case 0x62: return 0;                // waveform_mode_r (M37710S4): 0
	default: break;
	}

	if (a >= 0x20 && a <= 0x2f)         // ad_result_r (16-bit)
		return uint8_t(m_ad_result[(a - 0x20) >> 1] >> ((a & 1) * 8));
	if (a >= 0x46 && a <= 0x55)         // timer_reg_r (16-bit, & mem_mask)
		return uint8_t(m_timer_reg[(a - 0x46) >> 1] >> ((a & 1) * 8));
	if (a >= 0x56 && a <= 0x5d)         // timer_mode_r
		return m_timer_mode[a - 0x56];
	if (a >= 0x70 && a <= 0x7f)         // int_control_r<Level>
		return get_int_control(s_intControlLevel[a - 0x70]);

	return 0;                           // noprw()
}

void CM37710::SFRWrite(uint32_t a, uint8_t d)
{
	if (a >= 0x02 && a <= 0x15)
	{
		bool odd = (a & 1) != 0;
		if (!odd || a <= 0x11)
		{
			int k = int(a - 2) >> 1;
			int p = (k & ~1) + (odd ? 1 : 0);
			if (BIT(k, 0))
				set_port_dir(p, d);
			else
				set_port_reg(p, d);
		}
		return;
	}

	switch (a)
	{
	case 0x1e: ad_control_w(d); return;
	case 0x1f: m_ad_sweep = d; return;          // ad_sweep_w
	case 0x30: uart_mode_w(0, d); return;
	case 0x31: uart_baud_w(0, d); return;
	case 0x34: uart_ctrl_reg0_w(0, d); return;
	case 0x35: uart_ctrl_reg1_w(0, d); return;
	case 0x38: uart_mode_w(1, d); return;
	case 0x39: uart_baud_w(1, d); return;
	case 0x3c: uart_ctrl_reg0_w(1, d); return;
	case 0x3d: uart_ctrl_reg1_w(1, d); return;
	case 0x32: case 0x3a:                       // uart0/1_tbuf_w
		if (uartTransmit)
			uartTransmit(a == 0x3a ? 1 : 0, d);
		return;
	case 0x33: case 0x3b:                       // (the 9th bit)
		return;
	case 0x40: count_start_w(d); return;
	case 0x42: m_one_shot_start = d; return;    // one_shot_start_w
	case 0x44: m_up_down_reg = d; return;       // up_down_w
	case 0x5e: m_proc_mode = d; return;         // proc_mode_w
	case 0x60: return;                          // watchdog_timer_w: TODO in MAME
	case 0x61: m_watchdog_freq = d; return;     // watchdog_freq_w
	default: break;
	}

	// 0x1A/0x1C (M37710S4 da_reg_w), 0x62 (waveform_mode_w), 0x64-0x65
	// (pulse_output_w): MAME only logs these.
	if (a >= 0x46 && a <= 0x55)                 // timer_reg_w (16-bit, mem_mask)
	{
		if (a & 1)
			timer_reg_w((a - 0x46) >> 1, uint16_t(d << 8), 0xff00);
		else
			timer_reg_w((a - 0x46) >> 1, d, 0x00ff);
		return;
	}
	if (a >= 0x56 && a <= 0x5d)                 // timer_mode_w
	{
		m_timer_mode[a - 0x56] = d;
		return;
	}
	if (a >= 0x70 && a <= 0x7f)                 // int_control_w<Level>
	{
		set_int_control(s_intControlLevel[a - 0x70], d);
		return;
	}
}


// ---------------------------------------------------------------------------
// MAME m37710.cpp: interrupt vectors and on-board peripherals
// ---------------------------------------------------------------------------

/* interrupt control mapping */

const int CM37710::m37710_irq_vectors[M37710_INTERRUPT_MAX] =
{
	// maskable
	0xffce, // DMA3
	0xffd0, // DMA2
	0xffd2, // DMA1
	0xffd4, // DMA0
	0xffd6, // A-D converter
	0xffd8, // UART1 transmit
	0xffda, // UART1 receive
	0xffdc, // UART0 transmit
	0xffde, // UART0 receive
	0xffe0, // Timer B2
	0xffe2, // Timer B1
	0xffe4, // Timer B0
	0xffe6, // Timer A4
	0xffe8, // Timer A3
	0xffea, // Timer A2
	0xffec, // Timer A1
	0xffee, // Timer A0
	0xfff0, // external INT2 pin
	0xfff2, // external INT1 pin
	0xfff4, // external INT0 pin

	// non-maskable
	0xfff6, // watchdog timer
	0xfff8, // debugger control (not used in shipping ICs?)
	0xfffa, // BRK
	0xfffc, // divide by zero
	0xfffe, // RESET
};

// TIMER_CALLBACK_MEMBER( m37710_cpu_device::m37710_timer_cb ), run at the
// timer's expiry time (m_cbTime)
void CM37710::m37710_timer_cb(int which)
{
	int curirq = M37710_LINE_TIMERA0 - which;

//  logerror("Timer %d expired\n", which);

	// m_timers[which]->adjust(m_reload[which], param);
	// (a zero period would re-fire at the same time forever; it can't happen,
	// m37710_recalc_timer() never sets one)
	ScheduleEvent(which, m_reload[which] ? m_cbTime + m_reload[which] : NEVER);

	m37710_set_irq_line(curirq, ASSERT_LINE);
	// signal_interrupt_trigger(): MAME spin_until_trigger() support, not needed
}

void CM37710::m37710_external_tick(int timer, int state)
{
	// we only care if the state is "on"
	if (!state)
	{
		return;
	}

	// check if enabled and in event counter mode
	if (BIT(m_count_start, timer))
	{
		if ((m_timer_mode[timer] & 0x3) == 1)
		{
			int upcount = 0;

			// timer b always counts down
			if (timer <= 4)
			{
				if (BIT(m_timer_mode[timer], 4))
				{
					// up/down determined by timer out pin
					upcount = m_timer_out[timer];
				}
				else
					upcount = m_up_down_reg >> timer & 1;
			}

			if (upcount)
				m_timer_reg[timer]++;
			else
				m_timer_reg[timer]--;
		}
		else
		{
			logerror("M37710: external tick for timer %d, not in event counter mode!\n", timer);
		}
	}
}

void CM37710::m37710_recalc_timer(int timer)
{
	int tval;
	uint64_t time;
	static const int tscales[4] = { 2, 16, 64, 512 };

	// check if enabled
	if (BIT(m_count_start, timer))
	{
		// set the timer's value
		tval = m_timer_reg[timer];

		// HACK: ignore if timer is 8MHz (MAME slows down to a crawl)
		if (tval == 0 && (m_timer_mode[timer]&0xc0) == 0) return;

		// check timer's mode
		// modes are slightly different between timer groups A and B
		// (Supermodel port: clocks_to_attotime(n) is n / 2 CPU cycles)
		if (timer < 5)
		{
			switch (m_timer_mode[timer] & 0x3)
			{
				case 0:         // timer mode
					time = uint64_t(tscales[m_timer_mode[timer]>>6] / 2);
					time *= uint64_t(tval + 1);

					ScheduleEvent(timer, Now() + time);
					m_reload[timer] = time;
					break;

				case 1:         // event counter mode
					break;

				case 2:     // one-shot pulse mode
					break;

				case 3:         // PWM mode
					break;
			}
		}
		else
		{
			switch (m_timer_mode[timer] & 0x3)
			{
				case 0:         // timer mode
					time = uint64_t(tscales[m_timer_mode[timer]>>6] / 2);
					time *= uint64_t(tval + 1);

					ScheduleEvent(timer, Now() + time);
					m_reload[timer] = time;
					break;

				case 1:         // event counter mode
					break;

				case 2:     // pulse period/pulse width measurement mode
					break;

				case 3:
					break;
			}
		}
	}
}

uint8_t CM37710::get_port_reg(int p)
{
	uint8_t d = m_port_dir[p];
	if (d != 0xff)
	{
		uint8_t in = portRead ? portRead(p) : 0xff;    // m_port_in_cb[p](0, ~d), default 0xff
		return uint8_t((in & ~d) | (m_port_regs[p] & d));
	}
	else
		return m_port_regs[p];
}

uint8_t CM37710::get_port_dir(int p)
{
	return m_port_dir[p];
}

void CM37710::set_port_reg(int p, uint8_t data)
{
	uint8_t d = m_port_dir[p];
	if (d != 0 && portWrite)
		portWrite(p, uint8_t(data & d));             // m_port_out_cb[p](0, data & d, d)
	m_port_regs[p] = data;
}

void CM37710::set_port_dir(int p, uint8_t data)
{
	m_port_dir[p] = data;
}

void CM37710::ad_control_w(uint8_t data)
{
	if (BIT(data, 6) && !BIT(m_ad_control, 6))
	{
		// A-D conversion clock may be selected as f2/4 or f2/2
		// (MAME: clocks_to_attotime(57 * 2 * (BIT(data, 7) ? 2 : 4)))
		ScheduleEvent(EVENT_AD, Now() + uint64_t(57 * (BIT(data, 7) ? 2 : 4)));
		if (BIT(data, 4))
			data &= 0xf8;
	}
	else if (!BIT(data, 6))
		ScheduleEvent(EVENT_AD, NEVER);

	m_ad_control = data;
}

// TIMER_CALLBACK_MEMBER(m37710_cpu_device::ad_timer_cb), run at the
// conversion's end time (m_cbTime)
void CM37710::ad_timer_cb()
{
	int line = m_ad_control & 0x07;

	m_ad_result[line] = adcRead ? adcRead(line) : 0;   // m_analog_cb[line](), default 0

	if (BIT(m_ad_control, 4))
		m_ad_control = uint8_t((m_ad_control & 0xf8) | ((line + 1) & 0x07));

	// repeat or sweep conversion
	if (BIT(m_ad_control, 3) || (BIT(m_ad_control, 4) && line != (m_ad_sweep & 0x03) * 2 + 1))
	{
		ScheduleEvent(EVENT_AD, m_cbTime + uint64_t(57 * (BIT(m_ad_control, 7) ? 2 : 4)));
	}
	else
	{
		// interrupt occurs only when conversion stops
		m37710_set_irq_line(M37710_LINE_ADC, ASSERT_LINE);
		m_ad_control &= 0xbf;
	}
}

uint8_t CM37710::uart_mode_r(int n)
{
	return m_uart_mode[n];
}

void CM37710::uart_mode_w(int n, uint8_t data)
{
	m_uart_mode[n] = data;
}

void CM37710::uart_baud_w(int n, uint8_t data)
{
	m_uart_baud[n] = data;
}

void CM37710::uart_ctrl_reg0_w(int n, uint8_t data)
{
	// Tx empty flag is read-only
	m_uart_ctrl_reg0[n] = uint8_t((data & ~8) | (m_uart_ctrl_reg0[n] & 8));
}

void CM37710::uart_ctrl_reg1_w(int n, uint8_t data)
{
	m_uart_ctrl_reg1[n] = uint8_t((m_uart_ctrl_reg1[n] & (BIT(data, 2) ? 0xfa : 0x0a)) | (data & 0x05));
}

void CM37710::count_start_w(uint8_t data)
{
	uint8_t prevdata = m_count_start;
	m_count_start = data;

	for (int i = 0; i < 8; i++)
		if (BIT(data, i) && !BIT(prevdata, i))
			m37710_recalc_timer(i);
}

void CM37710::timer_reg_w(int offset, uint16_t data, uint16_t mem_mask)
{
	m_timer_reg[offset] = uint16_t((data & mem_mask) | (m_timer_reg[offset] & ~mem_mask));
}

uint8_t CM37710::proc_mode_r()
{
	return m_proc_mode & 0xf7;
}

uint8_t CM37710::get_int_control(int level)
{
	uint8_t result = m_int_control[level];

	return result;
}

void CM37710::set_int_control(int level, uint8_t data)
{
	m_int_control[level] = data;

	//m37710_set_irq_line(offset, (data & 8) ? HOLD_LINE : CLEAR_LINE);
	m37710i_update_irqs();

	// level-sense interrupts are not implemented yet
	if ((level == M37710_LINE_IRQ0 || level == M37710_LINE_IRQ1 || level == M37710_LINE_IRQ2) && BIT(data, 5))
		logerror("error M37710: INT%d level-sense\n", M37710_LINE_IRQ0 - level);
}

const CM37710::opcode_func *const CM37710::m37710i_opcodes[4] =
{
	m37710i_opcodes_M0X0,
	m37710i_opcodes_M0X1,
	m37710i_opcodes_M1X0,
	m37710i_opcodes_M1X1,
};

const CM37710::opcode_func *const CM37710::m37710i_opcodes2[4] =
{
	m37710i_opcodes42_M0X0,
	m37710i_opcodes42_M0X1,
	m37710i_opcodes42_M1X0,
	m37710i_opcodes42_M1X1,
};

const CM37710::opcode_func *const CM37710::m37710i_opcodes3[4] =
{
	m37710i_opcodes89_M0X0,
	m37710i_opcodes89_M0X1,
	m37710i_opcodes89_M1X0,
	m37710i_opcodes89_M1X1,
};

/* internal functions */

void CM37710::m37710i_update_irqs()
{
	int curirq, pending = LINE_IRQ;
	int wantedIRQ = -1;
	int curpri = 0;

	for (curirq = M37710_INTERRUPT_MAX - 1; curirq >= 0; curirq--)
	{
		if ((pending & (1 << curirq)))
		{
			// this IRQ is set
			if (curirq < M37710_MASKABLE_INTERRUPTS)
			{
				int control = m_int_control[curirq];
				int thispri = control & 7;
				// logerror("line %d set, level %x curpri %x IPL %x\n", curirq, thispri, curpri, m_ipl);
				// it's maskable, check if the level works, also make sure it's acceptable for the current CPU level
				if (!FLAG_I && thispri > curpri && uint32_t(thispri) > m_ipl)
				{
					// mark us as the best candidate
					wantedIRQ = curirq;
					curpri = thispri;
				}
			}
			else
			{
				// non-maskable
				wantedIRQ = curirq;
				curpri = 7;
				break;  // no more processing, NMIs always win
			}
		}
	}

	if (wantedIRQ != -1)
	{
		// standard_irq_callback(wantedIRQ, REG_PG | REG_PC);  -- not ported (see M37710.h)

		// make sure we're running to service the interrupt
		CPU_STOPPED &= ~STOP_LEVEL_WAI;

		// auto-clear line
		m37710_set_irq_line(wantedIRQ, CLEAR_LINE);

		// let's do it...
		// push PB, then PC, then status
		CLK(13);
		m37710i_push_8(REG_PG>>16);
		m37710i_push_16(REG_PC);
		m37710i_push_8(m_ipl);
		m37710i_push_8(m37710i_get_reg_ps());

		// set I to 1, set IPL to the interrupt we're taking
		FLAG_I = IFLAG_SET;
		m_ipl = curpri;
		// then PG=0, PC=(vector)
		REG_PG = 0;
		REG_PC = m37710_read_16(m37710_irq_vectors[wantedIRQ]);
	}
}

/* external functions */

void CM37710::Reset()
{
	int i;

	/* Reset MAME timers */
	for (i = 0; i < 8; i++)
	{
		m_eventTime[i] = NEVER;     // m_timers[i]->reset();
		m_reload[i] = 0;            // attotime::zero
	}

	/* Start the CPU */
	CPU_STOPPED = 0;

	/* Reset internal registers */
	// port direction
	std::fill(std::begin(m_port_dir), std::end(m_port_dir), uint8_t(0));

	// A-D
	m_ad_control &= 7;
	m_ad_sweep = uint8_t((m_ad_sweep & ~0xdc) | 3);
	m_eventTime[EVENT_AD] = NEVER;  // m_ad_timer->reset();
	UpdateNextEvent();

	// UARTs
	for (i = 0; i < 2; i++)
	{
		m_uart_mode[i] = 0;
		m_uart_ctrl_reg0[i] = uint8_t((m_uart_ctrl_reg0[i] & 0xe0) | 8);
		m_uart_ctrl_reg1[i] = 2;
	}

	// timers
	m_count_start = 0;
	m_one_shot_start &= ~0x1f;
	m_up_down_reg = 0;
	for (i = 0; i < 8; i++)
		m_timer_mode[i] = 0;

	m_proc_mode = 0; // processor mode
	m_watchdog_freq &= ~1; // watchdog timer frequency
	// (m_rto_control, m_dram_control: M37720 only, not ported)

	// interrupt control
	for (i = 0; i <= M37710_LINE_TIMERA0; i++)
		m_int_control[i] &= ~0xf;
	for (i = M37710_LINE_IRQ2; i <= M37710_LINE_IRQ0; i++)
		m_int_control[i] &= ~0x3f;

	/* Clear IPL, m, x, D and set I */
	m_ipl = 0;
	FLAG_M = MFLAG_CLEAR;
	FLAG_X = XFLAG_CLEAR;
	FLAG_D = DFLAG_CLEAR;
	FLAG_I = IFLAG_SET;

	/* Clear all pending interrupts (should we really do this?) */
	LINE_IRQ = 0;
	IRQ_DELAY = 0;

	/* 37710 boots in full native mode */
	REG_DPR = 0;
	REG_PG = 0;
	REG_DT = 0;
	REG_S = (REG_S & 0xff) | 0x100;
	REG_XH = REG_X & 0xff00; REG_X &= 0xff;
	REG_YH = REG_Y & 0xff00; REG_Y &= 0xff;
	REG_B = REG_A & 0xff00; REG_A &= 0xff;
	REG_BB = REG_BA & 0xff00; REG_BA &= 0xff;

	/* Set the function tables to emulation mode */
	m37710i_set_execution_mode(EXECUTION_MODE_M0X0);

	/* Fetch the reset vector */
	REG_PC = m37710_read_16(0xfffe);
}

/* Set an interrupt line */
void CM37710::m37710_set_irq_line(int line, int state)
{
	switch(line)
	{
		// maskable interrupts
		case M37710_LINE_ADC:
		case M37710_LINE_UART1XMIT:
		case M37710_LINE_UART1RECV:
		case M37710_LINE_UART0XMIT:
		case M37710_LINE_UART0RECV:
		case M37710_LINE_TIMERB2:
		case M37710_LINE_TIMERB1:
		case M37710_LINE_TIMERB0:
		case M37710_LINE_TIMERA4:
		case M37710_LINE_TIMERA3:
		case M37710_LINE_TIMERA2:
		case M37710_LINE_TIMERA1:
		case M37710_LINE_TIMERA0:
		case M37710_LINE_IRQ2:
		case M37710_LINE_IRQ1:
		case M37710_LINE_IRQ0:
		case M37710_LINE_DMA0:
		case M37710_LINE_DMA1:
		case M37710_LINE_DMA2:
		case M37710_LINE_DMA3:
			switch(state)
			{
				case CLEAR_LINE:
					LINE_IRQ &= ~(1 << line);
					m_int_control[line] &= ~8;
					break;

				case ASSERT_LINE:
				case HOLD_LINE:
					LINE_IRQ |= (1 << line);
					m_int_control[line] |= 8;
					break;

				default: break;
			}
			break;

		default: break;
	}
}

void CM37710::m37710_restore_state()
{
	// restore proper function pointers
	m37710i_set_execution_mode((FLAG_M>>4) | (FLAG_X>>4));
}

// MAME execute_set_input()
void CM37710::ApplyInput(int inputnum, int state)
{
	switch( inputnum )
	{
		case M37710_LINE_ADC:
		case M37710_LINE_IRQ0:
		case M37710_LINE_IRQ1:
		case M37710_LINE_IRQ2:
			m37710_set_irq_line(inputnum, state);
			break;

		case M37710_LINE_TIMERA0IN:
		case M37710_LINE_TIMERA1IN:
		case M37710_LINE_TIMERA2IN:
		case M37710_LINE_TIMERA3IN:
		case M37710_LINE_TIMERA4IN:
		case M37710_LINE_TIMERB0IN:
		case M37710_LINE_TIMERB1IN:
		case M37710_LINE_TIMERB2IN:
			m37710_external_tick(inputnum - M37710_LINE_TIMERA0IN, state);
			break;

		case M37710_LINE_TIMERA0OUT:
		case M37710_LINE_TIMERA1OUT:
		case M37710_LINE_TIMERA2OUT:
		case M37710_LINE_TIMERA3OUT:
		case M37710_LINE_TIMERA4OUT:
		case M37710_LINE_TIMERB0OUT:
		case M37710_LINE_TIMERB1OUT:
		case M37710_LINE_TIMERB2OUT:
			m_timer_out[inputnum - M37710_LINE_TIMERA0OUT] = state ? 1 : 0;
			break;
	}
}

void CM37710::m37710i_set_execution_mode(uint32_t mode)
{
	m_opcodes = m37710i_opcodes[mode];
	m_opcodes42 = m37710i_opcodes2[mode];
	m_opcodes89 = m37710i_opcodes3[mode];
	// (MAME's get_reg/set_reg/execute tables: not ported)
}

/* ======================================================================== */
/* =============================== INTERRUPTS ============================= */
/* ======================================================================== */

void CM37710::m37710i_interrupt_software(uint32_t vector)
{
	CLK(13);
	m37710i_push_8(REG_PG>>16);
	m37710i_push_16(REG_PC);
	m37710i_push_8(m_ipl);
	m37710i_push_8(m37710i_get_reg_ps());
	FLAG_I = IFLAG_SET;
	REG_PG = 0;
	REG_PC = m37710_read_16(vector);
}


// ---------------------------------------------------------------------------
// Supermodel port: execution and timing (MAME's execute_run() + scheduler)
// ---------------------------------------------------------------------------

uint64_t CM37710::Now() const
{
	if (!m_inRun)
		return m_totalCycles;
	return m_totalCycles + uint64_t(int64_t(m_runCycles - m_cyclesStolen) - m_ICount);
}

uint64_t CM37710::GetTotalCycles() const
{
	return Now();
}

int CM37710::GetRunCycles() const
{
	return m_inRun ? (m_runCycles - m_cyclesStolen) - m_ICount : 0;
}

uint32_t CM37710::GetPC() const
{
	return REG_PG | REG_PC;
}

// The value of m_ICount at which the CPU reaches m_nextEvent (0 if that is
// beyond the end of the Run(); INT_MAX-clamped if the event is already due).
int CM37710::SliceStop() const
{
	if (m_nextEvent == NEVER)
		return 0;
	int64_t eventAt = int64_t(m_nextEvent - m_totalCycles);     // cycles into this Run()
	int64_t stop = int64_t(m_runCycles - m_cyclesStolen) - eventAt;
	if (stop <= 0)
		return 0;
	return stop > INT_MAX ? INT_MAX : int(stop);
}

void CM37710::UpdateNextEvent()
{
	m_nextEvent = NEVER;
	for (int i = 0; i < NUM_EVENTS; i++)
		m_nextEvent = std::min(m_nextEvent, m_eventTime[i]);
	// MAME: a timer that becomes the head of the list aborts the timeslice
	// (emu_timer::adjust), so the CPU stops at the new expiry
	if (m_inRun)
		m_icountStop = SliceStop();
}

// emu_timer::adjust(): when = absolute expiry time in cycles, or NEVER
void CM37710::ScheduleEvent(int n, uint64_t when)
{
	m_eventTime[n] = when;
	UpdateNextEvent();
}

// The scheduler firing every timer due by now, in expiry order
void CM37710::ProcessEvents()
{
	uint64_t now = Now();
	while (m_nextEvent <= now)
	{
		int which = 0;
		for (int i = 1; i < NUM_EVENTS; i++)
		{
			if (m_eventTime[i] < m_eventTime[which])
				which = i;
		}
		m_cbTime = m_eventTime[which];
		m_eventTime[which] = NEVER;
		UpdateNextEvent();
		if (which == EVENT_AD)
			ad_timer_cb();
		else
			m37710_timer_cb(which);
	}
}

void CM37710::ExecuteRun()
{
	// MAME runs expired timers before the CPU's timeslice, then execute_run()
	// starts with m37710i_update_irqs()
	ProcessEvents();
	m37710i_update_irqs();

	while (CLOCKS > 0)
	{
		if (m_nextEvent <= Now())
		{
			// end of a timeslice at a timer: fire it, start a new timeslice
			ProcessEvents();
			m37710i_update_irqs();
			continue;
		}

		m_icountStop = SliceStop();

		if (CPU_STOPPED)
		{
			// MAME: execute() returns all its clocks (to the next timer)
			CLOCKS = m_icountStop;
			continue;
		}

		do
		{
			REG_PPC = REG_PC;
			if (m_trace)    // M37710_CALL_DEBUGGER(REG_PG | REG_PC);
				m_trace(REG_PG | REG_PC);
			REG_PC++;
			REG_IR = read_8_IMM(REG_PG | REG_PPC);
			(this->*m_opcodes[REG_IR])();
		} while (CLOCKS > m_icountStop);
	}
}

int CM37710::Run(int cycles)
{
	if (cycles <= 0)
		return 0;

	if (m_resetLine)
	{
		// held in reset (MAME: suspended)
		m_totalCycles += uint64_t(cycles);
		return cycles;
	}

	CLOCKS = cycles;
	m_runCycles = cycles;
	m_cyclesStolen = 0;
	m_inRun = true;
	ExecuteRun();
	m_inRun = false;

	int executed = (cycles - m_cyclesStolen) - CLOCKS;
	m_totalCycles += uint64_t(executed);
	CLOCKS = 0;

	// Input line changes made while executing take effect at the end of the timeslice
	ApplyPendingInputs();

	return executed;
}

void CM37710::AbortTimeslice()
{
	// cpu_device::abort_timeslice()
	if (!m_inRun)
		return;
	int delta = CLOCKS;
	m_cyclesStolen += delta;
	CLOCKS -= delta;
}

void CM37710::ApplyPendingInputs()
{
	// Delivered in order, like MAME's per-line input event queues after the sync
	for (size_t i = 0; i < m_pendingInputs.size(); i++)
	{
		int line = m_pendingInputs[i].first;
		int state = m_pendingInputs[i].second;
		if (line < 0)
			SetResetLine(state != 0);
		else
			ApplyInput(line, state);
	}
	m_pendingInputs.clear();
}

void CM37710::SetInputLine(Line line, LineState state)
{
	int mameLine;
	if (line >= IRQ0 && line <= IRQ2)
		mameLine = M37710_LINE_IRQ0 - (line - IRQ0);
	else if (line == ADC)
		mameLine = M37710_LINE_ADC;
	else if (line >= TIMERA0IN && line <= TIMERB2IN)
		mameLine = M37710_LINE_TIMERA0IN + (line - TIMERA0IN);
	else if (line >= TIMERA0OUT && line <= TIMERB2OUT)
		mameLine = M37710_LINE_TIMERA0OUT + (line - TIMERA0OUT);
	else
		return;

	int mameState = (state == CLEAR) ? CLEAR_LINE : (state == HOLD) ? HOLD_LINE : ASSERT_LINE;
	if (m_inRun)
	{
		m_pendingInputs.emplace_back(mameLine, mameState);
		AbortTimeslice();
	}
	else
		ApplyInput(mameLine, mameState);
}

void CM37710::SetResetLine(bool asserted)
{
	if (m_inRun)
	{
		m_pendingInputs.emplace_back(-1, asserted ? 1 : 0);
		AbortTimeslice();
		return;
	}

	// device_execute_interface: suspend on assert, reset() + resume on release
	if (asserted)
		m_resetLine = true;
	else if (m_resetLine)
	{
		m_resetLine = false;
		Reset();
	}
}


// ---------------------------------------------------------------------------
// Construction (MAME device_start())
// ---------------------------------------------------------------------------

CM37710::CM37710()
{
	Init(M37702M2, nullptr, nullptr, 0);
}

void CM37710::Init(Variant variant, IBus *bus, const uint8_t *internalROM, size_t romSize)
{
	m_variant = variant;
	m_bus = bus;

	// M37702M2: 512 bytes internal RAM, 16K internal mask ROM
	// M37710S4: 2048 bytes internal RAM, no internal ROM
	m_ramEnd = (variant == M37710S4) ? 0x880 : 0x280;
	m_hasROM = (variant == M37702M2);
	std::memset(m_rom, 0xff, sizeof(m_rom));
	if (m_hasROM && internalROM)
	{
		if (romSize != sizeof(m_rom))
			ErrorLog("M37710: internal ROM is %u bytes, expected %u.", unsigned(romSize), unsigned(sizeof(m_rom)));
		std::memcpy(m_rom, internalROM, std::min(romSize, sizeof(m_rom)));
	}
	std::memset(m_ram, 0, sizeof(m_ram));

	m_trace = nullptr;
	m_disasmRead = nullptr;
	m_totalCycles = 0;
	for (int i = 0; i < NUM_EVENTS; i++)
		m_eventTime[i] = NEVER;
	m_nextEvent = NEVER;
	m_cbTime = 0;
	m_inRun = false;
	m_runCycles = 0;
	m_cyclesStolen = 0;
	m_icountStop = 0;
	m_resetLine = false;
	m_pendingInputs.clear();

	m_a = 0;
	m_b = 0;
	m_ba = 0;
	m_bb = 0;
	m_x = 0;
	m_y = 0;
	m_xh = 0;
	m_yh = 0;
	m_s = 0;
	m_pc = 0;
	m_ppc = 0;
	m_pg = 0;
	m_dt = 0;
	m_dpr = 0;
	m_flag_e = 0;
	m_flag_m = 0;
	m_flag_x = 0;
	m_flag_n = 0;
	m_flag_v = 0;
	m_flag_d = 0;
	m_flag_i = 0;
	m_flag_z = 0;
	m_flag_c = 0;
	m_line_irq = 0;
	m_ipl = 0;
	m_ir = 0;
	m_im = 0;
	m_im2 = 0;
	m_im3 = 0;
	m_im4 = 0;
	m_irq_delay = 0;
	m_stopped = 0;
	std::fill(std::begin(m_port_regs), std::end(m_port_regs), uint8_t(0));
	std::fill(std::begin(m_port_dir), std::end(m_port_dir), uint8_t(0));
	m_ad_control = 0;
	m_ad_sweep = 0;
	std::fill(std::begin(m_ad_result), std::end(m_ad_result), uint16_t(0));
	std::fill(std::begin(m_uart_mode), std::end(m_uart_mode), uint8_t(0));
	std::fill(std::begin(m_uart_baud), std::end(m_uart_baud), uint8_t(0));
	std::fill(std::begin(m_uart_ctrl_reg0), std::end(m_uart_ctrl_reg0), uint8_t(0));
	std::fill(std::begin(m_uart_ctrl_reg1), std::end(m_uart_ctrl_reg1), uint8_t(0));
	m_count_start = 0;
	m_one_shot_start = 0;
	m_up_down_reg = 0;
	std::fill(std::begin(m_timer_reg), std::end(m_timer_reg), uint16_t(0));
	std::fill(std::begin(m_timer_mode), std::end(m_timer_mode), uint8_t(0));
	m_proc_mode = 0;
	m_watchdog_freq = 0;
	std::fill(std::begin(m_int_control), std::end(m_int_control), uint8_t(0));

	m_ICount = 0;

	m_source = 0;
	m_destination = 0;

	for (int i = 0; i < 8; i++)
	{
		m_reload[i] = 0;    // MAME: attotime::never (unused until a timer starts)
		m_timer_out[i] = 0;
	}

	// (MAME leaves the opcode tables unset until device_reset())
	m37710i_set_execution_mode(EXECUTION_MODE_M0X0);
}


// ---------------------------------------------------------------------------
// Save states (MAME's save_item list, plus the port's own state)
// ---------------------------------------------------------------------------

void CM37710::SaveState(CBlockFile *file, const char *name)
{
	file->NewBlock(name, __FILE__);
	file->Write(m_a);
	file->Write(m_b);
	file->Write(m_ba);
	file->Write(m_bb);
	file->Write(m_x);
	file->Write(m_y);
	file->Write(m_xh);
	file->Write(m_yh);
	file->Write(m_s);
	file->Write(m_pc);
	file->Write(m_ppc);
	file->Write(m_pg);
	file->Write(m_dt);
	file->Write(m_dpr);
	file->Write(m_flag_e);
	file->Write(m_flag_m);
	file->Write(m_flag_x);
	file->Write(m_flag_n);
	file->Write(m_flag_v);
	file->Write(m_flag_d);
	file->Write(m_flag_i);
	file->Write(m_flag_z);
	file->Write(m_flag_c);
	file->Write(m_line_irq);
	file->Write(m_ipl);
	file->Write(m_ir);
	file->Write(m_im);
	file->Write(m_im2);
	file->Write(m_im3);
	file->Write(m_im4);
	file->Write(m_irq_delay);
	file->Write(m_stopped);
	file->Write(m_port_regs);
	file->Write(m_port_dir);
	file->Write(m_ad_control);
	file->Write(m_ad_sweep);
	file->Write(m_ad_result);
	file->Write(m_uart_mode);
	file->Write(m_uart_baud);
	file->Write(m_uart_ctrl_reg0);
	file->Write(m_uart_ctrl_reg1);
	file->Write(m_count_start);
	file->Write(m_one_shot_start);
	file->Write(m_up_down_reg);
	file->Write(m_timer_reg);
	file->Write(m_timer_mode);
	file->Write(m_reload);
	file->Write(m_timer_out);
	file->Write(m_proc_mode);
	file->Write(m_watchdog_freq);
	file->Write(m_int_control);
	// Supermodel port
	file->Write(m_ram);
	file->Write(m_eventTime);
	file->Write(m_totalCycles);
	file->Write(m_resetLine);
}

void CM37710::LoadState(CBlockFile *file, const char *name)
{
	if (Result::OKAY != file->FindBlock(name))
	{
		ErrorLog("Unable to load M37710 state. Save state file is corrupt.");
		return;
	}
	file->Read(m_a);
	file->Read(m_b);
	file->Read(m_ba);
	file->Read(m_bb);
	file->Read(m_x);
	file->Read(m_y);
	file->Read(m_xh);
	file->Read(m_yh);
	file->Read(m_s);
	file->Read(m_pc);
	file->Read(m_ppc);
	file->Read(m_pg);
	file->Read(m_dt);
	file->Read(m_dpr);
	file->Read(m_flag_e);
	file->Read(m_flag_m);
	file->Read(m_flag_x);
	file->Read(m_flag_n);
	file->Read(m_flag_v);
	file->Read(m_flag_d);
	file->Read(m_flag_i);
	file->Read(m_flag_z);
	file->Read(m_flag_c);
	file->Read(m_line_irq);
	file->Read(m_ipl);
	file->Read(m_ir);
	file->Read(m_im);
	file->Read(m_im2);
	file->Read(m_im3);
	file->Read(m_im4);
	file->Read(m_irq_delay);
	file->Read(m_stopped);
	file->Read(m_port_regs);
	file->Read(m_port_dir);
	file->Read(m_ad_control);
	file->Read(m_ad_sweep);
	file->Read(m_ad_result);
	file->Read(m_uart_mode);
	file->Read(m_uart_baud);
	file->Read(m_uart_ctrl_reg0);
	file->Read(m_uart_ctrl_reg1);
	file->Read(m_count_start);
	file->Read(m_one_shot_start);
	file->Read(m_up_down_reg);
	file->Read(m_timer_reg);
	file->Read(m_timer_mode);
	file->Read(m_reload);
	file->Read(m_timer_out);
	file->Read(m_proc_mode);
	file->Read(m_watchdog_freq);
	file->Read(m_int_control);
	// Supermodel port
	file->Read(m_ram);
	file->Read(m_eventTime);
	file->Read(m_totalCycles);
	file->Read(m_resetLine);

	m_pendingInputs.clear();
	UpdateNextEvent();

	// MAME register_postload(m37710_restore_state)
	m37710_restore_state();
}


// ---------------------------------------------------------------------------
// Disassembler
// ---------------------------------------------------------------------------

std::string CM37710::Disassemble(uint32_t pc, unsigned *length)
{
	std::string text;
	uint32_t res = CM7700Disassembler::Disassemble(&text, pc & ADDR_MASK,
		[this](uint32_t a) -> uint8_t { return PeekByte(a); }, FLAG_M != 0, FLAG_X != 0);
	if (length)
		*length = res & CM7700Disassembler::LENGTHMASK;
	return text;
}


// ---------------------------------------------------------------------------
// Instructions: MAME's m37710o0.cpp..m37710o3.cpp
// ---------------------------------------------------------------------------

#undef EXECUTION_MODE
#define EXECUTION_MODE EXECUTION_MODE_M0X0
#include "m37710op.hxx"

#undef EXECUTION_MODE
#define EXECUTION_MODE EXECUTION_MODE_M0X1
#include "m37710op.hxx"

#undef EXECUTION_MODE
#define EXECUTION_MODE EXECUTION_MODE_M1X0
#include "m37710op.hxx"

#undef EXECUTION_MODE
#define EXECUTION_MODE EXECUTION_MODE_M1X1
#include "m37710op.hxx"
