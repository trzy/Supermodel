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
 * TMS32025.h
 *
 * Based on original work by Tony La Porta in MAME. Portions Copyright (c)
 * Tony La Porta, used under the BSD 3-Clause License: see Docs/README.txt.
 *
 * Ported to Supermodel from MAME (src/devices/cpu/tms320c2x/tms320c2x.h).
 */

//
// Texas Instruments TMS320C25 DSP core, standalone (no MAME framework). Only the C25
// variant of MAME's tms320c2x_device is ported (8-level stack, 8 auxiliary registers,
// fixed ST1 bits 0x0180, CNFD/CNFP, CONF is a no-op). Namco's C71 (System 22) and C67
// (System 21) are C25s with a 4K-word mask ROM, run in microcomputer mode.
//
// Timing: as in MAME, the cycle unit of Run() is one INPUT CLOCK (the device clock,
// 40 MHz on System 22); one machine cycle is 4 clocks (MAME's CLK), so a 1-cycle
// instruction costs 4.
//
// Port notes (framework-forced changes; the instruction semantics, cycle counts, timer,
// interrupt and repeat logic are MAME's, line for line):
//
//  - Memory: MAME's address maps are replaced by the core's own decoding plus
//    ITMS32025Bus. The core handles exactly what MAME's tms320c2x_data map and
//    tms320c25_device::device_start() install, and forwards everything else to the bus:
//      data 0x0000-0x0005 : DRR, DXR, TIM, PRD, IMR, GREG (internal registers)
//      data 0x0060-0x007F : B2 (32 words)
//      data 0x0200-0x02FF : B0 while CNF=0. While CNF=1 (CNFP) MAME unmaps this range:
//                           reads return 0 (the space's unmap value), writes are dropped.
//                           Same here; the bus is not called.
//      data 0x0300-0x03FF : B1
//      data (other)       : bus DataRead/DataWrite (MAME: the driver's AS_DATA map,
//                           including the reserved 0x0006-0x005F, 0x0080-0x01FF ranges)
//      program 0x0000-0x0FFF (microcomputer mode, internalROM != nullptr): reads (opcode
//                           fetches, TBLR, BLKP, MAC/MACD operands) come from the internal
//                           ROM. Writes (TBLW) go to the bus, as in MAME, where
//                           install_rom() replaces only the read handlers.
//      program 0xFF00-0xFFFF : B0 while CNF=1 (reads and writes).
//      program (other)    : bus ProgramRead/ProgramWrite.
//    One deviation: in MAME, CNFD (and device_reset with CNF=1) *unmaps* program
//    0xFF00-0xFFFF instead of restoring the driver's mapping, so after the first CNFP/CNFD
//    pair that range reads 0 in MAME, but goes to the external bus before it. Here CNF=0
//    always means "external" (what the hardware does). It makes no difference on System 22
//    (nothing is mapped at program 0xFF00). Also, because the mapping here is derived from
//    ST1.CNF, it is always consistent after LoadState() (in MAME, loading a state whose CNF
//    differs from the current one leaves the old mapping installed).
//    Internal RAM (B0/B1/B2) is zeroed by Init() (MAME's shared RAM is allocated zeroed),
//    not by Reset(), and is saved with the core state (MAME saves it as a memory share).
//
//  - Callbacks (devcb) become ITMS32025Bus virtuals, with MAME's semantics kept:
//      BIO()  : MAME's bio_in_cb. BIOZ branches when this returns NONZERO (MAME tests
//               "m_bio_in() != CLEAR_LINE": the callback returns the line state, ASSERT
//               meaning the active-low BIO pin is low). Default 1: an unset devcb_read16
//               returns 0xFFFF, which also branches.
//      HOLD() : MAME's hold_in_cb, polled once at the start of each Run(); the hold logic
//               runs only when it returns exactly 1 (ASSERT_LINE). Default 0: same effect as
//               an unset callback (MAME skips the hold logic entirely then).
//      HOLDA(), XF() : hold_ack_out_cb, xf_out_cb (called with 1 = ASSERT, 0 = CLEAR).
//      DR()   : dr_in_cb, read into DRR when RINT is taken. Default 0xFFFF, which is what
//               an unset devcb_read16 returns in MAME.
//      DX()   : dx_out_cb, called with DXR when XINT is taken.
//
//  - Interrupt lines keep MAME's numbering (TMS320C2X_INT0..XINT, FSX). Every
//    SetInputLine() with ASSERT or HOLD latches the IFR bit (MAME's execute_set_input
//    gets ASSERT_LINE for both); CLEAR does nothing (pending IRQs cannot be cleared). The
//    core never looks at the line level, so in MAME a HOLD_LINE is indistinguishable from
//    an ASSERT_LINE here: the acknowledge only calls execute_set_input(CLEAR), a no-op, and
//    only for INT0-2 (RINT/XINT/TINT have no standard_irq_callback). No line state is kept.
//    As in MAME, a SetInputLine() made while the core is executing (from a bus handler)
//    is queued, the timeslice is aborted after the current instruction, and the change is
//    applied just before Run() returns (MAME delivers it through a scheduler timer at the
//    current time, which aborts the timeslice). Calls from outside Run() apply at once.
//
//  - INPUT_LINE_RESET is a scheduler feature in MAME (device held in reset); the host
//    calls Reset() and simply doesn't call Run() while the line is held.
//
//  - fatalerror(): MAME aborts the emulation. The only fatalerror() in the C2x core is
//    opcodes_Dx()/opcodes_CE() ("Should never get here!"), which IS reachable: an
//    illegal 0xDxxx opcode (low byte not 0-7), or a Dxxx/CExx-table instruction placed
//    after RPT/RPTK (the repeat loop dispatches through the main table). Here the message
//    goes to ErrorLog(), the CPU enters a "fatal halt" state (IsFatalHalted()) in which
//    Run() just burns the cycles it is given, until the next Reset(). illegal() (MAME's
//    logerror) goes to DebugLog().
//
//  - Not ported: debugger hooks, state_add/state_string_export, standard_irq_callback.
//
//  - Save states: MAME's save_item list, plus m_opcode (MAME does not save it, but
//    process_IRQs() reads it to suppress an interrupt right after EINT) and B0/B1/B2.
//    m_tms320c2x_dec_cycles is only live inside an instruction and is not saved.
//

