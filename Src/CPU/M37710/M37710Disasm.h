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
 * M37710Disasm.h
 *
 * Mitsubishi 7700 series disassembler.
 *
 * Based on original work by R. Belmont and Karl Stenerud in MAME. Portions
 * Copyright (c) R. Belmont and Karl Stenerud, used under the BSD 3-Clause
 * License: see Docs/README.txt.
 *
 * Ported to Supermodel from MAME (src/devices/cpu/m37710/m7700ds.h). The
 * util::disasm_interface plumbing is replaced by a byte-read callback and the
 * M/X flags as arguments; the tables and the formatting are MAME's.
 */

#ifndef INCLUDED_M37710DISASM_H
#define INCLUDED_M37710DISASM_H

#include <cstdint>
#include <functional>
#include <string>

class CM7700Disassembler
{
public:
	// MAME's disasm_interface flags, returned in the upper bits of the result
	enum : uint32_t
	{
		LENGTHMASK = 0x0000ffff,
		STEP_OUT   = 0x40000000,
		STEP_OVER  = 0x20000000,
		STEP_COND  = 0x10000000,
		SUPPORTED  = 0x80000000
	};

	// Disassembles the instruction at pc (24-bit) into *out. read(addr) returns
	// the byte at a 24-bit address. mFlag/xFlag: the CPU's M and X flags (MAME's
	// get_m_flag()/get_x_flag()). Returns length | flags (MAME's return value).
	static uint32_t Disassemble(std::string *out, uint32_t pc, const std::function<uint8_t(uint32_t)> &read, bool mFlag, bool xFlag);

private:
	enum class op : unsigned
	{
		ADC ,  AND ,  ASL ,  BCC ,  BCS ,  BEQ ,  BIT ,  BMI ,  BNE ,  BPL ,  BRA ,
		BRK ,  BRL ,  BVC ,  BVS ,  CLC ,  CLD ,  CLI ,  CLV ,  CMP ,  COP ,  CPX ,
		CPY ,  DEA ,  DEC ,  DEX ,  DEY ,  EOR ,  INA ,  INC ,  INX ,  INY ,  JML ,
		JMP ,  JSL ,  JSR ,  LDA ,  LDX ,  LDY ,  LSR ,  MVN ,  MVP ,  NOP ,  ORA ,
		PEA ,  PEI ,  PER ,  PHA ,  PHT ,  PHD ,  PHK ,  PHP ,  PHX ,  PHY ,  PLA ,
		PLB ,  PLD ,  PLP ,  PLX ,  PLY ,  CLP ,  ROL ,  ROR ,  RTI ,  RTL ,  RTS ,
		SBC ,  SEC ,  SED ,  SEI ,  SEP ,  STA ,  STP ,  STX ,  STY ,  STZ ,  TAX ,
		TAY ,  TCS ,  TCD ,  TDC ,  TRB ,  TSB ,  TSC ,  TSX ,  TXA ,  TXS ,  TXY ,
		TYA ,  TYX ,  WAI ,  WDM ,  XBA ,  XCE ,  MPY ,  DIV ,  MPYS,  DIVS,  RLA ,
		EXTS, EXTZ ,  LDT ,  LDM ,  UNK ,  SEB ,  SEM ,  CLM ,  STB ,  LDB ,  ADCB ,
		SBCB, EORB ,  TBX ,  CMPB,  INB ,  DEB ,  TXB ,  TYB ,  LSRB,  ORB ,  CLB ,
		BBC,   BBS,   TBY,   ANDB,  PUL ,  PSH ,  PLAB,  XAB ,  PHB
	};

	enum
	{
		IMP , ACC , RELB, RELW, IMM , A   , AI  , AL  , ALX , AX  , AXI ,
		AY  , D   , DI  , DIY , DLI , DLIY, DX  , DXI , DY  , S   , SIY ,
		SIG , MVN , MVP , PEA , PEI , PER , LDM4, LDM5, LDM4X, LDM5X,
		BBCD, BBCA, ACCB
	};

	enum
	{
		I, /* ignore */
		M, /* check m bit */
		X  /* check x bit */
	};

	struct m7700_opcode_struct
	{
		bool is_call() const { return m_name == op::JSR; }
		bool is_return() const { return (m_name == op::RTS) || (m_name == op::RTI); }
		bool is_bcond() const { return (ea == RELB && m_name != op::BRA) || (m_name == op::BBS) || (m_name == op::BBC); }
		const char *name() const { return s_opnames[unsigned(m_name)]; }

		op m_name;
		unsigned char flag;
		unsigned char ea;
	};

	static const char *const s_opnames[];
	static const m7700_opcode_struct s_opcodes[256];
	static const m7700_opcode_struct s_opcodes_prefix42[256];
	static const m7700_opcode_struct s_opcodes_prefix89[256];

	static std::string int_8_str(unsigned int val);
	static std::string int_16_str(unsigned int val);
};

#endif	// INCLUDED_M37710DISASM_H
