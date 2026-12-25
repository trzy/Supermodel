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
 * F2MC16.h
 *
 * Fujitsu F2MC-16L/16F CPU core (16-bit, a 24-bit address in banks). After
 * MAME's cpu/f2mc16 (R. Belmont; BSD-3-Clause), with these changes:
 *   - ADDL and ADDCL set the carry: its sum was only 32 bits wide;
 *   - MOVW addr16, A sets N and Z from all 16 bits, not from 12;
 *   - an instruction that MAME doesn't have (ADDC A, CALLV and a few more)
 *     stops the CPU with an error, where MAME's stays on it for good.
 *
 * The cycles are MAME's: the base counts, without the corrections for the
 * bus. Taking an interrupt has none.
 */

#ifndef INCLUDED_F2MC16_H
#define INCLUDED_F2MC16_H

#include <cstdint>

class CBlockFile;

class IF2MC16Bus
{
public:
  // 24-bit addresses; 16-bit accesses are to even ones
  virtual uint8_t Read8(uint32_t addr) = 0;
  virtual uint16_t Read16(uint32_t addr) = 0;
  virtual void Write8(uint32_t addr, uint8_t data) = 0;
  virtual void Write16(uint32_t addr, uint16_t data) = 0;
  // the CPU takes an interrupt: its vector, or 0 if the controller has served
  // the request itself (EI2OS)
  virtual uint8_t AcknowledgeIRQ() = 0;
  virtual ~IF2MC16Bus() {}
};

class CF2MC16
{
public:
  void Init(IF2MC16Bus *bus) { m_bus = bus; }
  void Reset();
  int Step();                               // one instruction; its cycles
  void SetIRQLevel(uint8_t level) { m_irq_level = level & 7; }   // the highest request's (7: none)
  uint8_t IRQLevel() const { return m_irq_level; }
  bool RMW() const { return m_rmw; }        // the read is a read-modify-write instruction's
  uint32_t GetPC() const { return (uint32_t(m_pcb) << 16) | m_pc; }

  void SaveState(CBlockFile *file, const char *name);
  void LoadState(CBlockFile *file, const char *name);

private:
  enum
  {
    F_I = 0x40,
    F_S = 0x20,
    F_T = 0x10,
    F_N = 0x08,
    F_Z = 0x04,
    F_V = 0x02,
    F_C = 0x01
  };

  IF2MC16Bus *m_bus = nullptr;

  uint16_t m_pc = 0;
  uint16_t m_usp = 0;
  uint16_t m_ssp = 0;
  uint16_t m_ps = 0;
  uint8_t m_pcb = 0;
  uint8_t m_dtb = 0;
  uint8_t m_usb = 0;
  uint8_t m_ssb = 0;
  uint8_t m_adb = 0;
  uint8_t m_dpr = 0;
  uint8_t m_prefix = 0;
  bool m_prefix_valid = false;
  uint32_t m_acc = 0;
  uint8_t m_irq_level = 7;
  bool m_rmw = false;
  bool m_halted = false;
  int m_icount = 0;

  // (within an instruction)
  uint8_t m_tmp8 = 0;
  uint8_t m_tmp8aux = 0;
  uint8_t m_shifted_carry = 0;
  uint16_t m_tmp16 = 0;
  uint16_t m_tmp16aux = 0;
  uint32_t m_temp = 0;
  uint32_t m_tmp32 = 0;
  uint32_t m_tmpea = 0;

  void Unknown(uint8_t opcode);

