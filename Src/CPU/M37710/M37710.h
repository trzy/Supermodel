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
 * M37710.h
 *
 * Based on original work by R. Belmont and Karl Stenerud in MAME. Portions
 * Copyright (c) R. Belmont and Karl Stenerud, used under the BSD 3-Clause
 * License: see Docs/README.txt.
 *
 * Ported to Supermodel from MAME (src/devices/cpu/m37710/m37710.h).
 */

//
// Mitsubishi M37702/M37710 (7700 series) microcontroller, standalone (no MAME
// framework). Two variants, as MAME defines them:
//
//   M37702M2  (Namco C74, System 22's sound/IO MCU): 512 bytes of internal RAM
//             at 0x000080-0x00027F, 16 KB internal mask ROM at 0x00C000-
//             0x00FFFF, ports P0-P8 at 0x02-0x14.
//   M37710S4  (Super System 22's sound CPU): 2 KB of internal RAM at
//             0x000080-0x00087F, no internal ROM, ports P4-P8 at 0x0A-0x14
//             (0x02-0x09, P0-P3, are the external bus in microprocessor mode:
//             MAME leaves them out of the internal map, so they go to the bus
//             here too).
//
// Both have the A/D converter (an0-an7), UART0/1, timers A0-A4 and B0-B2, INT0-2.
//
// Port notes (framework-forced changes; the instruction code in m37710op.hxx,
// m37710il.hxx and m37710cm.hxx, and the peripheral logic in M37710.cpp, are
// MAME's):
//
//  - Clock: "cycles" everywhere in this class are MAME's CPU cycles, which are
//    the input clock divided by 2 (m37710's execute_clocks_to_cycles). The C74
//    and the M37710S4 on System 22 are fed 49.152 MHz / 3 = 16.384 MHz, so they
//    run 8.192 M cycles per second.
//
//  - Memory: the core handles its special function registers (0x00-0x7F),
//    internal RAM and internal ROM itself (MAME's internal maps, which take
//    priority over the board's map) and forwards every other access to the
//    IBus: 24-bit addresses (masked to 0xFFFFFF), 16-bit little-endian data bus.
//    Only Read8/Read16/Write8/Write16 are called, and every Read16/Write16 is
//    to an even address. Wider or unaligned accesses are split the way MAME's
//    memory system splits them on a 16-bit little-endian bus, lowest address
//    first:
//        byte          : Read8(A)
//        word @ even A : Read16(A)
//        word @ odd A  : Read8(A), Read8(A+1)      (read_word_unaligned)
//        24-bit @ even : Read16(A), Read8(A+2)     (m37710i_read_24_*)
//        24-bit @ odd  : Read8(A), Read16(A+1)
//    MAME issues the odd-address pieces as 16-bit accesses with a one-byte lane
//    mask (0xFF00 / 0x00FF); here they are Read8/Write8 of that byte, which is
//    what a masked access means for an IBus. Writes use the same order. Opcode
//    and operand fetches (MAME's m_cache path) go the same way. Accesses that
//    land in the SFR area are done byte by byte (low byte first), which gives
//    the same results as MAME's 8- and 16-bit SFR handlers. Unmapped SFR bytes
//    read 0 and ignore writes (MAME's noprw()). Writes to the internal ROM are
//    ignored.
//
//  - Timers and A/D converter: MAME drives them with emu_timers in emulated
//    time; here they are absolute times counted in CPU cycles since Init()
//    (GetTotalCycles()), so they are deterministic and saved exactly. MAME's
//    periods, converted to cycles (clocks / 2), are integers:
//        timer mode (A or B): period = {1, 8, 32, 256}[mode >> 6] * (n + 1)
//                             (MAME: clocks_to_attotime({2,16,64,512}) * (n+1))
//        A/D conversion:      57 * 2 = 114 cycles (bit 7 of the A/D control
//                             register set, f2/2), else 57 * 4 = 228 cycles
//    A timer started by an SFR write expires 'period' cycles after the CPU's
//    time at that write (cycles of the instructions so far, including the whole
//    charge of the writing instruction, which MAME's CLK() takes at its start;
//    the same as machine().time() during the access in MAME). On expiry the
//    timer re-arms at expiry + period (MAME's adjust(m_reload) from the
//    callback, whose time is the expiry time), and the A/D's repeat/sweep
//    reschedules from its expiry time likewise.
//    Run() executes instructions until the next timer/A-D expiry and then, at
//    that instruction boundary (the first one at or after the expiry time),
//    runs the expired callbacks in time order and calls m37710i_update_irqs(),
//    exactly where MAME's scheduler ends the CPU's timeslice at the timer,
//    fires it, and starts the next timeslice with execute_run()'s
//    m37710i_update_irqs(). So a timer interrupt is taken between the same two
//    instructions as in MAME. (MAME converts to attotime and back, which can
//    round an expiry by up to a cycle; this port has no rounding.) A timer the
//    CPU starts that expires before the current end of the slice shortens the
//    slice, which is what MAME's abort_timeslice() on a new head timer does.
//
//  - WAI/STP (USE_ALL_CLKS) and the stopped state: MAME burns the rest of the
//    timeslice, which the scheduler has ended at the next timer; here they burn
//    to the next timer/A-D expiry (or the end of Run()), so a timer interrupt
//    wakes a WAI at its expiry time, as in MAME.
//
//  - Input lines (SetInputLine): MAME's set_input_line() is synchronised
//    through the scheduler. Called from outside Run(), the change takes effect
//    immediately (MAME's execute_set_input(): sets/clears the request; the
//    interrupt is taken by the m37710i_update_irqs() at the start of the next
//    Run(), like MAME's next execute_run()). Called from inside Run() (from one
//    of this CPU's own bus handlers), the change is queued, the timeslice is
//    aborted after the current instruction, and the queued changes are applied
//    just before Run() returns. HOLD is MAME's HOLD_LINE; this core clears the
//    request when it takes an interrupt whatever the line state (MAME's
//    m37710i_update_irqs() does m37710_set_irq_line(CLEAR_LINE)), so HOLD and
//    ASSERT only differ in MAME's bookkeeping, not in behaviour. Every call is
//    delivered (MAME doesn't filter repeated states), so ASSERT twice re-raises
//    a request, and an ASSERT/HOLD of a TIMERxIN line is one event-counter tick
//    (MAME's pulse_input_line() is an ASSERT followed by a CLEAR).
//
//  - Reset line (SetResetLine): MAME's INPUT_LINE_RESET. While asserted, Run()
//    executes nothing and just returns the cycles requested; on release, Reset()
//    is called (MAME: suspend on assert, device reset() on release). MAME's
//    emu_timers keep running while the CPU is suspended, but the only things
//    they can change (interrupt requests, A/D results) are reset on release, so
//    they are not run here (the A/D input callback isn't called during reset).
//    Called from inside Run(), it is queued like SetInputLine().
//
//  - Init() is MAME's device_start(); it does not reset. Call Reset() (MAME
//    resets every device at machine start) once the bus can supply the reset
//    vector at 0xFFFE (in the internal ROM on the M37702M2).
//
//  - Ports: portRead(p) is MAME's p<p>_in_cb, called (as in MAME) only when
//    port p has at least one input bit (direction register != 0xFF); the result
//    is masked to the input bits. MAME also passes the input bits as mem_mask;
//    here the host can read them with GetPortDirection(). With no portRead set,
//    ports read 0xFF (MAME's default for an unbound p*_in_cb), and portRead must
//    return 0xFF itself for ports the board leaves unconnected. portWrite(p, d)
//    is MAME's p<p>_out_cb, called on a write to the port register when it has
//    at least one output bit, with d = data & direction (MAME passes the
//    direction as mem_mask). adcRead(ch) is MAME's an<ch>_cb (default 0).
//
//  - Not ported: MAME's debugger state (state_import/export, m_debugger_*,
//    get_reg/set_reg tables); standard_irq_callback() (only MAME's debugger and
//    HOLD_LINE bookkeeping use it; see above); signal_interrupt_trigger()
//    (spin_until_trigger support); the M37720/M37730/M37732 variants and the
//    M37720-only registers (DMA, DRAM control, real-time output; m_rto_control,
//    m_dram_control, m_dmac_control); the LOGMASKED verbose logging. MAME's
//    logerror() goes to DebugLog(). debugger_instruction_hook() is the optional
//    trace callback (SetTraceCallback).
//
//  - Fatal errors: the MAME core has no fatalerror() paths (unimplemented
//    opcodes are logged and skipped, as in MAME), so there is no fatal-halt
//    state.
//
//  - Save states: everything MAME saves (registers, flags, interrupt state,
//    ports, A/D, UART, timer registers and reload periods, timer output pins,
//    processor mode, watchdog frequency, interrupt control registers), plus the
//    internal RAM (MAME saves memory shares separately), the timer and A/D
//    expiry times (MAME saves emu_timers in the scheduler), the reset line
//    state, and the cycle counter. MAME's post-load m37710_restore_state()
//    (reselecting the M/X opcode tables) is done on load.
//
// Known MAME emulation problems, kept for fidelity (compared with Mitsubishi's
// 7700 Family Software Manual and 7702/7703 / 7710 Group User's Manuals):
//
//  1. EA_AY and EA_DIY add the page-crossing cycle when base + X (not + Y)
//     crosses a page (m37710il.hxx). Cycle counts only.
//  2. SBCB (0x42 0xE9 etc.) in 16-bit decimal mode computes the high byte from
//     A instead of B (OP_SBCB: MAKE_UINT_8(REG_A>>8)).
//  3. MPY and DIV set FLAG_N to 0 or 1, but N is tested as bit 7 (COND_MI,
//     m37710i_get_reg_ps), so N always reads clear after them.
//  4. MVN/MVP with the M flag set: REG_A |= REG_B is redone on every byte while
//     REG_B keeps the count's old high byte, so a count of 0x100 or more never
//     reaches zero.
//  5. PC overflow: PC is a 16-bit register stored unmasked; a sequential fetch
//     past 0xFFFF ORs bit 16 into the bank (REG_PG | 0x10000) instead of
//     incrementing PG, despite MAME's header comment. Branches wrap within the
//     bank.
//  6. Unimplemented opcodes after the 0x89 prefix take no cycles (OP_PFXM has
//     no CLK and OP_UNIMP charges none); after 0x42 they take 2.
//  7. Timers: only timer mode does anything. Clearing a count start bit does not
//     stop a running timer, and neither does changing its mode; writing the
//     timer register does not change the period of a running timer (only a 0->1
//     count start transition reloads it); reading the timer register returns
//     the reload value, not the count. One-shot and PWM modes (timer A) and
//     pulse period/width measurement (timer B) generate no interrupts or
//     outputs. Event counter mode counts TIMERxIN pulses up/down but never
//     underflows/overflows, so it never interrupts or reloads (namcos22.cpp's
//     Prop Cycle pedal and Armadillo Racing trackball comments expect timer
//     A2/A3 interrupts from those pulses). A count of 0 with the f2 prescaler
//     (an interrupt every 2 clocks) is ignored (MAME's "8MHz" performance hack;
//     a timer that was already running keeps its old period).
//  8. The interrupt request bit (bit 3 of each interrupt control register) is a
//     copy: the request itself is m_line_irq, which software writes to the
//     interrupt control register can neither set nor clear (on the chip,
//     writing 0 to the request bit cancels a pending request).
//  9. INT0-INT2 level-sense mode (bit 5) is not implemented (logged); the
//     inputs are always edge requests, cleared when taken.
// 10. Watchdog timer: not emulated (writes to 0x60 ignored, no watchdog
//     interrupt).
// 11. UARTs: only the registers are stored; uartTransmit gets the bytes
//     written to the transmit buffers, at once. Nothing is received, no UART
//     interrupts, receive buffers read 0.
//

