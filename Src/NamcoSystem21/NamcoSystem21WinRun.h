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
 * NamcoSystem21WinRun.h
 *
 * Namco System 21, the original board (Winning Run, Winning Run Suzuka GP,
 * Winning Run '91): three 68000s (master, slave, and the GPU drawing a bitmap
 * layer), one TMS320C25 DSP (its program uploaded by the master) turning the
 * display list into flat shaded quads, a C65 I/O MCU (HD63705), a 6809 running
 * the sound (C140, YM2151, two MB87077 volume controls). See
 * NamcoSystem21WinRun.cpp; the port follows MAME's namcos21.cpp and
 * namcos21_dsp.cpp.
 *
 * Based on original work by Phil Stroffolino, David Haywood, K.Wilkins, Angelo
 * Salese, Fabio Priuli, Philip Bennett and hap in MAME. Portions Copyright (c)
 * Phil Stroffolino, David Haywood, K.Wilkins, Angelo Salese, Fabio Priuli,
 * Philip Bennett and hap, used under the BSD 3-Clause License: see
 * Docs/README.txt.
 */

#ifndef INCLUDED_NAMCOSYSTEM21WINRUN_H
#define INCLUDED_NAMCOSYSTEM21WINRUN_H

#include "Supermodel.h"
#include "Model3/IEmulator.h"
#include "CPU/Bus.h"
#include "CPU/68K/68K.h"
#include "CPU/TMS32025/TMS32025.h"
#include "CPU/HD63705/HD63705.h"
#include "CPU/M6809/M6809.h"
#include "Sound/C140.h"
#include "NamcoSystem21/NamcoSystem21Video.h"
#include "Network/NetServer.h"
#include "Game.h"
#include "Util/NewConfig.h"
#include <cstdint>
#include <memory>
#include <vector>

class CInputs;
class COutputs;
class CNamcoSystem21Render;
class CYM2151;

class CNamcoSystem21WinRun: public IEmulator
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

  CNamcoSystem21WinRun(Util::Config::Node &config, CInputs *inputs, COutputs *outputs, std::shared_ptr<CNetServer> server = nullptr);
  ~CNamcoSystem21WinRun(void);

