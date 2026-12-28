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
 * NamcoSystem21.h
 *
 * Namco System 21, the later DSP board (Starblade, Solvalou, Air Combat, Cyber
 * Sled): two 68000s (master and slave), five TMS320C25 DSPs (Namco C67: one
 * master, four slaves) turning the display list into flat shaded quads, a C68
 * I/O MCU (M37450), a 6809 running the sound (C140, YM2151), and the C355
 * sprites. See NamcoSystem21.cpp; the port follows MAME's namcos21_c67.cpp. Also
 * Driver's Eyes (MAME's namcos21_de.cpp): this board with one DSP.
 *
 * Based on original work by Phil Stroffolino, David Haywood, Naibo, Angelo
 * Salese and K.Wilkins in MAME. Portions Copyright (c) Phil Stroffolino, David
 * Haywood, Naibo, Angelo Salese and K.Wilkins, used under the BSD 3-Clause
 * License: see Docs/README.txt.
 */

#ifndef INCLUDED_NAMCOSYSTEM21_H
#define INCLUDED_NAMCOSYSTEM21_H

#include "Supermodel.h"
#include "Model3/IEmulator.h"
#include "CPU/Bus.h"
#include "CPU/68K/68K.h"
#include "CPU/TMS32025/TMS32025.h"
#include "CPU/M740/M740.h"
#include "CPU/M6809/M6809.h"
#include "Sound/C140.h"
#include "NamcoSystem21/NamcoSystem21Video.h"
#include "NamcoSystem22/NamcoSystem22Link.h"
#include "Network/NetServer.h"
#include "Game.h"
#include "Util/NewConfig.h"
#include <cstdint>
#include <memory>
#include <vector>

class CInputs;
class COutputs;
class CNamcoSystem21Render;
class CYM2151;   // (its header, through ymfm, can't follow windows.h's min and max)

class CNamcoSystem21: public IEmulator
{
public:
  // IEmulator
  void SaveState(CBlockFile *SaveState) override;
  void LoadState(CBlockFile *SaveState) override;
  bool SupportsSaveStates(void) const override { return true; }
  void SaveNVRAM(CBlockFile *NVRAM) override;
  void LoadNVRAM(CBlockFile *NVRAM) override;
  void ClearNVRAM(void) override;
  double GetNativeRefreshRateHz(void) const override;
  void RunFrame(void) override;
  void RenderFrame(void) override;
  void Reset(void) override;
  const Game &GetGame(void) const override { return m_game; }
  void AttachRenderers(IRender2D *Render2DPtr, IRender3D *Render3DPtr, SuperAA *superAA) override;
  Result Init(const Game &game, const ROMSet &rom_set) override;
  bool PauseThreads(void) override { return true; }
  bool ResumeThreads(void) override { return true; }

  CNamcoSystem21(Util::Config::Node &config, CInputs *inputs, COutputs *outputs, std::shared_ptr<CNetServer> server = nullptr);
  ~CNamcoSystem21(void);

private:
  enum { MASTER = 0, SLAVE = 1 };

  // A 68000's address space (big-endian, 16-bit data bus)
  class C68KBus: public IBus
  {
  public:
    C68KBus(CNamcoSystem21 &board, int cpu): b(board), m_cpu(cpu) {}
    UINT8 Read8(UINT32 addr) override;
    UINT16 Read16(UINT32 addr) override { return b.ReadWord(m_cpu, addr & 0xFFFFFE); }
    UINT32 Read32(UINT32 addr) override { return UINT32(Read16(addr)) << 16 | Read16(addr + 2); }
    void Write8(UINT32 addr, UINT8 data) override;
    void Write16(UINT32 addr, UINT16 data) override { b.WriteWord(m_cpu, addr & 0xFFFFFE, data, 0xFFFF); }
    void Write32(UINT32 addr, UINT32 data) override { Write16(addr, UINT16(data >> 16)); Write16(addr + 2, UINT16(data)); }
  private:
    CNamcoSystem21 &b;
    int m_cpu;
  };
  uint16_t ReadWord(int cpu, uint32_t addr);
  void WriteWord(int cpu, uint32_t addr, uint16_t data, uint16_t mask);

