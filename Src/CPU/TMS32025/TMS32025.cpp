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
 * TMS32025.cpp
 *
 * Based on original work by Tony La Porta in MAME. Portions Copyright (c)
 * Tony La Porta, used under the BSD 3-Clause License: see Docs/README.txt.
 *
 * Ported to Supermodel from MAME (src/devices/cpu/tms320c2x/tms320c2x.cpp).
 * See TMS32025.h for the port notes.
 */

#include "TMS32025.h"
#include "TMS32025Disasm.h"
#include "BlockFile.h"
#include "OSD/Logger.h"

#include <cstdarg>
#include <cstdio>
#include <cstring>

/**************************************************************************\
* Texas Instruments TMS320C2x DSP Emulator
*
* Copyright Tony La Porta
* Written for the MAME project.
*
*
*  Four versions of the chip are available, and they are:
*  TMS32020    Internal ROM does not exist
*  TMS320C25   Internal ROM one time programmed at TI
*  TMS320E25   Internal ROM programmable as a normal EPROM
*  TMS320P25   Internal ROM programmable once as a normal EPROM only
*  These devices can also be used as a MicroController with external ROM
*
*
* Notes: The term 'DMA' within this document, is in reference
*            to Direct Memory Addressing, and NOT the usual term
*            of Direct Memory Access.
*        This is a word based microcontroller, with addressing
*            architecture based on the Harvard addressing scheme.
\**************************************************************************/

/*****************************************************************************
 To fix, or currently lacking from this emulator are:

 Fix the levels for S_IN and S_OUT - use assert/release line

 #  Architecture difference between TMS32020 and TMS320C25/6 is only
    partially implemented.

 #  Support for the built in Timer/Counter Page 91
    When idling, Counter must still be activly counting down. When counter
    reaches 0 it should issue a TINT (if it's not masked), then come out of
    IDLE mode.
    If TINT is masked, the Timer still needs to count down.

 #  Support for the built in Serial Port
 #  Support for the Global memory register
 #  Support for the switch for RAM block 0 banking between RAM and ROM space
 #  Correct the multi-cycle instruction cycle counts
 #  Add support to set ROM & RAM as Internal/External in order to correctly
    compute cycle timings
 #  Check (read) Hold signal level during execution loop ?
 #  Fix bugs
 #  Fix more bugs :-)
 #  Add/fix other things I forgot
*****************************************************************************/

/*
     TMS320C25 CONF Mode Decoding Table
|=======================================|
| Status bit |           Blocks         |
|     CNF    |   B0    |   B1    |  B2  |
|------------+---------+---------+------|
|     0  0   |  data   |  data   | data |
|     1  1   | program |  data   | data |
|=======================================|


Table 3-2.  TMS320C25 Memory Blocks
|===============================|
|    Configured As Data Memory  |
|-------+-------TMS320C25-------|
|       |         | Hexadecimal |
| Block |  Pages  |   Address   |
|-------+---------+-------------|
|   B2  |    0    | 0060h-007Fh |
|   B0  |   4-5   | 0200h-02FFh |
|   B1  |   6-7   | 0300h-03FFh |
|===============================|
|  Configured As Program Memory |
|-------+-------TMS320C25-------|
|       |         | Hexadecimal |
| Block |  Pages  |   Address   |
|-------+---------+-------------|
|   B2  | B2 is not configurable|
|   B0  | 510-511 | FF00h-FFFFh |
|   B1  | B1 is not configurable|
|===============================|
*/


#define CLK 4   /* 1 cycle equals 4 clock ticks */      /* PE/DI */

static constexpr int CLEAR_LINE = 0;
static constexpr int ASSERT_LINE = 1;


/****************************************************************************
 *******  The following is the Status (Flag) register 0 definition.  ********
| 15 | 14 | 13 | 12 |  11 | 10 |   9  | 8 | 7 | 6 | 5 | 4 | 3 | 2 | 1 | 0 |
| <----ARP---> | OV | OVM |  1 | INTM | <--------------DP---------------> | */

#define ARP_REG     0xe000  /* ARP  (Auxiliary Register Pointer) */
#define OV_FLAG     0x1000  /* OV   (Overflow flag) 1 indicates an overflow */
#define OVM_FLAG    0x0800  /* OVM  (Overflow Mode bit) 1 forces ACC overflow to greatest positive or negative saturation value */
#define INTM_FLAG   0x0200  /* INTM (Interrupt Mask flag) 0 enables maskable interrupts */
#define DP_REG      0x01ff  /* DP   (Data bank memory Pointer) */


/***********************************************************************************
 *** The following is the Status (Flag) register 1 definition for TMS320C25. ********
| 15 | 14 | 13 |  12  | 11 |  10 | 9 | 8 | 7 |  6 |  5  |  4 |  3 |  2  | 1 | 0  |
| <----ARB---> | CNF0 | TC | SXM | C | 1 | 1 | HM | FSM | XF | FO | TXM | <-PM-> | */

#define ARB_REG     0xe000  /* ARB  (Auxiliary Register pointer Backup) */
#define CNF0_REG    0x1000  /* CNF0 (Onchip RAM CoNFiguration) 0 means B0=data memory, 1means B0=program memory */
#define TC_FLAG     0x0800  /* TC   (Test Control flag) */
#define SXM_FLAG    0x0400  /* SXM  (Sign eXtension Mode) */
#define C_FLAG      0x0200  /* C    (Carry flag) */
#define HM_FLAG     0x0040  /* HM   (Processor Hold Mode) */
#define FSM_FLAG    0x0020  /* FSM  (Frame Synchronization Mode - for serial port) */
#define XF_FLAG     0x0010  /* XF   (XF output pin status) */
#define FO_FLAG     0x0008  /* FO   (Serial port Format In/Out mode) */
#define TXM_FLAG    0x0004  /* TXM  (Transmit Mode - for serial port) */
#define PM_REG      0x0003  /* PM   (Product shift Mode) */

// Supermodel: the C25's fixed ST1 bits (MAME's m_fixed_STR1 for tms320c25_device)
#define FIXED_STR1  0x0180


#define OV      ( m_STR0 & OV_FLAG)         /* OV   (Overflow flag) */
#define OVM     ( m_STR0 & OVM_FLAG)        /* OVM  (Overflow Mode bit) 1 indicates an overflow */
#define INTM    ( m_STR0 & INTM_FLAG)       /* INTM (Interrupt enable flag) 0 enables maskable interrupts */
#define ARP     ((m_STR0 & ARP_REG) >> 13)  /* ARP  (Auxiliary Register Pointer) */
#define DP      ((m_STR0 & DP_REG) << 7)    /* DP   (Data memory Pointer bit) */
#define ARB     ( m_STR1 & ARB_REG)         /* ARB  (Backup Auxiliary Register pointer) */
#define CNF0    ( m_STR1 & CNF0_REG)        /* CNF0 (Onchip Ram Config register) */
#define TC      ( m_STR1 & TC_FLAG)         /* TC   (Test Control Flag) */
#define SXM     ( m_STR1 & SXM_FLAG)        /* SXM  (Sign Extension Mode) */
#define CARRY   ( m_STR1 & C_FLAG)          /* C    (Carry Flag for accumulator) */
#define HM      ( m_STR1 & HM_FLAG)         /* HM   (Processor Hold Mode) */
#define FSM     ( m_STR1 & FSM_FLAG)        /* FSM  (Frame Synchronization Mode - for serial port) */
#define FO      ( m_STR1 & FO_FLAG)         /* FO   (Serial port Format In/Out mode) */
#define TXM     ( m_STR1 & TXM_FLAG)        /* TXM  (Transmit Mode - for serial port) */
#define PM      ( m_STR1 & PM_REG)          /* PM   (P register shift Mode. See SHIFT_Preg_TO_ALU below )*/

// Supermodel: MAME's PAIR fields of m_opcode (a 16-bit word)
#define OP_L    (m_opcode & 0xff)           /* m_opcode.b.l */
#define OP_H    (m_opcode >> 8)             /* m_opcode.b.h */

#define DMA     (DP | (OP_L & 0x7f))        /* address used in direct memory access operations */
#define DMApg0  (OP_L & 0x7f)               /* address used in direct memory access operations for sst instruction */
#define IND     m_AR[ARP]                   /* address used in indirect memory access operations */


// Supermodel: MAME's PAIR .w.l / .w.h views of a 32-bit register
static inline uint16_t LO16(uint32_t v) { return uint16_t(v); }
static inline uint16_t HI16(uint32_t v) { return uint16_t(v >> 16); }
static inline void SetLO16(uint32_t &v, uint32_t x) { v = (v & 0xffff0000u) | (x & 0xffffu); }
static inline void SetHI16(uint32_t &v, uint32_t x) { v = (v & 0x0000ffffu) | ((x & 0xffffu) << 16); }
// (int16_t)value, then sign-extended into a 32-bit register (MAME's "m_ALU.d = (int16_t)x")
static inline uint32_t SEXT16(uint32_t x) { return uint32_t(int32_t(int16_t(uint16_t(x)))); }


/****************************************************************************
 *  Supermodel: memory (replaces MAME's address spaces; see the port notes)
 ****************************************************************************/

uint16_t CTMS32025::prog_read(uint16_t addr)
{
	if (m_rom != nullptr && addr < 0x1000)
		return m_rom[addr];
	if (CNF0 && addr >= 0xff00)
		return m_b0[addr & 0xff];
	return m_bus->ProgramRead(addr);
}

void CTMS32025::prog_write(uint16_t addr, uint16_t data)
{
	if (CNF0 && addr >= 0xff00)
		m_b0[addr & 0xff] = data;
	else
		m_bus->ProgramWrite(addr, data);
}

uint16_t CTMS32025::data_read(uint16_t addr)
{
	if (addr < 0x0400)
	{
		switch (addr)
		{
		case 0x0000: return m_drr;
		case 0x0001: return m_dxr;
		case 0x0002: return m_tim;
		case 0x0003: return m_prd;
		case 0x0004: return m_imr;
		case 0x0005: return m_greg;
		default: break;
		}
		if (addr >= 0x0060 && addr <= 0x007f)
			return m_b2[addr & 0x1f];
		if (addr >= 0x0200 && addr <= 0x02ff)
			return CNF0 ? 0 : m_b0[addr & 0xff];     // MAME: unmapped while CNF=1
		if (addr >= 0x0300)
			return m_b1[addr & 0xff];
	}
	return m_bus->DataRead(addr);
}

void CTMS32025::data_write(uint16_t addr, uint16_t data)
{
	if (addr < 0x0400)
	{
		switch (addr)
		{
		case 0x0000: m_drr = data; return;
		case 0x0001: dxr_w(data); return;
		case 0x0002: m_tim = data; return;
		case 0x0003: m_prd = data; return;
		case 0x0004: m_imr = data; return;
		case 0x0005: m_greg = data; return;
		default: break;
		}
		if (addr >= 0x0060 && addr <= 0x007f)
		{
			m_b2[addr & 0x1f] = data;
			return;
		}
		if (addr >= 0x0200 && addr <= 0x02ff)
		{
			if (!CNF0)                                // MAME: unmapped while CNF=1
				m_b0[addr & 0xff] = data;
			return;
		}
		if (addr >= 0x0300)
		{
			m_b1[addr & 0xff] = data;
			return;
		}
	}
	m_bus->DataWrite(addr, data);
}

void CTMS32025::dxr_w(uint16_t data)
{
	m_dxr = data;

	if(TXM) {
		if(FSM)
			m_waiting_for_serial_frame = true;
		else
			m_IFR |= 0x20;
	}
}