#ifndef INCLUDED_M37710_H
#define INCLUDED_M37710_H

#include "Types.h"
#include "CPU/Bus.h"
#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

class CBlockFile;

// All the instruction handlers m37710op.hxx defines for each execution mode
#define M37710_OPCODE_LIST(X) \
	X(00) X(01) X(02) X(03) X(04) X(05) X(06) X(07) X(08) X(09) X(0a) X(0b) \
	X(0c) X(0d) X(0e) X(0f) X(10) X(11) X(12) X(13) X(14) X(15) X(16) X(17) \
	X(18) X(19) X(1a) X(1b) X(1c) X(1d) X(1e) X(1f) X(20) X(21) X(22) X(23) \
	X(24) X(25) X(26) X(27) X(28) X(29) X(2a) X(2b) X(2c) X(2d) X(2e) X(2f) \
	X(30) X(31) X(32) X(33) X(34) X(35) X(36) X(37) X(38) X(39) X(3a) X(3b) \
	X(3c) X(3d) X(3e) X(3f) X(40) X(41) X(42) X(43) X(44) X(45) X(46) X(47) \
	X(48) X(49) X(4a) X(4b) X(4c) X(4d) X(4e) X(4f) X(50) X(51) X(52) X(53) \
	X(54) X(55) X(56) X(57) X(58) X(59) X(5a) X(5b) X(5c) X(5d) X(5e) X(5f) \
	X(60) X(61) X(62) X(63) X(64) X(65) X(66) X(67) X(68) X(69) X(6a) X(6b) \
	X(6c) X(6d) X(6e) X(6f) X(70) X(71) X(72) X(73) X(74) X(75) X(76) X(77) \
	X(78) X(79) X(7a) X(7b) X(7c) X(7d) X(7e) X(7f) X(80) X(81) X(82) X(83) \
	X(84) X(85) X(86) X(87) X(88) X(89) X(8a) X(8b) X(8c) X(8d) X(8e) X(8f) \
	X(90) X(91) X(92) X(93) X(94) X(95) X(96) X(97) X(98) X(99) X(9a) X(9b) \
	X(9c) X(9d) X(9e) X(9f) X(a0) X(a1) X(a2) X(a3) X(a4) X(a5) X(a6) X(a7) \
	X(a8) X(a9) X(aa) X(ab) X(ac) X(ad) X(ae) X(af) X(b0) X(b1) X(b2) X(b3) \
	X(b4) X(b5) X(b6) X(b7) X(b8) X(b9) X(ba) X(bb) X(bc) X(bd) X(be) X(bf) \
	X(c0) X(c1) X(c2) X(c3) X(c4) X(c5) X(c6) X(c7) X(c8) X(c9) X(ca) X(cb) \
	X(cc) X(cd) X(ce) X(cf) X(d0) X(d1) X(d2) X(d3) X(d4) X(d5) X(d6) X(d7) \
	X(d8) X(d9) X(da) X(db) X(dc) X(dd) X(de) X(df) X(e0) X(e1) X(e2) X(e3) \
	X(e4) X(e5) X(e6) X(e7) X(e8) X(e9) X(ea) X(eb) X(ec) X(ed) X(ee) X(ef) \
	X(f0) X(f1) X(f2) X(f3) X(f4) X(f5) X(f6) X(f7) X(f8) X(f9) X(fa) X(fb) \
	X(fc) X(fd) X(fe) X(ff) X(101) X(103) X(105) X(107) X(109) X(10a) X(10d) X(10f) \
	X(111) X(112) X(113) X(115) X(117) X(119) X(11a) X(11b) X(11d) X(11f) X(121) X(123) \
	X(125) X(127) X(129) X(12a) X(12d) X(12f) X(131) X(132) X(133) X(135) X(137) X(139) \
	X(13a) X(13b) X(13d) X(13f) X(141) X(143) X(145) X(147) X(148) X(149) X(14a) X(14d) \
	X(14f) X(151) X(152) X(153) X(155) X(157) X(159) X(15b) X(15d) X(15f) X(161) X(163) \
	X(165) X(167) X(168) X(169) X(16a) X(16d) X(16f) X(171) X(172) X(173) X(175) X(177) \
	X(179) X(17b) X(17d) X(17f) X(181) X(183) X(185) X(187) X(18a) X(18d) X(18f) X(191) \
	X(192) X(193) X(195) X(197) X(198) X(199) X(19d) X(19f) X(1a1) X(1a3) X(1a5) X(1a7) \
	X(1a8) X(1a9) X(1aa) X(1ad) X(1af) X(1b1) X(1b2) X(1b3) X(1b5) X(1b7) X(1b9) X(1bd) \
	X(1bf) X(1c1) X(1c3) X(1c5) X(1c7) X(1c9) X(1cd) X(1cf) X(1d1) X(1d2) X(1d3) X(1d5) \
	X(1d7) X(1d9) X(1dd) X(1df) X(1e1) X(1e3) X(1e5) X(1e7) X(1e9) X(1ed) X(1ef) X(1f1) \
	X(1f2) X(1f3) X(1f5) X(1f7) X(1f9) X(1fd) X(1ff) X(200) X(201) X(203) X(205) X(207) \
	X(209) X(20d) X(20f) X(211) X(212) X(213) X(215) X(217) X(219) X(21d) X(21f) X(221) \
	X(223) X(225) X(227) X(228) X(229) X(22d) X(22f) X(231) X(232) X(233) X(235) X(237) \
	X(239) X(23d) X(23f) X(249) X(2c2)

