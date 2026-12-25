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
 * F2MC16.cpp
 *
 * Fujitsu F2MC-16L/16F CPU core. See F2MC16.h. The instructions are MAME's
 * (cpu/f2mc16/f2mc16.cpp, R. Belmont; BSD-3-Clause), one a Step().
 */

#include "F2MC16.h"
#include "BlockFile.h"
#include "OSD/Logger.h"

void CF2MC16::Reset()
{
  m_usb = m_ssb = 0;
  m_usp = m_ssp = 0;
  m_ps &= 0x009F;   // clear I and S
  m_ps |= F_S;      // the system stack, interrupts disabled, the registers at 0x180
  m_acc = 0;
  m_dpr = 0x01;
  m_dtb = 0;
  m_adb = 0;
  m_pc = read_16(0xFFFFDC);
  m_pcb = read_8(0xFFFFDE);
  m_prefix_valid = false;
  m_rmw = false;
  m_halted = false;
}

// An instruction that isn't there: the CPU stops until the next reset
void CF2MC16::Unknown(uint8_t opcode)
{
  ErrorLog("F2MC-16: unknown or missing instruction (%02X) at %02X%04X.", opcode, m_pcb, m_pc);
  m_halted = true;
  m_icount--;
}

void CF2MC16::SaveState(CBlockFile *file, const char *name)
{
  file->NewBlock(std::string(name) + " F2MC-16", __FILE__);
  file->Write(m_pc);
  file->Write(m_usp);
  file->Write(m_ssp);
  file->Write(m_ps);
  file->Write(m_pcb);
  file->Write(m_dtb);
  file->Write(m_usb);
  file->Write(m_ssb);
  file->Write(m_adb);
  file->Write(m_dpr);
  file->Write(m_prefix);
  file->Write(m_prefix_valid);
  file->Write(m_acc);
  file->Write(m_irq_level);
  file->Write(m_halted);
}

void CF2MC16::LoadState(CBlockFile *file, const char *name)
{
  if (file->FindBlock(std::string(name) + " F2MC-16") != Result::OKAY)
    return;
  file->Read(m_pc);
  file->Read(m_usp);
  file->Read(m_ssp);
  file->Read(m_ps);
  file->Read(m_pcb);
  file->Read(m_dtb);
  file->Read(m_usb);
  file->Read(m_ssb);
  file->Read(m_adb);
  file->Read(m_dpr);
  file->Read(m_prefix);
  file->Read(m_prefix_valid);
  file->Read(m_acc);
  file->Read(m_irq_level);
  file->Read(m_halted);
}

int CF2MC16::Step()
{
  if (m_halted)
    return 1;
  m_icount = 0;
  if (!m_prefix_valid && (m_ps & F_I) && m_irq_level < (m_ps >> 13))
  {
    uint8_t irq_level = m_irq_level;
    uint8_t irq_vector = m_bus->AcknowledgeIRQ();
    if (irq_vector)
    {
      take_irq_vector(irq_vector);
      m_ps = (m_ps & 0x1fff) | (irq_level << 13);
    }
  }

  uint8_t opcode = read_8((m_pcb << 16) | m_pc);

  switch (opcode)
  {
  // NOP
  case 0x00:
    m_icount--;
    m_pc++;
    break;

  // INT9
  case 0x01:
    m_pc++;
    take_irq_vector(9);
    m_ps &= ~F_I;
    break;

  // NEG A
  case 0x03:
    m_tmp8 = doSUB_8(0, m_acc & 0xff);
    m_acc &= 0xffff0000;
    m_acc |= m_tmp8;
    if (m_acc & 0x80)
    {
      m_acc |= 0xff00;
    }
    setNZ_8(m_tmp8);
    m_pc++;
    m_icount -= 2;
    break;

  // PCB prefix
  case 0x04:
    m_prefix = m_pcb;
    m_prefix_valid = true;
    m_pc++;
    break;

  // DTB prefix
  case 0x05:
    m_prefix = m_dtb;
    m_prefix_valid = true;
    m_pc++;
    break;

  // ADB prefix
  case 0x06:
    m_prefix = m_adb;
    m_prefix_valid = true;
    m_pc++;
    break;

  // SPB prefix
  case 0x07:
    if (m_ps & F_S)
    {
      m_prefix = m_ssb;
    }
    else
    {
      m_prefix = m_usb;
    }
    m_prefix_valid = true;
    m_pc++;
    break;

  // LINK #imm8
  case 0x08:
    m_tmp8 = read_8((m_pcb << 16) | (m_pc + 1));
    if (m_ps & F_S)
    {
      m_ssp-=2;
      write_16((m_ssb << 16) | m_ssp, read_rwX(3));
      write_rwX(3, m_ssp);
      m_ssp -= m_tmp8;
    }
    else
    {
      m_usp-=2;
      write_16((m_usb << 16) | m_usp, read_rwX(3));
      write_rwX(3, m_usp);
      m_usp -= m_tmp8;
    }
    m_pc += 2;
    m_icount -= 6;
    break;

  // UNLINK
  case 0x09:
    if (m_ps & F_S)
    {
      m_ssp = read_rwX(3);
    }
    else
    {
      m_usp = read_rwX(3);
    }
    write_rwX(3, pull_16());
    m_pc++;
    m_icount -= 5;
    break;

  // MOV RP, #imm8
  case 0x0a:
    m_tmp8 = read_8((m_pcb << 16) | (m_pc + 1)) & 0x1f;
    m_ps &= 0xe0ff;
    m_ps |= (m_tmp8<<8);
    m_pc += 2;
    m_icount -= 2;
    break;

  // NEGW A
  case 0x0b:
    m_tmp16 = doSUB_16(0, m_acc & 0xffff);
    m_acc &= 0xffff0000;
    m_acc |= m_tmp16;
    setNZ_16(m_tmp16);
    m_pc++;
    m_icount -= 2;
    break;

  // LSLW A
  case 0x0c:
    m_tmp16 = m_acc & 0xffff;
    m_ps &= ~F_C;
    if (m_tmp16 & 0x8000)
    {
      m_ps |= F_C;
    }
    m_tmp16 <<= 1;
    setNZ_16(m_tmp16);
    m_acc &= 0xffff0000;
    m_acc |= m_tmp16;
    m_pc++;
    m_icount -= 2;
    break;

  // ASRW A
  case 0x0e:
    m_tmp16 = m_acc & 0xffff;

    // T is set if either carry or T are set beforehand
    if ((m_ps & F_C) || (m_ps & F_T))
    {
      m_ps |= F_T;
    }
    // C becomes the previous LSB
    m_ps &= ~F_C;
    if (m_tmp16 & 1)
    {
      m_ps |= F_C;
    }

    if (m_tmp16 & 0x8000)
    {
      m_tmp16 >>= 1;
      m_tmp16 |= 0x8000;
    }
    else
    {
      m_tmp16 >>= 1;
      m_tmp16 &= ~0x8000;
    }
    setNZ_16(m_tmp16);

    m_acc &= 0xffff0000;
    m_acc |= m_tmp16;

    m_pc++;
    m_icount -= 2;
    break;

  // LSRW A
  case 0x0f:
    m_tmp16 = m_acc & 0xffff;
    // T is set if either carry or T are set beforehand
    if ((m_ps & F_C) || (m_ps & F_T))
    {
      m_ps |= F_T;
    }
    // C becomes the previous LSB
    m_ps &= ~F_C;
    if (m_tmp16 & 1)
    {
      m_ps |= F_C;
    }

    m_tmp16 >>= 1;
    setNZ_16(m_tmp16);

    m_acc &= 0xffff0000;
    m_acc |= m_tmp16;
    m_pc++;
    m_icount-=2;
    break;

  case 0x10:
    Unknown(opcode);   // CMR
    break;

  case 0x11:
    Unknown(opcode);   // NCC
    break;

  case 0x12:
    Unknown(opcode);   // SUBDC A
    break;

  // EXT
  case 0x14:
    m_ps &= ~(F_N|F_Z);
    if (m_acc & 0x80)
    {
      m_acc |= 0xff00;
      m_ps |= F_N;
    }
    else
    {
      m_acc &= 0xffff00ff;
      if ((m_acc & 0xff) == 0)
        m_ps |= F_Z;
    }
    m_pc++;
    m_icount--;
    break;

  // ZEXT
  case 0x15:
    m_acc &= 0xffff00ff;
    m_ps &= ~(F_N|F_Z);
    if ((m_acc & 0xffff) == 0)
    {
      m_ps |= F_Z;
    }
    m_pc++;
    m_icount--;
    break;

  // SWAP
  case 0x16:
    m_acc = (m_acc & 0xffff0000) | ((m_acc >> 8) & 0xff) | ((m_acc & 0xff) << 8);
    m_pc++;
    m_icount -= 3;
    break;

  // ADDSP #imm8
  case 0x17:
    m_tmp8 = read_8((m_pcb << 16) | (m_pc + 1));
    if (m_ps & F_S)
    {
      m_ssp += int8_t(m_tmp8);
    }
    else
    {
      m_usp += int8_t(m_tmp8);
    }
    m_pc += 2;
    m_icount -= 3;
    break;

  // ADDL A, #imm32
  case 0x18:
    m_tmp32 = read_32((m_pcb << 16) | (m_pc + 1));
    m_acc = doADD_32(m_acc, m_tmp32);
    m_pc += 5;
    m_icount -= 4;
    break;

  // SUBL A, #imm32
  case 0x19:
    m_tmp32 = read_32((m_pcb << 16) | (m_pc + 1));
    m_acc = doSUB_32(m_acc, m_tmp32);
    m_pc += 5;
    m_icount -= 4;
    break;

  // MOV ILM, #imm8
  case 0x1a:
    m_tmp8 = read_8((m_pcb << 16) | (m_pc + 1)) & 7;
    m_ps &= 0x1fff;
    m_ps |= (m_tmp8<<13);
    m_pc += 2;
    m_icount -= 2;
    break;

  // CMPL A, #imm32
  case 0x1b:
    m_tmp32 = read_32((m_pcb << 16) | (m_pc + 1));
    doCMP_32(m_acc, m_tmp32);
    m_pc += 5;
    m_icount -= 3;
    break;

  // EXTW
  case 0x1c:
    m_acc &= 0xffff;
    m_ps &= ~(F_N|F_Z);
    if (m_acc & 0x8000)
    {
      m_acc |= 0xffff0000;
      m_ps |= F_N;
    }
    else if (m_acc == 0)
    {
      m_ps |= F_Z;
    }
    m_pc++;
    m_icount-=2;
    break;

  // ZEXTW
  case 0x1d:
    m_acc &= 0xffff;
    setNZ_32(m_acc);
    m_pc++;
    m_icount--;
    break;

  // SWAPW
  case 0x1e:
    m_tmp16 = (m_acc & 0xffff);
    m_acc >>= 16;
    m_acc |= (m_tmp16 << 16);
    m_pc++;
    m_icount -= 2;
    break;

  // ADDSP #imm16
  case 0x1f:
    m_tmp16 = read_16((m_pcb << 16) | (m_pc + 1));
    if (m_ps & F_S)
    {
      m_ssp += m_tmp16;
    }
    else
    {
      m_usp += m_tmp16;
    }
    m_pc += 3;
    m_icount -= 3;
    break;

  case 0x20:
    Unknown(opcode);   // ADD A, dir
    break;

  case 0x21:
    Unknown(opcode);   // SUB A, dir
    break;

  case 0x22:
    Unknown(opcode);   // ADDC A
    break;

  // CMP A
  case 0x23:
    doCMP_16(m_acc>>16, m_acc & 0xffff);
    m_pc++;
    m_icount--;
    break;

  // AND CCR, #imm8
  case 0x24:
    m_tmp16 = read_8((m_pcb << 16) | (m_pc + 1)) | 0xff80;
    m_ps &= m_tmp16;
    m_pc += 2;
    m_icount -= 3;
    break;

  // OR CCR, #imm8
  case 0x25:
    m_tmp16 = read_8((m_pcb << 16) | (m_pc + 1)) & 0x7f;
    m_ps |= m_tmp16;
    m_pc += 2;
    m_icount -= 3;
    break;

  case 0x26:
    Unknown(opcode);   // DIVU A
    break;

  case 0x27:
    Unknown(opcode);   // MULU A
    break;

  // ADDW A
  case 0x28:
    m_tmp16 = doADD_16((m_acc>>16) & 0xffff, m_acc & 0xffff);
    m_acc &= 0xffff0000;
    m_acc |= m_tmp16;
    m_pc++;
    m_icount -= 2;
    break;

  // SUBW A
  case 0x29:
    m_tmp16 = doSUB_16((m_acc>>16) & 0xffff, m_acc & 0xffff);
    m_acc &= 0xffff0000;
    m_acc |= m_tmp16;
    m_pc++;
    m_icount -= 2;
    break;

  // CBNE A, #imm8
  case 0x2a:
    m_tmp8 = read_8((m_pcb << 16) | (m_pc + 1));
    doCMP_8(m_acc & 0xff, m_tmp8);
    if (m_ps & F_Z) // they're equal
    {
      m_pc += 3;
      m_icount -= 4;
    }
    else
    {
      m_pc++;
      take_branch();
    }
    break;

  // CMPW A
  case 0x2b:
    doCMP_16((m_acc>>16) & 0xffff, m_acc & 0xffff);
    m_pc++;
    m_icount--;
    break;

  // ANDW A
  case 0x2c:
    m_tmp32 = m_acc;
    m_tmp32 >>= 16;
    m_tmp32 |= 0xffff0000;
    m_acc &= m_tmp32;
    setNZ_16(m_acc & 0xffff);
    m_ps &= ~F_V;
    m_pc++;
    m_icount -= 2;
    break;

  // ORW A
  case 0x2d:
    m_tmp16 = (m_acc>>16) & 0xffff;
    m_acc |= m_tmp16;
    setNZ_16(m_acc & 0xffff);
    m_ps &= ~F_V;
    m_pc++;
    m_icount -= 2;
    break;

  // XORW A
  case 0x2e:
    m_tmp16 = (m_acc>>16) & 0xffff;
    m_acc ^= m_tmp16;
    setNZ_16(m_acc & 0xffff);
    m_ps &= ~F_V;
    m_pc++;
    m_icount -= 2;
    break;

  // MULUW A
  case 0x2f:
    m_tmp16 = (m_acc >> 16) & 0xffff;
    if (m_tmp16 == 0)
    {
      m_acc = 0;
      m_icount -= 3;
    }
    else
    {
      m_acc = m_tmp16 * (m_acc & 0xffff);
      m_icount -= 11;
    }
    m_pc++;
    break;

  // ADD A, #imm8
  case 0x30:
    m_tmp8 = read_8((m_pcb << 16) | (m_pc + 1));
    m_tmp8 = doADD_8(m_acc & 0xff, m_tmp8);
    m_acc &= 0xffff0000;
    m_acc |= m_tmp8;
    m_pc += 2;
    m_icount -= 2;
    break;

  // SUB A, #imm8
  case 0x31:
    m_tmp8 = read_8((m_pcb << 16) | (m_pc + 1));
    m_tmp8 = doSUB_8(m_acc & 0xff, m_tmp8);
    m_acc &= 0xffff0000;
    m_acc |= m_tmp8;
    m_pc += 2;
    m_icount -= 2;
    break;

  case 0x32:
    Unknown(opcode);   // SUBC A
    break;

  // CMP A, #imm8
  case 0x33:
    m_tmp8 = read_8((m_pcb << 16) | (m_pc + 1));
    doCMP_8(m_acc & 0xff, m_tmp8);
    m_pc += 2;
    m_icount -= 2;
    break;

  // AND A, #imm8
  case 0x34:
    m_tmp32 = read_8((m_pcb << 16) | (m_pc + 1));
    m_tmp32 |= 0xffffff00;
    m_acc &= m_tmp32;
    setNZ_8(m_acc & 0xff);
    m_ps &= ~F_V;
    m_pc += 2;
    m_icount -= 2;
    break;

  // OR A, #imm8
  case 0x35:
    m_tmp8 = read_8((m_pcb << 16) | (m_pc + 1));
    m_acc |= m_tmp8;
    setNZ_8(m_acc & 0xff);
    m_ps &= ~F_V;
    m_pc += 2;
    m_icount -= 2;
    break;

  // XOR A, #imm8
  case 0x36:
    m_tmp8 = read_8((m_pcb << 16) | (m_pc + 1));
    m_acc ^= m_tmp8;
    setNZ_8(m_acc & 0xff);
    m_ps &= ~F_V;
    m_pc += 2;
    m_icount -= 2;
    break;

  // NOT A
  case 0x37:
    m_acc ^= 0xff;
    setNZ_8(m_acc & 0xff);
    m_ps &= ~F_V;
    m_pc++;
    m_icount -= 2;
    break;

  // ADDW A, #imm16
  case 0x38:
    m_tmp16 = read_16((m_pcb << 16) | (m_pc + 1));
    m_tmp16 = doADD_16(m_acc & 0xffff, m_tmp16);
    m_acc &= 0xffff0000;
    m_acc |= m_tmp16;
    m_pc += 3;
    m_icount -= 2;
    break;

  // SUBW A, #imm16
  case 0x39:
    m_tmp16 = read_16((m_pcb << 16) | (m_pc + 1));
    m_tmp16 = doSUB_16(m_acc & 0xffff, m_tmp16);
    m_acc &= 0xffff0000;
    m_acc |= m_tmp16;
    m_pc += 3;
    m_icount -= 2;
    break;

  // CWBNE A, #imm16, disp8
  case 0x3a:
    m_tmp16 = read_16((m_pcb << 16) | (m_pc + 1));
    m_tmp8 = read_8((m_pcb << 16) | (m_pc + 3));
    doCMP_16(m_acc & 0xffff, m_tmp16);
    if (m_ps & F_Z)
    {
      m_pc += 4;
      m_icount -= 4;
    }
    else
    {
      m_pc = m_pc + 4 + int8_t(m_tmp8);
      m_icount -= 5;
    }
    break;

  // CMPW A, #imm16
  case 0x3b:
    m_tmp16 = read_16((m_pcb << 16) | (m_pc + 1));
    doCMP_16(m_acc & 0xffff, m_tmp16);
    m_pc += 3;
    m_icount -= 2;
    break;

  // ANDW A, #imm16
  case 0x3c:
    m_tmp32 = read_16((m_pcb << 16) | (m_pc + 1));
    m_tmp32 |= 0xffff0000;
    m_acc &= m_tmp32;
    setNZ_16(m_acc & 0xffff);
    m_ps &= ~F_V;
    m_pc += 3;
    m_icount -= 2;
    break;

  // ORW A, #imm16
  case 0x3d:
    m_tmp16 = read_16((m_pcb << 16) | (m_pc + 1));
    m_acc |= m_tmp16;
    setNZ_16(m_acc & 0xffff);
    m_ps &= ~F_V;
    m_pc += 3;
    m_icount -= 2;
    break;

  // XORW A, #imm16
  case 0x3e:
    m_tmp16 = read_16((m_pcb << 16) | (m_pc + 1));
    m_acc ^= m_tmp16;
    setNZ_16(m_acc & 0xffff);
    m_ps &= ~F_V;
    m_pc += 3;
    m_icount -= 2;
    break;

  // NOTW A
  case 0x3f:
    m_acc ^= 0xffff;
    setNZ_16(m_acc & 0xffff);
    m_ps &= ~F_V;
    m_pc++;
    m_icount -= 2;
    break;

  // MOV A, dir
  case 0x40:
    m_tmpea = getdirbank(read_8((m_pcb << 16) | (m_pc + 1)));
    m_tmp8 = read_8(m_tmpea);
    m_acc <<= 16;
    m_acc |= m_tmp8;
    setNZ_8(m_acc & 0xff);
    m_pc += 2;
    m_icount -= 3;
    break;

  // MOV dir, A
  case 0x41:
    m_tmpea = getdirbank(read_8((m_pcb << 16) | (m_pc + 1)));
    write_8(m_tmpea, m_acc & 0xff);
    setNZ_8(m_acc & 0xff);
    m_pc += 2;
    m_icount -= 3;
    break;

  // MOV A, #imm8
  case 0x42:
    m_tmp8 = read_8((m_pcb << 16) | (m_pc + 1));
    m_acc <<= 16;
    m_acc |= m_tmp8;
    setNZ_8(m_tmp8);
    m_pc += 2;
    m_icount -= 2;
    break;

  // MOVX A, #imm8
  case 0x43:
    m_tmp8 = read_8((m_pcb << 16) | (m_pc + 1));
    m_acc <<= 16;
    m_acc |= m_tmp8;
    if (m_acc & 0x80)
    {
      m_acc |= 0xff00;
    }
    setNZ_8(m_tmp8);
    m_pc += 2;
    m_icount -= 2;
    break;

  // MOV dir, #imm8
  case 0x44:
    m_tmpea = getdirbank(read_8((m_pcb << 16) | (m_pc + 1)));
    m_tmp8 = read_8((m_pcb << 16) | (m_pc + 2));
    write_8(m_tmpea, m_tmp8);
    m_pc += 3;
    m_icount -= 5;
    break;

  // MOVW A, SP
  case 0x46:
    m_acc <<= 16;
    if (m_ps & F_S)
    {
      m_acc |= m_ssp;
    }
    else
    {
      m_acc |= m_usp;
    }
    m_pc++;
    m_icount--;
    break;

  // MOVW SP, A
  case 0x47:
    if (m_ps & F_S)
    {
      m_ssp = m_acc & 0xffff;
    }
    else
    {
      m_usp = m_acc & 0xffff;
    }
    m_pc++;
    m_icount--;
    break;

  // MOVW A, dir
  case 0x48:
    m_tmpea = getdirbank(read_8((m_pcb << 16) | (m_pc + 1)));
    m_tmp16 = read_16(m_tmpea);
    m_acc <<= 16;
    m_acc |= m_tmp16;
    setNZ_16(m_acc & 0xffff);
    m_pc += 2;
    m_icount -= 3;
    break;

  // MOVW dir, A
  case 0x49:
    m_tmpea = getdirbank(read_8((m_pcb << 16) | (m_pc + 1)));
    write_16(m_tmpea, m_acc & 0xffff);
    setNZ_16(m_acc & 0xffff);
    m_pc += 2;
    m_icount -= 3;
    break;

  // MOVW A, #imm16
  case 0x4a:
    m_tmp16 = read_16((m_pcb << 16) | (m_pc + 1));
    m_acc <<= 16;
    m_acc |= m_tmp16;
    setNZ_16(m_tmp16);
    m_icount -= 2;
    m_pc += 3;
    break;

  // MOVL A, #imm32
  case 0x4b:
    m_acc = read_32((m_pcb << 16) | (m_pc + 1));
    setNZ_32(m_acc);
    m_icount -= 3;
    m_pc += 5;
    break;

  // PUSHW A
  case 0x4c:
    push_16(m_acc & 0xffff);
    m_icount -= 4;
    m_pc++;
    break;

  // PUSHW AH
  case 0x4d:
    push_16((m_acc >> 16) & 0xffff);
    m_icount -= 4;
    m_pc++;
    break;

  // PUSHW PS
  case 0x4e:
    push_16(m_ps);
    m_icount -= 4;
    m_pc++;
    break;

  // PUSHW (register bitmap)
  case 0x4f:
    m_tmp8 = read_8((m_pcb << 16) | (m_pc + 1));
    for (int i = 0; i < 8; i++)
    {
      if (m_tmp8 & (1<<i))
      {
        push_16(read_rwX(i));
        m_icount -= 3;
      }
    }
    m_pc += 2;
    if (m_tmp8 == 0)
    {
      m_icount -= 8;
    }
    else
    {
      m_icount -= 29;
    }
    break;

  // MOV A, io
  case 0x50:
    m_tmpea = read_8((m_pcb << 16) | (m_pc + 1));
    m_acc <<= 16;
    m_acc |= read_8(m_tmpea);
    setNZ_8(m_acc & 0xff);
    m_pc += 2;
    m_icount -= 3;
    break;

  // MOV io, A
  case 0x51:
    m_tmpea = read_8((m_pcb << 16) | (m_pc + 1));
    write_8(m_tmpea, m_acc & 0xff);
    setNZ_8(m_acc & 0xff);
    m_pc += 2;
    m_icount -= 3;
    break;

  // MOV A, addr16
  case 0x52:
    m_tmp16 = read_16((m_pcb << 16) | (m_pc + 1));
    m_acc <<= 16;
    if (m_prefix_valid)
    {
      m_prefix_valid = false;
      m_acc |= read_8((m_prefix << 16) | m_tmp16);
    }
    else
    {
      m_acc |= read_8((m_dtb<<16) | m_tmp16);
    }
    setNZ_8(m_acc & 0xff);
    m_pc += 3;
    m_icount -= 4;
    break;

  // MOV addr16, A
  case 0x53:
    m_tmp16 = read_16((m_pcb << 16) | (m_pc + 1));
    if (m_prefix_valid)
    {
      m_prefix_valid = false;
      write_8((m_prefix << 16) | m_tmp16, m_acc & 0xff);
    }
    else
    {
      write_8((m_dtb<<16) | m_tmp16, m_acc & 0xff);
    }
    setNZ_8(m_acc & 0xff);
    m_pc += 3;
    m_icount -= 4;
    break;

  // MOV io, #imm8
  case 0x54:
    m_tmpea = read_8((m_pcb << 16) | (m_pc + 1));
    m_tmp8 = read_8((m_pcb << 16) | (m_pc + 2));
    write_8(m_tmpea, m_tmp8);
    m_pc += 3;
    m_icount -= 5;
    break;

  // MOVW io, #imm16
  case 0x56:
    m_tmpea = read_8((m_pcb << 16) | (m_pc + 1));
    m_tmp16 = read_16((m_pcb << 16) | (m_pc + 2));
    write_16(m_tmpea, m_tmp16);
    m_pc += 4;
    m_icount -= 5;
    break;

  // MOVX A, addr16
  case 0x57:
    m_tmp16 = read_16((m_pcb << 16) | (m_pc + 1));
    m_acc <<= 16;
    if (m_prefix_valid)
    {
      m_prefix_valid = false;
      m_tmp8 = read_8((m_prefix << 16) | m_tmp16);
    }
    else
    {
      m_tmp8 = read_8((m_dtb<<16) | m_tmp16);
    }
    m_tmp16 = (m_tmp8 & 0x80) ? (m_tmp8 | 0xff00) : m_tmp8;
    m_acc |= m_tmp16;
    setNZ_16(m_acc & 0xffff);
    m_pc += 3;
    m_icount -= 4;
    break;

  // MOVW A, io
  case 0x58:
    m_tmpea = read_8((m_pcb << 16) | (m_pc + 1));
    m_acc <<= 16;
    m_acc |= read_16(m_tmpea);
    setNZ_16(m_acc & 0xffff);
    m_pc += 2;
    m_icount -= 3;
    break;

  // MOVW io, A
  case 0x59:
    m_tmpea = read_8((m_pcb << 16) | (m_pc + 1));
    write_16(m_tmpea, m_acc & 0xffff);
    setNZ_16(m_acc & 0xffff);
    m_pc += 2;
    m_icount -= 3;
    break;

  // MOVW A, addr16
  case 0x5a:
    m_tmp16 = read_16((m_pcb << 16) | (m_pc + 1));
    m_acc <<= 16;
    if (m_prefix_valid)
    {
      m_prefix_valid = false;
      m_acc |= read_16((m_prefix << 16) | m_tmp16);
    }
    else
    {
      m_acc |= read_16((m_dtb<<16) | m_tmp16);
    }
    setNZ_16(m_acc & 0xffff);
    m_pc += 3;
    m_icount -= 4;
    break;

  // MOVW addr16, A
  case 0x5b:
    m_tmp16 = read_16((m_pcb << 16) | (m_pc + 1));
    if (m_prefix_valid)
    {
      m_prefix_valid = false;
      write_16((m_prefix << 16) | m_tmp16, m_acc & 0xffff);
    }
    else
    {
      write_16((m_dtb<<16) | m_tmp16, m_acc & 0xffff);
    }
    setNZ_16(m_acc & 0xffff);
    m_pc += 3;
    m_icount -= 4;
    break;

  // POPW A
  case 0x5c:
    m_acc <<= 16;
    m_acc |= pull_16();
    m_pc++;
    m_icount -= 3;
    break;

  // POPW AH
  case 0x5d:
    m_acc &= 0xffff;
    m_acc |= (pull_16() << 16);
    m_pc++;
    m_icount -= 3;
    break;

  // POPW PS
  case 0x5e:
    m_ps = pull_16();
    m_pc++;
    m_icount -= 4;
    break;

  // POPW register list
  case 0x5f:
    m_tmp8 = read_8((m_pcb << 16) | (m_pc + 1));
    for (int i = 7; i >= 0; i--)
    {
      if (m_tmp8 & (1<<i))
      {
        write_rwX(i, pull_16());
        m_icount -= 3;
      }
    }
    m_pc += 2;
    if (m_tmp8 == 0)
    {
      m_icount -= 7;
    }
    break;

  // BRA
  case 0x60:
    take_branch();
    break;

  // JMP @A
  case 0x61:
    m_pc = (m_pcb << 16) | (m_acc & 0xffff);
    m_icount -= 2;
    break;

  // JMP addr16
  case 0x62:
    m_pc = read_16((m_pcb << 16) | (m_pc + 1));
    m_icount -= 3;
    break;

  // JMPP addr24
  case 0x63:
    m_tmp16 = read_16((m_pcb << 16) | (m_pc + 1));
    m_tmp8 = read_8((m_pcb << 16) | (m_pc + 3));
    m_pcb = m_tmp8;
    m_pc = m_tmp16;
    m_icount -= 4;
    break;

  // CALL addr16
  case 0x64:
    m_tmp16 = read_16((m_pcb << 16) | (m_pc + 1));
    push_16(m_pc + 3);
    m_pc = m_tmp16;
    m_icount -= 6;
    break;

  // CALLP addr24
  case 0x65:
    m_tmp16 = read_16((m_pcb << 16) | (m_pc + 1));
    m_tmp8 = read_8((m_pcb << 16) | (m_pc + 3));
    push_16(m_pcb);
    push_16(m_pc + 4);
    m_pcb = m_tmp8;
    m_pc = m_tmp16;
    m_icount -= 10;
    break;

  // RETP
  case 0x66:
    m_pc = pull_16();
    m_pcb = pull_16() & 0xff;
    m_icount -= 5;
    break;

  // RET
  case 0x67:
    m_pc = pull_16();
    m_icount -= 4;
    break;

  // INT #vct8
  case 0x68:
    m_tmp8 = read_8((m_pcb << 16) | (m_pc + 1));
    m_pc += 2;
    take_irq_vector(m_tmp8);
    m_ps &= ~F_I;
    break;

  // INT addr16
  case 0x69:
    m_tmp16 = read_16((m_pcb << 16) | (m_pc + 1));
    m_pc += 3;
    take_irq();
    m_pc = m_tmp16;
    m_ps &= ~F_I;
    break;

  // INTP addr24
  case 0x6a:
    m_tmp16 = read_16((m_pcb << 16) | (m_pc + 1));
    m_tmp8 = read_8((m_pcb << 16) | (m_pc + 3));
    m_pc += 4;
    take_irq();
    m_pcb = m_tmp8;
    m_pc = m_tmp16;
    m_ps &= ~F_I;
    break;

  // RETI
  case 0x6b:
    m_ps = pull_16_ssp();
    m_pc = pull_16_ssp();
    m_tmp16 = pull_16_ssp();
    m_pcb = m_tmp16 & 0xff;
    m_dtb = m_tmp16 >> 8;
    m_tmp16 = pull_16_ssp();
    m_adb = m_tmp16 & 0xff;
    m_dpr = m_tmp16 >> 8;
    m_acc = 0;
    m_acc = pull_16_ssp();
    m_acc |= (pull_16_ssp() << 16);
    m_icount -= 17;
    break;

  case 0x6c:  // bit operation instructions
    opcodes_bo6c(read_8((m_pcb << 16) | (m_pc + 1)));
    break;

  case 0x6e:  // string instructions
    opcodes_str6e(read_8((m_pcb << 16) | (m_pc + 1)));
    break;

  case 0x6f:  // 2-byte instructions
    opcodes_2b6f(read_8((m_pcb << 16) | (m_pc + 1)));
    break;

  case 0x70:  // ea-type instructions
    opcodes_ea70(read_8((m_pcb << 16) | (m_pc + 1)));
    break;

  case 0x71:  // ea-type instructions
    opcodes_ea71(read_8((m_pcb << 16) | (m_pc + 1)));
    break;

  case 0x72:  // ea-type instructions
    opcodes_ea72(read_8((m_pcb << 16) | (m_pc + 1)));
    break;

  case 0x73:  // ea-type instructions
    opcodes_ea73(read_8((m_pcb << 16) | (m_pc + 1)));
    break;

  case 0x74:  // ea-type instructions
    opcodes_ea74(read_8((m_pcb << 16) | (m_pc + 1)));
    break;

  case 0x75:  // ea-type instructions
    opcodes_ea75(read_8((m_pcb << 16) | (m_pc + 1)));
    break;

  case 0x76:  // ea-type instructions
    opcodes_ea76(read_8((m_pcb << 16) | (m_pc + 1)));
    break;

  case 0x77:  // ea-type instructions
    opcodes_ea77(read_8((m_pcb << 16) | (m_pc + 1)));
    break;

  case 0x78:  // ea-type instructions
    opcodes_ea78(read_8((m_pcb << 16) | (m_pc + 1)));
    break;

  case 0x79:  // RWi,ea-type instructions
    opcodes_rwiea79(read_8((m_pcb << 16) | (m_pc + 1)));
    break;

  case 0x7a:  // Ri,ea-type instructions
    opcodes_riea7a(read_8((m_pcb << 16) | (m_pc + 1)));
    break;

  case 0x7b:  // RWi,ea-type instructions
    opcodes_rwiea7b(read_8((m_pcb << 16) | (m_pc + 1)));
    break;

  case 0x7c:  // ea,Ri-type instructions
    opcodes_eari7c(read_8((m_pcb << 16) | (m_pc + 1)));
    break;

  case 0x7d:  // ea,RWi-type instructions
    opcodes_earwi7d(read_8((m_pcb << 16) | (m_pc + 1)));
    break;

  case 0x7f:  // RWi,ea-type instructions
    opcodes_rwiea7f(read_8((m_pcb << 16) | (m_pc + 1)));
    break;

  // MOV A, Rx
  case 0x80: case 0x81: case 0x82: case 0x83: case 0x84: case 0x85: case 0x86: case 0x87:
    m_acc <<= 16;
    m_acc |= read_rX(opcode & 7);
    setNZ_8(m_acc & 0xff);
    m_pc++;
    m_icount -= 2;
    break;

  // MOVW A, RWx
  case 0x88: case 0x89: case 0x8a: case 0x8b: case 0x8c: case 0x8d: case 0x8e: case 0x8f:
    m_acc <<= 16;
    m_acc |= read_rwX(opcode & 7);
    setNZ_16(m_acc & 0xffff);
    m_pc++;
    m_icount -= 2;
    break;

  // MOV Rx, A
  case 0x90: case 0x91: case 0x92: case 0x93: case 0x94: case 0x95: case 0x96: case 0x97:
    write_rX(opcode & 0x7, m_acc & 0xff);
    setNZ_8(m_acc & 0xff);
    m_pc++;
    m_icount -= 2;
    break;

  // MOVW RWx, A
  case 0x98: case 0x99: case 0x9a: case 0x9b: case 0x9c: case 0x9d: case 0x9e: case 0x9f:
    write_rwX(opcode & 0x7, m_acc & 0xffff);
    setNZ_16(m_acc & 0xffff);
    m_pc++;
    m_icount -= 2;
    break;

  // MOV Rx, #imm8
  case 0xa0: case 0xa1: case 0xa2: case 0xa3: case 0xa4: case 0xa5: case 0xa6: case 0xa7:
    m_tmp8 = read_8((m_pcb << 16) | (m_pc + 1));
    write_rX(opcode & 7, m_tmp8);
    setNZ_8(m_tmp8);
    m_icount -= 2;
    m_pc += 2;
    break;

  // MOVW RWx, #imm16
  case 0xa8: case 0xa9: case 0xaa: case 0xab: case 0xac: case 0xad: case 0xae: case 0xaf:
    m_tmp16 = read_16((m_pcb << 16) | (m_pc + 1));
    write_rwX(opcode & 7, m_tmp16);
    setNZ_16(m_tmp16);
    m_icount -= 2;
    m_pc += 3;
    break;

  // MOVX A, Rx
  case 0xb0: case 0xb1: case 0xb2: case 0xb3: case 0xb4: case 0xb5: case 0xb6: case 0xb7:
    m_acc <<= 16;
    m_acc |= read_rX(opcode & 7);
    if (m_acc & 0x80)
    {
      m_acc |= 0xff00;
    }
    setNZ_8(m_acc & 0xff);
    m_pc++;
    m_icount -= 2;
    break;

  // MOVW A, @RWx + disp8
  case 0xb8: case 0xb9: case 0xba: case 0xbb: case 0xbc: case 0xbd: case 0xbe: case 0xbf:
    m_tmp8 = read_8((m_pcb << 16) | (m_pc + 1));
    m_tmp16 = read_rwX(opcode & 0x7) + int8_t(m_tmp8);
    m_tmpea = getRWbank(opcode & 0x7, m_tmp16);
    m_acc <<= 16;
    m_acc |= read_16(m_tmpea);
    setNZ_16(m_acc & 0xffff);
    m_pc += 2;
    m_icount -= 10;
    break;

  // MOVX A, @RWx + disp8
  case 0xc0: case 0xc1: case 0xc2: case 0xc3: case 0xc4: case 0xc5: case 0xc6: case 0xc7:
    m_tmp8 = read_8((m_pcb << 16) | (m_pc + 1));
    m_tmp16 = read_rwX(opcode & 0x7) + int8_t(m_tmp8);
    m_tmpea = getRWbank(opcode & 7, m_tmp16);
    m_tmp8 = read_8(m_tmpea);
    m_tmp16 = uint16_t(int16_t(int8_t(m_tmp8)));
    m_acc <<= 16;
    m_acc |= m_tmp16;
    setNZ_16(m_acc & 0xffff);
    m_pc += 2;
    m_icount -= 3;
    break;

  // MOVW @RWx + disp8, A
  case 0xc8: case 0xc9: case 0xca: case 0xcb: case 0xcc: case 0xcd: case 0xce: case 0xcf:
    m_tmp8 = read_8((m_pcb << 16) | (m_pc + 1));
    m_tmp16 = read_rwX(opcode & 0x7) + int8_t(m_tmp8);
    m_tmpea = getRWbank(opcode & 0x7, m_tmp16);
    write_16(m_tmpea, m_acc & 0xffff);
    setNZ_16(m_acc & 0xffff);
    m_pc += 2;
    m_icount -= 10;
    break;

  // MOVN A, #imm4
  case 0xd0: case 0xd1: case 0xd2: case 0xd3: case 0xd4: case 0xd5: case 0xd6: case 0xd7:
  case 0xd8: case 0xd9: case 0xda: case 0xdb: case 0xdc: case 0xdd: case 0xde: case 0xdf:
    m_acc <<= 16;
    m_acc |= (opcode & 0xf);
    m_ps &= ~(F_N|F_Z);
    if (!(opcode & 0xf))
    {
      m_ps |= F_Z;
    }
    m_pc++;
    m_icount--;
    break;

  case 0xe0: case 0xe1: case 0xe2: case 0xe3: case 0xe4: case 0xe5: case 0xe6: case 0xe7:
  case 0xe8: case 0xe9: case 0xea: case 0xeb: case 0xec: case 0xed: case 0xee: case 0xef:
    Unknown(opcode);   // CALLV #imm4
    break;

  // BEQ
  case 0xf0:
    if (m_ps & F_Z)
    {
      take_branch();
    }
    else
    {
      m_pc += 2;
      m_icount -= 3;
    }
    break;

  // BNE
  case 0xf1:
    if (!(m_ps & F_Z))
    {
      take_branch();
    }
    else
    {
      m_pc += 2;
      m_icount -= 3;
    }
    break;

  // BC
  case 0xf2:
    if (m_ps & F_C)
    {
      take_branch();
    }
    else
    {
      m_pc += 2;
      m_icount -= 3;
    }
    break;

  // BNC
  case 0xf3:
    if (!(m_ps & F_C))
    {
      take_branch();
    }
    else
    {
      m_pc += 2;
      m_icount -= 3;
    }
    break;

  // BN
  case 0xf4:
    if (m_ps & F_N)
    {
      take_branch();
    }
    else
    {
      m_pc += 2;
      m_icount -= 3;
    }
    break;

  // BP
  case 0xf5:
    if (!(m_ps & F_N))
    {
      take_branch();
    }
    else
    {
      m_pc += 2;
      m_icount -= 3;
    }
    break;

  // BV
  case 0xf6:
    if (m_ps & F_V)
    {
      take_branch();
    }
    else
    {
      m_pc += 2;
      m_icount -= 3;
    }
    break;

  // BNV
  case 0xf7:
    if (!(m_ps & F_V))
    {
      take_branch();
    }
    else
    {
      m_pc += 2;
      m_icount -= 3;
    }
    break;

  // BT
  case 0xf8:
    if (m_ps & F_T)
    {
      take_branch();
    }
    else
    {
      m_pc += 2;
      m_icount -= 3;
    }
    break;

  // BNT
  case 0xf9:
    if (!(m_ps & F_T))
    {
      take_branch();
    }
    else
    {
      m_pc += 2;
      m_icount -= 3;
    }
    break;

  // BLT
  case 0xfa:
    {
      const uint8_t n = (m_ps & F_N) ? 1 : 0;
      const uint8_t v = (m_ps & F_V) ? 1 : 0;
      if (v ^ n)
      {
        take_branch();
      }
      else
      {
        m_pc += 2;
        m_icount -= 3;
      }
    }
    break;

  // BGE
  case 0xfb:
    {
      const uint8_t n = (m_ps & F_N) ? 1 : 0;
      const uint8_t v = (m_ps & F_V) ? 1 : 0;
      if (!(v ^ n))
      {
        take_branch();
      }
      else
      {
        m_pc += 2;
        m_icount -= 3;
      }
    }
    break;

  // BLE
  case 0xfc:
    {
      const uint8_t n = (m_ps & F_N) ? 1 : 0;
      const uint8_t v = (m_ps & F_V) ? 1 : 0;
      if ((v ^ n) || (m_ps & F_Z))
      {
        take_branch();
      }
      else
      {
        m_pc += 2;
        m_icount -= 3;
      }
    }
    break;

  // BGT
  case 0xfd:
    {
      const uint8_t n = (m_ps & F_N) ? 1 : 0;
      const uint8_t v = (m_ps & F_V) ? 1 : 0;
      if (!(v ^ n) && !(m_ps & F_Z))
      {
        take_branch();
      }
      else
      {
        m_pc += 2;
        m_icount -= 3;
      }
    }
    break;

  //BLS
  case 0xfe:
    if ((m_ps & F_C) || (m_ps & F_Z))
    {
      take_branch();
    }
    else
    {
      m_pc += 2;
      m_icount -= 3;
    }
    break;

  // BHI
  case 0xff:
    if (!(m_ps & F_C) && !(m_ps & F_Z))
    {
      take_branch();
    }
    else
    {
      m_pc += 2;
      m_icount -= 3;
    }
    break;

  default:
    Unknown(opcode);
    break;

  }

  return -m_icount;
}