  // The C148s (one each 68000): interrupt levels and acknowledges; the
  // master's also the sound CPU's and the sub CPUs' resets
  struct C148
  {
    uint8_t cpu = 0, ex = 0, pos = 0, sci = 0, vblank = 0, bus = 0;
  };
  uint16_t C148Read(int cpu, uint32_t offset);
  void C148Write(int cpu, uint32_t offset, uint16_t data);
  void C148Reset(int cpu);
  void SetLine(int cpu, int level, bool asserted, bool hold = false);
  void UpdateIRQ(int cpu);
  static int IRQAck(int level);
  void SoundReset(uint8_t data);          // master C148 ext1
  void ResetSubCPUs(bool asserted);       // master C148 ext2: the slave 68000, the C68, the DSPs

  // The DSPs (MAME's namcos21_dsp_c67): the master, and one slave doing the
  // four slaves' work at 4 times the clock (as MAME)
  class CMasterDSPBus: public ITMS32025Bus
  {
  public:
    CMasterDSPBus(CNamcoSystem21 &board): b(board) {}
    uint16_t ProgramRead(uint16_t addr) override;
    void     ProgramWrite(uint16_t addr, uint16_t data) override;
    uint16_t DataRead(uint16_t addr) override;
    void     DataWrite(uint16_t addr, uint16_t data) override;
    uint16_t IORead(unsigned port) override;
    void     IOWrite(unsigned port, uint16_t data) override;
    int      HOLD() override { return 0; }
  private:
    CNamcoSystem21 &b;
  };
  class CSlaveDSPBus: public ITMS32025Bus
  {
  public:
    CSlaveDSPBus(CNamcoSystem21 &board): b(board) {}
    uint16_t ProgramRead(uint16_t addr) override;
    void     ProgramWrite(uint16_t addr, uint16_t data) override;
    uint16_t DataRead(uint16_t addr) override { (void) addr; return 0; }
    void     DataWrite(uint16_t addr, uint16_t data) override { (void) addr; (void) data; }
    uint16_t IORead(unsigned port) override;
    void     IOWrite(unsigned port, uint16_t data) override;
    int      HOLD() override { return 0; }
  private:
    CNamcoSystem21 &b;
  };
  // Driver's Eyes' DSP: one TMS320C25 with an uploaded program (MAME's
  // namcos21_dsp, Winning Run's)
  class CDEDSPBus: public ITMS32025Bus
  {
  public:
    CDEDSPBus(CNamcoSystem21 &board): b(board) {}
    uint16_t ProgramRead(uint16_t addr) override;
    void     ProgramWrite(uint16_t addr, uint16_t data) override;
    uint16_t DataRead(uint16_t addr) override;
    void     DataWrite(uint16_t addr, uint16_t data) override;
    uint16_t IORead(unsigned port) override;
    void     IOWrite(unsigned port, uint16_t data) override;
    int      BIO() override { return 0; }
    int      HOLD() override { return 0; }
  private:
    CNamcoSystem21 &b;
  };
  uint16_t DECuskeyRead();
  void DERenderWrite(uint16_t data);
  void DECompleteWrite(uint16_t data);
  bool DEReadWord(uint32_t addr, uint16_t &data);
  bool DEWriteWord(uint32_t addr, uint16_t data, uint16_t mask);

  void ResetDSPs(bool asserted);
  void DSPDeviceReset();
  void Kickstart();
  void ResetKickstart();
  uint16_t CuskeyRead();
  void TransmitWordToSlave(uint16_t data);
  void TransferDSPData(bool first);
  uint16_t ReadWordFromSlaveInput();
  uint16_t InputBytesAdvertisedForSlave();
  void DSPRAMWrite(unsigned offset, uint16_t data, uint16_t mask);
  int32_t PointROM(uint32_t offset) const { return m_pointROM[offset & 0xFFFFF]; }
  void RenderSlaveOutput(uint16_t data);