#ifndef INCLUDED_TMS32025_H
#define INCLUDED_TMS32025_H

#include <cstdint>
#include <string>
#include <utility>
#include <vector>

class CBlockFile;

// Everything outside the chip. All addresses are word addresses.
class ITMS32025Bus
{
public:
	virtual uint16_t ProgramRead(uint16_t addr) = 0;               // external program space
	virtual void     ProgramWrite(uint16_t addr, uint16_t data) = 0;
	virtual uint16_t DataRead(uint16_t addr) = 0;                  // external data space (internal RAM/regs handled by the core)
	virtual void     DataWrite(uint16_t addr, uint16_t data) = 0;
	virtual uint16_t IORead(unsigned port) = 0;                    // IN, ports 0-15
	virtual void     IOWrite(unsigned port, uint16_t data) = 0;    // OUT
	virtual int      BIO() { return 1; }                           // nonzero = BIO asserted (pin low): BIOZ branches. MAME's bio_in_cb
	virtual int      HOLD() { return 0; }                          // 1 = HOLD asserted. MAME's hold_in_cb
	virtual void     HOLDA(int state) { }                          // hold_ack_out_cb
	virtual void     XF(int state) { }                             // xf_out_cb
	virtual uint16_t DR() { return 0xFFFF; }                       // dr_in_cb (serial receive; unset devcb reads 0xFFFF)
	virtual void     DX(uint16_t data) { }                         // dx_out_cb (serial transmit)
	virtual ~ITMS32025Bus() {}
};

class CTMS32025
{
public:
	// MAME's TMS320C2X_INT0..TMS320C2X_XINT and TMS320C2X_FSX (value = IFR bit number)
	enum Line { INT0 = 0, INT1 = 1, INT2 = 2, TINT = 3, RINT = 4, XINT = 5, FSX = 7 };
	enum LineState { CLEAR, ASSERT, HOLD };     // HOLD = MAME's HOLD_LINE (same effect as ASSERT, see port notes)