void CF2MC16::opcodes_str6e(uint8_t operand)
{
  const uint8_t spb = (m_ps & F_S) ? m_ssb : m_usb;

  // TODO: If an interrupt occurs during the transfer, the transfer is suspended to
  // handle the interrupt. The transfer is resumed after the interrupt has been handled.
  switch (operand)
  {
    // MOVSI destination_bank, source_bank
    case 0x00: movsi(m_pcb, m_pcb); break;
    case 0x01: movsi(m_pcb, m_dtb); break;
    case 0x02: movsi(m_pcb, m_adb); break;
    case 0x03: movsi(m_pcb,   spb); break;
    case 0x04: movsi(m_dtb, m_pcb); break;
    case 0x05: movsi(m_dtb, m_dtb); break;
    case 0x06: movsi(m_dtb, m_adb); break;
    case 0x07: movsi(m_dtb,   spb); break;
    case 0x08: movsi(m_adb, m_pcb); break;
    case 0x09: movsi(m_adb, m_dtb); break;
    case 0x0a: movsi(m_adb, m_adb); break;
    case 0x0b: movsi(m_adb,   spb); break;
    case 0x0c: movsi(spb,   m_pcb); break;
    case 0x0d: movsi(spb,   m_dtb); break;
    case 0x0e: movsi(spb,   m_adb); break;
    case 0x0f: movsi(spb,     spb); break;

    // MOVSWI destination_bank, source_bank
    case 0x20: movswi(m_pcb, m_pcb); break;
    case 0x21: movswi(m_pcb, m_dtb); break;
    case 0x22: movswi(m_pcb, m_adb); break;
    case 0x23: movswi(m_pcb,   spb); break;
    case 0x24: movswi(m_dtb, m_pcb); break;
    case 0x25: movswi(m_dtb, m_dtb); break;
    case 0x26: movswi(m_dtb, m_adb); break;
    case 0x27: movswi(m_dtb,   spb); break;
    case 0x28: movswi(m_adb, m_pcb); break;
    case 0x29: movswi(m_adb, m_dtb); break;
    case 0x2a: movswi(m_adb, m_adb); break;
    case 0x2b: movswi(m_adb,   spb); break;
    case 0x2c: movswi(spb,   m_pcb); break;
    case 0x2d: movswi(spb,   m_dtb); break;
    case 0x2e: movswi(spb,   m_adb); break;
    case 0x2f: movswi(spb,     spb); break;

    // FILSI destination_bank
    case 0xc0: filsi(m_pcb); break;
    case 0xc1: filsi(m_dtb); break;
    case 0xc2: filsi(m_adb); break;
    case 0xc3: filsi(  spb); break;

    // FILSWI destination_bank
    case 0xe0: filswi(m_pcb); break;
    case 0xe1: filswi(m_dtb); break;
    case 0xe2: filswi(m_adb); break;
    case 0xe3: filswi(  spb); break;

    default:
      Unknown(operand);
      break;
  }
}