void CTMS32025::Fatal(const char *fmt, ...)
{
	char buf[512];
	va_list vl;
	va_start(vl, fmt);
	vsnprintf(buf, sizeof(buf), fmt, vl);
	va_end(vl);
	ErrorLog("TMS32025: %s", buf);
	throw FatalError();
}


/****************************************************************************
 *  Status register / addressing helpers
 ****************************************************************************/

inline void CTMS32025::CLR0(uint16_t flag) { m_STR0 &= ~flag; m_STR0 |= 0x0400; }
inline void CTMS32025::SET0(uint16_t flag) { m_STR0 |=  flag; m_STR0 |= 0x0400; }
inline void CTMS32025::CLR1(uint16_t flag) { m_STR1 &= ~flag; m_STR1 |= FIXED_STR1; }
inline void CTMS32025::SET1(uint16_t flag) { m_STR1 |=  flag; m_STR1 |= FIXED_STR1; }

inline void CTMS32025::MODIFY_DP(int data)
{
	m_STR0 &= ~DP_REG;
	m_STR0 |= (data & DP_REG);
	m_STR0 |= 0x0400;
}

inline void CTMS32025::MODIFY_PM(int data)
{
	m_STR1 &= ~PM_REG;
	m_STR1 |= (data & PM_REG);
	m_STR1 |= FIXED_STR1;
}

inline void CTMS32025::MODIFY_ARP(int data)
{
	m_STR1 &= ~ARB_REG;
	m_STR1 |= (m_STR0 & ARP_REG);
	m_STR1 |= FIXED_STR1;
	m_STR0 &= ~ARP_REG;
	m_STR0 |= ((data << 13) & ARP_REG);
	m_STR0 |= 0x0400;
}

uint16_t CTMS32025::reverse_carry_add(uint16_t arg0, uint16_t arg1)
{
	uint16_t result = 0;
	int carry = 0;
	for (int count = 0; count < 16; count++)
	{
		int sum = (arg0 >> 15) + (arg1 >> 15) + carry;
		result = uint16_t((result << 1) | (sum & 1));
		carry = sum >> 1;
		arg0 <<= 1;
		arg1 <<= 1;
	}
	return result;
}

template <bool IgnoreARPHack>
inline void CTMS32025::MODIFY_AR_ARP()
{ /* modify address register referenced by ARP */
	switch (OP_L & 0x70)        /* Cases ordered by predicted useage */
	{
		case 0x00: /* 000   nop      */
			break;

		case 0x10: /* 001   *-       */
			m_AR[ARP]--;
			break;

		case 0x20: /* 010   *+       */
			m_AR[ARP]++;
			break;

		case 0x30: /* 011   reserved */
			break;

		case 0x40: /* 100   *BR0-    */
			m_AR[ARP] = reverse_carry_add(m_AR[ARP], uint16_t(-m_AR[0]));
			break;

		case 0x50: /* 101   *0-      */
			m_AR[ARP] -= m_AR[0];
			break;

		case 0x60: /* 110   *0+      */
			m_AR[ARP] += m_AR[0];
			break;

		case 0x70: /* 111   *BR0+    */
			m_AR[ARP] += reverse_carry_add(m_AR[ARP],m_AR[0]);     // sic (MAME): "+=", see the report
			break;
	}

	if (!IgnoreARPHack)
	{
		if (OP_L & 8)
		{ /* bit 3 determines if new value is loaded into ARP */
			MODIFY_ARP((OP_L & 7) );
		}
	}
}

inline void CTMS32025::CALCULATE_ADD_CARRY()
{
	if (uint32_t(m_oldacc) > uint32_t(m_ACC))
	{
		SET1(C_FLAG);
	}
	else
	{
		CLR1(C_FLAG);
	}
}

inline void CTMS32025::CALCULATE_SUB_CARRY()
{
	if (uint32_t(m_oldacc) < uint32_t(m_ACC))
	{
		CLR1(C_FLAG);
	}
	else
	{
		SET1(C_FLAG);
	}
}

inline void CTMS32025::CALCULATE_ADD_OVERFLOW(int32_t addval)
{
	if (int32_t((m_ACC ^ uint32_t(addval)) & (m_oldacc ^ m_ACC)) < 0)
	{
		SET0(OV_FLAG);
		if (OVM)
		{
			m_ACC = (int32_t(m_oldacc) < 0) ? 0x80000000 : 0x7fffffff;
		}
	}
}

inline void CTMS32025::CALCULATE_SUB_OVERFLOW(int32_t subval)
{
	if (int32_t((m_oldacc ^ uint32_t(subval)) & (m_oldacc ^ m_ACC)) < 0)
	{
		SET0(OV_FLAG);
		if (OVM)
		{
			m_ACC = (int32_t(m_oldacc) < 0) ? 0x80000000 : 0x7fffffff;
		}
	}
}

inline uint16_t CTMS32025::POP_STACK()
{
	// MAME: m_stack_limit = stack_depth - 1 = 7 on the C25
	uint16_t const data = m_STACK[7];
	for (unsigned i = 7; 0 < i; --i)
		m_STACK[i] = m_STACK[i - 1];
	return data;
}

inline void CTMS32025::PUSH_STACK(uint16_t data)
{
	for (unsigned i = 0; 7 > i; ++i)
		m_STACK[i] = m_STACK[i + 1];
	m_STACK[7] = data;
}

inline void CTMS32025::SHIFT_Preg_TO_ALU()
{
	switch (PM)      /* PM (in STR1) is the shift mode for Preg */
	{
		case 0:     m_ALU = m_Preg; break;
		case 1:     m_ALU = (m_Preg << 1); break;
		case 2:     m_ALU = (m_Preg << 4); break;
		case 3:     m_ALU = (m_Preg >> 6); if (m_Preg & 0x80000000) m_ALU |= 0xfc000000; break;
		default:    break;
	}
}

template <bool IgnoreARPHack>
inline void CTMS32025::GETDATA(int shift, int signext)
{
	if (OP_L & 0x80)
	{ /* indirect memory access */
		m_memaccess = IND;
	}
	else
	{ /* direct memory address */
		m_memaccess = DMA;
	}

	if (m_memaccess >= 0x800)
	{
		m_external_mem_access = 1;  /* Pause if hold pin is active */
	}
	else
	{
		m_external_mem_access = 0;
	}

	m_ALU = uint16_t(data_read(uint16_t(m_memaccess)));
	if (signext) m_ALU = SEXT16(m_ALU);
	m_ALU <<= shift;

	/* next ARP */
	if (OP_L & 0x80) MODIFY_AR_ARP<IgnoreARPHack>();
}

inline void CTMS32025::PUTDATA(uint16_t data)
{
	if (OP_L & 0x80)
	{
		if (m_memaccess >= 0x800) m_external_mem_access = 1;    /* Pause if hold pin is active */
		else m_external_mem_access = 0;

		data_write(IND, data);
		MODIFY_AR_ARP();
	}
	else
	{
		if (m_memaccess >= 0x800) m_external_mem_access = 1;    /* Pause if hold pin is active */
		else m_external_mem_access = 0;

		data_write(uint16_t(DMA), data);
	}
}

inline void CTMS32025::PUTDATA_SST(uint16_t data)
{
	if (OP_L & 0x80) m_memaccess = IND;
	else m_memaccess = DMApg0;

	if (m_memaccess >= 0x800) m_external_mem_access = 1;        /* Pause if hold pin is active */
	else m_external_mem_access = 0;

	if (OP_L & 0x80) {
		m_opcode &= 0xfff7;                     /* Stop ARP changes */  /* MAME: m_opcode.b.l &= 0xf7 */
		MODIFY_AR_ARP();
	}
	data_write(uint16_t(m_memaccess), data);
}



/****************************************************************************
 *  Emulate the Instructions
 ****************************************************************************/

/* The following functions are here to fill the void for the */
/* opcode call functions. These functions are never actually called. */
/* (Supermodel: they are, for an illegal Dxxx opcode or a Dxxx/CExx-table */
/* instruction after RPT/RPTK: see the port notes.) */
void CTMS32025::opcodes_CE() { Fatal("Should never get here! (PC = %04X, opcode = %04X)", m_PREVPC, m_opcode); }
void CTMS32025::opcodes_Dx() { Fatal("Should never get here! (PC = %04X, opcode = %04X)", m_PREVPC, m_opcode); }

void CTMS32025::illegal()
{
	DebugLog("TMS32025:  PC = %04x,  Illegal opcode = %04x\n", (m_PC-1) & 0xffff, m_opcode);
}