  inline uint8_t read_8(uint32_t addr)
  {
    return m_bus->Read8(addr);
  }
  inline uint16_t read_16(uint32_t addr)
  {
    if (addr & 1)
    {
      const uint8_t low = m_bus->Read8(addr);
      return uint16_t(low | (m_bus->Read8(addr + 1) << 8));
    }
    return m_bus->Read16(addr);
  }
  inline uint32_t read_32(uint32_t addr)
  {
    const uint16_t low = read_16(addr);
    return low | (uint32_t(read_16(addr + 2)) << 16);
  }
  inline void write_8(uint32_t addr, uint8_t data)
  {
    m_bus->Write8(addr, data);
  }
  inline void write_16(uint32_t addr, uint16_t data)
  {
    if (addr & 1)
    {
      m_bus->Write8(addr, uint8_t(data));
      m_bus->Write8(addr + 1, uint8_t(data >> 8));
    }
    else
      m_bus->Write16(addr, data);
  }
  inline void write_32(uint32_t addr, uint32_t data)
  {
    write_16(addr, uint16_t(data));
    write_16(addr + 2, uint16_t(data >> 16));
  }
  inline uint8_t read_rX(int reg)
  {
    reg &= 7;
    return m_temp = read_8(reg + 0x188 + (((m_ps>>8)&0x1f)*0x10));
  }
  inline uint16_t read_rwX(int reg)
  {
    reg &= 7;
    return m_temp = read_16((reg<<1) + 0x180 + (((m_ps>>8)&0x1f)*0x10));
  }
  inline uint32_t read_rlX(int reg)
  {
    reg &= 3;
    return m_temp = read_32((reg<<2) + 0x180 + (((m_ps>>8)&0x1f)*0x10));
  }
  inline void write_rX(int reg, uint8_t val)
  {
    reg &= 7;
    write_8(reg + 0x188 + (((m_ps>>8)&0x1f)*0x10), val);
  }
  inline void write_rwX(int reg, uint16_t val)
  {
    reg &= 7;
    write_16((reg<<1) + 0x180 + (((m_ps>>8)&0x1f)*0x10), val);
  }
  inline void write_rlX(int reg, uint32_t val)
  {
    reg &= 3;
    write_32((reg<<2) + 0x180 + (((m_ps>>8)&0x1f)*0x10), val);
  }

  inline void setNZ_8(uint8_t uVal) { m_ps &= ~(F_N|F_Z); m_ps |= (uVal == 0) ? F_Z : 0; m_ps |= (uVal & 0x80) ? F_N : 0; }
  inline void setNZ_16(uint16_t uVal) { m_ps &= ~(F_N|F_Z); m_ps |= (uVal == 0) ? F_Z : 0; m_ps |= (uVal & 0x8000) ? F_N : 0; }
  inline void setNZ_32(uint32_t uVal) { m_ps &= ~(F_N|F_Z); m_ps |= (uVal == 0) ? F_Z : 0; m_ps |= (uVal & 0x80000000) ? F_N : 0; }

  // get the full 24 bit address for an @RWx access
  inline uint32_t getRWbank(int iReg, uint16_t uBankAddr)
  {
    if (m_prefix_valid)
    {
      m_prefix_valid = false;
      return (m_prefix<<16) | uBankAddr;
    }

    iReg &= 7;
    switch (iReg)
    {
      case 0:
      case 1:
      case 4:
      case 5:
        return (m_dtb<<16) | uBankAddr;

      case 2:
      case 6:
        return (m_adb<<16) | uBankAddr;

      case 3:
      case 7:
        if (m_ps & F_S)
          return (m_ssb<<16) | uBankAddr;
        else
          return (m_usb<<16) | uBankAddr;
    }

    // this can't happen, but GCC insists
    return (m_dtb<<16) | uBankAddr;
  }

  // get the full 24 bit address for a short direct access
  inline uint32_t getdirbank(uint8_t uDirAddr)
  {
    if (m_prefix_valid)
    {
      m_prefix_valid = false;
      return (m_prefix<<16) | (m_dpr<<8) | uDirAddr;
    }
    else
      return (m_dtb<<16) | (m_dpr<<8) | uDirAddr;
  }

  inline void push_8(uint8_t val)
  {
    if (m_ps & F_S)
    {
      m_ssp--;
      write_8((m_ssb << 16) | m_ssp, val);
    }
    else
    {
      m_usp--;
      write_8((m_usb << 16) | m_usp, val);
    }
  }

  inline void push_16(uint16_t val)
  {
    if (m_ps & F_S)
    {
      m_ssp-=2;
      write_16((m_ssb << 16) | m_ssp, val);
    }
    else
    {
      m_usp-=2;
      write_16((m_usb << 16) | m_usp, val);
    }
  }

  inline void push_16_ssp(uint16_t val)
  {
    m_ssp-=2;
    write_16((m_ssb << 16) | m_ssp, val);
  }

  inline void push_32(uint32_t val)
  {
    if (m_ps & F_S)
    {
      m_ssp-=4;
      write_32((m_ssb << 16) | m_ssp, val);
    }
    else
    {
      m_usp-=4;
      write_32((m_usb << 16) | m_usp, val);
    }
  }

  inline uint8_t pull_8()
  {
    uint8_t rv = 0;
    if (m_ps & F_S)
    {
      rv = read_8((m_ssb << 16) | m_ssp);
      m_ssp ++;
    }
    else
    {
      rv = read_8((m_usb << 16) | m_usp);
      m_usp ++;
    }

    return rv;
  }