void CF2MC16::opcodes_bo6c(uint8_t operand)
{
  switch (operand)
  {
    // MOVB A, io:bp
    case 0x00: case 0x01: case 0x02: case 0x03: case 0x04: case 0x05: case 0x06: case 0x07:
      m_tmpea = read_8((m_pcb << 16) | (m_pc + 2));
      m_tmp8 = read_8(m_tmpea);
      m_acc &= 0xffff0000;
      if (m_tmp8 & (1 << (operand & 7)))
        m_acc |= 0xff;
      setNZ_8(m_acc & 0xff);
      m_pc += 3;
      m_icount -= 4;
      break;

    // MOVB A, dir:bp
    case 0x08: case 0x09: case 0x0a: case 0x0b: case 0x0c: case 0x0d: case 0x0e: case 0x0f:
      m_tmpea = getdirbank(read_8((m_pcb << 16) | (m_pc + 2)));
      m_tmp8 = read_8(m_tmpea);
      m_acc &= 0xffff0000;
      if (m_tmp8 & (1 << (operand & 7)))
        m_acc |= 0xff;
      setNZ_8(m_acc & 0xff);
      m_pc += 3;
      m_icount -= 5;
      break;

    // MOVB io:bp, A
    case 0x20: case 0x21: case 0x22: case 0x23: case 0x24: case 0x25: case 0x26: case 0x27:
      m_tmpea = read_8((m_pcb << 16) | (m_pc + 2));
      m_tmp8 = read_8(m_tmpea);
      if (m_acc & 0xff)
        m_tmp8 |= (1 << (operand & 7));
      else
        m_tmp8 &= ~(1 << (operand & 7));
      write_8(m_tmpea, m_tmp8);
      setNZ_8(m_acc & 0xff);
      m_pc += 3;
      m_icount -= 6;
      break;

    // MOVB dir:bp, A
    case 0x28: case 0x29: case 0x2a: case 0x2b: case 0x2c: case 0x2d: case 0x2e: case 0x2f:
      m_tmpea = getdirbank(read_8((m_pcb << 16) | (m_pc + 2)));
      m_tmp8 = read_8(m_tmpea);
      if (m_acc & 0xff)
        m_tmp8 |= (1 << (operand & 7));
      else
        m_tmp8 &= ~(1 << (operand & 7));
      write_8(m_tmpea, m_tmp8);
      setNZ_8(m_acc & 0xff);
      m_pc += 3;
      m_icount -= 7;
      break;

    // CLRB io:bp
    case 0x40: case 0x41: case 0x42: case 0x43: case 0x44: case 0x45: case 0x46: case 0x47:
      m_tmpea = read_8((m_pcb << 16) | (m_pc + 2));
      m_rmw = true;
      m_tmp8 = read_8(m_tmpea);
      m_tmp8 &= ~(1 << (operand & 7));
      write_8(m_tmpea, m_tmp8);
      m_rmw = false;
      m_pc += 3;
      m_icount -= 7;
      break;

    // CLRB dir:bp
    case 0x48: case 0x49: case 0x4a: case 0x4b: case 0x4c: case 0x4d: case 0x4e: case 0x4f:
      m_tmpea = getdirbank(read_8((m_pcb << 16) | (m_pc + 2)));
      m_rmw = true;
      m_tmp8 = read_8(m_tmpea);
      m_tmp8 &= ~(1 << (operand & 7));
      write_8(m_tmpea, m_tmp8);
      m_rmw = false;
      m_pc += 3;
      m_icount -= 7;
      break;

    // CLRB addr16:bp
    case 0x58: case 0x59: case 0x5a: case 0x5b: case 0x5c: case 0x5d: case 0x5e: case 0x5f:
      m_tmpea = read_16((m_pcb << 16) | (m_pc + 2));
      if (m_prefix_valid)
      {
        m_prefix_valid = false;
        m_tmpea |= (m_prefix << 16);
      }
      else
        m_tmpea |= (m_dtb<<16);
      m_rmw = true;
      m_tmp8 = read_8(m_tmpea);
      m_tmp8 &= ~(1 << (operand & 7));
      write_8(m_tmpea, m_tmp8);
      m_rmw = false;
      m_pc += 4;
      m_icount -= 7;
      break;

    // SETB io:bp
    case 0x60: case 0x61: case 0x62: case 0x63: case 0x64: case 0x65: case 0x66: case 0x67:
      m_tmpea = read_8((m_pcb << 16) | (m_pc + 2));
      m_rmw = true;
      m_tmp8 = read_8(m_tmpea);
      m_tmp8 |= (1 << (operand & 7));
      write_8(m_tmpea, m_tmp8);
      m_rmw = false;
      m_pc += 3;
      m_icount -= 7;
      break;

    // SETB dir:bp
    case 0x68: case 0x69: case 0x6a: case 0x6b: case 0x6c: case 0x6d: case 0x6e: case 0x6f:
      m_tmpea = getdirbank(read_8((m_pcb << 16) | (m_pc + 2)));
      m_rmw = true;
      m_tmp8 = read_8(m_tmpea);
      m_tmp8 |= (1 << (operand & 7));
      write_8(m_tmpea, m_tmp8);
      m_rmw = false;
      m_pc += 3;
      m_icount -= 7;
      break;

    // SETB addr16:bp
    case 0x78: case 0x79: case 0x7a: case 0x7b: case 0x7c: case 0x7d: case 0x7e: case 0x7f:
      m_tmp16 = read_16((m_pcb << 16) | (m_pc + 2));
      m_rmw = true;
      if (m_prefix_valid)
      {
        m_prefix_valid = false;
        m_tmp8 = read_8((m_prefix << 16) | m_tmp16);
        m_tmp8 |= (1 << (operand & 7));
        write_8((m_prefix << 16) | m_tmp16, m_tmp8);
      }
      else
      {
        m_tmp8 = read_8((m_dtb<<16) | m_tmp16);
        m_tmp8 |= (1 << (operand & 7));
        write_8((m_dtb<<16) | m_tmp16, m_tmp8);
      }
      m_rmw = false;
      m_pc += 4;
      m_icount -= 7;
      break;

    // BBC io:bp, disp8
    case 0x80: case 0x81: case 0x82: case 0x83: case 0x84: case 0x85: case 0x86: case 0x87:
      m_tmpea = read_8((m_pcb << 16) | (m_pc + 2));
      m_tmp8 = read_8((m_pcb << 16) | (m_pc + 3));
      m_ps &= ~F_Z;
      m_pc += 4;
      if (!(read_8(m_tmpea) & (1 << (operand & 7))))
      {
        m_ps |= F_Z;
        m_pc += int8_t(m_tmp8);
        m_icount--;
      }
      m_icount -= 6;
      break;

    // BBC dir:bp, disp8
    case 0x88: case 0x89: case 0x8a: case 0x8b: case 0x8c: case 0x8d: case 0x8e: case 0x8f:
      m_tmpea = getdirbank(read_8((m_pcb << 16) | (m_pc + 2)));
      m_tmp8 = read_8((m_pcb << 16) | (m_pc + 3));
      m_ps &= ~F_Z;
      m_pc += 4;
      if (!(read_8(m_tmpea) & (1 << (operand & 7))))
      {
        m_ps |= F_Z;
        m_pc += int8_t(m_tmp8);
        m_icount--;
      }
      m_icount -= 7;
      break;

    // BBC addr16:bp, disp8
    case 0x98: case 0x99: case 0x9a: case 0x9b: case 0x9c: case 0x9d: case 0x9e: case 0x9f:
      m_tmp16 = read_16((m_pcb << 16) | (m_pc + 2));
      m_tmp8 = read_8((m_pcb << 16) | (m_pc + 4));
      m_ps &= ~F_Z;
      m_pc += 5;
      if (m_prefix_valid)
      {
        m_prefix_valid = false;
        m_tmpea = (m_prefix << 16) | m_tmp16;
      }
      else
      {
        m_tmpea = (m_dtb<<16) | m_tmp16;
      }

      if (!(read_8(m_tmpea) & (1 << (operand & 7))))
      {
        m_ps |= F_Z;
        m_pc += int8_t(m_tmp8);
        m_icount--;
      }
      m_icount -= 7;
      break;

    // BBS io:bp, disp8
    case 0xa0: case 0xa1: case 0xa2: case 0xa3: case 0xa4: case 0xa5: case 0xa6: case 0xa7:
      m_tmpea = read_8((m_pcb << 16) | (m_pc + 2));
      m_tmp8 = read_8((m_pcb << 16) | (m_pc + 3));
      m_ps &= ~F_Z;
      m_pc += 4;
      if (read_8(m_tmpea) & (1 << (operand & 7)))
      {
        m_pc += int8_t(m_tmp8);
        m_icount--;
      }
      else
      {
        m_ps |= F_Z;
      }
      m_icount -= 6;
      break;

    // BBS dir:bp, disp8
    case 0xa8: case 0xa9: case 0xaa: case 0xab: case 0xac: case 0xad: case 0xae: case 0xaf:
      m_tmpea = getdirbank(read_8((m_pcb << 16) | (m_pc + 2)));
      m_tmp8 = read_8((m_pcb << 16) | (m_pc + 3));
      m_ps &= ~F_Z;
      m_pc += 4;
      if (read_8(m_tmpea) & (1 << (operand & 7)))
      {
        m_pc += int8_t(m_tmp8);
        m_icount--;
      }
      else
      {
        m_ps |= F_Z;
      }
      m_icount -= 7;
      break;

    // BBS addr16:bp, disp8
    case 0xb8: case 0xb9: case 0xba: case 0xbb: case 0xbc: case 0xbd: case 0xbe: case 0xbf:
      m_tmp16 = read_16((m_pcb << 16) | (m_pc + 2));
      m_tmp8 = read_8((m_pcb << 16) | (m_pc + 4));
      m_ps &= ~F_Z;
      m_pc += 5;
      if (m_prefix_valid)
      {
        m_prefix_valid = false;
        m_tmpea = (m_prefix << 16) | m_tmp16;
      }
      else
      {
        m_tmpea = (m_dtb << 16) | m_tmp16;
      }

      if (read_8(m_tmpea) & (1 << (operand & 7)))
      {
        m_pc += int8_t(m_tmp8);
        m_icount--;
      }
      else
      {
        m_ps |= F_Z;
      }
      m_icount -= 7;
      break;

    // WBTS io:bp
    case 0xc0: case 0xc1: case 0xc2: case 0xc3: case 0xc4: case 0xc5: case 0xc6: case 0xc7:
      m_tmpea = read_8((m_pcb << 16) | (m_pc + 2));
      m_tmp8 = read_8(m_tmpea);
      if (m_tmp8 & (1 << (operand & 7)))
        m_pc += 3;
      m_icount -= 4;
      break;

    // WBTC io:bp
    case 0xe0: case 0xe1: case 0xe2: case 0xe3: case 0xe4: case 0xe5: case 0xe6: case 0xe7:
      m_tmpea = read_8((m_pcb << 16) | (m_pc + 2));
      m_tmp8 = read_8(m_tmpea);
      if (!(m_tmp8 & (1 << (operand & 7))))
        m_pc += 3;
      m_icount -= 4;
      break;

    default:
      Unknown(operand);
      break;
  }
}

void CF2MC16::opcodes_2b6f(uint8_t operand)
{
  switch (operand)
  {
    // MOV A, DTB
    case 0x00:
      m_acc <<= 16;
      m_acc |= m_dtb;
      m_pc += 2;
      m_icount -= 2;
      break;

    // MOV A, ADB
    case 0x01:
      m_acc <<= 16;
      m_acc |= m_adb;
      m_pc += 2;
      m_icount -= 1;
      break;

    // MOV A, SSB
    case 0x02:
      m_acc <<= 16;
      m_acc |= m_ssb;
      m_pc += 2;
      m_icount -= 1;
      break;

    // MOV A, USB
    case 0x03:
      m_acc <<= 16;
      m_acc |= m_usb;
      m_pc += 2;
      m_icount -= 1;
      break;

    // MOV A, DPR
    case 0x04:
      m_acc <<= 16;
      m_acc |= m_dpr;
      m_pc += 2;
      m_icount -= 2;
      break;

    // MOV A, @A
    case 0x05:
      if (m_prefix_valid)
      {
        m_prefix_valid = false;
        m_tmp8 = read_8((m_prefix << 16) | (m_acc & 0xffff));
      }
      else
      {
        m_tmp8 = read_8((m_dtb << 16) | (m_acc & 0xffff));
      }
      setNZ_8(m_tmp8);
      m_acc &= 0xffff0000;
      m_acc |= m_tmp8;
      m_pc += 2;
      m_icount -= 3;
      break;

    // MOV A, PCB
    case 0x06:
      m_acc <<= 16;
      m_acc |= m_pcb;
      m_pc += 2;
      m_icount -= 1;
      break;

    // ROLC A
    case 0x07:
      m_shifted_carry = (m_ps & F_C) ? 1 : 0;
      m_tmp8 = m_acc & 0xff;
      m_ps &= ~F_C;
      if (m_tmp8 & 0x80)
      {
        m_ps |= F_C;
      }
      m_tmp8 <<= 1;
      m_tmp8 |= m_shifted_carry;
      m_acc &= 0xffffff00;
      m_acc |= m_tmp8;
      setNZ_8(m_tmp8);
      m_pc += 2;
      m_icount -= 2;
      break;

    // LSLW A, R0
    case 0x0c:
      m_tmp8 = read_rX(0);
      if (m_tmp8 == 0)
      {
        m_icount -= 6;
      }
      else
      {
        m_tmp16 = m_acc & 0xffff;
        for (uint8_t count = 0; count < m_tmp8; count++)
        {
          m_ps &= ~F_C;
          m_ps |= (m_tmp16 & 0x8000) ? F_C : 0;
          m_tmp16 <<= 1;
          m_icount -= 5;
        }
        setNZ_16(m_tmp16);
        m_acc &= 0xffff0000;
        m_acc |= m_tmp16;
      }
      m_pc += 2;
      break;

    // MOVW A, @A
    case 0x0d:
      if (m_prefix_valid)
      {
        m_prefix_valid = false;
        m_tmp16 = read_16((m_prefix << 16) | (m_acc & 0xffff));
      }
      else
      {
        m_tmp16 = read_16((m_dtb << 16) | (m_acc & 0xffff));
      }
      setNZ_16(m_tmp16);
      m_acc &= 0xffff0000;
      m_acc |= m_tmp16;
      m_pc += 2;
      m_icount -= 3;
      break;

    // ASRW A, R0
    case 0x0e:
      m_tmp8 = read_rX(0);
      if (m_tmp8 == 0)
      {
        // docs don't say if N is cleared in this case or not
        m_ps &= ~(F_C|F_T);
        m_ps |= F_Z;
        m_pc += 2;
        m_icount -= 6;
      }
      else
      {
        m_icount -= 5;
        m_tmp16 = m_acc & 0xffff;
        for (uint8_t count = 0; count < m_tmp8; count++)
        {
          // T is set if either carry or T are set beforehand
          if ((m_ps & F_C) || (m_ps & F_T))
          {
            m_ps |= F_T;
          }
          // C becomes the previous LSB
          m_ps &= ~F_C;
          if (m_tmp16 & 1)
          {
            m_ps |= F_C;
          }

          if (m_tmp16 & 0x8000)
          {
            m_tmp16 >>= 1;
            m_tmp16 |= 0x8000;
          }
          else
          {
            m_tmp16 >>= 1;
            m_tmp16 &= ~0x8000;
          }
          setNZ_16(m_tmp16);
          m_icount--;    // 1 additional cycle per iteration
        }

        m_acc &= 0xffff0000;
        m_acc |= m_tmp16;
        m_pc += 2;
      }
      break;

    // LSRW A, R0
    case 0x0f:
      m_tmp8 = read_rX(0);
      if (m_tmp8 == 0)
      {
        // docs don't say if N is cleared in this case or not
        m_ps &= ~(F_C | F_T);
        m_ps |= F_Z;
        m_pc += 2;
        m_icount -= 6;
      }
      else
      {
        m_icount -= 5;
        m_tmp16 = m_acc & 0xffff;
        for (uint8_t count = 0; count < m_tmp8; count++)
        {
          // T is set if either carry or T are set beforehand
          if ((m_ps & F_C) || (m_ps & F_T))
          {
            m_ps |= F_T;
          }
          // C becomes the previous LSB
          m_ps &= ~F_C;
          if (m_tmp16 & 1)
          {
            m_ps |= F_C;
          }

          m_tmp16 >>= 1;
          setNZ_16(m_tmp16);
          m_icount--;    // 1 additional cycle per iteration
        }

        m_acc &= 0xffff0000;
        m_acc |= m_tmp16;
        m_pc += 2;
      }
      break;

    // MOV DTB, A
    case 0x10:
      m_dtb = m_acc & 0xff;
      m_pc += 2;
      m_icount -= 1;
      break;

    // MOV ADB, A
    case 0x11:
      m_adb = m_acc & 0xff;
      m_pc += 2;
      m_icount -= 1;
      break;

    // MOV SSB, A
    case 0x12:
      m_ssb = m_acc & 0xff;
      m_pc += 2;
      m_icount -= 1;
      break;

    // MOV USB, A
    case 0x13:
      m_usb = m_acc & 0xff;
      m_pc += 2;
      m_icount -= 1;
      break;

    // MOV DPR, A
    case 0x14:
      m_dpr = m_acc & 0xff;
      m_pc += 2;
      m_icount -= 1;
      break;

    // MOV @AL, AH
    case 0x15:
      if (m_prefix_valid)
      {
        m_prefix_valid = false;
        write_8((m_prefix << 16) | (m_acc & 0xffff), (m_acc >> 16) & 0xff);
      }
      else
      {
        write_8((m_dtb << 16) | (m_acc & 0xffff), (m_acc >> 16) & 0xff);
      }
      m_pc += 2;
      m_icount -= 3;
      break;

    // MOVX A, @A
    case 0x16:
      if (m_prefix_valid)
      {
        m_prefix_valid = false;
        m_tmp8 = read_8((m_prefix << 16) | (m_acc & 0xffff));
      }
      else
      {
        m_tmp8 = read_8((m_dtb << 16) | (m_acc & 0xffff));
      }
      setNZ_8(m_tmp8);
      m_acc &= 0xffff0000;
      m_acc |= m_tmp8;
      if (m_acc & 0x80)
      {
        m_acc |= 0xff00;
      }
      m_pc += 2;
      m_icount -= 3;
      break;

    // LSLL A, R0
    case 0x1c:
      m_tmp8 = read_rX(0);
      m_icount -= 6;  // 6 cycles base
      if (m_tmp8 == 0)
      {
        m_ps &= ~F_C;
      }
      else
      {
        for (uint8_t count = 0; count < m_tmp8; count++)
        {
          m_ps &= ~F_C;
          m_ps |= (m_acc & 0x80000000) ? F_C : 0;
          m_acc <<= 1;
          m_icount--;    // 1 additional cycle per iteration
        }
        setNZ_32(m_acc);
      }
      m_pc += 2;
      break;

    // ASRL A, R0
    case 0x1e:
      m_tmp8 = read_rX(0);
      m_icount -= 6;  // 6 cycles base
      if (m_tmp8 == 0)
      {
        m_ps &= ~(F_C | F_T);
        m_ps |= F_Z;
      }
      else
      {
        for (uint8_t count = 0; count < m_tmp8; count++)
        {
          // T is set if either carry or T are set beforehand
          if ((m_ps & F_C) || (m_ps & F_T))
          {
            m_ps |= F_T;
          }
          // C becomes the previous LSB
          m_ps &= ~F_C;
          m_ps |= (m_acc & 1) ? F_C : 0;

          if (m_acc & 0x80000000)
          {
            m_acc >>= 1;
            m_acc |= 0x80000000;
          }
          else
          {
            m_acc >>= 1;
            m_acc &= ~0x80000000;
          }
          setNZ_32(m_acc);
          m_icount--;    // 1 additional cycle per iteration
        }
      }
      m_pc += 2;
      break;

    // LSRL A, R0
    case 0x1f:
      m_tmp8 = read_rX(0);
      m_icount -= 6;  // 6 cycles base
      if (m_tmp8 == 0)
      {
        m_ps &= ~(F_C | F_T);
        m_ps |= F_Z;
      }
      else
      {
        for (uint8_t count = 0; count < m_tmp8; count++)
        {
          // T is set if either carry or T are set beforehand
          if ((m_ps & F_C) || (m_ps & F_T))
          {
            m_ps |= F_T;
          }
          // C becomes the previous LSB
          m_ps &= ~F_C;
          m_ps |= (m_acc & 1) ? F_C : 0;

          m_acc >>= 1;
          setNZ_32(m_acc);
          m_icount--;    // 1 additional cycle per iteration
        }
      }
      m_pc += 2;
      break;

    // MOVX A, @RLx + disp8
    case 0x20: case 0x22: case 0x24: case 0x26:
      m_tmp8 = read_8((m_pcb << 16) | (m_pc + 2));
      m_tmpea = read_rlX((operand >> 1) & 0x3) + int8_t(m_tmp8);
      m_acc <<= 16;
      m_acc |= read_8(m_tmpea);
      if (m_acc & 0x80)
      {
        m_acc |= 0xff00;
      }
      setNZ_8(m_acc & 0xff);
      m_pc += 3;
      m_icount -= 10;
      break;

    // LSL A, R0
    case 0x2c:
      m_tmp8 = read_rX(0);
      if (m_tmp8 == 0)
      {
        m_icount -= 6;
      }
      else
      {
        m_tmp8aux = m_acc & 0xff;
        for (uint8_t count = 0; count < m_tmp8; count++)
        {
          m_ps &= ~F_C;
          m_ps |= (m_tmp8aux & 0x80) ? F_C : 0;
          m_tmp8aux <<= 1;
          m_icount -= 5;
        }
        setNZ_8(m_tmp8aux);
        m_acc &= 0xffffff00;
        m_acc |= m_tmp8aux;
      }
      m_pc += 2;
      break;

    // NRML A, R0
    case 0x2d:
      m_tmp8 = 0;
      if (m_acc != 0)
      {
        while (!(m_acc & 0x80000000))
        {
          m_acc <<= 1;
          m_tmp8++;
          m_icount--;    // 1 additional cycle per iteration
        }
        m_ps &= ~(F_Z);
        m_icount -= 6;
      }
      else
      {
        m_ps |= F_Z;
        m_icount -= 4;
      }
      write_rX(0, m_tmp8);
      m_pc += 2;
      break;

    // LSR A, R0
    case 0x2f:
      m_tmp8 = read_rX(0);
      if (m_tmp8 == 0)
      {
        // docs don't say if N is cleared in this case or not
        m_ps &= ~(F_C|F_T);
        m_ps |= F_Z;
        m_pc += 2;
        m_icount -= 6;
      }
      else
      {
        m_icount -= 5;
        m_tmp8aux = m_acc & 0xff;
        for (uint8_t count = 0; count < m_tmp8; count++)
        {
          // T is set if either carry or T are set beforehand
          if ((m_ps & F_C) || (m_ps & F_T))
          {
            m_ps |= F_T;
          }
          // C becomes the previous LSB
          m_ps &= ~F_C;
          if (m_tmp8aux & 1)
          {
            m_ps |= F_C;
          }

          m_tmp8aux >>= 1;
          setNZ_8(m_tmp8aux);
          m_icount--;    // 1 additional cycle per iteration
        }

        m_acc &= 0xffffff00;
        m_acc |= m_tmp8aux;
        m_pc += 2;
      }
      break;

    // MOV @RLx + disp8, A
    case 0x30: case 0x32: case 0x34: case 0x36:
      m_tmp8 = read_8((m_pcb << 16) | (m_pc + 2));
      m_tmpea = read_rlX((operand >> 1) & 0x3) + int8_t(m_tmp8);
      write_8(m_tmpea, m_acc & 0xff);
      setNZ_8(m_acc & 0xff);
      m_pc += 3;
      m_icount -= 10;
      break;

    // MOVW @RLx + disp8, A
    case 0x38: case 0x3a: case 0x3c: case 0x3e:
      m_tmp8 = read_8((m_pcb << 16) | (m_pc + 2));
      m_tmpea = read_rlX((operand >> 1) & 0x3) + int8_t(m_tmp8);
      write_16(m_tmpea, m_acc & 0xffff);
      setNZ_16(m_acc & 0xffff);
      m_pc += 3;
      m_icount -= 10;
      break;

    // MOV A, @RLx + disp8
    case 0x40: case 0x42: case 0x44: case 0x46:
      m_tmp8 = read_8((m_pcb << 16) | (m_pc + 2));
      m_tmpea = read_rlX((operand >> 1) & 0x3) + int8_t(m_tmp8);
      m_acc <<= 16;
      m_acc |= read_8(m_tmpea);
      setNZ_8(m_acc & 0xff);
      m_pc += 3;
      m_icount -= 10;
      break;

    // MOVW A, @RLx + disp8
    case 0x48: case 0x4a: case 0x4c: case 0x4e:
      m_tmp8 = read_8((m_pcb << 16) | (m_pc + 2));
      m_tmpea = read_rlX((operand >> 1) & 0x3) + int8_t(m_tmp8);
      m_acc <<= 16;
      m_acc |= read_16(m_tmpea);
      setNZ_16(m_acc & 0xffff);
      m_pc += 3;
      m_icount -= 10;
      break;

    default:
      Unknown(operand);
      break;
  }
}