void CTMS32025::abst()
{
	if (int32_t(m_ACC) < 0) {
		m_ACC = 0u - m_ACC;
		if (m_ACC == 0x80000000) {
			SET0(OV_FLAG);
			if (OVM) m_ACC--;
		}
	}
	CLR1(C_FLAG);
}
void CTMS32025::add()
{
	m_oldacc = m_ACC;
	GETDATA((OP_H & 0xf), SXM);
	m_ACC += m_ALU;
	CALCULATE_ADD_OVERFLOW(int32_t(m_ALU));
	CALCULATE_ADD_CARRY();
}
void CTMS32025::addc()
{
	m_oldacc = m_ACC;
	GETDATA(0, 0);
	if (CARRY) m_ACC++;
	m_ACC += m_ALU;
	CALCULATE_ADD_OVERFLOW(int32_t(m_ALU));
	if (m_ACC == m_oldacc) {}   /* edge case, carry remains same */
	else CALCULATE_ADD_CARRY();
}
void CTMS32025::addh()
{
	m_oldacc = m_ACC;
	GETDATA(0, 0);
	SetHI16(m_ACC, HI16(m_ACC) + LO16(m_ALU));
	if (uint16_t(HI16(m_oldacc)) > uint16_t(HI16(m_ACC))) {
		SET1(C_FLAG); /* Carry flag is not cleared, if no carry occurred */
	}
	if (int16_t((HI16(m_ACC) ^ LO16(m_ALU)) & (HI16(m_oldacc) ^ HI16(m_ACC))) < 0) {
		SET0(OV_FLAG);
		if (OVM) SetHI16(m_ACC, (int16_t(HI16(m_oldacc)) < 0) ? 0x8000 : 0x7fff);
	}
}
void CTMS32025::addk()
{
	m_oldacc = m_ACC;
	m_ALU = (uint8_t)OP_L;
	m_ACC += m_ALU;
	CALCULATE_ADD_OVERFLOW(int32_t(m_ALU));
	CALCULATE_ADD_CARRY();
}
void CTMS32025::adds()
{
	m_oldacc = m_ACC;
	GETDATA(0, 0);
	m_ACC += m_ALU;
	CALCULATE_ADD_OVERFLOW(int32_t(m_ALU));
	CALCULATE_ADD_CARRY();
}
void CTMS32025::addt()
{
	m_oldacc = m_ACC;
	GETDATA((m_Treg & 0xf), SXM);
	m_ACC += m_ALU;
	CALCULATE_ADD_OVERFLOW(int32_t(m_ALU));
	CALCULATE_ADD_CARRY();
}
void CTMS32025::adlk()
{
	m_oldacc = m_ACC;
	if (SXM) m_ALU = SEXT16(prog_read(m_PC));
	else     m_ALU = (uint16_t)prog_read(m_PC);
	m_PC++;
	m_ALU <<= (OP_H & 0xf);
	m_ACC += m_ALU;
	CALCULATE_ADD_OVERFLOW(int32_t(m_ALU));
	CALCULATE_ADD_CARRY();
}
void CTMS32025::adrk()
{
	m_AR[ARP] += OP_L;
}
void CTMS32025::and_()
{
	GETDATA(0, 0);
	m_ACC &= m_ALU;
}
void CTMS32025::andk()
{
	m_oldacc = m_ACC;
	m_ALU = (uint16_t)prog_read(m_PC);
	m_PC++;
	m_ALU <<= (OP_H & 0xf);
	m_ACC &= m_ALU;
}
void CTMS32025::apac()
{
	m_oldacc = m_ACC;
	SHIFT_Preg_TO_ALU();
	m_ACC += m_ALU;
	CALCULATE_ADD_OVERFLOW(int32_t(m_ALU));
	CALCULATE_ADD_CARRY();
}
void CTMS32025::br()
{
	m_PC = prog_read(m_PC);
	MODIFY_AR_ARP();
}
void CTMS32025::bacc()
{
	m_PC = LO16(m_ACC);
}
void CTMS32025::banz()
{
	if (m_AR[ARP]) m_PC = prog_read(m_PC);
	else m_PC++;
	MODIFY_AR_ARP();
}
void CTMS32025::bbnz()
{
	if (TC) m_PC = prog_read(m_PC);
	else m_PC++;
	MODIFY_AR_ARP();
}
void CTMS32025::bbz()
{
	if (TC == 0) m_PC = prog_read(m_PC);
	else m_PC++;
	MODIFY_AR_ARP();
}
void CTMS32025::bc()
{
	if (CARRY) m_PC = prog_read(m_PC);
	else m_PC++;
	MODIFY_AR_ARP();
}
void CTMS32025::bgez()
{
	if (int32_t(m_ACC) >= 0) m_PC = prog_read(m_PC);
	else m_PC++;
	MODIFY_AR_ARP();
}
void CTMS32025::bgz()
{
	if (int32_t(m_ACC) > 0) m_PC = prog_read(m_PC);
	else m_PC++;
	MODIFY_AR_ARP();
}
void CTMS32025::bioz()
{
	if (m_bus->BIO() != CLEAR_LINE) m_PC = prog_read(m_PC);
	else m_PC++;
	MODIFY_AR_ARP();
}
void CTMS32025::bit()
{
	GETDATA(0, 0);
	if (m_ALU & (0x8000 >> (OP_H & 0xf))) SET1(TC_FLAG);
	else CLR1(TC_FLAG);
}
void CTMS32025::bitt()
{
	GETDATA(0, 0);
	if (m_ALU & (0x8000 >> (m_Treg & 0xf))) SET1(TC_FLAG);
	else CLR1(TC_FLAG);
}
void CTMS32025::blez()
{
	if (int32_t(m_ACC) <= 0) m_PC = prog_read(m_PC);
	else m_PC++;
	MODIFY_AR_ARP();
}
void CTMS32025::blkd()
{                                       /** Fix cycle timing **/
	if (m_init_load_addr) {
		m_PFC = prog_read(m_PC);
		m_PC++;
	}
	m_ALU = data_read(m_PFC);
	PUTDATA(LO16(m_ALU));
	m_PFC++;
	m_tms320c2x_dec_cycles += (1*CLK);
}
void CTMS32025::blkp()
{                                       /** Fix cycle timing **/
	if (m_init_load_addr) {
		m_PFC = prog_read(m_PC);
		m_PC++;
	}
	m_ALU = prog_read(m_PFC);
	PUTDATA(LO16(m_ALU));
	m_PFC++;
	m_tms320c2x_dec_cycles += (2*CLK);
}
void CTMS32025::blz()
{
	if (int32_t(m_ACC) < 0) m_PC = prog_read(m_PC);
	else m_PC++;
	MODIFY_AR_ARP();
}
void CTMS32025::bnc()
{
	if (CARRY == 0) m_PC = prog_read(m_PC);
	else m_PC++;
	MODIFY_AR_ARP();
}
void CTMS32025::bnv()
{
	if (OV == 0) m_PC = prog_read(m_PC);
	else {
		m_PC++;
		CLR0(OV_FLAG);
	}
	MODIFY_AR_ARP();
}
void CTMS32025::bnz()
{
	if (m_ACC != 0) m_PC = prog_read(m_PC);
	else m_PC++;
	MODIFY_AR_ARP();
}
void CTMS32025::bv()
{
	if (OV) {
		m_PC = prog_read(m_PC);
		CLR0(OV_FLAG);
	}
	else m_PC++;
	MODIFY_AR_ARP();
}
void CTMS32025::bz()
{
	if (m_ACC == 0) m_PC = prog_read(m_PC);
	else m_PC++;
	MODIFY_AR_ARP();
}
void CTMS32025::cala()
{
	PUSH_STACK(m_PC);
	m_PC = LO16(m_ACC);
}
void CTMS32025::call()
{
	m_PC++;
	PUSH_STACK(m_PC);
	m_PC = prog_read(uint16_t(m_PC - 1));
	MODIFY_AR_ARP();
}
void CTMS32025::cmpl()
{
	m_ACC = (~m_ACC);
}
void CTMS32025::cmpr()
{
	switch (OP_L & 3)
	{
		case 0:
			if (uint16_t(m_AR[ARP]) == uint16_t(m_AR[0])) SET1(TC_FLAG);
			else CLR1(TC_FLAG);
			break;
		case 1:
			if (uint16_t(m_AR[ARP]) <  uint16_t(m_AR[0])) SET1(TC_FLAG);
			else CLR1(TC_FLAG);
			break;
		case 2:
			if (uint16_t(m_AR[ARP])  > uint16_t(m_AR[0])) SET1(TC_FLAG);
			else CLR1(TC_FLAG);
			break;
		case 3:
			if (uint16_t(m_AR[ARP]) != uint16_t(m_AR[0])) SET1(TC_FLAG);
			else CLR1(TC_FLAG);
			break;
	}
}
// Supermodel: MAME (un)installs B0 in the program/data spaces here; the memory
// functions above decode CNF directly instead.
void CTMS32025::cnfd()  /** next two fetches need to use previous CNF value ! **/
{
	if(m_STR1 & CNF0_REG) {
		CLR1(CNF0_REG);
	}
}
void CTMS32025::cnfp()  /** next two fetches need to use previous CNF value ! **/
{
	if(!(m_STR1 & CNF0_REG)) {
		SET1(CNF0_REG);
	}
}

void CTMS32025::conf()
{
	// Disabled on TMS320C25
}
void CTMS32025::dint()
{
	SET0(INTM_FLAG);
}
void CTMS32025::dmov()  /** Careful with how memory is configured !! */
{
	GETDATA(0, 0);
	data_write(uint16_t(m_memaccess + 1), LO16(m_ALU));
}
void CTMS32025::eint()
{
	CLR0(INTM_FLAG);
}
void CTMS32025::fort()
{
	if (OP_L & 1) SET1(FO_FLAG);
	else CLR1(FO_FLAG);
}
void CTMS32025::idle()
{
	CLR0(INTM_FLAG);
	m_idle = true;
}
void CTMS32025::in()
{
	SetLO16(m_ALU, m_bus->IORead(OP_H & 0xf));
	PUTDATA(LO16(m_ALU));
}
void CTMS32025::lac()
{
	GETDATA((OP_H & 0xf), SXM);
	m_ACC = m_ALU;
}
void CTMS32025::lack()      /* ZAC is a subset of this instruction */
{
	m_ACC = (uint8_t)OP_L;
}
void CTMS32025::lact()
{
	GETDATA((m_Treg & 0xf), SXM);
	m_ACC = m_ALU;
}
void CTMS32025::lalk()
{
	if (SXM) m_ALU = SEXT16(prog_read(m_PC));
	else     m_ALU = (uint16_t)prog_read(m_PC);
	m_PC++;
	m_ALU <<= (OP_H & 0xf);
	m_ACC = m_ALU;
}

template <unsigned N>
void CTMS32025::lar_ar()   { GETDATA(0, 0); m_AR[N] = LO16(m_ALU); }

template <unsigned N>
void CTMS32025::lark_ar()  { m_AR[N] = uint16_t(OP_L); }