  inline uint16_t pull_16()
  {
    uint16_t rv = 0;
    if (m_ps & F_S)
    {
      rv = read_16((m_ssb << 16) | m_ssp);
      m_ssp += 2;
    }
    else
    {
      rv = read_16((m_usb << 16) | m_usp);
      m_usp += 2;
    }

    return rv;
  }

  inline uint16_t peek_stack_16()
  {
    uint16_t rv = 0;
    if (m_ps & F_S)
    {
      rv = read_16((m_ssb << 16) | m_ssp);
    }
    else
    {
      rv = read_16((m_usb << 16) | m_usp);
    }

    return rv;
  }

  inline uint16_t pull_16_ssp()
  {
    uint16_t rv = read_16((m_ssb << 16) | m_ssp);
    m_ssp += 2;

    return rv;
  }

  inline uint32_t pull_32()
  {
    uint32_t rv = 0;
    if (m_ps & F_S)
    {
      rv = read_32((m_ssb << 16) | m_ssp);
      m_ssp += 4;
    }
    else
    {
      rv = read_32((m_usb << 16) | m_usp);
      m_usp += 4;
    }

    return rv;
  }

  inline void doCMP_8(uint8_t lhs, uint8_t rhs)
  {
    (void)doSUB_8(lhs, rhs);
  }
  inline void doCMP_16(uint16_t lhs, uint16_t rhs)
  {
    (void)doSUB_16(lhs, rhs);
  }
  inline void doCMP_32(uint32_t lhs, uint32_t rhs)
  {
    (void)doSUB_32(lhs, rhs);
  }

  inline uint8_t doSUB_8(uint8_t lhs, uint8_t rhs)
  {
    uint16_t tmp16 = uint16_t(lhs) - uint16_t(rhs);
    setNZ_8(tmp16 & 0xff);
    m_ps &= ~(F_C|F_V);
    if (tmp16 & 0x100)
    {
      m_ps |= F_C;
    }
    if ((lhs ^ rhs) & (lhs ^ (tmp16 & 0xff)) & 0x80)
    {
      m_ps |= F_V;
    }

    return tmp16 & 0xff;
  }
  inline uint16_t doSUB_16(uint16_t lhs, uint16_t rhs)
  {
    uint32_t tmp32 = uint32_t(lhs) - uint32_t(rhs);
    setNZ_16(tmp32 & 0xffff);
    m_ps &= ~(F_C|F_V);
    if (tmp32 & 0x10000)
    {
      m_ps |= F_C;
    }
    if ((lhs ^ rhs) & (lhs ^ (tmp32 & 0xffff)) & 0x8000)
    {
      m_ps |= F_V;
    }

    return tmp32 & 0xffff;
  }
  inline uint32_t doSUB_32(uint32_t lhs, uint32_t rhs)
  {
    uint64_t tmp64 = uint64_t(lhs) - uint64_t(rhs);
    setNZ_32(tmp64 & 0xffffffff);
    m_ps &= ~(F_C|F_V);
    if (tmp64 & 0x100000000)
    {
      m_ps |= F_C;
    }
    if ((lhs ^ rhs) & (lhs ^ (tmp64 & 0xffffffff)) & 0x80000000)
    {
      m_ps |= F_V;
    }

    return tmp64 & 0xffffffff;
  }

  inline uint8_t doSUBC_8(uint8_t lhs, uint8_t rhs)
  {
    uint16_t tmp16 = uint16_t(lhs) - uint16_t(rhs) - uint16_t((m_ps & F_C) ? 1 : 0);
    setNZ_8(tmp16 & 0xff);
    m_ps &= ~(F_C|F_V);
    if (tmp16 & 0x100)
    {
      m_ps |= F_C;
    }
    if ((lhs ^ rhs) & (lhs ^ (tmp16 & 0xff)) & 0x80)
    {
      m_ps |= F_V;
    }

    return tmp16 & 0xff;
  }
  inline uint16_t doSUBC_16(uint16_t lhs, uint16_t rhs)
  {
    uint32_t tmp32 = uint32_t(lhs) - uint32_t(rhs) - uint32_t((m_ps & F_C) ? 1 : 0);
    setNZ_16(tmp32 & 0xffff);
    m_ps &= ~(F_C|F_V);
    if (tmp32 & 0x10000)
    {
      m_ps |= F_C;
    }
    if ((lhs ^ rhs) & (lhs ^ (tmp32 & 0xffff)) & 0x8000)
    {
      m_ps |= F_V;
    }

    return tmp32 & 0xffff;
  }
  inline uint32_t doSUBC_32(uint32_t lhs, uint32_t rhs)
  {
    uint64_t tmp64 = uint64_t(lhs) - uint64_t(rhs) - uint64_t((m_ps & F_C) ? 1 : 0);
    setNZ_32(tmp64 & 0xffffffff);
    m_ps &= ~(F_C|F_V);
    if (tmp64 & 0x100000000)
    {
      m_ps |= F_C;
    }
    if ((lhs ^ rhs) & (lhs ^ (tmp64 & 0xffffffff)) & 0x80000000)
    {
      m_ps |= F_V;
    }

    return tmp64 & 0xffffffff;
  }