void CF2MC16::opcodes_ea70(uint8_t operand)
{
  switch (operand)
  {
    // ADDL A, RLx
    case 0x00: case 0x01: case 0x02: case 0x03: case 0x04: case 0x05: case 0x06: case 0x07:
      m_acc = doADD_32(m_acc, read_rlX((operand >> 1) & 3));
      m_pc += 2;
      m_icount -= 6;
      break;

    // ADDL A, @RWx + disp8
    case 0x10: case 0x11: case 0x12: case 0x13: case 0x14: case 0x15: case 0x16: case 0x17:
      m_tmp8 = read_8((m_pcb << 16) | (m_pc + 2));
      m_tmp16 = read_rwX(operand & 7) + int8_t(m_tmp8);
      m_tmpea = getRWbank(operand & 7, m_tmp16);
      m_tmp32 = read_32(m_tmpea);
      m_acc = doADD_32(m_acc, m_tmp32);
      m_pc += 3;
      m_icount -= 9;
      break;

    // ADDL A, @RWx + disp16
    case 0x18: case 0x19: case 0x1a: case 0x1b:
      m_tmp16 = read_16((m_pcb << 16) | (m_pc + 2));
      m_tmp16 = read_rwX(operand & 3) + int16_t(m_tmp16);
      m_tmpea = getRWbank(operand & 3, m_tmp16);
      m_tmp32 = read_32(m_tmpea);
      m_acc = doADD_32(m_acc, m_tmp32);
      m_pc += 4;
      m_icount -= 9;
      break;

    // ADDL A, addr16
    case 0x1f:
      m_tmpea = read_16((m_pcb << 16) | (m_pc + 2));
      if (m_prefix_valid)
      {
        m_prefix_valid = false;
        m_tmpea |= (m_prefix << 16);
      }
      else
      {
        m_tmpea |= (m_dtb << 16);
      }
      m_acc = doADD_32(m_acc, read_32(m_tmpea));
      m_pc += 4;
      m_icount -= 8;
      break;

    // SUBL A, RLx
    case 0x20: case 0x21: case 0x22: case 0x23: case 0x24: case 0x25: case 0x26: case 0x27:
      m_acc = doSUB_32(m_acc, read_rlX((operand >> 1) & 3));
      m_pc += 2;
      m_icount -= 6;
      break;

    // SUBL A, @RWx + disp8
    case 0x30: case 0x31: case 0x32: case 0x33: case 0x34: case 0x35: case 0x36: case 0x37:
      m_tmp8 = read_8((m_pcb << 16) | (m_pc + 2));
      m_tmp16 = read_rwX(operand & 7) + int8_t(m_tmp8);
      m_tmpea = getRWbank(operand & 7, m_tmp16);
      m_tmp32 = read_32(m_tmpea);
      m_acc = doSUB_32(m_acc, m_tmp32);
      m_pc += 3;
      m_icount -= 9;
      break;

    // SUBL A, @RWx + disp16
    case 0x38: case 0x39: case 0x3a: case 0x3b:
      m_tmp16 = read_16((m_pcb << 16) | (m_pc + 2));
      m_tmp16 = read_rwX(operand & 3) + int16_t(m_tmp16);
      m_tmpea = getRWbank(operand & 3, m_tmp16);
      m_tmp32 = read_32(m_tmpea);
      m_acc = doSUB_32(m_acc, m_tmp32);
      m_pc += 4;
      m_icount -= 9;
      break;

    // SUBL A, addr16
    case 0x3f:
      m_tmpea = read_16((m_pcb << 16) | (m_pc + 2));
      if (m_prefix_valid)
      {
        m_prefix_valid = false;
        m_tmpea |= (m_prefix << 16);
      }
      else
      {
        m_tmpea |= (m_dtb << 16);
      }
      m_acc = doSUB_32(m_acc, read_32(m_tmpea));
      m_pc += 4;
      m_icount -= 8;
      break;

    // CWBNE RWx, #imm16, disp8
    case 0x40: case 0x41: case 0x42: case 0x43: case 0x44: case 0x45: case 0x46: case 0x47:
      m_tmp16 = read_16((m_pcb << 16) | (m_pc + 2));
      m_tmp8 = read_8((m_pcb << 16) | (m_pc + 4));
      doCMP_16(read_rwX(operand & 7), m_tmp16);
      if (m_ps & F_Z)
      {
        m_pc += 5;
        m_icount -= 7;
      }
      else
      {
        m_pc = m_pc + 5 + int8_t(m_tmp8);
        m_icount -= 8;
      }
      break;

    // CMPL A, RLx
    case 0x60: case 0x61: case 0x62: case 0x63: case 0x64: case 0x65: case 0x66: case 0x67:
      doCMP_32(m_acc, read_rlX((operand >> 1) & 3));
      m_pc += 2;
      m_icount -= 6;
      break;

    // CMPL A, @RWx + disp8
    case 0x70: case 0x71: case 0x72: case 0x73: case 0x74: case 0x75: case 0x76: case 0x77:
      m_tmp8 = read_8((m_pcb << 16) | (m_pc + 2));
      m_tmp16 = read_rwX(operand & 7) + int8_t(m_tmp8);
      m_tmpea = getRWbank(operand & 7, m_tmp16);
      m_tmp32 = read_32(m_tmpea);
      doCMP_32(m_acc, m_tmp32);
      m_pc += 3;
      m_icount -= 9;
      break;

    // CMPL A, @RWx + disp16
    case 0x78: case 0x79: case 0x7a: case 0x7b:
      m_tmp16 = read_16((m_pcb << 16) | (m_pc + 2));
      m_tmp16 = read_rwX(operand & 3) + int16_t(m_tmp16);
      m_tmpea = getRWbank(operand & 3, m_tmp16);
      m_tmp32 = read_32(m_tmpea);
      doCMP_32(m_acc, m_tmp32);
      m_pc += 4;
      m_icount -= 9;
      break;

    // CMPL A, addr16
    case 0x7f:
      m_tmpea = read_16((m_pcb << 16) | (m_pc + 2));
      if (m_prefix_valid)
      {
        m_prefix_valid = false;
        m_tmpea |= (m_prefix << 16);
      }
      else
      {
        m_tmpea |= (m_dtb << 16);
      }
      doCMP_32(m_acc, read_32(m_tmpea));
      m_pc += 4;
      m_icount -= 8;
      break;

    // ANDL A, RLx
    case 0x80: case 0x81: case 0x82: case 0x83: case 0x84: case 0x85: case 0x86: case 0x87:
      m_tmp32 = read_rlX((operand >> 1) & 3);
      m_acc &= m_tmp32;
      setNZ_32(m_acc);
      m_ps &= ~F_V;
      m_pc += 2;
      m_icount -= 6;
      break;

    // ANDL A, @RWx + disp8
    case 0x90: case 0x91: case 0x92: case 0x93: case 0x94: case 0x95: case 0x96: case 0x97:
      m_tmp8 = read_8((m_pcb << 16) | (m_pc + 2));
      m_tmp16 = read_rwX(operand & 7) + int8_t(m_tmp8);
      m_tmpea = getRWbank(operand & 7, m_tmp16);
      m_tmp32 = read_32(m_tmpea);
      m_acc &= m_tmp32;
      setNZ_32(m_acc);
      m_ps &= ~F_V;
      m_pc += 3;
      m_icount -= 9;
      break;

    // ORL A, RLx
    case 0xa0: case 0xa1: case 0xa2: case 0xa3: case 0xa4: case 0xa5: case 0xa6: case 0xa7:
      m_tmp32 = read_rlX((operand >> 1) & 3);
      m_acc |= m_tmp32;
      setNZ_32(m_acc);
      m_ps &= ~F_V;
      m_pc += 2;
      m_icount -= 6;
      break;

    // ORL A, @RWx + disp8
    case 0xb0: case 0xb1: case 0xb2: case 0xb3: case 0xb4: case 0xb5: case 0xb6: case 0xb7:
      m_tmp8 = read_8((m_pcb << 16) | (m_pc + 2));
      m_tmp16 = read_rwX(operand & 7) + int8_t(m_tmp8);
      m_tmpea = getRWbank(operand & 7, m_tmp16);
      m_tmp32 = read_32(m_tmpea);
      m_acc |= m_tmp32;
      setNZ_32(m_acc);
      m_ps &= ~F_V;
      m_pc += 3;
      m_icount -= 9;
      break;

    // XORL A, RLx
    case 0xc0: case 0xc1: case 0xc2: case 0xc3: case 0xc4: case 0xc5: case 0xc6: case 0xc7:
      m_tmp32 = read_rlX((operand >> 1) & 3);
      m_acc ^= m_tmp32;
      setNZ_32(m_acc);
      m_ps &= ~F_V;
      m_pc += 2;
      m_icount -= 6;
      break;

    // XORL A, @RWx + disp8
    case 0xd0: case 0xd1: case 0xd2: case 0xd3: case 0xd4: case 0xd5: case 0xd6: case 0xd7:
      m_tmp8 = read_8((m_pcb << 16) | (m_pc + 2));
      m_tmp16 = read_rwX(operand & 7) + int8_t(m_tmp8);
      m_tmpea = getRWbank(operand & 7, m_tmp16);
      m_tmp32 = read_32(m_tmpea);
      m_acc ^= m_tmp32;
      setNZ_32(m_acc);
      m_ps &= ~F_V;
      m_pc += 3;
      m_icount -= 9;
      break;

    // CBNE Rx, #imm8, disp8
    case 0xe0: case 0xe1: case 0xe2: case 0xe3: case 0xe4: case 0xe5: case 0xe6: case 0xe7:
      m_tmp8aux = read_8((m_pcb << 16) | (m_pc + 2));
      m_tmp8 = read_8((m_pcb << 16) | (m_pc + 3));
      doCMP_8(read_rX(operand & 7), m_tmp8aux);
      if (m_ps & F_Z)
      {
        m_pc += 4;
        m_icount -= 12;
      }
      else
      {
        m_pc = m_pc + 4 + int8_t(m_tmp8);
        m_icount -= 13;
      }
      break;

    default:
      Unknown(operand);
      break;
  }
}

void CF2MC16::opcodes_ea71(uint8_t operand)
{
  switch (operand)
  {
    // CALLP @RWx + disp8
    case 0x30: case 0x31: case 0x32: case 0x33: case 0x34: case 0x35: case 0x36: case 0x37:
      push_16(m_pcb);
      push_16(m_pc + 4);
      m_tmp8 = read_8((m_pcb << 16) | (m_pc + 2));
      m_tmp16 = read_rwX(operand & 7) + int8_t(m_tmp8);
      m_tmpea = getRWbank(operand & 7, m_tmp16);
      m_tmp32 = read_32(m_tmpea);
      m_pc = m_tmp32 & 0xffff;
      m_pcb = (m_tmp32 >> 16) & 0xff;
      m_icount -= 11;
      break;

    // INCL RLx
    case 0x40: case 0x41: case 0x42: case 0x43: case 0x44: case 0x45: case 0x46: case 0x47:
      m_tmp32 = doINC_32(read_rlX((operand >> 1) & 3));
      write_rlX((operand >> 1) & 3, m_tmp32);
      m_pc += 2;
      m_icount -= 7;
      break;

    // INCL @RWx + disp8
    case 0x50: case 0x51: case 0x52: case 0x53: case 0x54: case 0x55: case 0x56: case 0x57:
      m_tmp8 = read_8((m_pcb << 16) | (m_pc + 2));
      m_tmp16 = read_rwX(operand & 7) + int8_t(m_tmp8);
      m_tmpea = getRWbank(operand & 7, m_tmp16);
      m_rmw = true;
      m_tmp32 = doINC_32(read_32(m_tmpea));
      write_32(m_tmpea, m_tmp32);
      m_rmw = false;
      m_pc += 3;
      m_icount -= 11;
      break;

    // INCL @RWx + disp16
    case 0x58: case 0x59: case 0x5a: case 0x5b:
      m_tmp16 = read_16((m_pcb << 16) | (m_pc + 2));
      m_tmp16 = read_rwX(operand & 3) + int16_t(m_tmp16);
      m_tmpea = getRWbank(operand & 3, m_tmp16);
      m_rmw = true;
      m_tmp32 = doINC_32(read_32(m_tmpea));
      write_32(m_tmpea, m_tmp32);
      m_rmw = false;
      m_pc += 4;
      m_icount -= 11;
      break;

    // INCL @RWx + RW7
    case 0x5c: case 0x5d:
      m_tmp16 = read_rwX(operand & 1) + read_rwX(7);
      m_tmpea = getRWbank(operand & 1, m_tmp16);
      m_rmw = true;
      m_tmp32 = doINC_32(read_32(m_tmpea));
      write_32(m_tmpea, m_tmp32);
      m_rmw = false;
      m_pc += 2;
      m_icount -= 13;
      break;

    // INCL addr16
    case 0x5f:
      m_tmpea = read_16((m_pcb << 16) | (m_pc + 2));
      if (m_prefix_valid)
      {
        m_prefix_valid = false;
        m_tmpea |= (m_prefix << 16);
      }
      else
        m_tmpea |= (m_dtb << 16);
      m_rmw = true;
      m_tmp32 = doINC_32(read_32(m_tmpea));
      write_32(m_tmpea, m_tmp32);
      m_rmw = false;
      m_pc += 4;
      m_icount -= 10;
      break;

    // DECL RLx
    case 0x60: case 0x61: case 0x62: case 0x63: case 0x64: case 0x65: case 0x66: case 0x67:
      m_tmp32 = doDEC_32(read_rlX((operand >> 1) & 3));
      write_rlX((operand >> 1) & 3, m_tmp32);
      m_pc += 2;
      m_icount -= 7;
      break;

    // DECL @RWx + disp8
    case 0x70: case 0x71: case 0x72: case 0x73: case 0x74: case 0x75: case 0x76: case 0x77:
      m_tmp8 = read_8((m_pcb << 16) | (m_pc + 2));
      m_tmp16 = read_rwX(operand & 7) + int8_t(m_tmp8);
      m_tmpea = getRWbank(operand & 7, m_tmp16);
      m_rmw = true;
      m_tmp32 = doDEC_32(read_32(m_tmpea));
      write_32(m_tmpea, m_tmp32);
      m_rmw = false;
      m_pc += 3;
      m_icount -= 11;
      break;

    // DECL @RWx + disp16
    case 0x78: case 0x79: case 0x7a: case 0x7b:
      m_tmp16 = read_16((m_pcb << 16) | (m_pc + 2));
      m_tmp16 = read_rwX(operand & 3) + int16_t(m_tmp16);
      m_tmpea = getRWbank(operand & 3, m_tmp16);
      m_rmw = true;
      m_tmp32 = doDEC_32(read_32(m_tmpea));
      write_32(m_tmpea, m_tmp32);
      m_rmw = false;
      m_pc += 4;
      m_icount -= 11;
      break;

    // DECL @RWx + RW7
    case 0x7c: case 0x7d:
      m_tmp16 = read_rwX(operand & 1) + read_rwX(7);
      m_tmpea = getRWbank(operand & 1, m_tmp16);
      m_rmw = true;
      m_tmp32 = doDEC_32(read_32(m_tmpea));
      write_32(m_tmpea, m_tmp32);
      m_rmw = false;
      m_pc += 2;
      m_icount -= 13;
      break;

    // DECL addr16
    case 0x7f:
      m_tmpea = read_16((m_pcb << 16) | (m_pc + 2));
      if (m_prefix_valid)
      {
        m_prefix_valid = false;
        m_tmpea |= (m_prefix << 16);
      }
      else
        m_tmpea |= (m_dtb << 16);
      m_rmw = true;
      m_tmp32 = doDEC_32(read_32(m_tmpea));
      write_32(m_tmpea, m_tmp32);
      m_rmw = false;
      m_pc += 4;
      m_icount -= 10;
      break;

    // MOVL A, RLx
    case 0x80: case 0x81: case 0x82: case 0x83: case 0x84: case 0x85: case 0x86: case 0x87:
      m_acc = read_rlX((operand >> 1) & 3);
      setNZ_32(m_acc);
      m_pc += 2;
      m_icount -= 4;
      break;

    // MOVL A, @RWx + disp8
    case 0x90: case 0x91: case 0x92: case 0x93: case 0x94: case 0x95: case 0x96: case 0x97:
      m_tmp8 = read_8((m_pcb << 16) | (m_pc + 2));
      m_tmp16 = read_rwX(operand & 7) + int8_t(m_tmp8);
      m_tmpea = getRWbank(operand & 7, m_tmp16);
      m_acc = read_32(m_tmpea);
      setNZ_32(m_acc);
      m_pc += 3;
      m_icount -= 7;
      break;

    // MOVL A, @RWx + disp16
    case 0x98: case 0x99: case 0x9a: case 0x9b:
      m_tmp16 = read_16((m_pcb << 16) | (m_pc + 2));
      m_tmp16 = read_rwX(operand & 3) + int16_t(m_tmp16);
      m_tmpea = getRWbank(operand & 3, m_tmp16);
      m_acc = read_32(m_tmpea);
      setNZ_32(m_acc);
      m_pc += 4;
      m_icount -= 7;
      break;

    // MOVL A, @RWx + RW7
    case 0x9c: case 0x9d:
      m_tmp16 = read_rwX(operand & 1) + read_rwX(7);
      m_tmpea = getRWbank(operand & 1, m_tmp16);
      m_acc = read_32(m_tmpea);
      setNZ_32(m_acc);
      m_pc += 2;
      m_icount -= 9;
      break;

    // MOVL A, addr16
    case 0x9f:
      m_tmpea = read_16((m_pcb << 16) | (m_pc + 2));
      if (m_prefix_valid)
      {
        m_prefix_valid = false;
        m_tmpea |= (m_prefix << 16);
      }
      else
      {
        m_tmpea |= (m_dtb << 16);
      }
      m_acc = read_32(m_tmpea);
      setNZ_32(m_acc);
      m_pc += 4;
      m_icount -= 4;
      break;

    // MOVL RLx, A
    case 0xa0: case 0xa1: case 0xa2: case 0xa3: case 0xa4: case 0xa5: case 0xa6: case 0xa7:
      write_rlX((operand & 7) >> 1, m_acc);
      setNZ_32(m_acc);
      m_pc += 2;
      m_icount -= 4;
      break;

    // MOVL @RWx + disp8, A
    case 0xb0: case 0xb1: case 0xb2: case 0xb3: case 0xb4: case 0xb5: case 0xb6: case 0xb7:
      m_tmp8 = read_8((m_pcb << 16) | (m_pc + 2));
      m_tmp16 = read_rwX(operand & 7) + int8_t(m_tmp8);
      m_tmpea = getRWbank(operand & 7, m_tmp16);
      write_32(m_tmpea, m_acc);
      setNZ_32(m_acc);
      m_pc += 3;
      m_icount -= 7;
      break;

    // MOVL @RWx + disp16, A
    case 0xb8: case 0xb9: case 0xba: case 0xbb:
      m_tmp16 = read_16((m_pcb << 16) | (m_pc + 2));
      m_tmp16 = read_rwX(operand & 3) + int16_t(m_tmp16);
      m_tmpea = getRWbank(operand & 3, m_tmp16);
      write_32(m_tmpea, m_acc);
      setNZ_32(m_acc);
      m_pc += 4;
      m_icount -= 7;
      break;

    // MOVL @RWx + RW7, A
    case 0xbc: case 0xbd:
      m_tmp16 = read_rwX(operand & 1) + read_rwX(7);
      m_tmpea = getRWbank(operand & 1, m_tmp16);
      write_32(m_tmpea, m_acc);
      setNZ_32(m_acc);
      m_pc += 2;
      m_icount -= 9;
      break;

    // MOVL addr16, A
    case 0xbf:
      m_tmp16 = read_16((m_pcb << 16) | (m_pc + 2));
      if (m_prefix_valid)
      {
        m_prefix_valid = false;
        write_32((m_prefix << 16) | m_tmp16, m_acc);
      }
      else
      {
        write_32((m_dtb << 16) | m_tmp16, m_acc);
      }
      setNZ_32(m_acc);
      m_pc += 4;
      m_icount -= 5;
      break;

    // MOV @RWx, #imm8
    case 0xc8: case 0xc9: case 0xca: case 0xcb:
      m_tmp8 = read_8((m_pcb << 16) | (m_pc + 2));
      m_tmp16 = read_rwX(operand & 3);
      m_tmpea = getRWbank(operand & 3, m_tmp16);
      write_8(m_tmpea, m_tmp8);
      setNZ_8(m_tmp8);
      m_pc += 3;
      m_icount -= 6;
      break;

    // MOV @RWx+, #imm8
    case 0xcc: case 0xcd: case 0xce: case 0xcf:
      m_tmp8 = read_8((m_pcb << 16) | (m_pc + 2));
      m_tmp16 = read_rwX(operand & 3);
      write_rwX(operand & 3, m_tmp16 + 1);
      m_tmpea = getRWbank(operand & 3, m_tmp16);
      write_8(m_tmpea, m_tmp8);
      setNZ_8(m_tmp8);
      m_pc += 3;
      m_icount -= 8;
      break;

    // MOV @RWx + disp8, #imm8
    case 0xd0: case 0xd1: case 0xd2: case 0xd3: case 0xd4: case 0xd5: case 0xd6: case 0xd7:
      m_tmp8 = read_8((m_pcb << 16) | (m_pc + 2));
      m_tmp16 = read_8((m_pcb << 16) | (m_pc + 3));
      m_tmpea = read_rwX(operand & 7) + int8_t(m_tmp8);
      m_tmpea = getRWbank(operand & 7, m_tmpea);
      write_8(m_tmpea, m_tmp16 & 0xff);
      setNZ_8(m_tmp16 & 0xff);
      m_pc += 4;
      m_icount -= 6;
      break;

    // MOV @RWx + disp16, #imm8
    case 0xd8: case 0xd9: case 0xda: case 0xdb:
      m_tmp16 = read_16((m_pcb << 16) | (m_pc + 2));
      m_tmp16 = read_rwX(operand & 3) + int16_t(m_tmp16);
      m_tmpea = getRWbank(operand & 3, m_tmp16);
      m_tmp8 = read_8((m_pcb << 16) | (m_pc + 4));
      write_8(m_tmpea, m_tmp8);
      setNZ_8(m_tmp8);
      m_pc += 5;
      m_icount -= 6;
      break;

    // MOV @RWx + RW7, #imm8
    case 0xdc: case 0xdd:
      m_tmp8 = read_8((m_pcb << 16) | (m_pc + 2));
      m_tmp16 = read_rwX(operand & 1) + read_rwX(7);
      m_tmpea = getRWbank(operand & 1, m_tmp16);
      m_tmp8 = read_8((m_pcb << 16) | (m_pc + 2));
      write_8(m_tmpea, m_tmp8);
      setNZ_8(m_tmp8);
      m_pc += 3;
      m_icount -= 8;
      break;

    // MOV addr16, #imm8
    case 0xdf:
      m_tmp16 = read_16((m_pcb << 16) | (m_pc + 2));
      m_tmp8 = read_8((m_pcb << 16) | (m_pc + 4));
      if (m_prefix_valid)
      {
        m_prefix_valid = false;
        write_8((m_prefix << 16) | m_tmp16, m_tmp8);
      }
      else
      {
        write_8((m_dtb << 16) | m_tmp16, m_tmp8);
      }
      setNZ_8(m_tmp8);
      m_pc += 5;
      m_icount -= 5;
      break;

    // MOVEA A, @RWx + disp8
    case 0xf0: case 0xf1: case 0xf2: case 0xf3: case 0xf4: case 0xf5: case 0xf6: case 0xf7:
      m_tmp8 = read_8((m_pcb << 16) | (m_pc + 2));
      m_tmp16 = read_rwX(operand & 7) + int8_t(m_tmp8);
      m_acc <<= 16;
      m_acc |= m_tmp16;
      m_pc += 3;
      m_icount -= 3;
      break;

    // MOVEA A, @RWx + disp16
    case 0xf8: case 0xf9: case 0xfa: case 0xfb:
      m_tmp16 = read_16((m_pcb << 16) | (m_pc + 2));
      m_tmp16 = read_rwX(operand & 3) + int16_t(m_tmp16);
      m_acc <<= 16;
      m_acc |= m_tmp16;
      m_pc += 4;
      m_icount -= 3;
      break;

    // MOVEA A, @RWx + RW7
    case 0xfc: case 0xfd:
      m_tmp16 = read_rwX(operand & 1) + read_rwX(7);
      m_acc <<= 16;
      m_acc |= m_tmp16;
      m_pc += 2;
      m_icount -= 5;
      break;

    default:
      Unknown(operand);
      break;
  }
}