class CM37710
{
public:
	enum Variant { M37702M2, M37710S4 };

	// External input lines (MAME's execute_set_input() inputs)
	enum Line
	{
		IRQ0, IRQ1, IRQ2,       // INT0-INT2 pins (M37710_LINE_IRQ0..2)
		ADC,                    // A/D interrupt request (M37710_LINE_ADC)
		TIMERA0IN, TIMERA1IN, TIMERA2IN, TIMERA3IN, TIMERA4IN,          // event counter clock inputs
		TIMERB0IN, TIMERB1IN, TIMERB2IN,
		TIMERA0OUT, TIMERA1OUT, TIMERA2OUT, TIMERA3OUT, TIMERA4OUT,     // up/down select inputs (TAjOUT pins)
		TIMERB0OUT, TIMERB1OUT, TIMERB2OUT,
		NUM_LINES
	};
	enum LineState { CLEAR, ASSERT, HOLD };   // HOLD = MAME's HOLD_LINE

	CM37710();

	// MAME device_start(). internalROM is copied (M37702M2: 16 KB at 0xC000;
	// ignored by the M37710S4). Does not reset: call Reset().
	void Init(Variant variant, IBus *bus, const uint8_t *internalROM, size_t romSize);

	// Ports P0-P8 and the A/D inputs (see the port notes)
	std::function<uint8_t(int port)> portRead;
	std::function<void(int port, uint8_t data)> portWrite;
	std::function<uint16_t(int channel)> adcRead;