  inline uint8_t doADD_8(uint8_t lhs, uint8_t rhs)
  {
    uint16_t tmp16 = lhs + rhs;
    m_ps &= ~(F_C|F_V);
    if ((tmp16 ^ lhs) & (tmp16 ^ rhs) & 0x80)
    {
      m_ps |= F_V;
    }
    if (tmp16 > 0xff)
    {
      m_ps |= F_C;
    }
    setNZ_8(tmp16 & 0xff);

    return tmp16 & 0xff;
  }
  inline uint16_t doADD_16(uint16_t lhs, uint16_t rhs)
  {
    uint32_t tmp32 = lhs + rhs;
    m_ps &= ~(F_C|F_V);
    if ((tmp32 ^ lhs) & (tmp32 ^ rhs) & 0x8000)
    {
      m_ps |= F_V;
    }
    if (tmp32 > 0xffff)
    {
      m_ps |= F_C;
    }
    setNZ_16(tmp32 & 0xffff);

    return tmp32 & 0xffff;
  }
  inline uint32_t doADD_32(uint32_t lhs, uint32_t rhs)
  {
    uint64_t tmp64 = uint64_t(lhs) + rhs;
    m_ps &= ~(F_C|F_V);
    if ((tmp64 ^ lhs) & (tmp64 ^ rhs) & 0x80000000)
    {
      m_ps |= F_V;
    }
    if (tmp64 > 0xffffffff)
    {
      m_ps |= F_C;
    }
    setNZ_32(tmp64 & 0xffffffff);

    return tmp64 & 0xffffffff;
  }

  inline uint8_t doADDC_8(uint8_t lhs, uint8_t rhs)
  {
    uint16_t tmp16 = lhs + rhs + ((m_ps & F_C) ? 1 : 0);
    m_ps &= ~(F_C|F_V);
    if ((tmp16 ^ lhs) & (tmp16 ^ rhs) & 0x80)
    {
      m_ps |= F_V;
    }
    if (tmp16 > 0xff)
    {
      m_ps |= F_C;
    }
    setNZ_8(tmp16 & 0xff);

    return tmp16 & 0xff;
  }
  inline uint16_t doADDC_16(uint16_t lhs, uint16_t rhs)
  {
    uint32_t tmp32 = lhs + rhs + ((m_ps & F_C) ? 1 : 0);
    m_ps &= ~(F_C|F_V);
    if ((tmp32 ^ lhs) & (tmp32 ^ rhs) & 0x8000)
    {
      m_ps |= F_V;
    }
    if (tmp32 > 0xffff)
    {
      m_ps |= F_C;
    }
    setNZ_16(tmp32 & 0xffff);

    return tmp32 & 0xffff;
  }
  inline uint32_t doADDC_32(uint32_t lhs, uint32_t rhs)
  {
    uint64_t tmp64 = uint64_t(lhs) + rhs + ((m_ps & F_C) ? 1 : 0);
    m_ps &= ~(F_C|F_V);
    if ((tmp64 ^ lhs) & (tmp64 ^ rhs) & 0x80000000)
    {
      m_ps |= F_V;
    }
    if (tmp64 > 0xffffffff)
    {
      m_ps |= F_C;
    }
    setNZ_32(tmp64 & 0xffffffff);

    return tmp64 & 0xffffffff;
  }

  inline uint8_t doINC_8(uint8_t val)
  {
    val++;
    setNZ_8(val);
    if (val == 0x80)
      m_ps |= F_V;
    else
      m_ps &= ~F_V;

    return val;
  }
  inline uint16_t doINC_16(uint16_t val)
  {
    val++;
    setNZ_16(val);
    if (val == 0x8000)
      m_ps |= F_V;
    else
      m_ps &= ~F_V;

    return val;
  }
  inline uint32_t doINC_32(uint32_t val)
  {
    val++;
    setNZ_32(val);
    if (val == 0x80000000)
      m_ps |= F_V;
    else
      m_ps &= ~F_V;

    return val;
  }