void CTMS32025::ldp()
{
	GETDATA(0, 0);
	MODIFY_DP(m_ALU & 0x1ff);
}
void CTMS32025::ldpk()
{
	MODIFY_DP(m_opcode & 0x1ff);
}
void CTMS32025::lph()
{
	GETDATA(0, 0);
	SetHI16(m_Preg, LO16(m_ALU));
}
void CTMS32025::lrlk()
{
	m_ALU = (uint16_t)prog_read(m_PC);
	m_PC++;
	m_AR[OP_H & 7] = LO16(m_ALU);
}
void CTMS32025::lst()
{
	GETDATA<true>(0, 0);

	SetLO16(m_ALU, LO16(m_ALU) & (~INTM_FLAG));
	m_STR0 &= INTM_FLAG;
	m_STR0 |= LO16(m_ALU);        /* Must not affect INTM */
	m_STR0 |= 0x0400;
}
void CTMS32025::lst1()
{
	GETDATA<true>(0, 0);

	m_STR1 = LO16(m_ALU) | FIXED_STR1;
	m_STR0 &= (~ARP_REG);       /* ARB also gets copied to ARP */
	m_STR0 |= (m_STR1 & ARB_REG);
}
void CTMS32025::lt()
{
	GETDATA(0, 0);
	m_Treg = LO16(m_ALU);
}
void CTMS32025::lta()
{
	m_oldacc = m_ACC;
	GETDATA(0, 0);
	m_Treg = LO16(m_ALU);
	SHIFT_Preg_TO_ALU();
	m_ACC += m_ALU;
	CALCULATE_ADD_OVERFLOW(int32_t(m_ALU));
	CALCULATE_ADD_CARRY();
}
void CTMS32025::ltd()   /** Careful with how memory is configured !! */
{
	m_oldacc = m_ACC;
	GETDATA(0, 0);
	m_Treg = LO16(m_ALU);
	data_write(uint16_t(m_memaccess+1), LO16(m_ALU));
	SHIFT_Preg_TO_ALU();
	m_ACC += m_ALU;
	CALCULATE_ADD_OVERFLOW(int32_t(m_ALU));
	CALCULATE_ADD_CARRY();
}
void CTMS32025::ltp()
{
	m_oldacc = m_ACC;
	GETDATA(0, 0);
	m_Treg = LO16(m_ALU);
	SHIFT_Preg_TO_ALU();
	m_ACC = m_ALU;
}
void CTMS32025::lts()
{
	m_oldacc = m_ACC;
	GETDATA(0, 0);
	m_Treg = LO16(m_ALU);
	SHIFT_Preg_TO_ALU();
	m_ACC -= m_ALU;
	CALCULATE_SUB_OVERFLOW(int32_t(m_ALU));
	CALCULATE_SUB_CARRY();
}
void CTMS32025::mac()           /** RAM blocks B0,B1,B2 may be important ! */
{                               /** Fix cycle timing **/
	m_oldacc = m_ACC;
	if (m_init_load_addr) {
		m_PFC = prog_read(m_PC);
		m_PC++;
	}
	SHIFT_Preg_TO_ALU();
	m_ACC += m_ALU;
	CALCULATE_ADD_OVERFLOW(int32_t(m_ALU));
	CALCULATE_ADD_CARRY();
	GETDATA(0, 0);
	m_Treg = LO16(m_ALU);
	m_Preg = uint32_t(int32_t(int16_t(LO16(m_ALU))) * int16_t(prog_read(m_PFC)));
	m_PFC++;
	m_tms320c2x_dec_cycles += (2*CLK);
}
void CTMS32025::macd()          /** RAM blocks B0,B1,B2 may be important ! */
{                                                   /** Fix cycle timing **/
	m_oldacc = m_ACC;
	if (m_init_load_addr) {
		m_PFC = prog_read(m_PC);
		m_PC++;
	}
	SHIFT_Preg_TO_ALU();
	m_ACC += m_ALU;
	CALCULATE_ADD_OVERFLOW(int32_t(m_ALU));
	CALCULATE_ADD_CARRY();
	GETDATA(0, 0);
	if ((OP_L & 0x80) || m_init_load_addr) {  /* No writing during repetition, or DMA mode */
		data_write(uint16_t(m_memaccess+1), LO16(m_ALU));
	}
	m_Treg = LO16(m_ALU);
	m_Preg = uint32_t(int32_t(int16_t(LO16(m_ALU))) * int16_t(prog_read(m_PFC)));
	m_PFC++;
	m_tms320c2x_dec_cycles += (2*CLK);
}
void CTMS32025::mar()       /* LARP and NOP are a subset of this instruction */
{
	if (OP_L & 0x80) MODIFY_AR_ARP();
}
void CTMS32025::mpy()
{
	GETDATA(0, 0);
	m_Preg = uint32_t(int32_t(int16_t(LO16(m_ALU))) * int16_t(m_Treg));
}
void CTMS32025::mpya()
{
	m_oldacc = m_ACC;
	SHIFT_Preg_TO_ALU();
	m_ACC += m_ALU;
	CALCULATE_ADD_OVERFLOW(int32_t(m_ALU));
	CALCULATE_ADD_CARRY();
	GETDATA(0, 0);
	m_Preg = uint32_t(int32_t(int16_t(LO16(m_ALU))) * int16_t(m_Treg));
}
void CTMS32025::mpyk()
{
	// MAME: int16_t(m_Treg) * (int16_t(m_opcode.w.l << 3) >> 3), a 13-bit signed constant
	m_Preg = uint32_t(int32_t(int16_t(m_Treg)) * (int32_t(int16_t(uint16_t(m_opcode << 3))) >> 3));
}
void CTMS32025::mpys()
{
	m_oldacc = m_ACC;
	SHIFT_Preg_TO_ALU();
	m_ACC -= m_ALU;
	CALCULATE_SUB_OVERFLOW(int32_t(m_ALU));
	CALCULATE_SUB_CARRY();
	GETDATA(0, 0);
	m_Preg = uint32_t(int32_t(int16_t(LO16(m_ALU))) * int16_t(m_Treg));
}
void CTMS32025::mpyu()
{
	GETDATA(0, 0);
	m_Preg = uint32_t(LO16(m_ALU)) * uint32_t(m_Treg);
}
void CTMS32025::neg()
{
	if (m_ACC == 0x80000000) {
		SET0(OV_FLAG);
		if (OVM) m_ACC = 0x7fffffff;
	}
	else m_ACC = 0u - m_ACC;
	if (m_ACC) CLR1(C_FLAG);
	else SET1(C_FLAG);
}
/*
void CTMS32025::nop() { }   // NOP is a subset of the MAR instruction
*/
void CTMS32025::norm()
{
	if (m_ACC != 0 && int32_t(m_ACC ^ (m_ACC << 1)) >= 0)
	{
		CLR1(TC_FLAG);
		m_ACC <<= 1;
		MODIFY_AR_ARP();
	}
	else SET1(TC_FLAG);
}
void CTMS32025::or_()
{
	GETDATA(0, 0);
	SetLO16(m_ACC, LO16(m_ACC) | LO16(m_ALU));
}
void CTMS32025::ork()
{
	m_ALU = (uint16_t)prog_read(m_PC);
	m_PC++;
	m_ALU <<= (OP_H & 0xf);
	m_ACC |=  (m_ALU);
}
void CTMS32025::out()
{
	GETDATA(0, 0);
	m_bus->IOWrite(OP_H & 0xf, LO16(m_ALU));
}
void CTMS32025::pac()
{
	SHIFT_Preg_TO_ALU();
	m_ACC = m_ALU;
}
void CTMS32025::pop()
{
	m_ACC = (uint16_t)POP_STACK();
}
void CTMS32025::popd()
{
	m_ALU = (uint16_t)POP_STACK();
	PUTDATA(LO16(m_ALU));
}
void CTMS32025::pshd()
{
	GETDATA(0, 0);
	PUSH_STACK(LO16(m_ALU));
}
void CTMS32025::push()
{
	PUSH_STACK(LO16(m_ACC));
}
void CTMS32025::rc()
{
	CLR1(C_FLAG);
}
void CTMS32025::ret()
{
	m_PC = POP_STACK();
}
void CTMS32025::rfsm()              /** serial port mode */
{
	CLR1(FSM_FLAG);
}
void CTMS32025::rhm()
{
	CLR1(HM_FLAG);
}
void CTMS32025::rol()
{
	m_ALU = m_ACC;
	m_ACC <<= 1;
	if (CARRY) m_ACC |= 1;
	if (m_ALU & 0x80000000) SET1(C_FLAG);
	else CLR1(C_FLAG);
}
void CTMS32025::ror()
{
	m_ALU = m_ACC;
	m_ACC >>= 1;
	if (CARRY) m_ACC |= 0x80000000;
	if (m_ALU & 1) SET1(C_FLAG);
	else CLR1(C_FLAG);
}
void CTMS32025::rovm()
{
	CLR0(OVM_FLAG);
}
void CTMS32025::rpt()
{
	GETDATA(0, 0);
	m_RPTC = uint8_t(m_ALU);
	m_init_load_addr = 2;       /* Initiate repeat mode */
}
void CTMS32025::rptk()
{
	m_RPTC = uint8_t(OP_L);
	m_init_load_addr = 2;       /* Initiate repeat mode */
}
void CTMS32025::rsxm()
{
	CLR1(SXM_FLAG);
}
void CTMS32025::rtc()
{
	CLR1(TC_FLAG);
}
void CTMS32025::rtxm()  /** Serial port stuff */
{
	CLR1(TXM_FLAG);
}
void CTMS32025::rxf()
{
	CLR1(XF_FLAG);
	m_bus->XF(CLEAR_LINE);
}
void CTMS32025::sach()
{
	m_ALU = (m_ACC << (OP_H & 7));
	PUTDATA(HI16(m_ALU));
}
void CTMS32025::sacl()
{
	m_ALU = (m_ACC << (OP_H & 7));
	PUTDATA(LO16(m_ALU));
}

template <unsigned N>
void CTMS32025::sar_ar()   { PUTDATA(m_AR[N]); }

void CTMS32025::sblk()
{
	m_oldacc = m_ACC;
	if (SXM) m_ALU = SEXT16(prog_read(m_PC));
	else     m_ALU = (uint16_t)prog_read(m_PC);
	m_PC++;
	m_ALU <<= (OP_H & 0xf);
	m_ACC -= m_ALU;
	CALCULATE_SUB_OVERFLOW(int32_t(m_ALU));
	CALCULATE_SUB_CARRY();
}
void CTMS32025::sbrk_ar()
{
	m_AR[ARP] -= OP_L;
}
void CTMS32025::sc()
{
	SET1(C_FLAG);
}
void CTMS32025::sfl()
{
	m_ALU = m_ACC;
	m_ACC <<= 1;
	if (m_ALU & 0x80000000) SET1(C_FLAG);
	else CLR1(C_FLAG);
}
void CTMS32025::sfr()
{
	m_ALU = m_ACC;
	m_ACC >>= 1;
	if (SXM) {
		if (m_ALU & 0x80000000) m_ACC |= 0x80000000;
	}
	if (m_ALU & 1) SET1(C_FLAG);
	else CLR1(C_FLAG);
}
void CTMS32025::sfsm()  /** Serial port mode */
{
	SET1(FSM_FLAG);
}
void CTMS32025::shm()
{
	SET1(HM_FLAG);
}
void CTMS32025::sovm()
{
	SET0(OVM_FLAG);
}
void CTMS32025::spac()
{
	m_oldacc = m_ACC;
	SHIFT_Preg_TO_ALU();
	m_ACC -= m_ALU;
	CALCULATE_SUB_OVERFLOW(int32_t(m_ALU));
	CALCULATE_SUB_CARRY();
}
void CTMS32025::sph()
{
	SHIFT_Preg_TO_ALU();
	PUTDATA(HI16(m_ALU));
}
void CTMS32025::spl()
{
	SHIFT_Preg_TO_ALU();
	PUTDATA(LO16(m_ALU));
}
void CTMS32025::spm()
{
	MODIFY_PM((OP_L & 3) );
}
void CTMS32025::sqra()
{
	m_oldacc = m_ACC;
	SHIFT_Preg_TO_ALU();
	m_ACC += m_ALU;
	CALCULATE_ADD_OVERFLOW(int32_t(m_ALU));
	CALCULATE_ADD_CARRY();
	GETDATA(0, 0);
	m_Treg = LO16(m_ALU);
	m_Preg = uint32_t(int32_t(int16_t(LO16(m_ALU))) * int16_t(LO16(m_ALU)));
}
void CTMS32025::sqrs()
{
	m_oldacc = m_ACC;
	SHIFT_Preg_TO_ALU();
	m_ACC -= m_ALU;
	CALCULATE_SUB_OVERFLOW(int32_t(m_ALU));
	CALCULATE_SUB_CARRY();
	GETDATA(0, 0);
	m_Treg = LO16(m_ALU);
	m_Preg = uint32_t(int32_t(int16_t(LO16(m_ALU))) * int16_t(LO16(m_ALU)));
}
void CTMS32025::sst()
{
	PUTDATA_SST(m_STR0);
}
void CTMS32025::sst1()
{
	PUTDATA_SST(m_STR1);
}
void CTMS32025::ssxm()
{
	SET1(SXM_FLAG);
}
void CTMS32025::stc()
{
	SET1(TC_FLAG);
}
void CTMS32025::stxm()      /** Serial port stuff */
{
	SET1(TXM_FLAG);
}
void CTMS32025::sub()
{
	m_oldacc = m_ACC;
	GETDATA((OP_H & 0xf), SXM);
	m_ACC -= m_ALU;
	CALCULATE_SUB_OVERFLOW(int32_t(m_ALU));
	CALCULATE_SUB_CARRY();
}
void CTMS32025::subb()
{
	m_oldacc = m_ACC;
	GETDATA(0, 0);
	if (CARRY == 0) m_ACC--;
	m_ACC -= m_ALU;
	CALCULATE_SUB_OVERFLOW(int32_t(m_ALU));
	if (m_ACC == m_oldacc) {}   /* edge case, carry remains same */
	else CALCULATE_SUB_CARRY();
}
void CTMS32025::subc()
{
	m_oldacc = m_ACC;
	GETDATA(15, SXM);
	m_ACC -= m_ALU;     /* Temporary switch to ACC. Actual calculation is done as (ACC)-[mem] -> ALU, will be preserved later on. */
	if (int32_t((m_oldacc ^ m_ALU) & (m_oldacc ^ m_ACC)) < 0) {
		SET0(OV_FLAG);            /* Not affected by OVM */
	}
	CALCULATE_SUB_CARRY();
	if( m_oldacc >= m_ALU ) {
		m_ALU = m_ACC;
		m_ACC = m_ACC << 1 | 1;
	}
	else {
		m_ALU = m_ACC;
		m_ACC = m_oldacc << 1;
	}
}
void CTMS32025::subh()
{
	m_oldacc = m_ACC;
	GETDATA(0, 0);
	SetHI16(m_ACC, HI16(m_ACC) - LO16(m_ALU));
	if (uint16_t(HI16(m_oldacc)) < uint16_t(HI16(m_ACC))) {
		CLR1(C_FLAG); /* Carry flag is not affected, if no borrow occurred */
	}
	if (int16_t((HI16(m_oldacc) ^ LO16(m_ALU)) & (HI16(m_oldacc) ^ HI16(m_ACC))) < 0) {
		SET0(OV_FLAG);
		if (OVM) SetHI16(m_ACC, (int16_t(HI16(m_oldacc)) < 0) ? 0x8000 : 0x7fff);
	}
}
void CTMS32025::subk()
{
	m_oldacc = m_ACC;
	m_ALU = (uint8_t)OP_L;
	m_ACC -= (m_ALU & 0xff);
	CALCULATE_SUB_OVERFLOW(int32_t(m_ALU));
	CALCULATE_SUB_CARRY();
}
void CTMS32025::subs()
{
	m_oldacc = m_ACC;
	GETDATA(0, 0);
	m_ACC -= LO16(m_ALU);
	CALCULATE_SUB_OVERFLOW(int32_t(m_ALU));
	CALCULATE_SUB_CARRY();
}
void CTMS32025::subt()
{
	m_oldacc = m_ACC;
	GETDATA((m_Treg & 0xf), SXM);
	m_ACC -= m_ALU;
	CALCULATE_SUB_OVERFLOW(int32_t(m_ALU));
	CALCULATE_SUB_CARRY();
}
void CTMS32025::sxf()
{
	SET1(XF_FLAG);
	m_bus->XF(ASSERT_LINE);
}
void CTMS32025::tblr()
{
	if (m_init_load_addr) {
		m_PFC = LO16(m_ACC);
	}
	SetLO16(m_ALU, prog_read(m_PFC));
	if (CNF0 && (uint16_t(m_PFC) >= 0xff00)) {}   /** TMS320C25 only */
	else m_tms320c2x_dec_cycles += (1*CLK);
	PUTDATA(LO16(m_ALU));
	m_PFC++;
}
void CTMS32025::tblw()
{
	if (m_init_load_addr) {
		m_PFC = LO16(m_ACC);
	}
	m_tms320c2x_dec_cycles += (1*CLK);
	GETDATA(0, 0);
	if (m_external_mem_access) m_tms320c2x_dec_cycles += (1*CLK);
	prog_write(m_PFC, LO16(m_ALU));
	m_PFC++;
}
void CTMS32025::trap()
{
	PUSH_STACK(m_PC);
	m_PC = 0x001E;     /* Trap vector */
}
void CTMS32025::xor_()
{
	GETDATA(0, 0);
	SetLO16(m_ACC, LO16(m_ACC) ^ LO16(m_ALU));
}
void CTMS32025::xork()
{
	m_ALU = prog_read(m_PC);
	m_PC++;
	m_ALU <<= (OP_H & 0xf);
	m_ACC ^= m_ALU;
}
void CTMS32025::zalh()
{
	GETDATA(0, 0);
	m_ACC = uint32_t(LO16(m_ALU)) << 16;
}
void CTMS32025::zalr()
{
	GETDATA(0, 0);
	m_ACC = (uint32_t(LO16(m_ALU)) << 16) | 0x8000;
}
void CTMS32025::zals()
{
	GETDATA(0, 0);
	m_ACC = LO16(m_ALU);
}