void CF2MC16::opcodes_ea72(uint8_t operand)
{
  switch (operand)
  {
    // ROLC Rx
    case 0x00: case 0x01: case 0x02: case 0x03: case 0x04: case 0x05: case 0x06: case 0x07:
      m_shifted_carry = (m_ps & F_C) ? 1 : 0;
      m_tmp8 = read_rX(operand & 7);
      m_ps &= ~F_C;
      if (m_tmp8 & 0x80)
      {
        m_ps |= F_C;
      }
      m_tmp8 <<= 1;
      m_tmp8 |= m_shifted_carry;
      write_rX(operand & 7, m_tmp8);
      setNZ_8(m_tmp8);
      m_pc += 2;
      m_icount -= 3;
      break;

    // RORC Rx
    case 0x20: case 0x21: case 0x22: case 0x23: case 0x24: case 0x25: case 0x26: case 0x27:
      m_shifted_carry = (m_ps & F_C) ? 1 : 0;
      m_tmp8 = read_rX(operand & 7);
      m_ps &= ~F_C;
      if (m_tmp8 & 1)
      {
        m_ps |= F_C;
      }
      m_tmp8 >>= 1;
      m_tmp8 |= m_shifted_carry ? 0x80 : 0;
      write_rX(operand & 7, m_tmp8);
      setNZ_8(m_tmp8);
      m_pc += 2;
      m_icount -= 3;
      break;

    // INC Rx
    case 0x40: case 0x41: case 0x42: case 0x43: case 0x44: case 0x45: case 0x46: case 0x47:
      m_tmp8 = doINC_8(read_rX(operand & 7));
      write_rX(operand & 7, m_tmp8);
      m_pc += 2;
      m_icount -= 3;
      break;

    // INC @RWx
    case 0x48: case 0x49: case 0x4a: case 0x4b:
      m_tmp16 = read_rwX(operand & 3);
      m_tmpea = getRWbank(operand & 3, m_tmp16);
      m_rmw = true;
      m_tmp8 = doINC_8(read_8(m_tmpea));
      write_8(m_tmpea, m_tmp8);
      m_rmw = false;
      m_pc += 2;
      m_icount -= 7;
      break;

    // INC @RWx + disp8
    case 0x50: case 0x51: case 0x52: case 0x53: case 0x54: case 0x55: case 0x56: case 0x57:
      m_tmp8 = read_8((m_pcb << 16) | (m_pc + 2));
      m_tmp16 = read_rwX(operand & 7) + int8_t(m_tmp8);
      m_tmpea = getRWbank(operand & 7, m_tmp16);
      m_rmw = true;
      m_tmp8 = doINC_8(read_8(m_tmpea));
      write_8(m_tmpea, m_tmp8);
      m_rmw = false;
      m_pc += 3;
      m_icount -= 7;
      break;

    // INC @RWx + disp16
    case 0x58: case 0x59: case 0x5a: case 0x5b:
      m_tmp16 = read_16((m_pcb << 16) | (m_pc + 2));
      m_tmp16 = read_rwX(operand & 3) + int16_t(m_tmp16);
      m_tmpea = getRWbank(operand & 3, m_tmp16);
      m_rmw = true;
      m_tmp8 = doINC_8(read_8(m_tmpea));
      write_8(m_tmpea, m_tmp8);
      m_rmw = false;
      m_pc += 4;
      m_icount -= 7;
      break;

    // INC @RWx + RW7
    case 0x5c: case 0x5d:
      m_tmp16 = read_rwX(operand & 1) + read_rwX(7);
      m_tmpea = getRWbank(operand & 1, m_tmp16);
      m_rmw = true;
      m_tmp8 = doINC_8(read_8(m_tmpea));
      write_8(m_tmpea, m_tmp8);
      m_rmw = false;
      m_pc += 2;
      m_icount -= 9;
      break;

    // INC addr16
    case 0x5f:
      m_tmpea = read_16((m_pcb << 16) | (m_pc + 2));
      if (m_prefix_valid)
      {
        m_prefix_valid = false;
        m_tmpea |= (m_prefix << 16);
      }
      else
      {
        m_tmpea |= (m_dtb << 16);
      }
      m_rmw = true;
      m_tmp8 = doINC_8(read_8(m_tmpea));
      write_8(m_tmpea, m_tmp8);
      m_rmw = false;
      m_pc += 4;
      m_icount -= 5;
      break;

    // DEC Rx
    case 0x60: case 0x61: case 0x62: case 0x63: case 0x64: case 0x65: case 0x66: case 0x67:
      m_tmp8 = doDEC_8(read_rX(operand & 7));
      write_rX(operand & 7, m_tmp8);
      m_pc += 2;
      m_icount -= 3;
      break;

    // DEC @RWx
    case 0x68: case 0x69: case 0x6a: case 0x6b:
      m_tmp16 = read_rwX(operand & 3);
      m_tmpea = getRWbank(operand & 3, m_tmp16);
      m_rmw = true;
      m_tmp8 = doDEC_8(read_8(m_tmpea));
      write_8(m_tmpea, m_tmp8);
      m_rmw = false;
      m_pc += 2;
      m_icount -= 7;
      break;

    // DEC @RWx + disp8
    case 0x70: case 0x71: case 0x72: case 0x73: case 0x74: case 0x75: case 0x76: case 0x77:
      m_tmp8 = read_8((m_pcb << 16) | (m_pc + 2));
      m_tmp16 = read_rwX(operand & 7) + int8_t(m_tmp8);
      m_tmpea = getRWbank(operand & 7, m_tmp16);
      m_rmw = true;
      m_tmp8 = doDEC_8(read_8(m_tmpea));
      write_8(m_tmpea, m_tmp8);
      m_rmw = false;
      m_pc += 3;
      m_icount -= 7;
      break;

    // DEC @RWx + disp16
    case 0x78: case 0x79: case 0x7a: case 0x7b:
      m_tmp16 = read_16((m_pcb << 16) | (m_pc + 2));
      m_tmp16 = read_rwX(operand & 3) + int16_t(m_tmp16);
      m_tmpea = getRWbank(operand & 3, m_tmp16);
      m_rmw = true;
      m_tmp8 = doDEC_8(read_8(m_tmpea));
      write_8(m_tmpea, m_tmp8);
      m_rmw = false;
      m_pc += 4;
      m_icount -= 7;
      break;

    // DEC @RWx + RW7
    case 0x7c: case 0x7d:
      m_tmp16 = read_rwX(operand & 1) + read_rwX(7);
      m_tmpea = getRWbank(operand & 1, m_tmp16);
      m_rmw = true;
      m_tmp8 = doDEC_8(read_8(m_tmpea));
      write_8(m_tmpea, m_tmp8);
      m_rmw = false;
      m_pc += 2;
      m_icount -= 9;
      break;

    // DEC addr16
    case 0x7f:
      m_tmpea = read_16((m_pcb << 16) | (m_pc + 2));
      if (m_prefix_valid)
      {
        m_prefix_valid = false;
        m_tmpea |= (m_prefix << 16);
      }
      else
      {
        m_tmpea |= (m_dtb << 16);
      }
      m_rmw = true;
      m_tmp8 = doDEC_8(read_8(m_tmpea));
      write_8(m_tmpea, m_tmp8);
      m_rmw = false;
      m_pc += 4;
      m_icount -= 6;
      break;

    // MOV A, @RWx
    case 0x88: case 0x89: case 0x8a: case 0x8b:
      m_tmp16 = read_rwX(operand & 3);
      m_tmpea = getRWbank(operand & 3, m_tmp16);
      m_acc <<= 16;
      m_acc |= read_8(m_tmpea);
      setNZ_8(m_acc & 0xff);
      m_pc += 2;
      m_icount -= 5;
      break;

    // MOV A, @RWx+
    case 0x8c: case 0x8d: case 0x8e: case 0x8f:
      m_tmp16 = read_rwX(operand & 3);
      write_rwX(operand & 3, m_tmp16 + 1);
      m_tmpea = getRWbank(operand & 3, m_tmp16);
      m_acc <<= 16;
      m_acc |= read_8(m_tmpea);
      setNZ_8(m_acc & 0xff);
      m_pc += 2;
      m_icount -= 7;
      break;

    // MOV @RWx, A
    case 0xa8: case 0xa9: case 0xaa: case 0xab:
      m_tmp16 = read_rwX(operand & 3);
      m_tmpea = getRWbank(operand & 3, m_tmp16);
      write_8(m_tmpea, m_acc & 0xff);
      setNZ_8(m_acc & 0xff);
      m_pc += 2;
      m_icount -= 5;
      break;

    // MOV @RWx+, A
    case 0xac: case 0xad: case 0xae: case 0xaf:
      m_tmp16 = read_rwX(operand & 3);
      write_rwX(operand & 3, m_tmp16 + 1);
      m_tmpea = getRWbank(operand & 3, m_tmp16);
      write_8(m_tmpea, m_acc & 0xff);
      setNZ_8(m_acc & 0xff);
      m_pc += 2;
      m_icount -= 7;
      break;

    // MOV A, @RWx + disp8
    case 0x90: case 0x91: case 0x92: case 0x93: case 0x94: case 0x95: case 0x96: case 0x97:
      m_tmp8 = read_8((m_pcb << 16) | (m_pc + 2));
      m_tmp16 = read_rwX(operand & 7) + int8_t(m_tmp8);
      m_tmpea = getRWbank(operand & 7, m_tmp16);
      m_acc <<= 16;
      m_acc |= read_8(m_tmpea);
      setNZ_8(m_acc & 0xff);
      m_pc += 3;
      m_icount -= 5;
      break;

    // MOV A, @RWx + disp16
    case 0x98: case 0x99: case 0x9a: case 0x9b:
      m_tmp16 = read_16((m_pcb << 16) | (m_pc + 2));
      m_tmp16 = read_rwX(operand & 3) + int16_t(m_tmp16);
      m_tmpea = getRWbank(operand & 3, m_tmp16);
      m_acc <<= 16;
      m_acc |= read_8(m_tmpea);
      setNZ_8(m_acc & 0xff);
      m_pc += 4;
      m_icount -= 5;
      break;

    // MOV A, @RWx + RW7
    case 0x9c: case 0x9d:
      m_tmp16 = read_rwX(operand & 1) + read_rwX(7);
      m_tmpea = getRWbank(operand & 1, m_tmp16);
      m_acc <<= 16;
      m_acc |= read_8(m_tmpea);
      setNZ_8(m_acc & 0xff);
      m_pc += 2;
      m_icount -= 7;
      break;

    // MOV @RWx + disp8, A
    case 0xb0: case 0xb1: case 0xb2: case 0xb3: case 0xb4: case 0xb5: case 0xb6: case 0xb7:
      m_tmp8 = read_8((m_pcb << 16) | (m_pc + 2));
      m_tmp16 = read_rwX(operand & 7) + int8_t(m_tmp8);
      m_tmpea = getRWbank(operand & 7, m_tmp16);
      write_8(m_tmpea, m_acc & 0xff);
      setNZ_8(m_acc & 0xff);
      m_pc += 3;
      m_icount -= 5;
      break;

    // MOV @RWx + disp16, A
    case 0xb8: case 0xb9: case 0xba: case 0xbb:
      m_tmp16 = read_16((m_pcb << 16) | (m_pc + 2));
      m_tmp16 = read_rwX(operand & 3) + int16_t(m_tmp16);
      m_tmpea = getRWbank(operand & 3, m_tmp16);
      write_8(m_tmpea, m_acc & 0xff);
      setNZ_8(m_acc & 0xff);
      m_pc += 4;
      m_icount -= 5;
      break;

    // MOV @RWx + RW7, A
    case 0xbc: case 0xbd:
      m_tmp16 = read_rwX(operand & 1) + read_rwX(7);
      m_tmpea = getRWbank(operand & 1, m_tmp16);
      write_8(m_tmpea, m_acc & 0xff);
      setNZ_8(m_acc & 0xff);
      m_pc += 2;
      m_icount -= 7;
      break;

    // MOVX A, @RWx
    case 0xc8: case 0xc9: case 0xca: case 0xcb:
      m_tmp16 = read_rwX(operand & 3);
      m_tmpea = getRWbank(operand & 3, m_tmp16);
      m_acc <<= 16;
      m_acc |= read_8(m_tmpea);
      if (m_acc & 0x80)
      {
        m_acc |= 0xff00;
      }
      setNZ_8(m_acc & 0xff);
      m_pc += 2;
      m_icount -= 5;
      break;

    // MOVX A, @RWx + disp8
    case 0xd0: case 0xd1: case 0xd2: case 0xd3: case 0xd4: case 0xd5: case 0xd6: case 0xd7:
      m_tmp8 = read_8((m_pcb << 16) | (m_pc + 2));
      m_tmp16 = read_rwX(operand & 7) + int8_t(m_tmp8);
      m_tmpea = getRWbank(operand & 7, m_tmp16);
      m_acc <<= 16;
      m_acc |= read_8(m_tmpea);
      if (m_acc & 0x80)
      {
        m_acc |= 0xff00;
      }
      setNZ_8(m_acc & 0xff);
      m_pc += 3;
      m_icount -= 5;
      break;

    // MOVX A, @RWx + disp16
    case 0xd8: case 0xd9: case 0xda: case 0xdb:
      m_tmp16 = read_16((m_pcb << 16) | (m_pc + 2));
      m_tmp16 = read_rwX(operand & 3) + int16_t(m_tmp16);
      m_tmpea = getRWbank(operand & 3, m_tmp16);
      m_acc <<= 16;
      m_acc |= read_8(m_tmpea);
      if (m_acc & 0x80)
      {
        m_acc |= 0xff00;
      }
      setNZ_8(m_acc & 0xff);
      m_pc += 4;
      m_icount -= 5;
      break;

    // MOVX A, @RWx + RW7
    case 0xdc: case 0xdd:
      m_tmp16 = read_rwX(operand & 1) + read_rwX(7);
      m_tmpea = getRWbank(operand & 1, m_tmp16);
      m_acc <<= 16;
      m_acc |= read_8(m_tmpea);
      if (m_acc & 0x80)
      {
        m_acc |= 0xff00;
      }
      setNZ_8(m_acc & 0xff);
      m_pc += 2;
      m_icount -= 7;
      break;

    default:
      Unknown(operand);
      break;
  }
}