  inline uint8_t doDEC_8(uint8_t val)
  {
    val--;
    setNZ_8(val);
    if (val == 0x7f)
      m_ps |= F_V;
    else
      m_ps &= ~F_V;

    return val;
  }
  inline uint16_t doDEC_16(uint16_t val)
  {
    val--;
    setNZ_16(val);
    if (val == 0x7fff)
      m_ps |= F_V;
    else
      m_ps &= ~F_V;

    return val;
  }
  inline uint32_t doDEC_32(uint32_t val)
  {
    val--;
    setNZ_32(val);
    if (val == 0x7fffffff)
      m_ps |= F_V;
    else
      m_ps &= ~F_V;

    return val;
  }

  inline void take_branch()
  {
    uint8_t tmp8 = read_8((m_pcb << 16) | (m_pc+1));
    m_pc = m_pc + 2 + (int8_t)tmp8;
    m_icount -= 4;
  }

  inline void movsi(uint8_t dst, uint8_t src)
  {
    if (read_rwX(0) > 0)
    {
      m_icount -= 4;
      while (uint16_t n = read_rwX(0))
      {
        uint16_t al = (m_acc & 0xffff);
        uint16_t ah = (m_acc >> 16) & 0xffff;
        m_tmp8 = read_8((src<<16) | al);
        write_8((dst<<16) | ah, m_tmp8);
        al++;
        ah++;
        m_acc = (ah<<16) | al;
        write_rwX(0, n - 1);
        m_icount -= 8;
      }
    }
    else
    {
      m_icount -= 5;
    }
    m_pc += 2;
  }

  inline void movswi(uint8_t dst, uint8_t src)
  {
    if (read_rwX(0) > 0)
    {
      m_icount -= 4;
      while (uint16_t n = read_rwX(0))
      {
        uint16_t al = (m_acc & 0xffff);
        uint16_t ah = (m_acc >> 16) & 0xffff;
        m_tmp16 = read_16((src<<16) | al);
        write_16((dst<<16) | ah, m_tmp16);
        al += 2;
        ah += 2;
        m_acc = (ah<<16) | al;
        write_rwX(0, n - 1);
        m_icount -= 8;
      }
    }
    else
    {
      m_icount -= 5;
    }
    m_pc += 2;
  }

  inline void filsi(uint8_t dst)
  {
    m_icount -= 6;
    while (uint16_t n = read_rwX(0))
    {
      uint16_t al = (m_acc & 0xffff);
      uint16_t ah = (m_acc >> 16) & 0xffff;
      write_8((dst<<16) | ah, al & 0xff);
      ah++;
      m_acc = (ah<<16) | al;
      write_rwX(0, n - 1);
      setNZ_8(m_acc & 0xff);
      m_icount -= 6;
    }
    m_pc += 2;
  }

  inline void filswi(uint8_t dst)
  {
    m_icount -= 6;
    while (uint16_t n = read_rwX(0))
    {
      uint16_t al = (m_acc & 0xffff);
      uint16_t ah = (m_acc >> 16) & 0xffff;
      write_16((dst<<16) | ah, al);
      ah += 2;
      m_acc = (ah<<16) | al;
      write_rwX(0, n - 1);
      setNZ_16(m_acc & 0xffff);
      m_icount -= 6;
    }
    m_pc += 2;
  }

  void opcodes_bo6c(uint8_t operand);
  void opcodes_str6e(uint8_t operand);
  void opcodes_2b6f(uint8_t operand);
  void opcodes_ea70(uint8_t operand);
  void opcodes_ea71(uint8_t operand);
  void opcodes_ea72(uint8_t operand);
  void opcodes_ea73(uint8_t operand);
  void opcodes_ea74(uint8_t operand);
  void opcodes_ea75(uint8_t operand);
  void opcodes_ea76(uint8_t operand);
  void opcodes_ea77(uint8_t operand);
  void opcodes_ea78(uint8_t operand);
  void opcodes_rwiea79(uint8_t operand);
  void opcodes_riea7a(uint8_t operand);
  void opcodes_rwiea7b(uint8_t operand);
  void opcodes_eari7c(uint8_t operand);
  void opcodes_earwi7d(uint8_t operand);
  void opcodes_rwiea7f(uint8_t operand);

  void take_irq();
  void take_irq_vector(uint8_t irq_vector);
};

#endif  // INCLUDED_F2MC16_H
