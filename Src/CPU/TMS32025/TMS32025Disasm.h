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
 * TMS32025Disasm.h
 *
 * Based on original work by Tony La Porta in MAME. Portions Copyright (c)
 * Tony La Porta, used under the BSD 3-Clause License: see Docs/README.txt.
 *
 * Ported to Supermodel from MAME (src/devices/cpu/tms320c2x/tms320c2x_dasm.h).
 */

#ifndef INCLUDED_TMS32025DISASM_H
#define INCLUDED_TMS32025DISASM_H

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

/*
 * MAME's tms320c2x_disassembler. Opcode words come from the read callback (word
 * addresses). Returns the text; *length (if not null) gets the instruction length in
 * words (1 or 2). MAME's step flags (STEP_OVER/OUT/COND) are not returned. The
 * encoding table is MAME's, unchanged (including its mistakes: see the .cpp).
 */
class CTMS32025Disassembler
{
public:
	CTMS32025Disassembler();

	std::string Disassemble(uint16_t pc, const std::function<uint16_t(uint16_t)> &read, unsigned *length) const;

private:
	struct TMS320C2xOpcode
	{
		uint16_t mask;          // instruction mask
		uint16_t bits;          // constant bits
		uint16_t extcode;       // value that gets extension code
		const char *parse;      // how to parse bits
		const char *fmt;        // instruction format

		TMS320C2xOpcode(uint16_t m, uint16_t b, uint16_t e, const char *p, const char *f) : mask(m), bits(b), extcode(e), parse(p), fmt(f) {}
	};

	static const char *const arith[8];
	static const char *const nextar[16];
	static const char *const cmpmode[4];
	static const char *const TMS320C2xFormats[];

	std::vector<TMS320C2xOpcode> Op;
};

#endif // INCLUDED_TMS32025DISASM_H