	// A byte the program sends on UART 0 or 1 (see note 11)
	std::function<void(int uart, uint8_t data)> uartTransmit;

	// MAME device_reset(): fetches the reset vector at 0xFFFE.
	void Reset();

	// MAME execute_run(): runs until 'cycles' are used up or the timeslice is
	// aborted; returns the cycles executed, which can exceed 'cycles' by the
	// rest of the last instruction (or interrupt entry), as MAME's m_ICount
	// overshoots.
	int Run(int cycles);

	void SetInputLine(Line line, LineState state);
	void SetResetLine(bool asserted);
	bool IsInReset() const { return m_resetLine; }

	// End Run() after the current instruction (MAME cpu_device::abort_timeslice()).
	void AbortTimeslice();

	// Cycles executed so far in the current Run() (0 outside Run()).
	int GetRunCycles() const;
	// The CPU's local time: cycles run since Init(), including the current Run().
	uint64_t GetTotalCycles() const;

	uint32_t GetPC() const;              // full 24-bit PB:PC
	uint8_t GetPortDirection(int port) const { return (port >= 0 && port < 11) ? m_port_dir[port] : 0; }

	// Called with PB:PC before each instruction (MAME's debugger_instruction_hook).
	void SetTraceCallback(std::function<void(uint32_t pc)> cb) { m_trace = cb; }