/***********************************************************************
 *  Opcode Table (Cycles, Instruction)
 ***********************************************************************/

const CTMS32025::Opcode CTMS32025::s_opcode_main[256]=
{
/*00*/ {1*CLK, &CTMS32025::add      },{1*CLK, &CTMS32025::add       },{1*CLK, &CTMS32025::add       },{1*CLK, &CTMS32025::add       },{1*CLK, &CTMS32025::add       },{1*CLK, &CTMS32025::add       },{1*CLK, &CTMS32025::add       },{1*CLK, &CTMS32025::add       },
/*08*/ {1*CLK, &CTMS32025::add      },{1*CLK, &CTMS32025::add       },{1*CLK, &CTMS32025::add       },{1*CLK, &CTMS32025::add       },{1*CLK, &CTMS32025::add       },{1*CLK, &CTMS32025::add       },{1*CLK, &CTMS32025::add       },{1*CLK, &CTMS32025::add       },
/*10*/ {1*CLK, &CTMS32025::sub      },{1*CLK, &CTMS32025::sub       },{1*CLK, &CTMS32025::sub       },{1*CLK, &CTMS32025::sub       },{1*CLK, &CTMS32025::sub       },{1*CLK, &CTMS32025::sub       },{1*CLK, &CTMS32025::sub       },{1*CLK, &CTMS32025::sub       },
/*18*/ {1*CLK, &CTMS32025::sub      },{1*CLK, &CTMS32025::sub       },{1*CLK, &CTMS32025::sub       },{1*CLK, &CTMS32025::sub       },{1*CLK, &CTMS32025::sub       },{1*CLK, &CTMS32025::sub       },{1*CLK, &CTMS32025::sub       },{1*CLK, &CTMS32025::sub       },
/*20*/ {1*CLK, &CTMS32025::lac      },{1*CLK, &CTMS32025::lac       },{1*CLK, &CTMS32025::lac       },{1*CLK, &CTMS32025::lac       },{1*CLK, &CTMS32025::lac       },{1*CLK, &CTMS32025::lac       },{1*CLK, &CTMS32025::lac       },{1*CLK, &CTMS32025::lac       },
/*28*/ {1*CLK, &CTMS32025::lac      },{1*CLK, &CTMS32025::lac       },{1*CLK, &CTMS32025::lac       },{1*CLK, &CTMS32025::lac       },{1*CLK, &CTMS32025::lac       },{1*CLK, &CTMS32025::lac       },{1*CLK, &CTMS32025::lac       },{1*CLK, &CTMS32025::lac       },
/*30*/ {1*CLK, &CTMS32025::lar_ar<0>},{1*CLK, &CTMS32025::lar_ar<1> },{1*CLK, &CTMS32025::lar_ar<2> },{1*CLK, &CTMS32025::lar_ar<3> },{1*CLK, &CTMS32025::lar_ar<4> },{1*CLK, &CTMS32025::lar_ar<5> },{1*CLK, &CTMS32025::lar_ar<6> },{1*CLK, &CTMS32025::lar_ar<7> },
/*38*/ {1*CLK, &CTMS32025::mpy      },{1*CLK, &CTMS32025::sqra      },{1*CLK, &CTMS32025::mpya      },{1*CLK, &CTMS32025::mpys      },{1*CLK, &CTMS32025::lt        },{1*CLK, &CTMS32025::lta       },{1*CLK, &CTMS32025::ltp       },{1*CLK, &CTMS32025::ltd       },
/*40*/ {1*CLK, &CTMS32025::zalh     },{1*CLK, &CTMS32025::zals      },{1*CLK, &CTMS32025::lact      },{1*CLK, &CTMS32025::addc      },{1*CLK, &CTMS32025::subh      },{1*CLK, &CTMS32025::subs      },{1*CLK, &CTMS32025::subt      },{1*CLK, &CTMS32025::subc      },
/*48*/ {1*CLK, &CTMS32025::addh     },{1*CLK, &CTMS32025::adds      },{1*CLK, &CTMS32025::addt      },{1*CLK, &CTMS32025::rpt       },{1*CLK, &CTMS32025::xor_      },{1*CLK, &CTMS32025::or_       },{1*CLK, &CTMS32025::and_      },{1*CLK, &CTMS32025::subb      },
/*50*/ {1*CLK, &CTMS32025::lst      },{1*CLK, &CTMS32025::lst1      },{1*CLK, &CTMS32025::ldp       },{1*CLK, &CTMS32025::lph       },{1*CLK, &CTMS32025::pshd      },{1*CLK, &CTMS32025::mar       },{1*CLK, &CTMS32025::dmov      },{1*CLK, &CTMS32025::bitt      },
/*58*/ {3*CLK, &CTMS32025::tblr     },{2*CLK, &CTMS32025::tblw      },{1*CLK, &CTMS32025::sqrs      },{1*CLK, &CTMS32025::lts       },{2*CLK, &CTMS32025::macd      },{2*CLK, &CTMS32025::mac       },{2*CLK, &CTMS32025::bc        },{2*CLK, &CTMS32025::bnc       },
/*60*/ {1*CLK, &CTMS32025::sacl     },{1*CLK, &CTMS32025::sacl      },{1*CLK, &CTMS32025::sacl      },{1*CLK, &CTMS32025::sacl      },{1*CLK, &CTMS32025::sacl      },{1*CLK, &CTMS32025::sacl      },{1*CLK, &CTMS32025::sacl      },{1*CLK, &CTMS32025::sacl      },
/*68*/ {1*CLK, &CTMS32025::sach     },{1*CLK, &CTMS32025::sach      },{1*CLK, &CTMS32025::sach      },{1*CLK, &CTMS32025::sach      },{1*CLK, &CTMS32025::sach      },{1*CLK, &CTMS32025::sach      },{1*CLK, &CTMS32025::sach      },{1*CLK, &CTMS32025::sach      },
/*70*/ {1*CLK, &CTMS32025::sar_ar<0>},{1*CLK, &CTMS32025::sar_ar<1> },{1*CLK, &CTMS32025::sar_ar<2> },{1*CLK, &CTMS32025::sar_ar<3> },{1*CLK, &CTMS32025::sar_ar<4> },{1*CLK, &CTMS32025::sar_ar<5> },{1*CLK, &CTMS32025::sar_ar<6> },{1*CLK, &CTMS32025::sar_ar<7> },
/*78*/ {1*CLK, &CTMS32025::sst      },{1*CLK, &CTMS32025::sst1      },{1*CLK, &CTMS32025::popd      },{1*CLK, &CTMS32025::zalr      },{1*CLK, &CTMS32025::spl       },{1*CLK, &CTMS32025::sph       },{1*CLK, &CTMS32025::adrk      },{1*CLK, &CTMS32025::sbrk_ar   },
/*80*/ {2*CLK, &CTMS32025::in       },{2*CLK, &CTMS32025::in        },{2*CLK, &CTMS32025::in        },{2*CLK, &CTMS32025::in        },{2*CLK, &CTMS32025::in        },{2*CLK, &CTMS32025::in        },{2*CLK, &CTMS32025::in        },{2*CLK, &CTMS32025::in        },
/*88*/ {2*CLK, &CTMS32025::in       },{2*CLK, &CTMS32025::in        },{2*CLK, &CTMS32025::in        },{2*CLK, &CTMS32025::in        },{2*CLK, &CTMS32025::in        },{2*CLK, &CTMS32025::in        },{2*CLK, &CTMS32025::in        },{2*CLK, &CTMS32025::in        },
/*90*/ {1*CLK, &CTMS32025::bit      },{1*CLK, &CTMS32025::bit       },{1*CLK, &CTMS32025::bit       },{1*CLK, &CTMS32025::bit       },{1*CLK, &CTMS32025::bit       },{1*CLK, &CTMS32025::bit       },{1*CLK, &CTMS32025::bit       },{1*CLK, &CTMS32025::bit       },
/*98*/ {1*CLK, &CTMS32025::bit      },{1*CLK, &CTMS32025::bit       },{1*CLK, &CTMS32025::bit       },{1*CLK, &CTMS32025::bit       },{1*CLK, &CTMS32025::bit       },{1*CLK, &CTMS32025::bit       },{1*CLK, &CTMS32025::bit       },{1*CLK, &CTMS32025::bit       },
/*A0*/ {1*CLK, &CTMS32025::mpyk     },{1*CLK, &CTMS32025::mpyk      },{1*CLK, &CTMS32025::mpyk      },{1*CLK, &CTMS32025::mpyk      },{1*CLK, &CTMS32025::mpyk      },{1*CLK, &CTMS32025::mpyk      },{1*CLK, &CTMS32025::mpyk      },{1*CLK, &CTMS32025::mpyk      },
/*A8*/ {1*CLK, &CTMS32025::mpyk     },{1*CLK, &CTMS32025::mpyk      },{1*CLK, &CTMS32025::mpyk      },{1*CLK, &CTMS32025::mpyk      },{1*CLK, &CTMS32025::mpyk      },{1*CLK, &CTMS32025::mpyk      },{1*CLK, &CTMS32025::mpyk      },{1*CLK, &CTMS32025::mpyk      },
/*B0*/ {1*CLK, &CTMS32025::mpyk     },{1*CLK, &CTMS32025::mpyk      },{1*CLK, &CTMS32025::mpyk      },{1*CLK, &CTMS32025::mpyk      },{1*CLK, &CTMS32025::mpyk      },{1*CLK, &CTMS32025::mpyk      },{1*CLK, &CTMS32025::mpyk      },{1*CLK, &CTMS32025::mpyk      },
/*B8*/ {1*CLK, &CTMS32025::mpyk     },{1*CLK, &CTMS32025::mpyk      },{1*CLK, &CTMS32025::mpyk      },{1*CLK, &CTMS32025::mpyk      },{1*CLK, &CTMS32025::mpyk      },{1*CLK, &CTMS32025::mpyk      },{1*CLK, &CTMS32025::mpyk      },{1*CLK, &CTMS32025::mpyk      },
/*C0*/ {1*CLK, &CTMS32025::lark_ar<0>},{1*CLK, &CTMS32025::lark_ar<1>},{1*CLK, &CTMS32025::lark_ar<2>},{1*CLK, &CTMS32025::lark_ar<3>},{1*CLK, &CTMS32025::lark_ar<4>},{1*CLK, &CTMS32025::lark_ar<5>},{1*CLK, &CTMS32025::lark_ar<6>},{1*CLK, &CTMS32025::lark_ar<7>},
/*C8*/ {1*CLK, &CTMS32025::ldpk     },{1*CLK, &CTMS32025::ldpk      },{1*CLK, &CTMS32025::lack      },{1*CLK, &CTMS32025::rptk      },{1*CLK, &CTMS32025::addk      },{1*CLK, &CTMS32025::subk      },{1*CLK, &CTMS32025::opcodes_CE},{1*CLK, &CTMS32025::mpyu      },
/*D0*/ {1*CLK, &CTMS32025::opcodes_Dx},{1*CLK, &CTMS32025::opcodes_Dx},{1*CLK, &CTMS32025::opcodes_Dx},{1*CLK, &CTMS32025::opcodes_Dx},{1*CLK, &CTMS32025::opcodes_Dx},{1*CLK, &CTMS32025::opcodes_Dx},{1*CLK, &CTMS32025::opcodes_Dx},{0*CLK, &CTMS32025::opcodes_Dx},
/*D8*/ {1*CLK, &CTMS32025::opcodes_Dx},{1*CLK, &CTMS32025::opcodes_Dx},{1*CLK, &CTMS32025::opcodes_Dx},{1*CLK, &CTMS32025::opcodes_Dx},{1*CLK, &CTMS32025::opcodes_Dx},{1*CLK, &CTMS32025::opcodes_Dx},{1*CLK, &CTMS32025::opcodes_Dx},{1*CLK, &CTMS32025::opcodes_Dx},
/*E0*/ {2*CLK, &CTMS32025::out      },{2*CLK, &CTMS32025::out       },{2*CLK, &CTMS32025::out       },{2*CLK, &CTMS32025::out       },{2*CLK, &CTMS32025::out       },{2*CLK, &CTMS32025::out       },{2*CLK, &CTMS32025::out       },{2*CLK, &CTMS32025::out       },
/*E8*/ {2*CLK, &CTMS32025::out      },{2*CLK, &CTMS32025::out       },{2*CLK, &CTMS32025::out       },{2*CLK, &CTMS32025::out       },{2*CLK, &CTMS32025::out       },{2*CLK, &CTMS32025::out       },{2*CLK, &CTMS32025::out       },{2*CLK, &CTMS32025::out       },
/*F0*/ {2*CLK, &CTMS32025::bv       },{2*CLK, &CTMS32025::bgz       },{2*CLK, &CTMS32025::blez      },{2*CLK, &CTMS32025::blz       },{2*CLK, &CTMS32025::bgez      },{2*CLK, &CTMS32025::bnz       },{2*CLK, &CTMS32025::bz        },{2*CLK, &CTMS32025::bnv       },
/*F8*/ {2*CLK, &CTMS32025::bbz      },{2*CLK, &CTMS32025::bbnz      },{2*CLK, &CTMS32025::bioz      },{2*CLK, &CTMS32025::banz      },{2*CLK, &CTMS32025::blkp      },{2*CLK, &CTMS32025::blkd      },{2*CLK, &CTMS32025::call      },{2*CLK, &CTMS32025::br        }
};