void CF2MC16::opcodes_ea73(uint8_t operand)
{
  switch (operand)
  {
    // INCW RWx
    case 0x40: case 0x41: case 0x42: case 0x43: case 0x44: case 0x45: case 0x46: case 0x47:
      m_tmp16 = doINC_16(read_rwX(operand & 7));
      write_rwX(operand & 7, m_tmp16);
      m_pc += 2;
      m_icount -= 3;
      break;

    // INCW @RWx
    case 0x48: case 0x49: case 0x4a: case 0x4b:
      m_tmp16 = read_rwX(operand & 3);
      m_tmpea = getRWbank(operand & 3, m_tmp16);
      m_rmw = true;
      m_tmp16 = doINC_16(read_16(m_tmpea));
      write_16(m_tmpea, m_tmp16);
      m_rmw = false;
      m_pc += 2;
      m_icount -= 5;
      break;

    // INCW @RWx + disp8
    case 0x50: case 0x51: case 0x52: case 0x53: case 0x54: case 0x55: case 0x56: case 0x57:
      m_tmp8 = read_8((m_pcb << 16) | (m_pc + 2));
      m_tmp16 = read_rwX(operand & 7) + int8_t(m_tmp8);
      m_tmpea = getRWbank(operand & 7, m_tmp16);
      m_rmw = true;
      m_tmp16 = doINC_16(read_16(m_tmpea));
      write_16(m_tmpea, m_tmp16);
      m_rmw = false;
      m_pc += 3;
      m_icount -= 5;
      break;

    // INCW @RWx + disp16
    case 0x58: case 0x59: case 0x5a: case 0x5b:
      m_tmp16 = read_16((m_pcb << 16) | (m_pc + 2));
      m_tmp16 = read_rwX(operand & 3) + int16_t(m_tmp16);
      m_tmpea = getRWbank(operand & 3, m_tmp16);
      m_rmw = true;
      m_tmp16 = doINC_16(read_16(m_tmpea));
      write_16(m_tmpea, m_tmp16);
      m_rmw = false;
      m_pc += 4;
      m_icount -= 5;
      break;

    // INCW addr16
    case 0x5f:
      m_tmpea = read_16((m_pcb << 16) | (m_pc + 2));
      if (m_prefix_valid)
      {
        m_prefix_valid = false;
        m_tmpea |= (m_prefix << 16);
      }
      else
      {
        m_tmpea |= (m_dtb << 16);
      }
      m_rmw = true;
      m_tmp16 = doINC_16(read_16(m_tmpea));
      write_16(m_tmpea, m_tmp16);
      m_rmw = false;
      m_pc += 4;
      m_icount -= 5;
      break;

    // DECW RWx
    case 0x60: case 0x61: case 0x62: case 0x63: case 0x64: case 0x65: case 0x66: case 0x67:
      m_tmp16 = doDEC_16(read_rwX(operand & 7));
      write_rwX(operand & 7, m_tmp16);
      m_pc += 2;
      m_icount -= 3;
      break;

    // DECW @RWx
    case 0x68: case 0x69: case 0x6a: case 0x6b:
      m_tmp16 = read_rwX(operand & 3);
      m_tmpea = getRWbank(operand & 3, m_tmp16);
      m_rmw = true;
      m_tmp16 = doDEC_16(read_16(m_tmpea));
      write_16(m_tmpea, m_tmp16);
      m_rmw = false;
      m_pc += 2;
      m_icount -= 5;
      break;

    // DECW @RWx + disp8
    case 0x70: case 0x71: case 0x72: case 0x73: case 0x74: case 0x75: case 0x76: case 0x77:
      m_tmp8 = read_8((m_pcb << 16) | (m_pc + 2));
      m_tmp16 = read_rwX(operand & 7) + int8_t(m_tmp8);
      m_tmpea = getRWbank(operand & 7, m_tmp16);
      m_rmw = true;
      m_tmp16 = doDEC_16(read_16(m_tmpea));
      write_16(m_tmpea, m_tmp16);
      m_rmw = false;
      m_pc += 3;
      m_icount -= 5;
      break;

    // DECW @RWx + disp16
    case 0x78: case 0x79: case 0x7a: case 0x7b:
      m_tmp16 = read_16((m_pcb << 16) | (m_pc + 2));
      m_tmp16 = read_rwX(operand & 3) + int16_t(m_tmp16);
      m_tmpea = getRWbank(operand & 3, m_tmp16);
      m_rmw = true;
      m_tmp16 = doDEC_16(read_16(m_tmpea));
      write_16(m_tmpea, m_tmp16);
      m_rmw = false;
      m_pc += 4;
      m_icount -= 5;
      break;

    // DECW addr16
    case 0x7f:
      m_tmpea = read_16((m_pcb << 16) | (m_pc + 2));
      if (m_prefix_valid)
      {
        m_prefix_valid = false;
        m_tmpea |= (m_prefix << 16);
      }
      else
      {
        m_tmpea |= (m_dtb << 16);
      }
      m_rmw = true;
      m_tmp16 = doDEC_16(read_16(m_tmpea));
      write_16(m_tmpea, m_tmp16);
      m_rmw = false;
      m_pc += 4;
      m_icount -= 5;
      break;

    // MOVW A, @RWx
    case 0x88: case 0x89: case 0x8a: case 0x8b:
      m_tmp16 = read_rwX(operand & 3);
      m_tmpea = getRWbank(operand & 3, m_tmp16);
      m_acc <<= 16;
      m_acc |= read_16(m_tmpea);
      setNZ_16(m_acc & 0xffff);
      m_pc += 2;
      m_icount -= 5;
      break;

    // MOVW A, @RWx+
    case 0x8c: case 0x8d: case 0x8e: case 0x8f:
      m_tmp16 = read_rwX(operand & 3);
      write_rwX(operand & 3, m_tmp16 + 2);
      m_tmpea = getRWbank(operand & 3, m_tmp16);
      m_acc <<= 16;
      m_acc |= read_16(m_tmpea);
      setNZ_16(m_acc & 0xffff);
      m_pc += 2;
      m_icount -= 7;
      break;

    // MOVW A, @RWx + disp8
    case 0x90: case 0x91: case 0x92: case 0x93: case 0x94: case 0x95: case 0x96: case 0x97:
      m_tmp8 = read_8((m_pcb << 16) | (m_pc + 2));
      m_tmp16 = read_rwX(operand & 0x7) + int8_t(m_tmp8);
      m_tmpea = getRWbank(operand & 0x7, m_tmp16);
      m_acc <<= 16;
      m_acc |= read_16(m_tmpea);
      setNZ_16(m_acc & 0xffff);
      m_pc += 3;
      m_icount -= 5;
      break;

    // MOVW A, @RWx + disp16
    case 0x98: case 0x99: case 0x9a: case 0x9b:
      m_tmp16 = read_16((m_pcb << 16) | (m_pc + 2));
      m_tmp16 = read_rwX(operand & 3) + int16_t(m_tmp16);
      m_tmpea = getRWbank(operand & 3, m_tmp16);
      m_acc <<= 16;
      m_acc |= read_16(m_tmpea);
      setNZ_16(m_acc & 0xffff);
      m_pc += 4;
      m_icount -= 5;
      break;

    // MOVW @RWx, A
    case 0xa8: case 0xa9: case 0xaa: case 0xab:
      m_tmp16 = read_rwX(operand & 3);
      m_tmpea = getRWbank(operand & 3, m_tmp16);
      write_16(m_tmpea, m_acc & 0xffff);
      setNZ_16(m_acc & 0xffff);
      m_pc += 2;
      m_icount -= 5;
      break;

    // MOVW @RWx+, A
    case 0xac: case 0xad: case 0xae: case 0xaf:
      m_tmp16 = read_rwX(operand & 3);
      write_rwX(operand & 3, m_tmp16 + 2);
      m_tmpea = getRWbank(operand & 3, m_tmp16);
      write_16(m_tmpea, m_acc & 0xffff);
      setNZ_16(m_acc & 0xffff);
      m_pc += 2;
      m_icount -= 7;
      break;

    // MOVW @RWx + disp8, A
    case 0xb0: case 0xb1: case 0xb2: case 0xb3: case 0xb4: case 0xb5: case 0xb6: case 0xb7:
      m_tmp8 = read_8((m_pcb << 16) | (m_pc + 2));
      m_tmp16 = read_rwX(operand & 7) + int8_t(m_tmp8);
      m_tmpea = getRWbank(operand & 7, m_tmp16);
      write_16(m_tmpea, m_acc & 0xffff);
      setNZ_16(m_acc & 0xffff);
      m_pc += 3;
      m_icount -= 5;
      break;

    // MOVW @RWx + disp16, A
    case 0xb8: case 0xb9: case 0xba: case 0xbb:
      m_tmp16 = read_16((m_pcb << 16) | (m_pc + 2));
      m_tmp16 = read_rwX(operand & 3) + int16_t(m_tmp16);
      m_tmpea = getRWbank(operand & 3, m_tmp16);
      write_16(m_tmpea, m_acc & 0xffff);
      setNZ_16(m_acc & 0xffff);
      m_pc += 4;
      m_icount -= 5;
      break;

    // MOVW @RWx + RW7, A
    case 0xbc: case 0xbd:
      m_tmp16 = read_rwX(operand & 1) + read_rwX(7);
      m_tmpea = getRWbank(operand & 1, m_tmp16);
      write_16(m_tmpea, m_acc & 0xffff);
      setNZ_16(m_acc & 0xffff);
      m_pc += 2;
      m_icount -= 7;
      break;

    // MOVW @RWx, #imm16
    case 0xc8: case 0xc9: case 0xca: case 0xcb:
      m_tmp16 = read_16((m_pcb << 16) | (m_pc + 2));
      m_tmpea = read_rwX(operand & 3);
      m_tmpea = getRWbank(operand & 3, m_tmpea);
      write_16(m_tmpea, m_tmp16);
      m_pc += 4;
      m_icount -= 6;
      break;

    // MOVW @RWx+, #imm16
    case 0xcc: case 0xcd: case 0xce: case 0xcf:
      m_tmp16 = read_16((m_pcb << 16) | (m_pc + 2));
      m_tmpea = read_rwX(operand & 3);
      write_rwX(operand & 3, (m_tmpea + 2) & 0xffff);
      m_tmpea = getRWbank(operand & 3, m_tmpea);
      write_16(m_tmpea, m_tmp16);
      m_pc += 4;
      m_icount -= 8;
      break;

    // MOVW @RWx + disp8, #imm16
    case 0xd0: case 0xd1: case 0xd2: case 0xd3: case 0xd4: case 0xd5: case 0xd6: case 0xd7:
      m_tmp8 = read_8((m_pcb << 16) | (m_pc + 2));
      m_tmp16 = read_16((m_pcb << 16) | (m_pc + 3));
      m_tmpea = read_rwX(operand & 7) + int8_t(m_tmp8);
      m_tmpea = getRWbank(operand & 7, m_tmpea);
      write_16(m_tmpea, m_tmp16);
      m_pc += 5;
      m_icount -= 6;
      break;

    // MOVW @RWx + disp16, #imm16
    case 0xd8: case 0xd9: case 0xda: case 0xdb:
      m_tmp16aux = read_16((m_pcb << 16) | (m_pc + 2));
      m_tmp16 = read_16((m_pcb << 16) | (m_pc + 4));
      m_tmpea = read_rwX(operand & 3) + int16_t(m_tmp16aux);
      m_tmpea = getRWbank(operand & 3, m_tmpea);
      write_16(m_tmpea, m_tmp16);
      m_pc += 6;
      m_icount -= 6;
      break;

    // MOVW addr16, #imm16
    case 0xdf:
      m_tmpea = read_16((m_pcb << 16) | (m_pc + 2));
      m_tmp16 = read_16((m_pcb << 16) | (m_pc + 4));
      if (m_prefix_valid)
      {
        m_prefix_valid = false;
        write_16((m_prefix << 16) | m_tmpea, m_tmp16);
      }
      else
      {
        write_16((m_dtb<<16) | m_tmpea, m_tmp16);
      }
      m_pc += 6;
      m_icount -= 5;
      break;

    // XCHW A, RWx
    case 0xe0: case 0xe1: case 0xe2: case 0xe3: case 0xe4: case 0xe5: case 0xe6: case 0xe7:
      m_tmp16 = read_rwX(operand & 7);
      write_rwX(operand & 7, m_acc & 0xffff);
      m_acc &= 0xffff0000;
      m_acc |= m_tmp16;
      m_pc += 2;
      m_icount -= 4;
      break;

    // XCHW A, @RWx
    case 0xe8: case 0xe9: case 0xea: case 0xeb:
      m_tmp16 = read_rwX(operand & 3);
      m_tmpea = getRWbank(operand & 3, m_tmp16);
      m_tmp16 = read_16(m_tmpea);
      write_rwX(operand & 3, m_acc & 0xffff);
      m_acc &= 0xffff0000;
      m_acc |= m_tmp16;
      m_pc += 2;
      m_icount -= 7;
      break;

    // XCHW A, @RWx+
    case 0xec: case 0xed: case 0xee: case 0xef:
      m_tmp16 = read_rwX(operand & 3);
      write_rwX(operand & 3, (m_tmpea + 2) & 0xffff);
      m_tmpea = getRWbank(operand & 3, m_tmp16);
      m_tmp16 = read_16(m_tmpea);
      write_rwX(operand & 3, m_acc & 0xffff);
      m_acc &= 0xffff0000;
      m_acc |= m_tmp16;
      m_pc += 2;
      m_icount -= 9;
      break;

    default:
      Unknown(operand);
      break;
  }
}

void CF2MC16::opcodes_ea74(uint8_t operand)
{
  switch (operand)
  {
    // ADD A, Rx
    case 0x00: case 0x01: case 0x02: case 0x03: case 0x04: case 0x05: case 0x06: case 0x07:
      m_tmp8 = read_rX(operand & 7);
      m_tmp8 = doADD_8(m_acc & 0xff, m_tmp8);
      m_acc &= 0xffff0000;
      m_acc |= m_tmp8;
      m_pc += 2;
      m_icount -= 3;
      break;

    // ADD A, @RWx + disp8
    case 0x10: case 0x11: case 0x12: case 0x13: case 0x14: case 0x15: case 0x16: case 0x17:
      m_tmp8 = read_8((m_pcb << 16) | (m_pc + 2));
      m_tmp16 = read_rwX(operand & 7) + int8_t(m_tmp8);
      m_tmpea = getRWbank(operand & 7, m_tmp16);
      m_tmp8 = read_8(m_tmpea);
      m_tmp8 = doADD_8(m_acc & 0xff, m_tmp8);
      m_acc &= 0xffff0000;
      m_acc |= m_tmp8;
      m_pc += 3;
      m_icount -= 5;
      break;

    // SUB A, Rx
    case 0x20: case 0x21: case 0x22: case 0x23: case 0x24: case 0x25: case 0x26: case 0x27:
      m_tmp8 = read_rX(operand & 7);
      m_tmp8 = doSUB_8(m_acc & 0xff, m_tmp8);
      m_acc &= 0xffff0000;
      m_acc |= m_tmp8;
      m_pc += 2;
      m_icount -= 3;
      break;

    // SUB A, @RWx + disp8
    case 0x30: case 0x31: case 0x32: case 0x33: case 0x34: case 0x35: case 0x36: case 0x37:
      m_tmp8 = read_8((m_pcb << 16) | (m_pc + 2));
      m_tmp16 = read_rwX(operand & 7) + int8_t(m_tmp8);
      m_tmpea = getRWbank(operand & 7, m_tmp16);
      m_tmp8 = read_8(m_tmpea);
      m_tmp8 = doSUB_8(m_acc & 0xff, m_tmp8);
      m_acc &= 0xffff0000;
      m_acc |= m_tmp8;
      m_pc += 3;
      m_icount -= 5;
      break;

    // ADDC A, Rx
    case 0x40: case 0x41: case 0x42: case 0x43: case 0x44: case 0x45: case 0x46: case 0x47:
      m_tmp8 = read_rX(operand & 7);
      m_tmp8 = doADDC_8(m_acc & 0xff, m_tmp8);
      m_acc &= 0xffff0000;
      m_acc |= m_tmp8;
      m_pc += 2;
      m_icount -= 3;
      break;

    // ADDC A, @RWx + disp8
    case 0x50: case 0x51: case 0x52: case 0x53: case 0x54: case 0x55: case 0x56: case 0x57:
      m_tmp8 = read_8((m_pcb << 16) | (m_pc + 2));
      m_tmp16 = read_rwX(operand & 7) + int8_t(m_tmp8);
      m_tmpea = getRWbank(operand & 7, m_tmp16);
      m_tmp8 = read_8(m_tmpea);
      m_tmp8 = doADDC_8(m_acc & 0xff, m_tmp8);
      m_acc &= 0xffff0000;
      m_acc |= m_tmp8;
      m_pc += 3;
      m_icount -= 5;
      break;

    // CMP A, Rx
    case 0x60: case 0x61: case 0x62: case 0x63: case 0x64: case 0x65: case 0x66: case 0x67:
      doCMP_8(m_acc & 0xff, read_rX(operand & 7));
      m_pc += 2;
      m_icount -= 2;
      break;

    // CMP A, @RWx
    case 0x68: case 0x69: case 0x6a: case 0x6b:
      m_tmp16 = read_rwX(operand & 3);
      m_tmpea = getRWbank(operand & 3, m_tmp16);
      doCMP_8(m_acc & 0xff, read_8(m_tmpea));
      m_pc += 2;
      m_icount -= 5;
      break;

    // CMP A, @RWx+
    case 0x6c: case 0x6d: case 0x6e: case 0x6f:
      m_tmp16 = read_rwX(operand & 3);
      write_rwX(operand & 3, m_tmp16 + 1);
      m_tmpea = getRWbank(operand & 3, m_tmp16);
      doCMP_8(m_acc & 0xff, read_8(m_tmpea));
      m_pc += 2;
      m_icount -= 7;
      break;

    // CMP A, @RWx + disp8
    case 0x70: case 0x71: case 0x72: case 0x73: case 0x74: case 0x75: case 0x76: case 0x77:
      m_tmp8 = read_8((m_pcb << 16) | (m_pc + 2));
      m_tmp16 = read_rwX(operand & 7) + int8_t(m_tmp8);
      m_tmpea = getRWbank(operand & 7, m_tmp16);
      m_tmp8 = read_8(m_tmpea);
      doCMP_8(m_acc & 0xff, m_tmp8);
      m_pc += 3;
      m_icount -= 5;
      break;

    // CMP A, @RWx + disp16
    case 0x78: case 0x79: case 0x7a: case 0x7b:
      m_tmp16 = read_16((m_pcb << 16) | (m_pc + 2));
      m_tmp16 = read_rwX(operand & 3) + int16_t(m_tmp16);
      m_tmpea = getRWbank(operand & 3, m_tmp16);
      m_tmp8 = read_8(m_tmpea);
      doCMP_8(m_acc & 0xff, m_tmp8);
      m_pc += 4;
      m_icount -= 5;
      break;

    // CMP A, @RWx + RW7
    case 0x7c: case 0x7d:
      m_tmp16 = read_rwX(operand & 1) + read_rwX(7);
      m_tmpea = getRWbank(operand & 1, m_tmp16);
      m_tmp8 = read_8(m_tmpea);
      doCMP_8(m_acc & 0xff, m_tmp8);
      m_pc += 2;
      m_icount -= 7;
      break;

    // CMP A, addr16
    case 0x7f:
      m_tmp16 = read_16((m_pcb << 16) | (m_pc + 2));
      if (m_prefix_valid)
      {
        m_prefix_valid = false;
        m_tmp8 = read_8((m_prefix << 16) | m_tmp16);
      }
      else
      {
        m_tmp8 = read_8((m_dtb<<16) | m_tmp16);
      }
      doCMP_8(m_acc & 0xff, m_tmp8);
      m_pc += 4;
      m_icount -= 4;
      break;

    // AND A, Rx
    case 0x80: case 0x81: case 0x82: case 0x83: case 0x84: case 0x85: case 0x86: case 0x87:
      m_tmp32 = read_rX(operand & 7);
      m_tmp32 |= 0xffffff00;
      m_acc &= m_tmp32;
      setNZ_8(m_acc & 0xff);
      m_ps &= ~F_V;
      m_pc += 2;
      m_icount -= 3;
      break;

    // AND A, @RWx + disp8
    case 0x90: case 0x91: case 0x92: case 0x93: case 0x94: case 0x95: case 0x96: case 0x97:
      m_tmp8 = read_8((m_pcb << 16) | (m_pc + 2));
      m_tmp16 = read_rwX(operand & 7) + int8_t(m_tmp8);
      m_tmpea = getRWbank(operand & 7, m_tmp16);
      m_tmp32 = read_8(m_tmpea);
      m_tmp32 |= 0xffffff00;
      m_acc &= m_tmp32;
      setNZ_8(m_acc & 0xff);
      m_ps &= ~F_V;
      m_pc += 3;
      m_icount -= 5;
      break;

    // OR A, Rx
    case 0xa0: case 0xa1: case 0xa2: case 0xa3: case 0xa4: case 0xa5: case 0xa6: case 0xa7:
      m_acc |= read_rX(operand & 7);
      setNZ_8(m_acc & 0xff);
      m_ps &= ~F_V;
      m_pc += 2;
      m_icount -= 3;
      break;

    // OR A, @RWx
    case 0xa8: case 0xa9: case 0xaa: case 0xab:
      m_tmp16 = read_rwX(operand & 3);
      m_tmpea = getRWbank(operand & 3, m_tmp16);
      m_acc |= read_8(m_tmpea);
      setNZ_8(m_acc & 0xff);
      m_ps &= ~F_V;
      m_pc += 2;
      m_icount -= 6;
      break;

    // OR A, @RWx + disp8
    case 0xb0: case 0xb1: case 0xb2: case 0xb3: case 0xb4: case 0xb5: case 0xb6: case 0xb7:
      m_tmp8 = read_8((m_pcb << 16) | (m_pc + 2));
      m_tmp16 = read_rwX(operand & 7) + int8_t(m_tmp8);
      m_tmpea = getRWbank(operand & 7, m_tmp16);
      m_tmp8 = read_8(m_tmpea);
      m_acc |= m_tmp8;
      setNZ_8(m_acc & 0xff);
      m_ps &= ~F_V;
      m_pc += 3;
      m_icount -= 5;
      break;

    // OR A, addr16
    case 0xbf:
      m_tmp16 = read_16((m_pcb << 16) | (m_pc + 2));
      if (m_prefix_valid)
      {
        m_prefix_valid = false;
        m_tmp8 = read_8((m_prefix << 16) | m_tmp16);
      }
      else
      {
        m_tmp8 = read_8((m_dtb<<16) | m_tmp16);
      }
      m_acc |= m_tmp8;
      setNZ_8(m_acc & 0xff);
      m_ps &= ~F_V;
      m_pc += 4;
      m_icount -= 5;
      break;

    // XOR A, Rx
    case 0xc0: case 0xc1: case 0xc2: case 0xc3: case 0xc4: case 0xc5: case 0xc6: case 0xc7:
      m_acc ^= read_rX(operand & 7);
      setNZ_8(m_acc & 0xff);
      m_ps &= ~F_V;
      m_pc += 2;
      m_icount -= 3;
      break;

    // XOR A, @RWx
    case 0xc8: case 0xc9: case 0xca: case 0xcb:
      m_tmp16 = read_rwX(operand & 3);
      m_tmpea = getRWbank(operand & 3, m_tmp16);
      m_acc ^= read_8(m_tmpea);
      setNZ_8(m_acc & 0xff);
      m_ps &= ~F_V;
      m_pc += 2;
      m_icount -= 6;
      break;

    // XOR A, @RWx + disp8
    case 0xd0: case 0xd1: case 0xd2: case 0xd3: case 0xd4: case 0xd5: case 0xd6: case 0xd7:
      m_tmp8 = read_8((m_pcb << 16) | (m_pc + 2));
      m_tmp16 = read_rwX(operand & 7) + int8_t(m_tmp8);
      m_tmpea = getRWbank(operand & 7, m_tmp16);
      m_tmp8 = read_8(m_tmpea);
      m_acc ^= m_tmp8;
      setNZ_8(m_acc & 0xff);
      m_ps &= ~F_V;
      m_pc += 3;
      m_icount -= 5;
      break;

    // XOR A, addr16
    case 0xdf:
      m_tmp16 = read_16((m_pcb << 16) | (m_pc + 2));
      if (m_prefix_valid)
      {
        m_prefix_valid = false;
        m_tmp8 = read_8((m_prefix << 16) | m_tmp16);
      }
      else
      {
        m_tmp8 = read_8((m_dtb<<16) | m_tmp16);
      }
      m_acc ^= m_tmp8;
      setNZ_8(m_acc & 0xff);
      m_ps &= ~F_V;
      m_pc += 4;
      m_icount -= 5;
      break;

    // DBNZ Rx, disp8
    case 0xe0: case 0xe1: case 0xe2: case 0xe3: case 0xe4: case 0xe5: case 0xe6: case 0xe7:
      m_tmp8 = doDEC_8(read_rX(operand & 7));
      write_rX(operand & 7, m_tmp8);
      if (m_tmp8 != 0)
      {
        m_tmp8 = read_8((m_pcb << 16) | (m_pc + 2));
        m_pc = (m_pc + 3) + int8_t(m_tmp8);
        m_icount -= 7;
      }
      else
      {
        m_pc += 3;
        m_icount -= 6;
      }
      break;

    default:
      Unknown(operand);
      break;
  }
}