	void SaveState(CBlockFile *file, const char *name);
	void LoadState(CBlockFile *file, const char *name);

	// Disassembles with the current M and X flags. Reads internal RAM/ROM
	// directly, SFRs as 0, and external memory with the callback set by
	// SetDisasmReadCallback() if any, else IBus::Read8 (which may have side
	// effects on I/O addresses).
	void SetDisasmReadCallback(std::function<uint8_t(uint32_t addr)> cb) { m_disasmRead = cb; }
	std::string Disassemble(uint32_t pc, unsigned *length);

private:
	// MAME's input line numbers (m37710.h); the maskable ones are also indices
	// into m_int_control[] and the vector table, in priority-scan order.
	enum
	{
		M37710_LINE_DMA3 = 0, M37710_LINE_DMA2, M37710_LINE_DMA1, M37710_LINE_DMA0,
		M37710_LINE_ADC, M37710_LINE_UART1XMIT, M37710_LINE_UART1RECV,
		M37710_LINE_UART0XMIT, M37710_LINE_UART0RECV,
		M37710_LINE_TIMERB2, M37710_LINE_TIMERB1, M37710_LINE_TIMERB0,
		M37710_LINE_TIMERA4, M37710_LINE_TIMERA3, M37710_LINE_TIMERA2,
		M37710_LINE_TIMERA1, M37710_LINE_TIMERA0,
		M37710_LINE_IRQ2, M37710_LINE_IRQ1, M37710_LINE_IRQ0,
		M37710_LINE_WATCHDOG, M37710_LINE_DEBUG, M37710_LINE_BRK,
		M37710_LINE_ZERODIV, M37710_LINE_RESET,
		M37710_LINE_TIMERA0IN, M37710_LINE_TIMERA1IN, M37710_LINE_TIMERA2IN,
		M37710_LINE_TIMERA3IN, M37710_LINE_TIMERA4IN, M37710_LINE_TIMERB0IN,
		M37710_LINE_TIMERB1IN, M37710_LINE_TIMERB2IN,
		M37710_LINE_TIMERA0OUT, M37710_LINE_TIMERA1OUT, M37710_LINE_TIMERA2OUT,
		M37710_LINE_TIMERA3OUT, M37710_LINE_TIMERA4OUT, M37710_LINE_TIMERB0OUT,
		M37710_LINE_TIMERB1OUT, M37710_LINE_TIMERB2OUT,
		M37710_LINE_MAX
	};
	static constexpr int M37710_INTERRUPT_MAX = M37710_LINE_RESET + 1;
	static constexpr int M37710_MASKABLE_INTERRUPTS = M37710_INTERRUPT_MAX - 5;
	static constexpr int CLEAR_LINE = 0, ASSERT_LINE = 1, HOLD_LINE = 2;