  // The C68 I/O MCU (an M37450 with Namco's internal ROM, MAME's namcoc68)
  class CC68Bus: public IM740Bus
  {
  public:
    CC68Bus(CNamcoSystem21 &board): b(board) {}
    uint8_t Read(uint16_t addr) override;
    void    Write(uint16_t addr, uint8_t data) override;
    uint8_t PortRead(int port) override;
    void    PortWrite(int port, uint8_t data) override;
    uint8_t ADRead(int channel) override;
  private:
    CNamcoSystem21 &b;
  };
  void UpdateInputs();

  // The sound CPU (6809), the C140 and the YM2151
  class CSoundBus: public IM6809Bus
  {
  public:
    CSoundBus(CNamcoSystem21 &board): b(board) {}
    uint8_t Read(uint16_t addr) override;
    void    Write(uint16_t addr, uint8_t data) override;
  private:
    CNamcoSystem21 &b;
  };
  void UpdateSound();
  void MixAudio();
  void ResetAudio();

  bool LoadROMs(const ROMSet &rom_set);
  void RunSlice();
  void Run68K(int cpu, int cycles);
  void VBlank();
  void MakeFrame();
  void WriteDump();

  Util::Config::Node &m_config;
  CInputs *m_inputs;
  COutputs *m_outputs;
  std::shared_ptr<CNetServer> m_server;
  Game m_game;
  CNamcoSystem21Render *m_render = nullptr;
  SuperAA *m_superAA = nullptr;
  bool m_softwareRender = false;

  // ROMs
  std::vector<uint8_t> m_masterROM, m_slaveROM, m_dataROM, m_edataROM, m_audioROM, m_spriteROM, m_c68ROM, m_nvramDefault;
  std::vector<uint16_t> m_c67ROM, m_c140ROM;
  std::vector<int32_t> m_pointROM;        // 24-bit words (MAME's point24 region)

  // RAM
  std::vector<uint8_t> m_masterRAM, m_slaveRAM, m_sharedRAM, m_nvram, m_dpram, m_c139RAM;
  std::vector<uint16_t> m_paletteRAM, m_paletteExt, m_spriteRAM;
  uint16_t m_spritePosition[4] = {};
  uint16_t m_videoEnable = 0;

  // The 68000s
  C68KBus m_masterBus{ *this, MASTER }, m_slaveBus{ *this, SLAVE };
  M68KCtx m_68K[2];
  C148 m_c148[2];
  uint8_t m_lines[2] = {};                // the levels asserted (bit n: level n)
  uint8_t m_held[2] = {};                 // ... of those, the ones cleared by their acknowledge (MAME's HOLD_LINE)
  int m_irqLevel[2] = {};
  bool m_slaveHalted = true;              // held in reset by the master's C148
  int m_slaveResetPending = -1;           // (a change of the slave's reset line made while the master ran)
  int m_activeCPU = -1;                   // the 68000 running, -1 none

  // The DSPs
  CMasterDSPBus m_masterDSPBus{ *this };
  CSlaveDSPBus m_slaveDSPBus{ *this };
  CTMS32025 m_masterDSP, m_slaveDSP;
  bool m_dspsHalted = true, m_dspsPresent = false;
  bool m_slaveDSPRunning = false, m_slaveDSPResetPending = false;
  std::vector<uint16_t> m_masterDSPProgram, m_slaveDSPProgram, m_dspRAM;
  static constexpr unsigned DSP_BUF_MAX = 4096 * 12;
  static constexpr unsigned PTRAM_SIZE = 0x20000;
  std::vector<uint8_t> m_pointRAM;
  uint8_t m_depthcue[2][0x400] = {};
  struct DSPState
  {
    uint16_t masterPortData[0x10];
    uint16_t masterSourceAddress;
    uint16_t masterDDrawBuffer[256];
    int32_t masterDDrawSize;
    int32_t masterFinished;
    int32_t slaveBytesAvailable, slaveBytesAdvertised, slaveInputStart;
    int32_t slaveOutputSize;
    int32_t slaveActive;
    uint32_t pointRAMIndex;
    uint16_t pointRAMControl;
    uint32_t pointROMIndex;
    int32_t pointData;
    int32_t pointDataAvailable;
    int32_t needKickstart;
  } m_dsp = {};
  std::vector<uint16_t> m_slaveInput, m_slaveOutput;
  enum { STARBLADE = 1, SOLVALOU, CYBERSLED, AIRCOMBAT, DRIVEYES };
  int m_gameType = STARBLADE;