void CF2MC16::opcodes_ea75(uint8_t operand)
{
  switch (operand)
  {
    // ADD Rx, A
    case 0x00: case 0x01: case 0x02: case 0x03: case 0x04: case 0x05: case 0x06: case 0x07:
      m_tmp8 = doADD_8(read_rX(operand & 7), m_acc & 0xff);
      write_rX(operand & 7, m_tmp8);
      m_pc += 2;
      m_icount -= 3;
      break;

    // ADD @RWx, A
    case 0x08: case 0x09: case 0x0a: case 0x0b:
      m_tmp16 = read_rwX(operand & 3);
      m_tmpea = getRWbank(operand & 3, m_tmp16);
      m_rmw = true;
      m_tmp8 = doADD_8(read_8(m_tmpea), m_acc & 0xff);
      write_8(m_tmpea, m_tmp8);
      m_rmw = false;
      m_pc += 2;
      m_icount -= 7;
      break;

    // ADD @RWx + disp8, A
    case 0x10: case 0x11: case 0x12: case 0x13: case 0x14: case 0x15: case 0x16: case 0x17:
      m_tmp8 = read_8((m_pcb << 16) | (m_pc + 2));
      m_tmp16 = read_rwX(operand & 7) + int8_t(m_tmp8);
      m_tmpea = getRWbank(operand & 7, m_tmp16);
      m_rmw = true;
      m_tmp8 = doADD_8(read_8(m_tmpea), m_acc & 0xff);
      write_8(m_tmpea, m_tmp8);
      m_rmw = false;
      m_pc += 3;
      m_icount -= 6;
      break;

    // ADD @RWx + disp16, A
    case 0x18: case 0x19: case 0x1a: case 0x1b:
      m_tmp16 = read_16((m_pcb << 16) | (m_pc + 2));
      m_tmp16 = read_rwX(operand & 3) + int16_t(m_tmp16);
      m_tmpea = getRWbank(operand & 3, m_tmp16);
      m_rmw = true;
      m_tmp8 = doADD_8(read_8(m_tmpea), m_acc & 0xff);
      write_8(m_tmpea, m_tmp8);
      m_rmw = false;
      m_pc += 4;
      m_icount -= 6;
      break;

    // SUB Rx, A
    case 0x20: case 0x21: case 0x22: case 0x23: case 0x24: case 0x25: case 0x26: case 0x27:
      m_tmp8 = doSUB_8(read_rX(operand & 7), m_acc & 0xff);
      write_rX(operand & 7, m_tmp8);
      m_pc += 2;
      m_icount -= 3;
      break;

    // SUB @RWx + disp8, A
    case 0x30: case 0x31: case 0x32: case 0x33: case 0x34: case 0x35: case 0x36: case 0x37:
      m_tmp8 = read_8((m_pcb << 16) | (m_pc + 2));
      m_tmp16 = read_rwX(operand & 7) + int8_t(m_tmp8);
      m_tmpea = getRWbank(operand & 7, m_tmp16);
      m_rmw = true;
      m_tmp8 = doSUB_8(read_8(m_tmpea), m_acc & 0xff);
      write_8(m_tmpea, m_tmp8);
      m_rmw = false;
      m_pc += 3;
      m_icount -= 6;
      break;

    // SUB @RWx + disp16, A
    case 0x38: case 0x39: case 0x3a: case 0x3b:
      m_tmp16 = read_16((m_pcb << 16) | (m_pc + 2));
      m_tmp16 = read_rwX(operand & 3) + int16_t(m_tmp16);
      m_tmpea = getRWbank(operand & 3, m_tmp16);
      m_rmw = true;
      m_tmp8 = doSUB_8(read_8(m_tmpea), m_acc & 0xff);
      write_8(m_tmpea, m_tmp8);
      m_rmw = false;
      m_pc += 4;
      m_icount -= 6;
      break;

    // SUBC Rx, A
    case 0x40: case 0x41: case 0x42: case 0x43: case 0x44: case 0x45: case 0x46: case 0x47:
      m_tmp8 = doSUBC_8(read_rX(operand & 7), m_acc & 0xff);
      write_rX(operand & 7, m_tmp8);
      m_pc += 2;
      m_icount -= 3;
      break;

    // SUBC @RWx + disp8, A
    case 0x50: case 0x51: case 0x52: case 0x53: case 0x54: case 0x55: case 0x56: case 0x57:
      m_tmp8 = read_8((m_pcb << 16) | (m_pc + 2));
      m_tmp16 = read_rwX(operand & 7) + int8_t(m_tmp8);
      m_tmpea = getRWbank(operand & 7, m_tmp16);
      m_rmw = true;
      m_tmp8 = doSUBC_8(read_8(m_tmpea), m_acc & 0xff);
      write_8(m_tmpea, m_tmp8);
      m_rmw = false;
      m_pc += 3;
      m_icount -= 6;
      break;

    // SUBC @RWx + disp16, A
    case 0x58: case 0x59: case 0x5a: case 0x5b:
      m_tmp16 = read_16((m_pcb << 16) | (m_pc + 2));
      m_tmp16 = read_rwX(operand & 3) + int16_t(m_tmp16);
      m_tmpea = getRWbank(operand & 3, m_tmp16);
      m_rmw = true;
      m_tmp8 = doSUBC_8(read_8(m_tmpea), m_acc & 0xff);
      write_8(m_tmpea, m_tmp8);
      m_rmw = false;
      m_pc += 4;
      m_icount -= 6;
      break;

    // AND Rx, A
    case 0x80: case 0x81: case 0x82: case 0x83: case 0x84: case 0x85: case 0x86: case 0x87:
      m_tmp8 = read_rX(operand & 7);
      m_tmp8 &= m_acc & 0xff;
      write_rX(operand & 7, m_tmp8);
      setNZ_8(m_acc & 0xff);
      m_ps &= ~F_V;
      m_pc += 2;
      m_icount -= 3;
      break;

    // AND @RWx + disp8, A
    case 0x90: case 0x91: case 0x92: case 0x93: case 0x94: case 0x95: case 0x96: case 0x97:
      m_tmp8 = read_8((m_pcb << 16) | (m_pc + 2));
      m_tmp16 = read_rwX(operand & 7) + int8_t(m_tmp8);
      m_tmpea = getRWbank(operand & 7, m_tmp16);
      m_rmw = true;
      m_tmp8 = read_8(m_tmpea);
      m_tmp8 &= m_acc & 0xff;
      write_8(m_tmpea, m_tmp8);
      m_rmw = false;
      setNZ_8(m_tmp8);
      m_ps &= ~F_V;
      m_pc += 3;
      m_icount -= 6;
      break;

    // AND @RWx + disp16, A
    case 0x98: case 0x99: case 0x9a: case 0x9b:
      m_tmp16 = read_16((m_pcb << 16) | (m_pc + 2));
      m_tmp16 = read_rwX(operand & 3) + int16_t(m_tmp16);
      m_tmpea = getRWbank(operand & 3, m_tmp16);
      m_rmw = true;
      m_tmp8 = read_8(m_tmpea);
      m_tmp8 &= m_acc & 0xff;
      write_8(m_tmpea, m_tmp8);
      m_rmw = false;
      setNZ_8(m_tmp8);
      m_ps &= ~F_V;
      m_pc += 4;
      m_icount -= 6;
      break;

    // OR Rx, A
    case 0xa0: case 0xa1: case 0xa2: case 0xa3: case 0xa4: case 0xa5: case 0xa6: case 0xa7:
      m_tmp8 = read_rX(operand & 7);
      m_tmp8 |= m_acc & 0xff;
      write_rX(operand & 7, m_tmp8);
      setNZ_8(m_acc & 0xff);
      m_ps &= ~F_V;
      m_pc += 2;
      m_icount -= 3;
      break;

    // OR @RWx + disp8, A
    case 0xb0: case 0xb1: case 0xb2: case 0xb3: case 0xb4: case 0xb5: case 0xb6: case 0xb7:
      m_tmp8 = read_8((m_pcb << 16) | (m_pc + 2));
      m_tmp16 = read_rwX(operand & 7) + int8_t(m_tmp8);
      m_tmpea = getRWbank(operand & 7, m_tmp16);
      m_rmw = true;
      m_tmp8 = read_8(m_tmpea);
      m_tmp8 |= m_acc & 0xff;
      write_8(m_tmpea, m_tmp8);
      m_rmw = false;
      setNZ_8(m_tmp8);
      m_ps &= ~F_V;
      m_pc += 3;
      m_icount -= 6;
      break;

    // OR @RWx + disp16, A
    case 0xb8: case 0xb9: case 0xba: case 0xbb:
      m_tmp16 = read_16((m_pcb << 16) | (m_pc + 2));
      m_tmp16 = read_rwX(operand & 3) + int16_t(m_tmp16);
      m_tmpea = getRWbank(operand & 3, m_tmp16);
      m_rmw = true;
      m_tmp8 = read_8(m_tmpea);
      m_tmp8 |= m_acc & 0xff;
      write_8(m_tmpea, m_tmp8);
      m_rmw = false;
      setNZ_8(m_tmp8);
      m_ps &= ~F_V;
      m_pc += 4;
      m_icount -= 6;
      break;

    // XOR Rx, A
    case 0xc0: case 0xc1: case 0xc2: case 0xc3: case 0xc4: case 0xc5: case 0xc6: case 0xc7:
      m_tmp8 = read_rX(operand & 7);
      m_tmp8 ^= m_acc & 0xff;
      write_rX(operand & 7, m_tmp8);
      setNZ_8(m_acc & 0xff);
      m_ps &= ~F_V;
      m_pc += 2;
      m_icount -= 3;
      break;

    // XOR @RWx + disp8, A
    case 0xd0: case 0xd1: case 0xd2: case 0xd3: case 0xd4: case 0xd5: case 0xd6: case 0xd7:
      m_tmp8 = read_8((m_pcb << 16) | (m_pc + 2));
      m_tmp16 = read_rwX(operand & 7) + int8_t(m_tmp8);
      m_tmpea = getRWbank(operand & 7, m_tmp16);
      m_rmw = true;
      m_tmp8 = read_8(m_tmpea);
      m_tmp8 ^= m_acc & 0xff;
      write_8(m_tmpea, m_tmp8);
      m_rmw = false;
      setNZ_8(m_tmp8);
      m_ps &= ~F_V;
      m_pc += 4;
      m_icount -= 6;
      break;

    // XOR @RWx + disp16, A
    case 0xd8: case 0xd9: case 0xda: case 0xdb:
      m_tmp16 = read_16((m_pcb << 16) | (m_pc + 2));
      m_tmp16 = read_rwX(operand & 3) + int16_t(m_tmp16);
      m_tmpea = getRWbank(operand & 3, m_tmp16);
      m_rmw = true;
      m_tmp8 = read_8(m_tmpea);
      m_tmp8 ^= m_acc & 0xff;
      write_8(m_tmpea, m_tmp8);
      m_rmw = false;
      setNZ_8(m_tmp8);
      m_ps &= ~F_V;
      m_pc += 4;
      m_icount -= 6;
      break;

    default:
      Unknown(operand);
      break;
  }
}

void CF2MC16::opcodes_ea76(uint8_t operand)
{
  switch (operand)
  {
    // ADDW A, RWx
    case 0x00: case 0x01: case 0x02: case 0x03: case 0x04: case 0x05: case 0x06: case 0x07:
      m_tmp16 = doADD_16(m_acc & 0xffff, read_rwX(operand & 7));
      m_acc &= 0xffff0000;
      m_acc |= m_tmp16;
      m_pc += 2;
      m_icount -= 3;
      break;

    // ADDW A, @RWx
    case 0x08: case 0x09: case 0x0a: case 0x0b:
      m_tmp16 = read_rwX(operand & 3);
      m_tmpea = getRWbank(operand & 3, m_tmp16);
      m_tmp16 = read_16(m_tmpea);
      m_tmp16aux = doADD_16(m_acc & 0xffff, m_tmp16);
      m_acc &= 0xffff0000;
      m_acc |= m_tmp16aux;
      m_pc += 2;
      m_icount -= 5;
      break;

    // ADDW A, @RWx + disp8
    case 0x10: case 0x11: case 0x12: case 0x13: case 0x14: case 0x15: case 0x16: case 0x17:
      m_tmp8 = read_8((m_pcb << 16) | (m_pc + 2));
      m_tmp16 = read_rwX(operand & 7) + int8_t(m_tmp8);
      m_tmpea = getRWbank(operand & 7, m_tmp16);
      m_tmp16 = read_16(m_tmpea);
      m_tmp16aux = doADD_16(m_acc & 0xffff, m_tmp16);
      m_acc &= 0xffff0000;
      m_acc |= m_tmp16aux;
      m_pc += 3;
      m_icount -= 6;
      break;

    // ADDW A, @RWx + disp16
    case 0x18: case 0x19: case 0x1a: case 0x1b:
      m_tmp16 = read_16((m_pcb << 16) | (m_pc + 2));
      m_tmp16 = read_rwX(operand & 3) + int16_t(m_tmp16);
      m_tmpea = getRWbank(operand & 3, m_tmp16);
      m_tmp16 = read_16(m_tmpea);
      m_tmp16aux = doADD_16(m_acc & 0xffff, m_tmp16);
      m_acc &= 0xffff0000;
      m_acc |= m_tmp16aux;
      m_pc += 4;
      m_icount -= 6;
      break;

    // ADDW A, @RWx + RW7
    case 0x1c: case 0x1d:
      m_tmp16 = read_rwX(operand & 1) + read_rwX(7);
      m_tmpea = getRWbank(operand & 1, m_tmp16);
      m_tmp16 = read_16(m_tmpea);
      m_tmp16aux = doADD_16(m_acc & 0xffff, m_tmp16);
      m_acc &= 0xffff0000;
      m_acc |= m_tmp16aux;
      m_pc += 2;
      m_icount -= 8;
      break;

    // ADDW A, addr16
    case 0x1f:
      m_tmp16 = read_16((m_pcb << 16) | (m_pc + 2));
      if (m_prefix_valid)
      {
        m_prefix_valid = false;
        m_tmp16aux = read_16((m_prefix << 16) | m_tmp16);
      }
      else
      {
        m_tmp16aux = read_16((m_dtb<<16) | m_tmp16);
      }
      m_tmp16aux = doADD_16(m_acc & 0xffff, m_tmp16aux);
      m_acc &= 0xffff0000;
      m_acc |= m_tmp16aux;
      m_pc += 4;
      m_icount -= 5;
      break;

    // SUBW A, RWx
    case 0x20: case 0x21: case 0x22: case 0x23: case 0x24: case 0x25: case 0x26: case 0x27:
      m_tmp16 = doSUB_16(m_acc & 0xffff, read_rwX(operand & 7));
      m_acc &= 0xffff0000;
      m_acc |= m_tmp16;
      m_pc += 2;
      m_icount -= 3;
      break;

    // SUBW A, @RWx
    case 0x28: case 0x29: case 0x2a: case 0x2b:
      m_tmp16 = read_rwX(operand & 3);
      m_tmpea = getRWbank(operand & 3, m_tmp16);
      m_tmp16 = read_16(m_tmpea);
      m_tmp16aux = doSUB_16(m_acc & 0xffff, m_tmp16);
      m_acc &= 0xffff0000;
      m_acc |= m_tmp16aux;
      m_pc += 2;
      m_icount -= 6;
      break;

    // SUBW A, @RWx + disp8
    case 0x30: case 0x31: case 0x32: case 0x33: case 0x34: case 0x35: case 0x36: case 0x37:
      m_tmp8 = read_8((m_pcb << 16) | (m_pc + 2));
      m_tmp16 = read_rwX(operand & 7) + int8_t(m_tmp8);
      m_tmpea = getRWbank(operand & 7, m_tmp16);
      m_tmp16 = read_16(m_tmpea);
      m_tmp16aux = doSUB_16(m_acc & 0xffff, m_tmp16);
      m_acc &= 0xffff0000;
      m_acc |= m_tmp16aux;
      m_pc += 3;
      m_icount -= 6;
      break;

    // SUBW A, @RWx + disp16
    case 0x38: case 0x39: case 0x3a: case 0x3b:
      m_tmp16 = read_16((m_pcb << 16) | (m_pc + 2));
      m_tmp16 = read_rwX(operand & 3) + int16_t(m_tmp16);
      m_tmpea = getRWbank(operand & 3, m_tmp16);
      m_tmp16 = read_16(m_tmpea);
      m_tmp16aux = doSUB_16(m_acc & 0xffff, m_tmp16);
      m_acc &= 0xffff0000;
      m_acc |= m_tmp16aux;
      m_pc += 4;
      m_icount -= 6;
      break;

    // SUBW A, @RWx + RW7
    case 0x3c: case 0x3d:
      m_tmp16 = read_rwX(operand & 1) + read_rwX(7);
      m_tmpea = getRWbank(operand & 1, m_tmp16);
      m_tmp16 = read_16(m_tmpea);
      m_tmp16aux = doSUB_16(m_acc & 0xffff, m_tmp16);
      m_acc &= 0xffff0000;
      m_acc |= m_tmp16aux;
      m_pc += 2;
      m_icount -= 8;
      break;

    // SUBW A, addr16
    case 0x3f:
      m_tmp16 = read_16((m_pcb << 16) | (m_pc + 2));
      if (m_prefix_valid)
      {
        m_prefix_valid = false;
        m_tmp16aux = read_16((m_prefix << 16) | m_tmp16);
      }
      else
      {
        m_tmp16aux = read_16((m_dtb<<16) | m_tmp16);
      }
      m_tmp16aux = doSUB_16(m_acc & 0xffff, m_tmp16aux);
      m_acc &= 0xffff0000;
      m_acc |= m_tmp16aux;
      m_pc += 4;
      m_icount -= 5;
      break;

    // ADDCW A, RWx
    case 0x40: case 0x41: case 0x42: case 0x43: case 0x44: case 0x45: case 0x46: case 0x47:
      m_tmp16 = doADDC_16(m_acc & 0xffff, read_rwX(operand & 7));
      m_acc &= 0xffff0000;
      m_acc |= m_tmp16;
      m_pc += 2;
      m_icount -= 3;
      break;

    // CMPW A, RWx
    case 0x60: case 0x61: case 0x62: case 0x63: case 0x64: case 0x65: case 0x66: case 0x67:
      doCMP_16(m_acc & 0xffff, read_rwX(operand & 7));
      m_pc += 2;
      m_icount -= 2;
      break;

    // CMPW A, @RWx + disp8
    case 0x70: case 0x71: case 0x72: case 0x73: case 0x74: case 0x75: case 0x76: case 0x77:
      m_tmp8 = read_8((m_pcb << 16) | (m_pc + 2));
      m_tmp16 = read_rwX(operand & 7) + int8_t(m_tmp8);
      m_tmpea = getRWbank(operand & 7, m_tmp16);
      m_tmp16 = read_16(m_tmpea);
      doCMP_16(m_acc & 0xffff, m_tmp16);
      m_pc += 3;
      m_icount -= 5;
      break;

    // CMPW A, @RWx + disp16
    case 0x78: case 0x79: case 0x7a: case 0x7b:
      m_tmp16 = read_16((m_pcb << 16) | (m_pc + 2));
      m_tmp16 = read_rwX(operand & 3) + int16_t(m_tmp16);
      m_tmpea = getRWbank(operand & 3, m_tmp16);
      m_tmp16 = read_16(m_tmpea);
      doCMP_16(m_acc & 0xffff, m_tmp16);
      m_pc += 4;
      m_icount -= 5;
      break;

    // CMPW A, @RWx + RW7
    case 0x7c: case 0x7d:
      m_tmp16 = read_rwX(operand & 1) + read_rwX(7);
      m_tmpea = getRWbank(operand & 1, m_tmp16);
      m_tmp16 = read_16(m_tmpea);
      doCMP_16(m_acc & 0xffff, m_tmp16);
      m_pc += 2;
      m_icount -= 7;
      break;

    // CMPW A, addr16
    case 0x7f:
      m_tmp16 = read_16((m_pcb << 16) | (m_pc + 2));
      if (m_prefix_valid)
      {
        m_prefix_valid = false;
        m_tmp16aux = read_16((m_prefix << 16) | m_tmp16);
      }
      else
      {
        m_tmp16aux = read_16((m_dtb<<16) | m_tmp16);
      }
      doCMP_16(m_acc & 0xffff, m_tmp16aux);
      m_pc += 4;
      m_icount -= 4;
      break;

    // ANDW A, RWx
    case 0x80: case 0x81: case 0x82: case 0x83: case 0x84: case 0x85: case 0x86: case 0x87:
      m_tmp32 = read_rwX(operand & 7);
      m_tmp32 |= 0xffff0000;
      m_acc &= m_tmp32;
      setNZ_16(m_acc & 0xffff);
      m_ps &= ~F_V;
      m_pc += 2;
      m_icount -= 3;
      break;

    // ANDW A, @RWx
    case 0x88: case 0x89: case 0x8a: case 0x8b:
      m_tmp16 = read_rwX(operand & 3);
      m_tmpea = getRWbank(operand & 3, m_tmp16);
      m_tmp32 = read_16(m_tmpea);
      m_tmp32 |= 0xffff0000;
      m_acc &= m_tmp32;
      setNZ_16(m_acc & 0xffff);
      m_ps &= ~F_V;
      m_pc += 2;
      m_icount -= 6;
      break;

    // ANDW A, @RWx+
    case 0x8c: case 0x8d: case 0x8e: case 0x8f:
      m_tmp16 = read_rwX(operand & 3);
      write_rwX(operand & 3, m_tmp16 + 2);
      m_tmpea = getRWbank(operand & 3, m_tmp16);
      m_tmp32 = read_16(m_tmpea);
      m_tmp32 |= 0xffff0000;
      m_acc &= m_tmp32;
      setNZ_16(m_acc & 0xffff);
      m_ps &= ~F_V;
      m_pc += 2;
      m_icount -= 8;
      break;

    // ANDW A, @RWx + disp8
    case 0x90: case 0x91: case 0x92: case 0x93: case 0x94: case 0x95: case 0x96: case 0x97:
      m_tmp8 = read_8((m_pcb << 16) | (m_pc + 2));
      m_tmp16 = read_rwX(operand & 7) + int8_t(m_tmp8);
      m_tmpea = getRWbank(operand & 7, m_tmp16);
      m_tmp32 = read_16(m_tmpea);
      m_tmp32 |= 0xffff0000;
      m_acc &= m_tmp32;
      setNZ_16(m_acc & 0xffff);
      m_ps &= ~F_V;
      m_pc += 3;
      m_icount -= 6;
      break;

    // ANDW A, @RWx + disp16
    case 0x98: case 0x99: case 0x9a: case 0x9b:
      m_tmp16 = read_16((m_pcb << 16) | (m_pc + 2));
      m_tmp16 = read_rwX(operand & 3) + int16_t(m_tmp16);
      m_tmpea = getRWbank(operand & 3, m_tmp16);
      m_tmp32 = read_16(m_tmpea);
      m_tmp32 |= 0xffff0000;
      m_acc &= m_tmp32;
      setNZ_16(m_acc & 0xffff);
      m_ps &= ~F_V;
      m_pc += 4;
      m_icount -= 6;
      break;

    // ANDW A, @RWx + RW7
    case 0x9c: case 0x9d:
      m_tmp16 = read_rwX(operand & 1) + read_rwX(7);
      m_tmpea = getRWbank(operand & 1, m_tmp16);
      m_tmp32 = read_16(m_tmpea);
      m_tmp32 |= 0xffff0000;
      m_acc &= m_tmp32;
      setNZ_16(m_acc & 0xffff);
      m_ps &= ~F_V;
      m_pc += 2;
      m_icount -= 8;
      break;

    // ORW A, RWx
    case 0xa0: case 0xa1: case 0xa2: case 0xa3: case 0xa4: case 0xa5: case 0xa6: case 0xa7:
      m_tmp16 = read_rwX(operand & 7);
      m_acc |= m_tmp16;
      setNZ_16(m_acc & 0xffff);
      m_ps &= ~F_V;
      m_pc += 2;
      m_icount -= 3;
      break;

    // ORW A, @RWx
    case 0xa8: case 0xa9: case 0xaa: case 0xab:
      m_tmp16 = read_rwX(operand & 3);
      m_tmpea = getRWbank(operand & 3, m_tmp16);
      m_tmp16 = read_16(m_tmpea);
      m_acc |= m_tmp16;
      setNZ_16(m_acc & 0xffff);
      m_ps &= ~F_V;
      m_pc += 2;
      m_icount -= 6;
      break;

    // ORW A, @RWx+
    case 0xac: case 0xad: case 0xae: case 0xaf:
      m_tmp16 = read_rwX(operand & 3);
      write_rwX(operand & 3, m_tmp16 + 2);
      m_tmpea = getRWbank(operand & 3, m_tmp16);
      m_tmp16 = read_16(m_tmpea);
      m_acc |= m_tmp16;
      setNZ_16(m_acc & 0xffff);
      m_ps &= ~F_V;
      m_pc += 2;
      m_icount -= 8;
      break;

    // ORW A, @RWx + disp8
    case 0xb0: case 0xb1: case 0xb2: case 0xb3: case 0xb4: case 0xb5: case 0xb6: case 0xb7:
      m_tmp8 = read_8((m_pcb << 16) | (m_pc + 2));
      m_tmp16 = read_rwX(operand & 7) + int8_t(m_tmp8);
      m_tmpea = getRWbank(operand & 7, m_tmp16);
      m_tmp16 = read_16(m_tmpea);
      m_acc |= m_tmp16;
      setNZ_16(m_acc & 0xffff);
      m_ps &= ~F_V;
      m_pc += 3;
      m_icount -= 6;
      break;

    // ORW A, @RWx + disp16
    case 0xb8: case 0xb9: case 0xba: case 0xbb:
      m_tmp16 = read_16((m_pcb << 16) | (m_pc + 2));
      m_tmp16 = read_rwX(operand & 3) + int16_t(m_tmp16);
      m_tmpea = getRWbank(operand & 3, m_tmp16);
      m_tmp16 = read_16(m_tmpea);
      m_acc |= m_tmp16;
      setNZ_16(m_acc & 0xffff);
      m_ps &= ~F_V;
      m_pc += 4;
      m_icount -= 6;
      break;

    // ORW A, @RWx + RW7
    case 0xbc: case 0xbd:
      m_tmp16 = read_rwX(operand & 1) + read_rwX(7);
      m_tmpea = getRWbank(operand & 1, m_tmp16);
      m_tmp16 = read_16(m_tmpea);
      m_acc |= m_tmp16;
      setNZ_16(m_acc & 0xffff);
      m_ps &= ~F_V;
      m_pc += 2;
      m_icount -= 8;
      break;

    // XORW A, RWx
    case 0xc0: case 0xc1: case 0xc2: case 0xc3: case 0xc4: case 0xc5: case 0xc6: case 0xc7:
      m_tmp16 = read_rwX(operand & 7);
      m_acc ^= m_tmp16;
      setNZ_16(m_acc & 0xffff);
      m_ps &= ~F_V;
      m_pc += 2;
      m_icount -= 3;
      break;

    // XORW A, @RWx
    case 0xc8: case 0xc9: case 0xca: case 0xcb:
      m_tmp16 = read_rwX(operand & 3);
      m_tmpea = getRWbank(operand & 3, m_tmp16);
      m_tmp16 = read_16(m_tmpea);
      m_acc ^= m_tmp16;
      setNZ_16(m_acc & 0xffff);
      m_ps &= ~F_V;
      m_pc += 2;
      m_icount -= 6;
      break;

    // XORW A, @RWx+
    case 0xcc: case 0xcd: case 0xce: case 0xcf:
      m_tmp16 = read_rwX(operand & 3);
      write_rwX(operand & 3, m_tmp16 + 2);
      m_tmpea = getRWbank(operand & 3, m_tmp16);
      m_tmp16 = read_16(m_tmpea);
      m_acc ^= m_tmp16;
      setNZ_16(m_acc & 0xffff);
      m_ps &= ~F_V;
      m_pc += 2;
      m_icount -= 8;
      break;

    // XORW A, @RWx + disp8
    case 0xd0: case 0xd1: case 0xd2: case 0xd3: case 0xd4: case 0xd5: case 0xd6: case 0xd7:
      m_tmp8 = read_8((m_pcb << 16) | (m_pc + 2));
      m_tmp16 = read_rwX(operand & 7) + int8_t(m_tmp8);
      m_tmpea = getRWbank(operand & 7, m_tmp16);
      m_tmp16 = read_16(m_tmpea);
      m_acc ^= m_tmp16;
      setNZ_16(m_acc & 0xffff);
      m_ps &= ~F_V;
      m_pc += 3;
      m_icount -= 6;
      break;

    // XORW A, @RWx + disp16
    case 0xd8: case 0xd9: case 0xda: case 0xdb:
      m_tmp16 = read_16((m_pcb << 16) | (m_pc + 2));
      m_tmp16 = read_rwX(operand & 3) + int16_t(m_tmp16);
      m_tmpea = getRWbank(operand & 3, m_tmp16);
      m_tmp16 = read_16(m_tmpea);
      m_acc ^= m_tmp16;
      setNZ_16(m_acc & 0xffff);
      m_ps &= ~F_V;
      m_pc += 4;
      m_icount -= 6;
      break;

    // XORW A, @RWx + RW7
    case 0xdc: case 0xdd:
      m_tmp16 = read_rwX(operand & 1) + read_rwX(7);
      m_tmpea = getRWbank(operand & 1, m_tmp16);
      m_tmp16 = read_16(m_tmpea);
      m_acc ^= m_tmp16;
      setNZ_16(m_acc & 0xffff);
      m_ps &= ~F_V;
      m_pc += 2;
      m_icount -= 8;
      break;

    // DWBNZ RWx, disp8
    case 0xe0: case 0xe1: case 0xe2: case 0xe3: case 0xe4: case 0xe5: case 0xe6: case 0xe7:
      m_tmp16 = doDEC_16(read_rwX(operand & 7));
      write_rwX(operand & 7, m_tmp16);
      if (m_tmp16 != 0)
      {
        m_tmp8 = read_8((m_pcb << 16) | (m_pc + 2));
        m_pc = (m_pc + 3) + int8_t(m_tmp8);
        m_icount -= 7;
      }
      else
      {
        m_pc += 3;
        m_icount -= 6;
      }
      break;

    default:
      Unknown(operand);
      break;
  }
}