const CTMS32025::Opcode CTMS32025::s_opcode_CE_subset[256]=  /* Instructions living under the CExx opcode */
{
/*00*/ {1*CLK, &CTMS32025::eint     },{1*CLK, &CTMS32025::dint      },{1*CLK, &CTMS32025::rovm      },{1*CLK, &CTMS32025::sovm      },{1*CLK, &CTMS32025::cnfd      },{1*CLK, &CTMS32025::cnfp      },{1*CLK, &CTMS32025::rsxm      },{1*CLK, &CTMS32025::ssxm      },
/*08*/ {1*CLK, &CTMS32025::spm      },{1*CLK, &CTMS32025::spm       },{1*CLK, &CTMS32025::spm       },{1*CLK, &CTMS32025::spm       },{1*CLK, &CTMS32025::rxf       },{1*CLK, &CTMS32025::sxf       },{1*CLK, &CTMS32025::fort      },{1*CLK, &CTMS32025::fort      },
/*10*/ {0*CLK, &CTMS32025::illegal  },{0*CLK, &CTMS32025::illegal   },{0*CLK, &CTMS32025::illegal   },{0*CLK, &CTMS32025::illegal   },{1*CLK, &CTMS32025::pac       },{1*CLK, &CTMS32025::apac      },{1*CLK, &CTMS32025::spac      },{0*CLK, &CTMS32025::illegal   },
/*18*/ {1*CLK, &CTMS32025::sfl      },{1*CLK, &CTMS32025::sfr       },{0*CLK, &CTMS32025::illegal   },{1*CLK, &CTMS32025::abst      },{1*CLK, &CTMS32025::push      },{1*CLK, &CTMS32025::pop       },{2*CLK, &CTMS32025::trap      },{3*CLK, &CTMS32025::idle      },
/*20*/ {1*CLK, &CTMS32025::rtxm     },{1*CLK, &CTMS32025::stxm      },{0*CLK, &CTMS32025::illegal   },{1*CLK, &CTMS32025::neg       },{2*CLK, &CTMS32025::cala      },{2*CLK, &CTMS32025::bacc      },{2*CLK, &CTMS32025::ret       },{1*CLK, &CTMS32025::cmpl      },
/*28*/ {0*CLK, &CTMS32025::illegal  },{0*CLK, &CTMS32025::illegal   },{0*CLK, &CTMS32025::illegal   },{0*CLK, &CTMS32025::illegal   },{0*CLK, &CTMS32025::illegal   },{0*CLK, &CTMS32025::illegal   },{0*CLK, &CTMS32025::illegal   },{0*CLK, &CTMS32025::illegal   },
/*30*/ {1*CLK, &CTMS32025::rc       },{1*CLK, &CTMS32025::sc        },{1*CLK, &CTMS32025::rtc       },{1*CLK, &CTMS32025::stc       },{1*CLK, &CTMS32025::rol       },{1*CLK, &CTMS32025::ror       },{1*CLK, &CTMS32025::rfsm      },{1*CLK, &CTMS32025::sfsm      },
/*38*/ {1*CLK, &CTMS32025::rhm      },{1*CLK, &CTMS32025::shm       },{0*CLK, &CTMS32025::illegal   },{0*CLK, &CTMS32025::illegal   },{1*CLK, &CTMS32025::conf      },{1*CLK, &CTMS32025::conf      },{1*CLK, &CTMS32025::conf      },{1*CLK, &CTMS32025::conf      },
/*40*/ {0*CLK, &CTMS32025::illegal  },{0*CLK, &CTMS32025::illegal   },{0*CLK, &CTMS32025::illegal   },{0*CLK, &CTMS32025::illegal   },{0*CLK, &CTMS32025::illegal   },{0*CLK, &CTMS32025::illegal   },{0*CLK, &CTMS32025::illegal   },{0*CLK, &CTMS32025::illegal   },
/*48*/ {0*CLK, &CTMS32025::illegal  },{0*CLK, &CTMS32025::illegal   },{0*CLK, &CTMS32025::illegal   },{0*CLK, &CTMS32025::illegal   },{0*CLK, &CTMS32025::illegal   },{0*CLK, &CTMS32025::illegal   },{0*CLK, &CTMS32025::illegal   },{0*CLK, &CTMS32025::illegal   },
/*50*/ {1*CLK, &CTMS32025::cmpr     },{1*CLK, &CTMS32025::cmpr      },{1*CLK, &CTMS32025::cmpr      },{1*CLK, &CTMS32025::cmpr      },{0*CLK, &CTMS32025::illegal   },{0*CLK, &CTMS32025::illegal   },{0*CLK, &CTMS32025::illegal   },{0*CLK, &CTMS32025::illegal   },
/*58*/ {0*CLK, &CTMS32025::illegal  },{0*CLK, &CTMS32025::illegal   },{0*CLK, &CTMS32025::illegal   },{0*CLK, &CTMS32025::illegal   },{0*CLK, &CTMS32025::illegal   },{0*CLK, &CTMS32025::illegal   },{0*CLK, &CTMS32025::illegal   },{0*CLK, &CTMS32025::illegal   },
/*60*/ {0*CLK, &CTMS32025::illegal  },{0*CLK, &CTMS32025::illegal   },{0*CLK, &CTMS32025::illegal   },{0*CLK, &CTMS32025::illegal   },{0*CLK, &CTMS32025::illegal   },{0*CLK, &CTMS32025::illegal   },{0*CLK, &CTMS32025::illegal   },{0*CLK, &CTMS32025::illegal   },
/*68*/ {0*CLK, &CTMS32025::illegal  },{0*CLK, &CTMS32025::illegal   },{0*CLK, &CTMS32025::illegal   },{0*CLK, &CTMS32025::illegal   },{0*CLK, &CTMS32025::illegal   },{0*CLK, &CTMS32025::illegal   },{0*CLK, &CTMS32025::illegal   },{0*CLK, &CTMS32025::illegal   },
/*70*/ {0*CLK, &CTMS32025::illegal  },{0*CLK, &CTMS32025::illegal   },{0*CLK, &CTMS32025::illegal   },{0*CLK, &CTMS32025::illegal   },{0*CLK, &CTMS32025::illegal   },{0*CLK, &CTMS32025::illegal   },{0*CLK, &CTMS32025::illegal   },{0*CLK, &CTMS32025::illegal   },
/*78*/ {0*CLK, &CTMS32025::illegal  },{0*CLK, &CTMS32025::illegal   },{0*CLK, &CTMS32025::illegal   },{0*CLK, &CTMS32025::illegal   },{0*CLK, &CTMS32025::illegal   },{0*CLK, &CTMS32025::illegal   },{0*CLK, &CTMS32025::illegal   },{0*CLK, &CTMS32025::illegal   },
/*80*/ {0*CLK, &CTMS32025::illegal  },{0*CLK, &CTMS32025::illegal   },{1*CLK, &CTMS32025::norm      },{0*CLK, &CTMS32025::illegal   },{0*CLK, &CTMS32025::illegal   },{0*CLK, &CTMS32025::illegal   },{0*CLK, &CTMS32025::illegal   },{0*CLK, &CTMS32025::illegal   },
/*88*/ {0*CLK, &CTMS32025::illegal  },{0*CLK, &CTMS32025::illegal   },{0*CLK, &CTMS32025::illegal   },{0*CLK, &CTMS32025::illegal   },{0*CLK, &CTMS32025::illegal   },{0*CLK, &CTMS32025::illegal   },{0*CLK, &CTMS32025::illegal   },{0*CLK, &CTMS32025::illegal   },
/*90*/ {0*CLK, &CTMS32025::illegal  },{0*CLK, &CTMS32025::illegal   },{1*CLK, &CTMS32025::norm      },{0*CLK, &CTMS32025::illegal   },{0*CLK, &CTMS32025::illegal   },{0*CLK, &CTMS32025::illegal   },{0*CLK, &CTMS32025::illegal   },{0*CLK, &CTMS32025::illegal   },
/*98*/ {0*CLK, &CTMS32025::illegal  },{0*CLK, &CTMS32025::illegal   },{0*CLK, &CTMS32025::illegal   },{0*CLK, &CTMS32025::illegal   },{0*CLK, &CTMS32025::illegal   },{0*CLK, &CTMS32025::illegal   },{0*CLK, &CTMS32025::illegal   },{0*CLK, &CTMS32025::illegal   },
/*A0*/ {0*CLK, &CTMS32025::illegal  },{0*CLK, &CTMS32025::illegal   },{1*CLK, &CTMS32025::norm      },{0*CLK, &CTMS32025::illegal   },{0*CLK, &CTMS32025::illegal   },{0*CLK, &CTMS32025::illegal   },{0*CLK, &CTMS32025::illegal   },{0*CLK, &CTMS32025::illegal   },
/*A8*/ {0*CLK, &CTMS32025::illegal  },{0*CLK, &CTMS32025::illegal   },{0*CLK, &CTMS32025::illegal   },{0*CLK, &CTMS32025::illegal   },{0*CLK, &CTMS32025::illegal   },{0*CLK, &CTMS32025::illegal   },{0*CLK, &CTMS32025::illegal   },{0*CLK, &CTMS32025::illegal   },
/*B0*/ {0*CLK, &CTMS32025::illegal  },{0*CLK, &CTMS32025::illegal   },{1*CLK, &CTMS32025::norm      },{0*CLK, &CTMS32025::illegal   },{0*CLK, &CTMS32025::illegal   },{0*CLK, &CTMS32025::illegal   },{0*CLK, &CTMS32025::illegal   },{0*CLK, &CTMS32025::illegal   },
/*B8*/ {0*CLK, &CTMS32025::illegal  },{0*CLK, &CTMS32025::illegal   },{0*CLK, &CTMS32025::illegal   },{0*CLK, &CTMS32025::illegal   },{0*CLK, &CTMS32025::illegal   },{0*CLK, &CTMS32025::illegal   },{0*CLK, &CTMS32025::illegal   },{0*CLK, &CTMS32025::illegal   },
/*C0*/ {0*CLK, &CTMS32025::illegal  },{0*CLK, &CTMS32025::illegal   },{1*CLK, &CTMS32025::norm      },{0*CLK, &CTMS32025::illegal   },{0*CLK, &CTMS32025::illegal   },{0*CLK, &CTMS32025::illegal   },{0*CLK, &CTMS32025::illegal   },{0*CLK, &CTMS32025::illegal   },
/*C8*/ {0*CLK, &CTMS32025::illegal  },{0*CLK, &CTMS32025::illegal   },{0*CLK, &CTMS32025::illegal   },{0*CLK, &CTMS32025::illegal   },{0*CLK, &CTMS32025::illegal   },{0*CLK, &CTMS32025::illegal   },{0*CLK, &CTMS32025::illegal   },{0*CLK, &CTMS32025::illegal   },
/*D0*/ {0*CLK, &CTMS32025::illegal  },{0*CLK, &CTMS32025::illegal   },{1*CLK, &CTMS32025::norm      },{0*CLK, &CTMS32025::illegal   },{0*CLK, &CTMS32025::illegal   },{0*CLK, &CTMS32025::illegal   },{0*CLK, &CTMS32025::illegal   },{0*CLK, &CTMS32025::illegal   },
/*D8*/ {0*CLK, &CTMS32025::illegal  },{0*CLK, &CTMS32025::illegal   },{0*CLK, &CTMS32025::illegal   },{0*CLK, &CTMS32025::illegal   },{0*CLK, &CTMS32025::illegal   },{0*CLK, &CTMS32025::illegal   },{0*CLK, &CTMS32025::illegal   },{0*CLK, &CTMS32025::illegal   },
/*E0*/ {0*CLK, &CTMS32025::illegal  },{0*CLK, &CTMS32025::illegal   },{1*CLK, &CTMS32025::norm      },{0*CLK, &CTMS32025::illegal   },{0*CLK, &CTMS32025::illegal   },{0*CLK, &CTMS32025::illegal   },{0*CLK, &CTMS32025::illegal   },{0*CLK, &CTMS32025::illegal   },
/*E8*/ {0*CLK, &CTMS32025::illegal  },{0*CLK, &CTMS32025::illegal   },{0*CLK, &CTMS32025::illegal   },{0*CLK, &CTMS32025::illegal   },{0*CLK, &CTMS32025::illegal   },{0*CLK, &CTMS32025::illegal   },{0*CLK, &CTMS32025::illegal   },{0*CLK, &CTMS32025::illegal   },
/*F0*/ {0*CLK, &CTMS32025::illegal  },{0*CLK, &CTMS32025::illegal   },{1*CLK, &CTMS32025::norm      },{0*CLK, &CTMS32025::illegal   },{0*CLK, &CTMS32025::illegal   },{0*CLK, &CTMS32025::illegal   },{0*CLK, &CTMS32025::illegal   },{0*CLK, &CTMS32025::illegal   },
/*F8*/ {0*CLK, &CTMS32025::illegal  },{0*CLK, &CTMS32025::illegal   },{0*CLK, &CTMS32025::illegal   },{0*CLK, &CTMS32025::illegal   },{0*CLK, &CTMS32025::illegal   },{0*CLK, &CTMS32025::illegal   },{0*CLK, &CTMS32025::illegal   },{0*CLK, &CTMS32025::illegal   }
};

