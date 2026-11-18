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
 * V25.h
 *
 * NEC V25 microcontroller (used as System 32's protection CPU), from MAME's
 * NEC V25/V35 core (license BSD-3-Clause, copyright holders Bryan McPhail,
 * Alex W. Jackson). The instruction files (nec*.h, nec*.hxx, v25instr.*,
 * v25priv.ipp) are MAME's, unchanged; this class keeps the member names they
 * use, with the MAME device framework replaced: memory and I/O go through an
 * IBus (program space: Read8/Write8, I/O ports: IORead8/IOWrite8), and the
 * internal timers count clocks as the CPU runs. The serial interface and DMA
 * to and from I/O devices are not connected.
 */

#ifndef INCLUDED_V25_H
#define INCLUDED_V25_H

#include "CPU/Bus.h"
#include "BlockFile.h"
#include <cstdint>

class CV25
{
public:
  // the input clock; instructions run at clock / PCK (the PRC register)
  void Init(IBus *bus, const uint8_t *decryptionTable = nullptr);
  void Reset();
  int Run(int clocks);   // returns the clocks run
  void SetIRQLine(int line, int state);   // 0 = INT, -1 = NMI, 10..12 = INTP0..2
  void SaveState(CBlockFile *state, const char *name);
  void LoadState(CBlockFile *state, const char *name);
  uint32_t GetPC() const { return (uint32_t(m_internal_ram[m_RBW + 0x0C / 2]) << 4) + m_ip; }

  CV25();

  // (the remaining members are the MAME core's)
  enum { CLEAR_LINE = 0, ASSERT_LINE = 1, INPUT_LINE_NMI = -1 };
  typedef uint32_t offs_t;

  // MAME's address space accessors, as the core uses them
  struct ProgramSpace
  {
    CV25 *cpu;
    uint8_t read_byte(offs_t a) { return cpu->m_bus->Read8(a & 0xFFFFF); }
    uint16_t read_word(offs_t a) { return uint16_t(read_byte(a) | (read_byte(a + 1) << 8)); }
    void write_byte(offs_t a, uint8_t d) { cpu->m_bus->Write8(a & 0xFFFFF, d); }
    void write_word(offs_t a, uint16_t d) { write_byte(a, uint8_t(d)); write_byte(a + 1, uint8_t(d >> 8)); }
    int addr_width() const { return 8; }   // (the data bus width: the V25's is 8 bits)
    int data_width() const { return 8; }
  };
  struct IOSpace
  {
    CV25 *cpu;
    uint8_t read_byte(offs_t a) { return cpu->m_bus->IORead8(a & 0xFFFF); }
    void write_byte(offs_t a, uint8_t d) { cpu->m_bus->IOWrite8(a & 0xFFFF, d); }
    int data_width() const { return 8; }
  };
  struct DataSpace   // internal RAM and the special function registers (0x000-0x1FF)
  {
    CV25 *cpu;
    uint8_t read_byte(offs_t a) { return cpu->sfr_read(a & 0x1FF); }
    uint16_t read_word(offs_t a) { return cpu->sfr_read_word(a & 0x1FF); }
    void write_byte(offs_t a, uint8_t d) { cpu->sfr_write(a & 0x1FF, d); }
    void write_word(offs_t a, uint16_t d) { cpu->sfr_write_word(a & 0x1FF, d); }
  };

  // the internal timers, in clocks
  struct Timer
  {
    bool     enabled = false;
    int64_t  remaining = 0;
    int64_t  period = 0;     // 0: one shot
    int64_t  elapsed = 0;    // since it was last set
    uint32_t param = 0;
  };

private:
  IBus *m_bus = nullptr;
  int m_clockCarry = 0;   // clocks short of a whole cycle, from the last Run()
  bool halt_wake();
  ProgramSpace m_programSpace;
  IOSpace m_ioSpace;

  uint8_t sfr_read(unsigned a);
  void sfr_write(unsigned a, uint8_t d);
  uint16_t sfr_read_word(unsigned a);
  void sfr_write_word(unsigned a, uint16_t d);
  void timer_adjust(int n, int64_t clocks, uint32_t param, int64_t period = 0);
  void timer_stop(int n) { m_timers[n].enabled = false; }
  void run_timers(int64_t clocks);
  void v25_timer_callback(uint32_t param);
  void notify_clock_changed() {}
  template <typename... Args> void logerror(Args &&...) const {}
  bool access_to_be_redone() const { return false; }
  bool access_to_be_redone_noclear() const { return false; }
  uint32_t standard_irq_callback(int, uint32_t) { return 0xFF; }
  void debugger_exception_hook(int) {}
  void debugger_instruction_hook(uint32_t) {}
  void debugger_wait_hook() {}

  /* internal RAM and register banks */
  uint16_t  m_internal_ram[0x80];

  uint16_t  m_ip;
  uint16_t  m_prev_ip;
  uint16_t  m_rep_ip;

  /* PSW flags */
  int32_t   m_SignVal;
  uint32_t  m_AuxVal, m_OverVal, m_ZeroVal, m_CarryVal, m_ParityVal;  /* 0 or non-0 valued flags */
  uint8_t   m_IBRK, m_F0, m_F1, m_TF, m_IF, m_DF, m_MF;   /* 0 or 1 valued flags */
  uint8_t   m_RBW, m_RBB;   /* current register bank base, preshifted for word and byte registers */

  /* interrupt related */
  uint32_t  m_pending_irq;
  uint32_t  m_unmasked_irq;
  uint32_t  m_macro_service;
  uint32_t  m_bankswitch_irq;
  uint8_t   m_priority_inttu, m_priority_intd, m_priority_intp, m_priority_ints0, m_priority_ints1;
  uint8_t   m_ems[3];
  uint8_t   m_srms[2];
  uint8_t   m_stms[2];
  uint8_t   m_tmms[3];
  uint8_t   m_IRQS, m_ISPR;
  uint32_t  m_nmi_state;
  uint32_t  m_irq_state;
  uint32_t  m_poll_state;
  uint32_t  m_mode_state;
  uint32_t  m_intp_state[3];
  uint8_t   m_intm;
  uint8_t   m_no_interrupt;
  uint8_t   m_halted;
  uint32_t  m_rep_params;
  bool      m_io_retry;

  // timer related
  uint16_t  m_TM0, m_MD0, m_TM1, m_MD1;
  uint8_t   m_TMC0, m_TMC1;
  Timer     m_timers[4];

  // serial interface registers (not connected)
  uint8_t   m_scm[2];
  uint8_t   m_scc[2];
  uint8_t   m_brg[2];
  uint8_t   m_sce[2];
  uint8_t   m_txb[2];
  uint8_t   m_rxb[2];

  // DMA related
  uint8_t   m_dmac[2];
  uint8_t   m_dmam[2];
  int8_t    m_dma_channel;
  int8_t    m_last_dma_channel;

  // system control
  uint8_t   m_RAMEN, m_TB, m_PCK; // PRC register
  uint8_t   m_RFM;
  uint16_t  m_WTC;
  uint32_t  m_IDB;

  ProgramSpace *m_program;
  DataSpace m_data;
  IOSpace *m_io;
  int     m_icount;

  int32_t   m_cur_cycles;
  uint8_t   m_prefetch_size;
  int32_t   m_prefetch_cycles;
  int32_t   m_prefetch_count;
  uint8_t   m_prefetch_reset;
  uint32_t  m_chip_type;
  bool      m_has_div_quirk;

  uint32_t  m_prefix_base;    /* base address of the latest prefix segment */
  uint8_t   m_seg_prefix;     /* prefix segment indicator */

  uint32_t m_EA;
  uint16_t m_EO;
  uint16_t m_E16;

  const uint8_t *m_v25v35_decryptiontable;  // internal decryption table

  typedef void (CV25::*nec_ophandler)();
  typedef uint32_t (CV25::*nec_eahandler)();
  static const nec_ophandler s_nec_instruction[256];
  static const nec_eahandler s_GetEA[192];

  uint8_t m_dr8(offs_t a) { return m_bus->Read8(a & 0xFFFFF); }

  inline void prefetch();
  void do_prefetch();
  inline uint8_t fetch();
  inline uint16_t fetchword();
  inline uint8_t fetchop();
  void nec_interrupt(unsigned int_num, int /*INTSOURCES*/ source);
  void nec_bankswitch(unsigned bank_num);
  void nec_trap();
  void external_int();
  void dma_process();
  bool dma_requested(unsigned n) const;

  uint8_t read_irqcontrol(int /*INTSOURCES*/ source, uint8_t priority);
  void write_irqcontrol(int /*INTSOURCES*/ source, uint8_t d);
  uint16_t tm1_r();
  void tm1_w(uint16_t d);
  void tmc0_w(uint8_t d);
  void tmc1_w(uint8_t d);
  void prc_w(uint8_t d);
  uint8_t prc_r();

  uint8_t v25_read_byte(unsigned a);
  uint16_t v25_read_word(unsigned a);
  void v25_write_byte(unsigned a, uint8_t d);
  void v25_write_word(unsigned a, uint16_t d);
  uint16_t io_read_word(offs_t a);
  void io_write_word(offs_t a, uint16_t v);

  uint8_t start_rep();
  void cont_rep();
  void do_repnc(uint8_t next);
  void do_repc(uint8_t next);
  void do_repne(uint8_t next);
  void do_repe(uint8_t next);
  bool has_v30_quirks() const { return false; }
  void decimal_adjust(bool subtract);
  void ascii_adjust(bool subtract);
  void packed_decimal(bool subtract, bool store);
  void bitfield_flags(unsigned position, unsigned length, bool extract);
  void mul_flags(uint32_t low, bool word);
  void divu_flags(uint32_t remainder, uint32_t divisor, bool word, bool overflow);
  void div_flags(int32_t quotient, bool word, bool overflow);
  void shift_rotate(uint32_t value, uint8_t modrm, uint8_t count, bool word, bool count_one);

  void i_add_br8();
  void i_add_wr16();
  void i_add_r8b();
  void i_add_r16w();
  void i_add_ald8();
  void i_add_axd16();
  void i_push_es();
  void i_pop_es();
  void i_or_br8();
  void i_or_r8b();
  void i_or_wr16();
  void i_or_r16w();
  void i_or_ald8();
  void i_or_axd16();
  void i_push_cs();
  void i_pre_nec();
  void i_pre_v25();
  void i_adc_br8();
  void i_adc_wr16();
  void i_adc_r8b();
  void i_adc_r16w();
  void i_adc_ald8();
  void i_adc_axd16();
  void i_push_ss();
  void i_pop_ss();
  void i_sbb_br8();
  void i_sbb_wr16();
  void i_sbb_r8b();
  void i_sbb_r16w();
  void i_sbb_ald8();
  void i_sbb_axd16();
  void i_push_ds();
  void i_pop_ds();
  void i_and_br8();
  void i_and_r8b();
  void i_and_wr16();
  void i_and_r16w();
  void i_and_ald8();
  void i_and_axd16();
  void i_es();
  void i_daa();
  void i_sub_br8();
  void i_sub_wr16();
  void i_sub_r8b();
  void i_sub_r16w();
  void i_sub_ald8();
  void i_sub_axd16();
  void i_cs();
  void i_das();
  void i_xor_br8();
  void i_xor_r8b();
  void i_xor_wr16();
  void i_xor_r16w();
  void i_xor_ald8();
  void i_xor_axd16();
  void i_ss();
  void i_aaa();
  void i_cmp_br8();
  void i_cmp_wr16();
  void i_cmp_r8b();
  void i_cmp_r16w();
  void i_cmp_ald8();
  void i_cmp_axd16();
  void i_ds();
  void i_aas();
  void i_inc_ax();
  void i_inc_cx();
  void i_inc_dx();
  void i_inc_bx();
  void i_inc_sp();
  void i_inc_bp();
  void i_inc_si();
  void i_inc_di();
  void i_dec_ax();
  void i_dec_cx();
  void i_dec_dx();
  void i_dec_bx();
  void i_dec_sp();
  void i_dec_bp();
  void i_dec_si();
  void i_dec_di();
  void i_push_ax();
  void i_push_cx();
  void i_push_dx();
  void i_push_bx();
  void i_push_sp();
  void i_push_bp();
  void i_push_si();
  void i_push_di();
  void i_pop_ax();
  void i_pop_cx();
  void i_pop_dx();
  void i_pop_bx();
  void i_pop_sp();
  void i_pop_bp();
  void i_pop_si();
  void i_pop_di();
  void i_pusha();
  void i_popa();
  void i_chkind();
  void i_repnc();
  void i_repc();
  void i_push_d16();
  void i_imul_d16();
  void i_push_d8();
  void i_imul_d8();
  void i_insb();
  void i_insw();
  void i_outsb();
  void i_outsw();
  void i_jo();
  void i_jno();
  void i_jc();
  void i_jnc();
  void i_jz();
  void i_jnz();
  void i_jce();
  void i_jnce();
  void i_js();
  void i_jns();
  void i_jp();
  void i_jnp();
  void i_jl();
  void i_jnl();
  void i_jle();
  void i_jnle();
  void i_80pre();
  void i_82pre();
  void i_81pre();
  void i_83pre();
  void i_test_br8();
  void i_test_wr16();
  void i_xchg_br8();
  void i_xchg_wr16();
  void i_mov_br8();
  void i_mov_r8b();
  void i_mov_wr16();
  void i_mov_r16w();
  void i_mov_wsreg();
  void i_lea();
  void i_mov_sregw();
  void i_invalid();
  void i_popw();
  void i_nop();
  void i_xchg_axcx();
  void i_xchg_axdx();
  void i_xchg_axbx();
  void i_xchg_axsp();
  void i_xchg_axbp();
  void i_xchg_axsi();
  void i_xchg_axdi();
  void i_cbw();
  void i_cwd();
  void i_call_far();
  void i_pushf();
  void i_popf();
  void i_sahf();
  void i_lahf();
  void i_mov_aldisp();
  void i_mov_axdisp();
  void i_mov_dispal();
  void i_mov_dispax();
  void i_movsb();
  void i_movsw();
  void i_cmpsb();
  void i_cmpsw();
  void i_test_ald8();
  void i_test_axd16();
  void i_stosb();
  void i_stosw();
  void i_lodsb();
  void i_lodsw();
  void i_scasb();
  void i_scasw();
  void i_mov_ald8();
  void i_mov_cld8();
  void i_mov_dld8();
  void i_mov_bld8();
  void i_mov_ahd8();
  void i_mov_chd8();
  void i_mov_dhd8();
  void i_mov_bhd8();
  void i_mov_axd16();
  void i_mov_cxd16();
  void i_mov_dxd16();
  void i_mov_bxd16();
  void i_mov_spd16();
  void i_mov_bpd16();
  void i_mov_sid16();
  void i_mov_did16();
  void i_rotshft_bd8();
  void i_rotshft_wd8();
  void i_ret_d16();
  void i_ret();
  void i_les_dw();
  void i_lds_dw();
  void i_mov_bd8();
  void i_mov_wd16();
  void i_enter();
  void i_leave();
  void i_retf_d16();
  void i_retf();
  void i_int3();
  void i_int();
  void i_into();
  void i_iret();
  void i_rotshft_b();
  void i_rotshft_w();
  void i_rotshft_bcl();
  void i_rotshft_wcl();
  void i_aam();
  void i_aad();
  void i_setalc();
  void i_trans();
  void i_fpo();
  void i_loopne();
  void i_loope();
  void i_loop();
  void i_jcxz();
  void i_inal();
  void i_inax();
  void i_outal();
  void i_outax();
  void i_call_d16();
  void i_jmp_d16();
  void i_jmp_far();
  void i_jmp_d8();
  void i_inaldx();
  void i_inaxdx();
  void i_outdxal();
  void i_outdxax();
  void i_lock();
  void i_repne();
  void i_repe();
  void i_hlt();
  void i_cmc();
  void i_f6pre();
  void i_f7pre();
  void i_clc();
  void i_stc();
  void i_di();
  void i_ei();
  void i_cld();
  void i_std();
  void i_fepre();
  void i_ffpre();
  void i_wait();
  void i_brkn();
  void i_brks();

  uint32_t EA_000();
  uint32_t EA_001();
  uint32_t EA_002();
  uint32_t EA_003();
  uint32_t EA_004();
  uint32_t EA_005();
  uint32_t EA_006();
  uint32_t EA_007();
  uint32_t EA_100();
  uint32_t EA_101();
  uint32_t EA_102();
  uint32_t EA_103();
  uint32_t EA_104();
  uint32_t EA_105();
  uint32_t EA_106();
  uint32_t EA_107();
  uint32_t EA_200();
  uint32_t EA_201();
  uint32_t EA_202();
  uint32_t EA_203();
  uint32_t EA_204();
  uint32_t EA_205();
  uint32_t EA_206();
  uint32_t EA_207();
};

#endif  // INCLUDED_V25_H