	static constexpr uint64_t NEVER = ~uint64_t(0);
	enum { EVENT_AD = 8, NUM_EVENTS = 9 };   // 0-7 = timers A0-A4, B0-B2

	// ---- Supermodel port: memory ----
	uint8_t  ReadByte(uint32_t a);
	uint16_t ReadWord(uint32_t a);              // aligned (bit 0 ignored, as MAME's read_word)
	uint16_t ReadWordUnaligned(uint32_t a);
	void     WriteByte(uint32_t a, uint8_t d);
	void     WriteWord(uint32_t a, uint16_t d);
	void     WriteWordUnaligned(uint32_t a, uint16_t d);
	bool     IsSFR(uint32_t a) const;
	uint8_t  SFRRead(uint32_t a);
	void     SFRWrite(uint32_t a, uint8_t d);
	uint8_t  PeekByte(uint32_t a);              // disassembler: no side effects inside the chip

	// ---- Supermodel port: timing ----
	uint64_t Now() const;
	void     ScheduleEvent(int n, uint64_t when);
	void     UpdateNextEvent();
	int      SliceStop() const;
	void     ProcessEvents();
	void     ExecuteRun();
	void     ApplyInput(int line, int state);
	void     ApplyPendingInputs();

	Variant m_variant;
	IBus *m_bus;
	uint8_t m_rom[0x4000];
	uint8_t m_ram[0x800];
	uint32_t m_ramEnd;      // end of internal RAM (exclusive)
	bool m_hasROM;

	std::function<void(uint32_t)> m_trace;
	std::function<uint8_t(uint32_t)> m_disasmRead;

	uint64_t m_totalCycles;           // CPU time at the start of the current Run() (or now, outside)
	uint64_t m_eventTime[NUM_EVENTS]; // absolute expiry times (NEVER = disabled)
	uint64_t m_nextEvent;             // min of m_eventTime[]
	uint64_t m_cbTime;                // expiry time of the event being processed (MAME's machine time in a timer callback)
	bool m_inRun;
	int m_runCycles;
	int m_cyclesStolen;
	int m_icountStop;                 // the inner loop stops when m_ICount <= this (next event)
	bool m_resetLine;
	std::vector<std::pair<int, int>> m_pendingInputs;   // line (-1 = reset), state