const CTMS32025::Opcode CTMS32025::s_opcode_Dx_subset[8]=    /* Instructions living under the Dxxx opcode */
{
/*00*/ {2*CLK, &CTMS32025::lrlk     },{2*CLK, &CTMS32025::lalk      },{2*CLK, &CTMS32025::adlk      },{2*CLK, &CTMS32025::sblk      },{2*CLK, &CTMS32025::andk      },{2*CLK, &CTMS32025::ork       },{2*CLK, &CTMS32025::xork      },{0*CLK, &CTMS32025::illegal   }
};


/****************************************************************************
 *  Initialise the CPU emulation
 ****************************************************************************/

CTMS32025::CTMS32025()
{
	m_bus = nullptr;
	m_rom = nullptr;
	m_inRun = false;
	m_fatal = false;
	m_runCycles = 0;
	m_cyclesStolen = 0;
	m_icount = 0;
	memset(m_b0, 0, sizeof(m_b0));
	memset(m_b1, 0, sizeof(m_b1));
	memset(m_b2, 0, sizeof(m_b2));
	m_PC = 0;
	m_IFR = 0;
	m_RPTC = 0;
	m_tim = m_prd = m_imr = m_greg = 0;
	m_idle = m_hold = false;
	m_init_load_addr = 1;
	m_tms320c2x_dec_cycles = 0;
}

void CTMS32025::Init(ITMS32025Bus *bus, const uint16_t *internalROM)
{
	m_bus = bus;
	m_rom = internalROM;
	m_fatal = false;
	m_pendingInputs.clear();

	// MAME: B0/B1/B2 are memory shares allocated by the internal data map (zeroed)
	memset(m_b0, 0, sizeof(m_b0));
	memset(m_b1, 0, sizeof(m_b1));
	memset(m_b2, 0, sizeof(m_b2));

	// device_start()
	m_PREVPC = 0;
	m_PFC = 0;
	m_STR0 = 0;
	m_STR1 = FIXED_STR1;
	m_ACC = 0;
	m_Preg = 0;
	m_Treg = 0;
	m_AR[0] = m_AR[1] = m_AR[2] = m_AR[3] = m_AR[4] = m_AR[5] = m_AR[6] = m_AR[7] = 0;
	m_STACK[0] = m_STACK[1] = m_STACK[2] = m_STACK[3] = m_STACK[4] = m_STACK[5] = m_STACK[6] = m_STACK[7] = 0;
	m_ALU = 0;
	m_drr = 0;
	m_dxr = 0;
	m_timerover = 0;
	m_opcode = 0;
	m_external_mem_access = 0;
	m_oldacc = 0;
	m_memaccess = 0;
	m_waiting_for_serial_frame = false;
}


/****************************************************************************
 *  Reset registers to their initial values
 ****************************************************************************/

void CTMS32025::Reset()
{
	// device_reset(): MAME uninstalls B0 from program space and reinstalls it in data
	// space here if CNF was set; common_reset() clears CNF, which does the same here.

	// common_reset()
	m_PC = 0;                          /* Starting address on a reset */
	m_STR0 |= 0x0600;                  /* INTM and unused bit set to 1 */
	m_STR0 &= 0xefff;                  /* OV cleared to 0. Remaining bits undefined */
	m_STR1 |= 0x0670 | FIXED_STR1;     /* SXM, C, HM, FSM, XF and unused bits set to 1 */
	m_STR1 &= 0xeff0;                  /* CNF, FO, TXM, PM bits cleared to 0. Remaining bits undefined */
	m_RPTC = 0;                        /* Reset repeat counter to 0 */
	m_IFR = 0;                         /* IRQ pending flags */

	m_bus->XF(ASSERT_LINE); /* XF flag is high. Must set the pin */

	m_greg = 0;
	m_tim  = 0xffff;
	m_prd  = 0xffff;
	m_imr  = 0xffc0;

	m_idle = false;
	m_hold = false;
	m_tms320c2x_dec_cycles = 0;
	m_init_load_addr = 1;

	// Supermodel
	m_fatal = false;
}


/****************************************************************************
 *  Issue an interrupt if necessary
 ****************************************************************************/