	static constexpr int CLOCKS_PER_CYCLE = 4;  // MAME's CLK: Run() counts input clocks

	CTMS32025();

	// MAME device_start(). internalROM: 0x1000 words in host order (microcomputer mode,
	// MP/MC pin low), not copied: must stay valid. nullptr = microprocessor mode (all
	// program space external). Zeroes B0/B1/B2. Call Reset() before running.
	void Init(ITMS32025Bus *bus, const uint16_t *internalROM);

	// MAME device_reset(). Also clears a fatal halt.
	void Reset();

	// MAME execute_run(): runs until the clock budget is used up or the timeslice is
	// aborted. Returns clocks executed (may overshoot, as MAME's m_icount does).
	int Run(int cycles);

	void SetInputLine(Line line, LineState state);

	// End Run() after the current instruction (MAME cpu_device::abort_timeslice()).
	void AbortTimeslice();

	// Clocks executed so far in the current Run() (0 outside Run()). The current
	// instruction's own cycles are charged after it completes, as in MAME.
	int GetRunCycles() const;

	uint16_t GetPC() const { return m_PC; }
	uint16_t GetPPC() const { return m_PREVPC; }   // PC of the last instruction started

	// Register access for debugging
	uint32_t GetACC() const { return m_ACC; }
	uint32_t GetPreg() const { return m_Preg; }
	uint16_t GetTreg() const { return m_Treg; }
	uint16_t GetAR(unsigned n) const { return m_AR[n & 7]; }
	uint16_t GetST0() const { return m_STR0; }
	uint16_t GetST1() const { return m_STR1; }
	uint8_t  GetIFR() const { return m_IFR; }
	uint8_t  GetRPTC() const { return m_RPTC; }
	uint16_t GetStack(unsigned n) const { return m_STACK[n & 7]; }
	bool     IsIdle() const { return m_idle; }

	bool IsFatalHalted() const { return m_fatal; }

	// Disassembles one instruction at pc (reads program memory through the core's own
	// fetch path: internal ROM, B0 when CNF=1, or the bus). *length = 1 or 2 words.
	std::string Disassemble(uint16_t pc, unsigned *length);

	void SaveState(CBlockFile *file, const char *name);
	void LoadState(CBlockFile *file, const char *name);

private:
	struct FatalError {};

	typedef void (CTMS32025::*opcode_func)();
	struct Opcode
	{
		uint8_t     cycles;
		opcode_func function;
	};
	static const Opcode s_opcode_main[256];
	static const Opcode s_opcode_CE_subset[256];
	static const Opcode s_opcode_Dx_subset[8];

	// Framework
	ITMS32025Bus *m_bus;
	const uint16_t *m_rom;
	bool m_inRun;
	bool m_fatal;
	int m_runCycles;
	int m_cyclesStolen;
	std::vector<std::pair<int, int>> m_pendingInputs;

	// Internal RAM
	uint16_t m_b0[0x100];
	uint16_t m_b1[0x100];
	uint16_t m_b2[0x20];

	// ---- MAME tms320c2x_device state ----
	uint16_t  m_PREVPC;
	uint16_t  m_PC;
	uint16_t  m_PFC;
	uint16_t  m_STR0, m_STR1;
	uint8_t   m_IFR;
	uint8_t   m_RPTC;
	uint32_t  m_ACC;
	uint32_t  m_Preg;
	uint16_t  m_Treg;
	uint16_t  m_AR[8];
	uint16_t  m_STACK[8];
	uint32_t  m_ALU;
	uint16_t  m_drr, m_dxr, m_tim, m_prd, m_imr, m_greg;
	uint8_t   m_timerover;
	uint16_t  m_opcode;
	bool      m_idle;
	bool      m_hold;
	int       m_external_mem_access;
	int       m_init_load_addr;          // 0=No, 1=Yes, 2=Once for repeat mode
	int       m_tms320c2x_dec_cycles;
	uint32_t  m_oldacc;
	uint32_t  m_memaccess;
	int       m_icount;
	bool      m_waiting_for_serial_frame;