	// ---- MAME m37710_cpu_device state ----
	uint32_t m_a;         /* Accumulator */
	uint32_t m_b;         /* holds high byte of accumulator */
	uint32_t m_ba;        /* Secondary Accumulator */
	uint32_t m_bb;        /* holds high byte of secondary accumulator */
	uint32_t m_x;         /* Index Register X */
	uint32_t m_y;         /* Index Register Y */
	uint32_t m_xh;        /* holds high byte of x */
	uint32_t m_yh;        /* holds high byte of y */
	uint32_t m_s;         /* Stack Pointer */
	uint32_t m_pc;        /* Program Counter */
	uint32_t m_ppc;       /* Previous Program Counter */
	uint32_t m_pg;        /* Program Bank (shifted left 16) */
	uint32_t m_dt;        /* Data Bank (shifted left 16) */
	uint32_t m_dpr;       /* Direct Page Register */
	uint32_t m_flag_e;        /* Emulation Mode Flag */
	uint32_t m_flag_m;        /* Memory/Accumulator Select Flag */
	uint32_t m_flag_x;        /* Index Select Flag */
	uint32_t m_flag_n;        /* Negative Flag */
	uint32_t m_flag_v;        /* Overflow Flag */
	uint32_t m_flag_d;        /* Decimal Mode Flag */
	uint32_t m_flag_i;        /* Interrupt Mask Flag */
	uint32_t m_flag_z;        /* Zero Flag (inverted) */
	uint32_t m_flag_c;        /* Carry Flag */
	uint32_t m_line_irq;      /* Bitmask of pending IRQs */
	uint32_t m_ipl;       /* Interrupt priority level (top of PSW) */
	uint32_t m_ir;        /* Instruction Register */
	uint32_t m_im;        /* Immediate load value */
	uint32_t m_im2;       /* Immediate load target */
	uint32_t m_im3;       /* Immediate load target */
	uint32_t m_im4;       /* Immediate load target */
	uint32_t m_irq_delay;     /* delay 1 instruction before checking irq */
	int m_ICount;     /* cycle count */
	uint32_t m_source;        /* temp register */
	uint32_t m_destination;   /* temp register */
	uint32_t m_stopped;       /* Sets how the CPU is stopped */

	// ports
	uint8_t m_port_regs[11];
	uint8_t m_port_dir[11];

	// A/D
	uint8_t m_ad_control;
	uint8_t m_ad_sweep;
	uint16_t m_ad_result[8];

	// UARTs
	uint8_t m_uart_mode[2];
	uint8_t m_uart_baud[2];
	uint8_t m_uart_ctrl_reg0[2];
	uint8_t m_uart_ctrl_reg1[2];

	// timers
	uint8_t m_count_start;
	uint8_t m_one_shot_start;
	uint8_t m_up_down_reg;
	uint16_t m_timer_reg[8];
	uint8_t m_timer_mode[8];
	uint64_t m_reload[8];     // MAME: attotime; here cycles (0 = attotime::zero)
	int m_timer_out[8];

	// misc. internal registers
	uint8_t m_proc_mode;
	uint8_t m_watchdog_freq;

	// interrupt controller
	uint8_t m_int_control[M37710_MASKABLE_INTERRUPTS];

	// Statics
	typedef void (CM37710::*opcode_func)();

	static const int m37710_irq_vectors[M37710_INTERRUPT_MAX];
	static const opcode_func *const m37710i_opcodes[4];
	static const opcode_func *const m37710i_opcodes2[4];
	static const opcode_func *const m37710i_opcodes3[4];
	static const opcode_func m37710i_opcodes_M0X0[256];
	static const opcode_func m37710i_opcodes_M0X1[256];
	static const opcode_func m37710i_opcodes_M1X0[256];
	static const opcode_func m37710i_opcodes_M1X1[256];
	static const opcode_func m37710i_opcodes42_M0X0[256];
	static const opcode_func m37710i_opcodes42_M0X1[256];
	static const opcode_func m37710i_opcodes42_M1X0[256];
	static const opcode_func m37710i_opcodes42_M1X1[256];
	static const opcode_func m37710i_opcodes89_M0X0[256];
	static const opcode_func m37710i_opcodes89_M0X1[256];
	static const opcode_func m37710i_opcodes89_M1X0[256];
	static const opcode_func m37710i_opcodes89_M1X1[256];

	const opcode_func *m_opcodes;    /* opcodes with no prefix */
	const opcode_func *m_opcodes42;  /* opcodes with 0x42 prefix */
	const opcode_func *m_opcodes89;  /* opcodes with 0x89 prefix */