  // Driver's Eyes' DSP
  CDEDSPBus m_deDSPBus{ *this };
  CTMS32025 m_deDSP;
  bool m_deDSPSuspended = true;           // (until its program is loaded)
  bool m_deDSPRunning = false, m_deDSPResetPending = false;
  std::vector<uint16_t> m_deDSPProgram, m_polyData, m_dspComRAM, m_pointROM16;
  static constexpr unsigned DE_MAX_POLY_PARAM = 256 * 3 + 1;
  struct DEDSPState
  {
    uint16_t comRAMControl[8];
    uint16_t polyBuf[DE_MAX_POLY_PARAM];
    uint32_t polyIndex, polySize;
    uint32_t pointROMAddr;
    uint16_t busy, complete;
  } m_deDSPState = {};
  NamcoSystem22::CLink m_link;                 // (Driver's Eyes: the C139, the link between the screens' boards)
  enum { SCREEN_CENTRE, SCREEN_LEFT, SCREEN_RIGHT };
  int m_screen = SCREEN_CENTRE;           // (Driver's Eyes: which screen's board this is)

  // The C68
  CC68Bus m_c68Bus{ *this };
  CM740 m_c68;
  bool m_c68Halted = true;
  uint8_t m_playerMux = 0;
  uint8_t m_mcuB = 0xFF, m_mcuC = 0xFF, m_mcuH = 0xFF, m_dsw = 0xFF, m_analog[8] = {};
  uint8_t m_mcuDI0 = 0xFF;                // (Driver's Eyes: the gearbox)
  int m_gear = 0;                         // (Driver's Eyes: 0 neutral, 1-6)
  bool m_shiftUpWas = false, m_shiftDownWas = false;

  // Sound
  CSoundBus m_soundBus{ *this };
  CM6809 m_soundCPU;
  bool m_soundHalted = true;
  int m_audioBank = 0;
  std::vector<uint8_t> m_soundRAM;
  CC140 m_c140;
  std::unique_ptr<CYM2151> m_ym2151;
  uint64_t m_soundCycles = 0;             // the 6809's clocks run so far
  uint64_t m_c140Done = 0, m_ymDone = 0;  // the samples made so far
  std::vector<float> m_c140L, m_c140R, m_ymL, m_ymR;   // this frame's
  std::vector<float> m_outL, m_outR, m_rearL, m_rearR;   // (rear: Cyber Sled's and Driver's Eyes' speakers)
  struct MB87077                          // (Driver's Eyes: the speakers' volumes)
  {
    uint8_t data = 0, control = 0;
    uint16_t latch[4] = { 0x7F, 0x7F, 0x7F, 0x7F };
  } m_mb87077[2];
  void MB87077Write(int chip, int offset, uint8_t data);
  double m_outRate = 0.0, m_sampleRemainder = 0.0;

  // Video
  NamcoSystem21::CPolygons m_polygons;
  NamcoSystem21::CSprites m_sprites;
  std::vector<uint16_t> m_spriteLayer;    // (native resolution)
  std::vector<uint16_t> m_pens;           // (software: the final pens)
  std::vector<uint32_t> m_image;          // (software: the image, 0xAARRGGBB)
  std::vector<uint32_t> m_palette;        // (the colours, 0x00RRGGBB)
  bool m_frameValid = false;

  // Scheduling
  uint64_t m_frameNumber = 0;
  double m_frac[5] = {};
  bool m_testSwitch = false, m_testKeyWas = false;
};

#endif  // INCLUDED_NAMCOSYSTEM21_H