private:
  enum { MASTER = 0, SLAVE = 1, GPU = 2, NUM_68K = 3 };

  class C68KBus: public IBus
  {
  public:
    C68KBus(CNamcoSystem21WinRun &board, int cpu): b(board), m_cpu(cpu) {}
    UINT8 Read8(UINT32 addr) override;
    UINT16 Read16(UINT32 addr) override { return b.ReadWord(m_cpu, addr & 0xFFFFFE); }
    UINT32 Read32(UINT32 addr) override { return UINT32(Read16(addr)) << 16 | Read16(addr + 2); }
    void Write8(UINT32 addr, UINT8 data) override;
    void Write16(UINT32 addr, UINT16 data) override { b.WriteWord(m_cpu, addr & 0xFFFFFE, data, 0xFFFF); }
    void Write32(UINT32 addr, UINT32 data) override { Write16(addr, UINT16(data >> 16)); Write16(addr + 2, UINT16(data)); }
  private:
    CNamcoSystem21WinRun &b;
    int m_cpu;
  };
  uint16_t ReadWord(int cpu, uint32_t addr);
  void WriteWord(int cpu, uint32_t addr, uint16_t data, uint16_t mask);
  uint16_t ReadGPU(uint32_t addr);
  void WriteGPU(uint32_t addr, uint16_t data, uint16_t mask);

  // The C148s (one each 68000)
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
  void ResetSubCPUs(bool asserted);       // master C148 ext2: the slave, the GPU, the C65
  void ApplySubResets();

  // The DSP (MAME's namcos21_dsp)
  class CDSPBus: public ITMS32025Bus
  {
  public:
    CDSPBus(CNamcoSystem21WinRun &board): b(board) {}
    uint16_t ProgramRead(uint16_t addr) override;
    void     ProgramWrite(uint16_t addr, uint16_t data) override;
    uint16_t DataRead(uint16_t addr) override;
    void     DataWrite(uint16_t addr, uint16_t data) override;
    uint16_t IORead(unsigned port) override;
    void     IOWrite(unsigned port, uint16_t data) override;
    int      BIO() override { return 0; }
    int      HOLD() override { return 0; }
  private:
    CNamcoSystem21WinRun &b;
  };
  uint16_t CuskeyRead();
  void RenderWrite(uint16_t data);
  void DSPCompleteWrite(uint16_t data);

  // The C65 (an HD63705 with Namco's internal ROM, MAME's namcoc65)
  class CC65Bus: public IHD63705Bus
  {
  public:
    CC65Bus(CNamcoSystem21WinRun &board): b(board) {}
    uint8_t Read(uint16_t addr) override;
    void    Write(uint16_t addr, uint8_t data) override;
  private:
    CNamcoSystem21WinRun &b;
  };
  void UpdateInputs();

  // The sound CPU (6809), the C140, the YM2151, the MB87077s
  class CSoundBus: public IM6809Bus
  {
  public:
    CSoundBus(CNamcoSystem21WinRun &board): b(board) {}
    uint8_t Read(uint16_t addr) override;
    void    Write(uint16_t addr, uint8_t data) override;
  private:
    CNamcoSystem21WinRun &b;
  };
  void MB87077Write(int chip, int offset, uint8_t data);
  void UpdateSound();
  void MixAudio();
  void ResetAudio();

  // Video
  void DrawBitmapLines(int lastLine);     // the bitmap layer's lines up to lastLine (MAME's partial updates)
  void MakeFrame();
  void WriteDump();

  bool LoadROMs(const ROMSet &rom_set);
  void RunSlice();
  void Run68K(int cpu, int cycles);
  void ScanLine(int line);

  Util::Config::Node &m_config;
  CInputs *m_inputs;
  COutputs *m_outputs;
  std::shared_ptr<CNetServer> m_server;
  Game m_game;
  CNamcoSystem21Render *m_render = nullptr;
  SuperAA *m_superAA = nullptr;
  bool m_softwareRender = false;

  // ROMs
  std::vector<uint8_t> m_masterROM, m_slaveROM, m_gpuROM, m_dataROM, m_gdataROM, m_audioROM, m_c65ROM, m_c65Internal, m_nvramDefault;
  std::vector<uint16_t> m_pointROM, m_c140ROM;

  // RAM
  std::vector<uint8_t> m_masterRAM, m_slaveRAM, m_gpuRAM, m_gpuComRAM, m_sharedRAM, m_nvram, m_dpram, m_c139RAM, m_dsp26RAM;
  std::vector<uint16_t> m_paletteRAM, m_paletteExt;

  // The 68000s
  C68KBus m_masterBus{ *this, MASTER }, m_slaveBus{ *this, SLAVE }, m_gpuBus{ *this, GPU };
  M68KCtx m_68K[NUM_68K];
  C148 m_c148[NUM_68K];
  uint8_t m_lines[NUM_68K] = {};
  uint8_t m_held[NUM_68K] = {};
  int m_irqLevel[NUM_68K] = {};
  bool m_subHeld = true;                  // the slave, the GPU and the C65 held in reset (master C148 ext2)
  bool m_subResetRequest = false;
  int m_activeCPU = -1;

  // The GPU's bitmap layer
  std::vector<uint8_t> m_gpuVideoRAM;     // 0x400 lines of 0x200
  uint8_t m_gpuVideoRAMMask = 0;
  uint16_t m_gpuColor = 0;
  uint16_t m_gpuRegister[8] = {};
  uint8_t m_posIRQLine = 0;
  uint8_t m_videoEnable = 0;

  // The DSP
  CDSPBus m_dspBus{ *this };
  CTMS32025 m_dsp;
  bool m_dspSuspended = true;
  bool m_dspRunning = false, m_dspResetPending = false;
  std::vector<uint16_t> m_dspProgram, m_polyData, m_dspComRAM;
  static constexpr unsigned PTRAM_SIZE = 0x20000;
  static constexpr unsigned MAX_POLY_PARAM = 256 * 3 + 1;
  std::vector<uint8_t> m_pointRAM;
  struct DSPState
  {
    uint16_t comRAMControl[8];
    uint16_t polyBuf[MAX_POLY_PARAM];
    uint32_t polyIndex, polySize;
    uint32_t pointROMAddr;
    uint32_t pointRAMIndex;
    uint16_t pointRAMControl;
    uint16_t busy, complete;
  } m_dspState = {};
  enum { WINRUN = 1, WINRUNGP, WINRUN91 };
  int m_gameType = WINRUN91;

  // The C65
  CC65Bus m_c65Bus{ *this };
  CHD63705 m_c65;
  uint8_t m_c65RAM[0x40] = {};            // (its registers at 00-3F: MAME's RAM there)
  uint8_t m_analogCtrl = 0, m_analogData = 0xAA, m_analogComplete = 0;
  uint8_t m_mcuB = 0xFF, m_mcuC = 0xFF, m_mcuH = 0xFF, m_dsw = 0xFF, m_analog[8] = {};

  // Sound
  CSoundBus m_soundBus{ *this };
  CM6809 m_soundCPU;
  bool m_soundHalted = true;
  int m_audioBank = 0;
  std::vector<uint8_t> m_soundRAM;
  CC140 m_c140;
  std::unique_ptr<CYM2151> m_ym2151;
  struct MB87077
  {
    uint8_t data = 0, control = 0;
    uint16_t latch[4] = { 0x7F, 0x7F, 0x7F, 0x7F };
  } m_mb87077[2];
  uint64_t m_soundCycles = 0;
  uint64_t m_c140Done = 0, m_ymDone = 0;
  std::vector<float> m_c140L, m_c140R, m_ymL, m_ymR;
  std::vector<float> m_outFL, m_outFR, m_outRL, m_outRR;
  double m_outRate = 0.0, m_sampleRemainder = 0.0;

  // Video
  NamcoSystem21::CPolygons m_polygons;
  std::vector<uint16_t> m_bitmapLayer;    // (native: base | pen, 0xFFFF where transparent)
  std::vector<uint16_t> m_lineInfo;       // (per line: the background pen, pri | enable << 8)
  int m_linesDrawn = 0;                   // the bitmap layer's lines drawn this frame
  std::vector<uint16_t> m_pens;
  std::vector<uint32_t> m_image;
  std::vector<uint32_t> m_palette;
  bool m_frameValid = false;

  // Scheduling
  int m_line = 0;                         // the scan line running (0: the first visible)
  uint64_t m_frameNumber = 0;
  double m_frac[6] = {};
  bool m_testSwitch = false, m_testKeyWas = false;
};

#endif  // INCLUDED_NAMCOSYSTEM21WINRUN_H