void CF2MC16::opcodes_ea77(uint8_t operand)
{
  switch (operand)
  {
    // ADDW RWx, A
    case 0x00: case 0x01: case 0x02: case 0x03: case 0x04: case 0x05: case 0x06: case 0x07:
      m_tmp16 = doADD_16(read_rwX(operand & 7), m_acc & 0xffff);
      write_rwX(operand & 0x7, m_tmp16);
      m_pc += 2;
      m_icount -= 3;
      break;

    // ADDW @RWx, A
    case 0x08: case 0x09: case 0x0a: case 0x0b:
      m_tmp16 = read_rwX(operand & 3);
      m_tmpea = getRWbank(operand & 3, m_tmp16);
      m_rmw = true;
      m_tmp16 = doADD_16(read_16(m_tmpea), m_acc & 0xffff);
      write_16(m_tmpea, m_tmp16);
      m_rmw = false;
      m_pc += 2;
      m_icount -= 6;
      break;

    // SUBW RWx, A
    case 0x20: case 0x21: case 0x22: case 0x23: case 0x24: case 0x25: case 0x26: case 0x27:
      m_tmp16 = doSUB_16(read_rwX(operand & 7), m_acc & 0xffff);
      write_rwX(operand & 0x7, m_tmp16);
      m_pc += 2;
      m_icount -= 3;
      break;

    // SUBW @RWx, A
    case 0x28: case 0x29: case 0x2a: case 0x2b:
      m_tmp16 = read_rwX(operand & 3);
      m_tmpea = getRWbank(operand & 3, m_tmp16);
      m_rmw = true;
      m_tmp16 = doSUB_16(read_16(m_tmpea), m_acc & 0xffff);
      write_16(m_tmpea, m_tmp16);
      m_rmw = false;
      m_pc += 2;
      m_icount -= 6;
      break;

    // SUBCW A, RWx
    case 0x40: case 0x41: case 0x42: case 0x43: case 0x44: case 0x45: case 0x46: case 0x47:
      m_tmp16 = doSUBC_16(m_acc & 0xffff, read_rwX(operand & 7));
      m_acc &= 0xffff0000;
      m_acc |= m_tmp16;
      m_pc += 2;
      m_icount -= 3;
      break;

    // NEGW RWx
    case 0x60: case 0x61: case 0x62: case 0x63: case 0x64: case 0x65: case 0x66: case 0x67:
      m_tmp16 = doSUB_16(0, read_rwX(operand & 7));
      write_rwX(operand & 0x7, m_tmp16);
      m_pc += 2;
      m_icount -= 3;
      break;

    // NEGW @RWx
    case 0x68: case 0x69: case 0x6a: case 0x6b:
      m_tmp16 = read_rwX(operand & 3);
      m_tmpea = getRWbank(operand & 3, m_tmp16);
      m_rmw = true;
      m_tmp16 = doSUB_16(0, read_16(m_tmpea));
      write_16(m_tmpea, m_tmp16);
      m_rmw = false;
      m_pc += 2;
      m_icount -= 6;
      break;

    // ANDW RWx, A
    case 0x80: case 0x81: case 0x82: case 0x83: case 0x84: case 0x85: case 0x86: case 0x87:
      m_tmp16 = read_rwX(operand & 7);
      m_tmp16 &= (m_acc & 0xffff);
      write_rwX(operand & 0x7, m_tmp16);
      setNZ_16(m_tmp16);
      m_ps &= ~F_V;
      m_pc += 2;
      m_icount -= 3;
      break;

    // ANDW @RWx, A
    case 0x88: case 0x89: case 0x8a: case 0x8b:
      m_tmp16 = read_rwX(operand & 3);
      m_tmpea = getRWbank(operand & 3, m_tmp16);
      m_rmw = true;
      m_tmp16 = read_16(m_tmpea);
      m_tmp16 &= (m_acc & 0xffff);
      write_16(m_tmpea, m_tmp16);
      m_rmw = false;
      setNZ_16(m_tmp16);
      m_ps &= ~F_V;
      m_pc += 2;
      m_icount -= 6;
      break;

    // ORW RWx, A
    case 0xa0: case 0xa1: case 0xa2: case 0xa3: case 0xa4: case 0xa5: case 0xa6: case 0xa7:
      m_tmp16 = read_rwX(operand & 7);
      m_tmp16 |= (m_acc & 0xffff);
      write_rwX(operand & 0x7, m_tmp16);
      setNZ_16(m_tmp16);
      m_ps &= ~F_V;
      m_pc += 2;
      m_icount -= 3;
      break;

    // ORW @RWx, A
    case 0xa8: case 0xa9: case 0xaa: case 0xab:
      m_tmp16 = read_rwX(operand & 3);
      m_tmpea = getRWbank(operand & 3, m_tmp16);
      m_rmw = true;
      m_tmp16 = read_16(m_tmpea);
      m_tmp16 |= (m_acc & 0xffff);
      write_16(m_tmpea, m_tmp16);
      m_rmw = false;
      setNZ_16(m_tmp16);
      m_ps &= ~F_V;
      m_pc += 2;
      m_icount -= 6;
      break;

    // XORW RWx, A
    case 0xc0: case 0xc1: case 0xc2: case 0xc3: case 0xc4: case 0xc5: case 0xc6: case 0xc7:
      m_tmp16 = read_rwX(operand & 7);
      m_tmp16 ^= (m_acc & 0xffff);
      write_rwX(operand & 0x7, m_tmp16);
      setNZ_16(m_tmp16);
      m_ps &= ~F_V;
      m_pc += 2;
      m_icount -= 3;
      break;

    // XORW @RWx, A
    case 0xc8: case 0xc9: case 0xca: case 0xcb:
      m_tmp16 = read_rwX(operand & 3);
      m_tmpea = getRWbank(operand & 3, m_tmp16);
      m_rmw = true;
      m_tmp16 = read_16(m_tmpea);
      m_tmp16 ^= (m_acc & 0xffff);
      write_16(m_tmpea, m_tmp16);
      m_rmw = false;
      setNZ_16(m_tmp16);
      m_ps &= ~F_V;
      m_pc += 2;
      m_icount -= 6;
      break;

    // NOTW RWx
    case 0xe0: case 0xe1: case 0xe2: case 0xe3: case 0xe4: case 0xe5: case 0xe6: case 0xe7:
      m_tmp16 = read_rwX(operand & 7) ^ 0xffff;
      write_rwX(operand & 0x7, m_tmp16);
      setNZ_16(m_tmp16);
      m_ps &= ~F_V;
      m_pc += 2;
      m_icount -= 3;
      break;

    // NOTW @RWx
    case 0xe8: case 0xe9: case 0xea: case 0xeb:
      m_tmp16 = read_rwX(operand & 3);
      m_tmpea = getRWbank(operand & 3, m_tmp16);
      m_rmw = true;
      m_tmp16 = read_16(m_tmpea) ^ 0xffff;
      write_16(m_tmpea, m_tmp16);
      m_rmw = false;
      setNZ_16(m_tmp16);
      m_ps &= ~F_V;
      m_pc += 2;
      m_icount -= 6;
      break;

    default:
      Unknown(operand);
      break;
  }
}

void CF2MC16::opcodes_ea78(uint8_t operand)
{
  switch (operand)
  {
    // MULU A, Rx
    case 0x00: case 0x01: case 0x02: case 0x03: case 0x04: case 0x05: case 0x06: case 0x07:
      m_tmp16 = read_rX(operand & 7);
      if (m_tmp16 == 0)
      {
        m_icount -= 4;
        m_acc &= 0xffff0000;
      }
      else
      {
        m_icount -= 8;
        m_tmp8aux = m_acc & 0xff;
        m_acc &= 0xffff0000;
        m_acc |= (m_tmp16 * m_tmp8aux) & 0xffff;
      }
      m_pc += 2;
      break;

    // MULU A, @RWx + disp8
    case 0x10: case 0x11: case 0x12: case 0x13: case 0x14: case 0x15: case 0x16: case 0x17:
      m_tmp8 = read_8((m_pcb << 16) | (m_pc + 2));
      m_tmp16 = read_rwX(operand & 7) + int8_t(m_tmp8);
      m_tmpea = getRWbank(operand & 7, m_tmp16);
      m_tmp16 = read_8(m_tmpea);
      if (m_tmp16 == 0)
      {
        m_icount -= 7;
        m_acc &= 0xffff0000;
      }
      else
      {
        m_icount -= 11;
        m_tmp8aux = m_acc & 0xff;
        m_acc &= 0xffff0000;
        m_acc |= (m_tmp16 * m_tmp8aux) & 0xffff;
      }
      m_pc += 3;
      break;

    // MULUW A, RWx
    case 0x20: case 0x21: case 0x22: case 0x23: case 0x24: case 0x25: case 0x26: case 0x27:
      m_tmp16 = read_rwX(operand & 7);
      if (m_tmp16 == 0)
      {
        m_icount -= 4;
        m_acc = 0;
      }
      else
      {
        m_icount -= 12;
        m_acc = m_tmp16 * (m_acc & 0xffff);
      }
      m_pc += 2;
      break;

    // MULUW A, @RWx + disp8
    case 0x30: case 0x31: case 0x32: case 0x33: case 0x34: case 0x35: case 0x36: case 0x37:
      m_tmp8 = read_8((m_pcb << 16) | (m_pc + 2));
      m_tmp16 = read_rwX(operand & 7) + int8_t(m_tmp8);
      m_tmpea = getRWbank(operand & 7, m_tmp16);
      m_tmp16 = read_16(m_tmpea);
      if (m_tmp16 == 0)
      {
        m_icount -= 7;
        m_acc = 0;
      }
      else
      {
        m_icount -= 15;
        m_acc = m_tmp16 * (m_acc & 0xffff);
      }
      m_pc += 3;
      break;

    // MULUW A, @RWx + disp16
    case 0x38: case 0x39: case 0x3a: case 0x3b:
      m_tmp16 = read_16((m_pcb << 16) | (m_pc + 2));
      m_tmp16 = read_rwX(operand & 3) + int16_t(m_tmp16);
      m_tmpea = getRWbank(operand & 3, m_tmp16);
      m_tmp16 = read_16(m_tmpea);
      if (m_tmp16 == 0)
      {
        m_icount -= 7;
        m_acc = 0;
      }
      else
      {
        m_icount -= 15;
        m_acc = m_tmp16 * (m_acc & 0xffff);
      }
      m_pc += 4;
      break;

    // MULUW A, @RWx + RW7
    case 0x3c: case 0x3d:
      m_tmp16 = read_rwX(operand & 1) + read_rwX(7);
      m_tmpea = getRWbank(operand & 1, m_tmp16);
      m_tmp16 = read_16(m_tmpea);
      if (m_tmp16 == 0)
      {
        m_icount -= 9;
        m_acc = 0;
      }
      else
      {
        m_icount -= 17;
        m_acc = m_tmp16 * (m_acc & 0xffff);
      }
      m_pc += 2;
      break;

    // DIVUW A, RWx
    case 0xa0: case 0xa1: case 0xa2: case 0xa3: case 0xa4: case 0xa5: case 0xa6: case 0xa7:
      m_ps &= ~(F_V|F_C);
      m_tmp16 = read_rwX(operand & 7);
      if (m_tmp16)
      {
        m_tmp32 = m_acc / m_tmp16;
        m_tmp16 = (m_acc % m_tmp16) & 0xffff;

        // overflow?
        if (m_tmp32 >= 0x10000)
        {
          m_ps |= F_V;
          m_icount -= 7;
        }
        else    // normal operation
        {
          m_acc &= ~0xffff;
          m_acc |= (m_tmp32 & 0xffff);
          write_rwX(operand & 7, m_tmp16);
          m_icount -= 22;
        }
      }
      else    // divide by zero
      {
        m_ps |= (F_V|F_C);
        m_icount -= 4;
      }
      m_pc += 2;
      break;

    default:
      Unknown(operand);
      break;
  }
}

void CF2MC16::opcodes_rwiea79(uint8_t operand)
{
  switch (operand & 0x1f)
  {
    // MOVEA RWx, @RWy + disp8
    case 0x10: case 0x11: case 0x12: case 0x13: case 0x14: case 0x15: case 0x16: case 0x17:
      m_tmp8 = read_8((m_pcb << 16) | (m_pc + 2));
      m_tmp16 = read_rwX(operand & 7) + int8_t(m_tmp8);
      write_rwX((operand>>5) & 0x7, m_tmp16);
      m_pc += 3;
      m_icount -= 3;
      break;

    // MOVEA RWx, @RWy + disp16
    case 0x18: case 0x19: case 0x1a: case 0x1b:
      m_tmp16 = read_16((m_pcb << 16) | (m_pc + 2));
      m_tmp16 = read_rwX(operand & 3) + int16_t(m_tmp16);
      write_rwX((operand>>5) & 0x7, m_tmp16);
      m_pc += 4;
      m_icount -= 3;
      break;

    // MOVEA RWx, @RWy + RW7
    case 0x1c: case 0x1d:
      m_tmp16 = read_rwX(operand & 1) + read_rwX(7);
      write_rwX((operand>>5) & 0x7, m_tmp16);
      m_pc += 2;
      m_icount -= 5;
      break;

    default:
      Unknown(operand);
      break;
  }
}

void CF2MC16::opcodes_riea7a(uint8_t operand)
{
  if ((operand & 0x1f) == 0x1f)
  {
    // MOV Rx, addr16
    m_tmp16 = read_16((m_pcb << 16) | (m_pc + 2));
    if (m_prefix_valid)
    {
      m_prefix_valid = false;
      m_tmp8 = read_8((m_prefix << 16) | m_tmp16);
    }
    else
    {
      m_tmp8 = read_8((m_dtb<<16) | m_tmp16);
    }
    write_rX((operand>>5) & 0x7, m_tmp8);
    setNZ_8(m_tmp8);
    m_pc += 4;
    m_icount -= 5;
  }
  else if (operand & 0x08)
  {
    Unknown(operand);
  }
  else if (operand & 0x10)
  {
    // MOV Rx, @RWy + disp8
    m_tmp16 = read_rwX(operand & 7) + int8_t(read_8((m_pcb << 16) | (m_pc + 2)));
    m_tmpea = getRWbank(operand & 0x7, m_tmp16);
    m_tmp8 = read_8(m_tmpea);
    write_rX((operand >> 5) & 0x7, m_tmp8);
    setNZ_8(m_tmp8);
    m_pc += 3;
    m_icount -= 6;
  }
  else
  {
    // MOV Rx, Ry
    m_tmp8 = read_rX(operand & 0x7);
    write_rX((operand >> 5) & 0x7, m_tmp8);
    setNZ_8(m_tmp8);
    m_pc += 2;
    m_icount -= 3;
  }
}

void CF2MC16::opcodes_rwiea7b(uint8_t operand)
{
  if ((operand & 0x1f) == 0x1f)
  {
    // MOVW RWx, addr16
    m_tmp16 = read_16((m_pcb << 16) | (m_pc + 2));
    if (m_prefix_valid)
    {
      m_prefix_valid = false;
      m_tmp16 = read_16((m_prefix << 16) | m_tmp16);
    }
    else
    {
      m_tmp16 = read_16((m_dtb << 16) | m_tmp16);
    }
    write_rwX((operand >> 5) & 0x7, m_tmp16);
    setNZ_16(m_tmp16);
    m_pc += 4;
    m_icount -= 6;
  }
  else if (operand & 0x08)
  {
    Unknown(operand);
  }
  else if (operand & 0x10)
  {
    // MOVW RWx, @RWy + disp8
    m_tmp16 = read_rwX(operand & 7) + int8_t(read_8((m_pcb << 16) | (m_pc + 2)));
    m_tmpea = getRWbank(operand & 0x7, m_tmp16);
    m_tmp16 = read_16(m_tmpea);
    write_rwX((operand >> 5) & 0x7, m_tmp16);
    setNZ_16(m_tmp16);
    m_pc += 3;
    m_icount -= 7;
  }
  else
  {
    // MOVW RWx, RWy
    m_tmp16 = read_rwX(operand & 0x7);
    write_rwX((operand >> 5) & 0x7, m_tmp16);
    setNZ_16(m_tmp16);
    m_pc += 2;
    m_icount -= 4;
  }
}

void CF2MC16::opcodes_eari7c(uint8_t operand)
{
  if ((operand & 0x1f) == 0x1f)
  {
    // MOV addr16, Rx
    m_tmp8 = read_rX((operand >> 5) & 0x7);
    m_tmp16 = read_16((m_pcb << 16) | (m_pc + 2));
    if (m_prefix_valid)
    {
      m_prefix_valid = false;
      write_8((m_prefix << 16) | m_tmp16, m_tmp8);
    }
    else
    {
      write_8((m_dtb << 16) | m_tmp16, m_tmp8);
    }
    setNZ_8(m_tmp8);
    m_pc += 4;
    m_icount -= 5;
  }
  else if (operand & 0x08)
  {
    Unknown(operand);
  }
  else if (operand & 0x10)
  {
    // MOV @RWx + disp8, Ry
    m_tmp8 = read_rX((operand >> 5) & 0x7);
    m_tmp16 = read_rwX(operand & 0x7) + int8_t(read_8((m_pcb << 16) | (m_pc + 2)));
    m_tmpea = getRWbank(operand & 0x7, m_tmp16);
    write_8(m_tmpea, m_tmp8);
    setNZ_8(m_tmp8);
    m_pc += 3;
    m_icount -= 6;
  }
  else
  {
    // MOV Rx, Ry
    m_tmp8 = read_rX((operand >> 5) & 0x7);
    write_rX(operand & 0x7, m_tmp8);
    setNZ_8(m_tmp8);
    m_pc += 2;
    m_icount -= 3;
  }
}

void CF2MC16::opcodes_earwi7d(uint8_t operand)
{
  if ((operand & 0x1f) == 0x1f)
  {
    // MOVW addr16, RWx
    m_tmp16aux = read_rwX((operand >> 5) & 0x7);
    m_tmp16 = read_16((m_pcb << 16) | (m_pc + 2));
    if (m_prefix_valid)
    {
      m_prefix_valid = false;
      write_16((m_prefix << 16) | m_tmp16, m_tmp16aux);
    }
    else
    {
      write_16((m_dtb << 16) | m_tmp16, m_tmp16aux);
    }
    setNZ_16(m_tmp16aux);
    m_pc += 4;
    m_icount -= 5;
  }
  else if (operand & 0x08)
  {
    Unknown(operand);
  }
  else if (operand & 0x10)
  {
    // MOVW @RWx + disp8, RWy
    m_tmp16aux = read_rwX((operand >> 5) & 0x7);
    m_tmp16 = read_rwX(operand & 0x7) + int8_t(read_8((m_pcb << 16) | (m_pc + 2)));
    m_tmpea = getRWbank(operand & 0x7, m_tmp16);
    write_16(m_tmpea, m_tmp16aux);
    setNZ_16(m_tmp16aux);
    m_pc += 3;
    m_icount -= 6;
  }
  else
  {
    // MOVW RWx, RWy
    m_tmp16 = read_rwX((operand >> 5) & 0x7);
    write_rwX(operand & 0x7, m_tmp16);
    setNZ_16(m_tmp16);
    m_pc += 2;
    m_icount -= 3;
  }
}

void CF2MC16::opcodes_rwiea7f(uint8_t operand)
{
  if (operand & 0x18)
  {
    Unknown(operand);
  }
  else
  {
    // XCHW RWx, RWy
    m_tmp16 = read_rwX(operand & 0x7);
    m_tmp16aux = read_rwX((operand>>5) & 0x7);
    write_rwX((operand>>5) & 0x7, m_tmp16);
    write_rwX(operand & 0x7, m_tmp16aux);
    m_pc += 2;
    m_icount -= 7;
  }
}

void CF2MC16::take_irq_vector(uint8_t irq_vector)
{
  take_irq();

  uint32_t uVecAddr = 0xfffffc - (irq_vector * 4);
  m_pc = read_16(uVecAddr);
  m_pcb = read_8(uVecAddr + 2);
}

// note: this function must not use m_tmp8/m_tmp16
void CF2MC16::take_irq()
{
  push_16_ssp(m_acc>>16);
  push_16_ssp(m_acc & 0xffff);
  push_16_ssp((m_dpr<<8) | m_adb);
  push_16_ssp((m_dtb<<8) | m_pcb);
  push_16_ssp(m_pc);
  push_16_ssp(m_ps);

  m_ps |= F_S;
}