	// internal registers (MAME's handlers)
	uint8_t get_port_reg(int p);
	uint8_t get_port_dir(int p);
	void set_port_reg(int p, uint8_t data);
	void set_port_dir(int p, uint8_t data);
	void ad_control_w(uint8_t data);
	void ad_timer_cb();
	uint8_t uart_mode_r(int n);
	void uart_mode_w(int n, uint8_t data);
	void uart_baud_w(int n, uint8_t data);
	void uart_ctrl_reg0_w(int n, uint8_t data);
	void uart_ctrl_reg1_w(int n, uint8_t data);
	void count_start_w(uint8_t data);
	void timer_reg_w(int offset, uint16_t data, uint16_t mem_mask);
	uint8_t proc_mode_r();
	uint8_t get_int_control(int level);
	void set_int_control(int level, uint8_t data);

	// Implementation
	void m37710i_set_execution_mode(uint32_t mode);
	void m37710_timer_cb(int which);
	void m37710_external_tick(int timer, int state);
	void m37710_recalc_timer(int timer);
	void m37710i_update_irqs();
	void m37710_set_irq_line(int line, int state);
	void m37710_restore_state();
	uint32_t m37710i_read_8_normal(uint32_t address);
	uint32_t m37710i_read_8_immediate(uint32_t address);
	uint32_t m37710i_read_8_direct(uint32_t address);
	void m37710i_write_8_normal(uint32_t address, uint32_t value);
	void m37710i_write_8_direct(uint32_t address, uint32_t value);
	uint32_t m37710i_read_16_normal(uint32_t address);
	uint32_t m37710i_read_16_immediate(uint32_t address);
	uint32_t m37710i_read_16_direct(uint32_t address);
	void m37710i_write_16_normal(uint32_t address, uint32_t value);
	void m37710i_write_16_direct(uint32_t address, uint32_t value);
	uint32_t m37710i_read_24_normal(uint32_t address);
	uint32_t m37710i_read_24_immediate(uint32_t address);
	uint32_t m37710i_read_24_direct(uint32_t address);
	void m37710i_push_8(uint32_t value);
	uint32_t m37710i_pull_8();
	void m37710i_push_16(uint32_t value);
	uint32_t m37710i_pull_16();
	void m37710i_push_24(uint32_t value);
	uint32_t m37710i_pull_24();
	void m37710i_jump_16(uint32_t address);
	void m37710i_jump_24(uint32_t address);
	void m37710i_branch_8(uint32_t offset);
	void m37710i_branch_16(uint32_t offset);
	uint32_t m37710i_get_reg_ps();
	void m37710i_set_reg_ipl(uint32_t value);
	void m37710i_interrupt_software(uint32_t vector);
	void m37710i_set_flag_m0x0(uint32_t value);
	void m37710i_set_flag_m0x1(uint32_t value);
	void m37710i_set_flag_m1x0(uint32_t value);
	void m37710i_set_flag_m1x1(uint32_t value);
	void m37710i_set_reg_ps_m0x0(uint32_t value);
	void m37710i_set_reg_ps_m0x1(uint32_t value);
	void m37710i_set_reg_ps_m1x0(uint32_t value);
	void m37710i_set_reg_ps_m1x1(uint32_t value);
	uint32_t EA_IMM8();
	uint32_t EA_IMM16();
	uint32_t EA_IMM24();
	uint32_t EA_D();
	uint32_t EA_A();
	uint32_t EA_AL();
	uint32_t EA_DX();
	uint32_t EA_DY();
	uint32_t EA_AX();
	uint32_t EA_ALX();
	uint32_t EA_AY();
	uint32_t EA_DI();
	uint32_t EA_DLI();
	uint32_t EA_AI();
	uint32_t EA_ALI();
	uint32_t EA_DXI();
	uint32_t EA_DIY();
	uint32_t EA_DLIY();
	uint32_t EA_AXI();
	uint32_t EA_S();
	uint32_t EA_SIY();

#define M37710_DECLARE_OPCODE(code) \
	void m37710i_##code##_M0X0(); void m37710i_##code##_M0X1(); \
	void m37710i_##code##_M1X0(); void m37710i_##code##_M1X1();
	M37710_OPCODE_LIST(M37710_DECLARE_OPCODE)
#undef M37710_DECLARE_OPCODE
};

#endif	// INCLUDED_M37710_H