	// Memory (replaces MAME's address spaces)
	uint16_t prog_read(uint16_t addr);
	void     prog_write(uint16_t addr, uint16_t data);
	uint16_t data_read(uint16_t addr);
	void     data_write(uint16_t addr, uint16_t data);
	void     dxr_w(uint16_t data);

	[[noreturn]] void Fatal(const char *fmt, ...);
	void execute_run();
	void execute_set_input(int irqline, int state);

	void CLR0(uint16_t flag);
	void SET0(uint16_t flag);
	void CLR1(uint16_t flag);
	void SET1(uint16_t flag);
	void MODIFY_DP(int data);
	void MODIFY_PM(int data);
	void MODIFY_ARP(int data);
	static uint16_t reverse_carry_add(uint16_t arg0, uint16_t arg1);
	template <bool IgnoreARPHack = false> void MODIFY_AR_ARP();
	void CALCULATE_ADD_CARRY();
	void CALCULATE_SUB_CARRY();
	void CALCULATE_ADD_OVERFLOW(int32_t addval);
	void CALCULATE_SUB_OVERFLOW(int32_t subval);
	uint16_t POP_STACK();
	void PUSH_STACK(uint16_t data);
	void SHIFT_Preg_TO_ALU();
	template <bool IgnoreARPHack = false> void GETDATA(int shift, int signext);
	void PUTDATA(uint16_t data);
	void PUTDATA_SST(uint16_t data);

	int process_IRQs();
	void process_timer(int clocks);

	void opcodes_CE();
	void opcodes_Dx();
	void illegal();
	void abst();
	void add();
	void addc();
	void addh();
	void addk();
	void adds();
	void addt();
	void adlk();
	void adrk();
	void and_();
	void andk();
	void apac();
	void br();
	void bacc();
	void banz();
	void bbnz();
	void bbz();
	void bc();
	void bgez();
	void bgz();
	void bioz();
	void bit();
	void bitt();
	void blez();
	void blkd();
	void blkp();
	void blz();
	void bnc();
	void bnv();
	void bnz();
	void bv();
	void bz();
	void cala();
	void call();
	void cmpl();
	void cmpr();
	void cnfd();
	void cnfp();
	void conf();
	void dint();
	void dmov();
	void eint();
	void fort();
	void idle();
	void in();
	void lac();
	void lack();
	void lact();
	void lalk();
	template <unsigned N> void lar_ar();
	template <unsigned N> void lark_ar();
	void ldp();
	void ldpk();
	void lph();
	void lrlk();
	void lst();
	void lst1();
	void lt();
	void lta();
	void ltd();
	void ltp();
	void lts();
	void mac();
	void macd();
	void mar();
	void mpy();
	void mpya();
	void mpyk();
	void mpys();
	void mpyu();
	void neg();
	void norm();
	void or_();
	void ork();
	void out();
	void pac();
	void pop();
	void popd();
	void pshd();
	void push();
	void rc();
	void ret();
	void rfsm();
	void rhm();
	void rol();
	void ror();
	void rovm();
	void rpt();
	void rptk();
	void rsxm();
	void rtc();
	void rtxm();
	void rxf();
	void sach();
	void sacl();
	template <unsigned N> void sar_ar();
	void sblk();
	void sbrk_ar();
	void sc();
	void sfl();
	void sfr();
	void sfsm();
	void shm();
	void sovm();
	void spac();
	void sph();
	void spl();
	void spm();
	void sqra();
	void sqrs();
	void sst();
	void sst1();
	void ssxm();
	void stc();
	void stxm();
	void sub();
	void subb();
	void subc();
	void subh();
	void subk();
	void subs();
	void subt();
	void sxf();
	void tblr();
	void tblw();
	void trap();
	void xor_();
	void xork();
	void zalh();
	void zalr();
	void zals();
};

#endif // INCLUDED_TMS32025_H