inline int CTMS32025::process_IRQs()
{
	/********** Interrupt Flag Register (IFR) **********
	    |  5  |  4  |  3  |  2  |  1  |  0  |
	    | XINT| RINT| TINT| INT2| INT1| INT0|
	*/

	int irq_cycles = 0;

	/* Dont service Interrupts if masked, or prev instruction was EINT ! */

	if ((INTM == 0) && (m_opcode != 0xce00) && (m_IFR & m_imr))
	{
		irq_cycles = (3*CLK);    /* 3 clock cycles used due to PUSH and DINT operation ? */
		PUSH_STACK(m_PC);

		if ((m_IFR & 0x01) && (m_imr & 0x01)) {       /* IRQ line 0 */
			m_PC = 0x0002;
			m_idle = false;
			m_IFR &= (~0x01);
			SET0(INTM_FLAG);
			return irq_cycles;
		}
		if ((m_IFR & 0x02) && (m_imr & 0x02)) {       /* IRQ line 1 */
			m_PC = 0x0004;
			m_idle = false;
			m_IFR &= (~0x02);
			SET0(INTM_FLAG);
			return irq_cycles;
		}
		if ((m_IFR & 0x04) && (m_imr & 0x04)) {       /* IRQ line 2 */
			m_PC = 0x0006;
			m_idle = false;
			m_IFR &= (~0x04);
			SET0(INTM_FLAG);
			return irq_cycles;
		}
		if ((m_IFR & 0x08) && (m_imr & 0x08)) {       /* Timer IRQ (internal) */
			m_PC = 0x0018;
			m_idle = false;
			m_IFR &= (~0x08);
			SET0(INTM_FLAG);
			return irq_cycles;
		}
		if ((m_IFR & 0x10) && (m_imr & 0x10)) {       /* Serial port receive IRQ (internal) */
			m_drr = m_bus->DR();
			m_PC = 0x001A;
			m_idle = false;
			m_IFR &= (~0x10);
			SET0(INTM_FLAG);
			return irq_cycles;
		}
		if ((m_IFR & 0x20) && (m_imr & 0x20)) {       /* Serial port transmit IRQ (internal) */
			m_bus->DX(m_dxr);
			m_PC = 0x001C;
			m_idle = false;
			m_IFR &= (~0x20);
			SET0(INTM_FLAG);
			return irq_cycles;
		}
	}
	return irq_cycles;
}


inline void CTMS32025::process_timer(int clocks)
{
	while (true)
	{
		int const preclocks = CLK - m_timerover;
		if (clocks < preclocks)
		{
			/* easy case: no actual ticks */
			m_timerover = uint8_t(m_timerover + clocks);
			m_icount -= clocks;
			break;
		}

		int const ticks = 1 + (clocks - preclocks) / CLK;
		if (ticks <= m_tim)
		{
			/* if we're not going to overflow the timer, just count the clocks */
			m_icount -= clocks;
			m_timerover = uint8_t(clocks - (ticks - 1) * CLK - preclocks);
			m_tim = uint16_t(m_tim - ticks);
			break;
		}

		/* otherwise, overflow the timer and signal an interrupt */
		m_icount -= preclocks + CLK * m_tim;
		m_timerover = 0;
		m_tim = m_prd;

		m_IFR |= 0x08;
		clocks = process_IRQs();        /* Handle Timer IRQ */
	}
}


/****************************************************************************
 *  Execute ICount cycles. Exit when 0 or less
 ****************************************************************************/
void CTMS32025::execute_run()
{
	/**** Respond to external hold signal */
	// (Supermodel: MAME skips this block when hold_in_cb is unset; HOLD()'s default of 0
	// has the same effect.)
	{
		if (m_bus->HOLD() == ASSERT_LINE) {
			if (!m_hold) {
				m_bus->HOLDA(ASSERT_LINE);  /* Hold-Ack (active low) */
				m_hold = true;
			}

			if (HM || m_external_mem_access) {
				m_icount = 0;   /* Exit */
			}
		}
		else if (m_hold) {
			m_bus->HOLDA(CLEAR_LINE);   /* Hold-Ack (active low) */
			process_timer(3);
			m_hold = false;
		}
	}

	/**** If idling, update timer and/or exit execution, but test for irqs first */
	if (m_idle && m_IFR && m_icount > 0)
		m_icount -= process_IRQs();

	if (m_idle) {
		while (m_idle && m_icount > 0)
			process_timer(m_icount);
	}

	while (m_icount > 0)
	{
		m_tms320c2x_dec_cycles = 0;

		if (m_IFR) {    /* Check IRQ Flag Register for pending IRQs */
			m_tms320c2x_dec_cycles += process_IRQs();
		}

		m_PREVPC = m_PC;

		m_opcode = prog_read(m_PC);
		m_PC++;

		if (OP_H == 0xCE)   /* Opcode 0xCExx has many sub-opcodes in its minor byte */
		{
			m_tms320c2x_dec_cycles += s_opcode_CE_subset[OP_L].cycles;
			(this->*s_opcode_CE_subset[OP_L].function)();
		}
		else if ((m_opcode & 0xf0f8) == 0xd000) /* Opcode 0xDxxx has many sub-opcodes in its minor byte */
		{
			m_tms320c2x_dec_cycles += s_opcode_Dx_subset[OP_L].cycles;
			(this->*s_opcode_Dx_subset[OP_L].function)();
		}
		else            /* Do all opcodes except the CExx and Dxxx ones */
		{
			m_tms320c2x_dec_cycles += s_opcode_main[OP_H].cycles;
			(this->*s_opcode_main[OP_H].function)();
		}


		if (m_init_load_addr == 2) {        /* Repeat next instruction */
			/****************************************************\
			******* These instructions are not repeatable ********
			** ADLK, ANDK, LALK, LRLK, ORK,  SBLK, XORK         **
			** ADDK, ADRK, LACK, LARK, LDPK, MPYK, RPTK         **
			** SBRK, SPM,  SUBK, ZAC,  IDLE, RPT,  TRAP         **
			** BACC, CALA, RET                                  **
			** B,    BANZ, BBNZ, BBZ,  BC,   BGEZ, BGZ,  BIOZ   **
			** BNC,  BNV,  BNZ,  BV,   BZ,   CALL, BLEZ, BLZ    **
			\****************************************************/
			m_PREVPC = m_PC;

			m_opcode = prog_read(m_PC);
			m_PC++;
			m_tms320c2x_dec_cycles += (1*CLK);

			do {
				if (OP_H == 0xCE)
				{                           /* Do all 0xCExx Opcodes */
					if (m_init_load_addr) {
						m_tms320c2x_dec_cycles += (1*CLK);
					}
					else {
						m_tms320c2x_dec_cycles += (1*CLK);
					}
					(this->*s_opcode_CE_subset[OP_L].function)();
				}
				else
				{                           /* Do all other opcodes */
					if (m_init_load_addr) {
						m_tms320c2x_dec_cycles += (1*CLK);
					}
					else {
						m_tms320c2x_dec_cycles += (1*CLK);
					}
					(this->*s_opcode_main[OP_H].function)();
				}
				m_init_load_addr = 0;
				m_RPTC--;
			} while (int8_t(m_RPTC) != -1);
			m_RPTC = 0;
			m_PFC = m_PC;
			m_init_load_addr = 1;
		}

		process_timer(m_tms320c2x_dec_cycles);

		/**** If device is put into idle mode, exit and wait for an interrupt */
		while (m_idle && m_icount > 0)
			process_timer(m_icount);


		/**** If hold pin is active, exit if accessing external memory or if HM is set */
		if (m_hold) {
			if (m_external_mem_access || HM) {
				if (m_icount > 0) {
					m_icount = 0;
				}
			}
		}
	}
}


/****************************************************************************
 *  Set IRQ line state
 ****************************************************************************/
void CTMS32025::execute_set_input(int irqline, int state)
{
	if (irqline == FSX) {
		if (state != CLEAR_LINE && m_waiting_for_serial_frame)
		{
			m_waiting_for_serial_frame = false;
			m_IFR = 0x20;
		}
	}
	else
	{
		/* Pending IRQs cannot be cleared */
		if (state != CLEAR_LINE)
		{
			m_IFR |= (1 << irqline);
		}
	}
}


/****************************************************************************
 *  Supermodel interface
 ****************************************************************************/

int CTMS32025::Run(int cycles)
{
	if (m_fatal)
		return cycles;

	m_icount = cycles;
	m_runCycles = cycles;
	m_cyclesStolen = 0;
	m_inRun = true;
	try
	{
		execute_run();
	}
	catch (const FatalError &)
	{
		m_fatal = true;
	}
	m_inRun = false;

	int executed = (cycles - m_cyclesStolen) - m_icount;
	if (m_fatal)
		executed = cycles;

	// Input line changes made while executing take effect at the end of the timeslice
	for (const auto &p : m_pendingInputs)
		execute_set_input(p.first, p.second);
	m_pendingInputs.clear();

	return executed;
}

int CTMS32025::GetRunCycles() const
{
	return m_inRun ? (m_runCycles - m_cyclesStolen) - m_icount : 0;
}

void CTMS32025::AbortTimeslice()
{
	// cpu_device::abort_timeslice()
	if (!m_inRun)
		return;
	int delta = m_icount;
	m_cyclesStolen += delta;
	m_icount -= delta;
}

void CTMS32025::SetInputLine(Line line, LineState state)
{
	// HOLD_LINE and ASSERT_LINE both reach execute_set_input() as ASSERT_LINE in MAME
	int s = (state == CLEAR) ? CLEAR_LINE : ASSERT_LINE;
	if (m_inRun)
	{
		m_pendingInputs.emplace_back(int(line), s);
		AbortTimeslice();
	}
	else
		execute_set_input(int(line), s);
}

std::string CTMS32025::Disassemble(uint16_t pc, unsigned *length)
{
	static const CTMS32025Disassembler dasm;
	return dasm.Disassemble(pc, [this](uint16_t a) { return prog_read(a); }, length);
}

void CTMS32025::SaveState(CBlockFile *file, const char *name)
{
	file->NewBlock(name, __FILE__);
	// MAME's save_item list
	file->Write(m_PREVPC);
	file->Write(m_PC);
	file->Write(m_PFC);
	file->Write(m_STR0);
	file->Write(m_STR1);
	file->Write(m_IFR);
	file->Write(m_RPTC);
	file->Write(m_ACC);
	file->Write(m_ALU);
	file->Write(m_Preg);
	file->Write(m_Treg);
	file->Write(m_AR);
	file->Write(m_STACK);
	file->Write(m_drr);
	file->Write(m_dxr);
	file->Write(m_tim);
	file->Write(m_prd);
	file->Write(m_imr);
	file->Write(m_greg);
	file->Write(m_timerover);
	file->Write(m_idle);
	file->Write(m_hold);
	file->Write(m_external_mem_access);
	file->Write(m_init_load_addr);
	file->Write(m_oldacc);
	file->Write(m_memaccess);
	file->Write(m_waiting_for_serial_frame);
	// Supermodel additions
	file->Write(m_opcode);
	file->Write(m_b0);
	file->Write(m_b1);
	file->Write(m_b2);
}

void CTMS32025::LoadState(CBlockFile *file, const char *name)
{
	if (Result::OKAY != file->FindBlock(name))
	{
		ErrorLog("Unable to load TMS32025 state. Save state file is corrupt.");
		return;
	}
	file->Read(m_PREVPC);
	file->Read(m_PC);
	file->Read(m_PFC);
	file->Read(m_STR0);
	file->Read(m_STR1);
	file->Read(m_IFR);
	file->Read(m_RPTC);
	file->Read(m_ACC);
	file->Read(m_ALU);
	file->Read(m_Preg);
	file->Read(m_Treg);
	file->Read(m_AR);
	file->Read(m_STACK);
	file->Read(m_drr);
	file->Read(m_dxr);
	file->Read(m_tim);
	file->Read(m_prd);
	file->Read(m_imr);
	file->Read(m_greg);
	file->Read(m_timerover);
	file->Read(m_idle);
	file->Read(m_hold);
	file->Read(m_external_mem_access);
	file->Read(m_init_load_addr);
	file->Read(m_oldacc);
	file->Read(m_memaccess);
	file->Read(m_waiting_for_serial_frame);
	file->Read(m_opcode);
	file->Read(m_b0);
	file->Read(m_b1);
	file->Read(m_b2);
	m_pendingInputs.clear();
}
