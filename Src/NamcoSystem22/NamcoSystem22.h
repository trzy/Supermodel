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
 * NamcoSystem22.h
 *
 * Namco System 22: 68020 main CPU, two TMS320C25 DSPs (Namco C71) that turn
 * the display list into polygons, an M37702 (Namco C74) running the C352
 * sound chip, and the video board (polygons, text layer, mixer). See
 * NamcoSystem22.cpp.
 *
 * Based on original work by Phil Stroffolino, hap and R. Belmont in MAME.
 * Portions Copyright (c) Phil Stroffolino, hap and R. Belmont, used under the
 * BSD 3-Clause License: see Docs/README.txt.
 */

#ifndef INCLUDED_NAMCOSYSTEM22_H
#define INCLUDED_NAMCOSYSTEM22_H

#include "Supermodel.h"
#include "Model3/IEmulator.h"
#include "CPU/Bus.h"
#include "CPU/68K/68K.h"
#include "CPU/TMS32025/TMS32025.h"
#include "CPU/M37710/M37710.h"
#include "Sound/C352.h"
#include "NamcoSystem22/NamcoSystem22Video.h"
#include "NamcoSystem22/NamcoSystem22Poly.h"
#include "NamcoSystem22/NamcoSystem22Link.h"
#include "NamcoSystem22/NamcoWheelMotor.h"
#include "Network/NetServer.h"
#include "Game.h"
#include "Util/NewConfig.h"
#include <cstdint>
#include <memory>
#include <vector>

class CInputs;
class COutputs;
class CNamcoSystem22Render;

class CNamcoSystem22: public IEmulator, public IBus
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
  // (paused, or closing: the wheel isn't held)
  bool PauseThreads(void) override
  {
    m_wheelMotor.Stop();
    return true;
  }
  bool ResumeThreads(void) override { return true; }

  // 68020 address space (IBus): big-endian, 32-bit data bus
  UINT8 Read8(UINT32 addr) override;
  UINT16 Read16(UINT32 addr) override;
  UINT32 Read32(UINT32 addr) override;
  void Write8(UINT32 addr, UINT8 data) override;
  void Write16(UINT32 addr, UINT16 data) override;
  void Write32(UINT32 addr, UINT32 data) override;

  CNamcoSystem22(Util::Config::Node &config, CInputs *inputs, COutputs *outputs, std::shared_ptr<CNetServer> server = nullptr);
  ~CNamcoSystem22(void);

private:
  // Writes the texture banks and the sprite tiles as BMP files (DumpTextures)
  void DumpTextures(void) const;

  // A 32-bit bus cycle with a byte lane mask (bits 31-24 = the byte at the
  // aligned address), as MAME's handlers see it
  uint32_t ReadLong(uint32_t addr, uint32_t mask);
  void WriteLong(uint32_t addr, uint32_t data, uint32_t mask);
  uint32_t ReadLongSuper(uint32_t addr, uint32_t mask);   // (Super System 22's map)
  void WriteLongSuper(uint32_t addr, uint32_t data, uint32_t mask);

  // System controller (C383): interrupts, DSP and MCU control
  uint8_t SysconRead(unsigned offset) const { return m_syscontrol[offset & 0x1F]; }
  void SysconWrite(unsigned offset, uint8_t data);
  void SysconIRQLevel(unsigned offset, uint8_t data);
  void SysconIRQAck(unsigned offset);
  void SysconDSPControl(uint8_t data);
  void SetLevel(int level, bool asserted);
  void UpdateIRQ();
  static int IRQAck(int level);
  void RaiseIRQ(unsigned line);           // syscon line (S22: 0 = position, 4 = vblank; Super 22: 0 = vblank, 1 = position)
  unsigned VBlankLine() const { return m_super ? 0 : 4; }
  unsigned PositionLine() const { return m_super ? 1 : 0; }

  // The text layer's registers
  uint16_t TilemapAttrRead(unsigned offset) const;
  void TilemapAttrWrite(unsigned offset, uint16_t data, uint16_t mask);
  void PosIRQUpdate();

  // Keycus (protection / random numbers)
  uint16_t KeycusRead(unsigned offset);
  uint16_t Rand();

  // The I/O board (MAME's HLE of its C74: handle_driving_io)
  void UpdateInputs();
  void OpticalLine();
  void OpticalUpdate();
  void OpticalPulse(int param);
  void DrivingIO();
  void DrivingMotor();

  // Super System 22: the sound MCU (M37710S4) reads the controls itself
  // (MAME's mcu_port4/5/6, mcu_adc_r)
  uint8_t MCUPortRead(int port);
  void MCUPortWrite(int port, uint8_t data);
  uint16_t MCUADCRead(int channel);

  // The DSPs (C71 = TMS320C25 with Namco's internal ROM): the master turns
  // the display list into transformed polygons, the slave ... (MAME simulates
  // its output: simulate_slavedsp)
  class CMasterDSPBus: public ITMS32025Bus
  {
  public:
    CMasterDSPBus(CNamcoSystem22 &board): b(board) {}
    uint16_t ProgramRead(uint16_t addr) override;
    void     ProgramWrite(uint16_t addr, uint16_t data) override;
    uint16_t DataRead(uint16_t addr) override;
    void     DataWrite(uint16_t addr, uint16_t data) override;
    uint16_t IORead(unsigned port) override;
    void     IOWrite(unsigned port, uint16_t data) override;
    int      BIO() override { return b.m_dspMasterBioz; }
    uint16_t DR() override { return b.m_serialSlaveToMasterCurrent; }
  private:
    CNamcoSystem22 &b;
  };
  class CSlaveDSPBus: public ITMS32025Bus
  {
  public:
    CSlaveDSPBus(CNamcoSystem22 &board): b(board) {}
    uint16_t ProgramRead(uint16_t addr) override;
    void     ProgramWrite(uint16_t addr, uint16_t data) override { (void) addr; (void) data; }
    uint16_t DataRead(uint16_t addr) override;
    void     DataWrite(uint16_t addr, uint16_t data) override;
    uint16_t IORead(unsigned port) override;
    void     IOWrite(unsigned port, uint16_t data) override { (void) port; (void) data; }
    int      BIO() override { return 1; }
    void     DX(uint16_t data) override { b.m_serialSlaveToMasterNext = data; }
  private:
    CNamcoSystem22 &b;
  };
  void MasterEnable(bool enable);
  void SlaveEnable(bool enable);
  uint16_t DSPRAM16Read(unsigned offset);
  void DSPRAM16Write(unsigned offset, uint16_t data);
  int32_t PointRead(uint32_t offs) const;
  void PointWrite(uint32_t offs, uint32_t data);
  void PDPCommands(uint16_t offs);
  void PDPScatter(uint16_t &offs);
  void PolygonRAMWritten(unsigned offset);
  void UploadToSlave(uint16_t data);
  void RunDSPs();

  // The sound MCU (C74 = M37702 with Namco's internal ROM) and the C352
  class CMCUBus: public IBus
  {
  public:
    CMCUBus(CNamcoSystem22 &board): b(board) {}
    UINT8 Read8(UINT32 addr) override;
    UINT16 Read16(UINT32 addr) override;
    UINT32 Read32(UINT32 addr) override { return Read16(addr) | (UINT32(Read16(addr + 2)) << 16); }
    void Write8(UINT32 addr, UINT8 data) override;
    void Write16(UINT32 addr, UINT16 data) override;
    void Write32(UINT32 addr, UINT32 data) override { Write16(addr, UINT16(data)); Write16(addr + 2, UINT16(data >> 16)); }
  private:
    uint16_t ReadWord(uint32_t addr);
    void WriteWord(uint32_t addr, uint16_t data, uint16_t mask);
    CNamcoSystem22 &b;
  };
  void RunMCU();
  uint64_t MCUNow() const { return m_mcu.GetTotalCycles() + uint64_t(m_mcu.GetRunCycles()); }
  void UpdateSound();                     // the C352's samples up to now
  void GenerateSound(size_t n);
  void VolumeWrite(unsigned offset, uint8_t data);   // (Super 22's MB87078)
  void VolumeRecalc();
  void ResetAudio();
  void MixAudio();

  void VicsCopySpriteData();              // (Super 22)

  // Scheduling
  void LineEvents();
  void RunSlice();
  int  CurrentLine() const;

  bool LoadROMs(const ROMSet &rom_set);

  Util::Config::Node &m_config;
  CInputs   *m_inputs;
  COutputs  *m_outputs;
  std::shared_ptr<CNetServer> m_server;  // the network (the link)
  Game      m_game;
  bool      m_super = false;              // Super System 22
  bool      m_dirtDash = false;           // Dirt Dash (its own input layout)

  // System 22's DIP switches (0 = on)
  static constexpr uint32_t ALL_SWITCHES_OFF = 0xFFFFFFFF;
  static constexpr uint32_t SWITCH_2_1 = 0x00010000;
  static constexpr uint32_t SWITCH_2_2 = 0x00020000;
  uint32_t  m_dipSwitches = ALL_SWITCHES_OFF;
  bool      m_threeMonitors = false;      // Ridge Racer's three monitor version

  bool      m_airCombat = false;          // Air Combat 22 (its own input layout, no keycus)
  bool      m_timeCrisis = false;         // Time Crisis (a light gun at 430000)
  bool      m_tokyoWars = false;          // Tokyo Wars (a wheel, two pedals and two triggers)
  bool      m_cyberCommando = false;      // Cyber Commando (two analog sticks, the System 22 I/O board)
  bool      m_cyberCycles = false;        // Cyber Cycles (a bike: bank, throttle grip, brake lever)
  bool      m_propCycle = false;          // Prop Cycle (a handlebar stick, an optical pedal)
  bool      m_armadillo = false;          // Armadillo Racing (an optical trackball)
  bool      m_alpine = false;             // the skiing games (ski steps, step-lock motor)
  bool      m_alpineSurfer = false;       // Alpine Surfer (its program ROM banked)
  bool      m_alpineRacer2 = false;       // Alpine Racer 2 (PDP commands in its display list)
  CNamcoSystem22Render *m_render = nullptr;
  SuperAA   *m_superAA = nullptr;

  // Devices
  M68KCtx   m_68K;
  NamcoSystem22::CVideo m_videoChip;
  NamcoSystem22::CPolygons m_polygons;
  CNamcoWheelMotor m_wheelMotor;               // (ForceFeedback)
  bool m_hasWheelMotor = false;                // Rave Racer, Ace Driver, Victory Lap: see DrivingMotor
  bool m_wheelRelay = false;                   // its relay (as of the last frame), or Dirt Dash's
  NamcoSystem22::CLink m_link;                 // the C139 SCI (its buffer is here)

  // ROMs
  std::vector<uint8_t>  m_programROM;   // 2 MB, big-endian
  std::vector<uint8_t>  m_mcuDataROM;   // 512 KB (the C74's data ROM)
  std::vector<uint8_t>  m_textileROM;   // 16 MB, 16x16 8-bit texture tiles
  std::vector<uint8_t>  m_textilemapROM; // the texture tilemap and attributes
  std::vector<int32_t>  m_pointROM;     // 3D model data, sign-extended 24-bit words
  std::vector<uint8_t>  m_c352ROM;      // 16 MB of samples
  std::vector<uint8_t>  m_gammaPROMs;   // 0x300
  std::vector<uint16_t> m_c71ROM;       // the DSPs' internal ROM (0x1000 words), if found
  std::vector<uint8_t>  m_c74ROM;       // the sound MCU's internal ROM (16 KB), if found

  // RAM, in the 68020's byte order (byte n = address base + n) unless noted
  std::vector<uint8_t>  m_mainRAM;      // 128 KB
  std::vector<uint16_t> m_sharedRAM;    // 16K words, shared with the sound MCU (68020 60004000, MCU 4000)
  std::vector<uint32_t> m_polygonRAM;   // 32K words of 24 bits, shared with the master DSP
  std::vector<uint8_t>  m_czRAM;        // 32 KB, depth cueing table
  std::vector<uint8_t>  m_mixerRAM;     // 32 KB
  std::vector<uint8_t>  m_paletteRAM;   // 96 KB
  std::vector<uint8_t>  m_cgRAM;        // 128 KB, character RAM (the text tilemap at 1E000)
  std::vector<uint8_t>  m_eeprom;       // 8 KB (28C64)
  std::vector<uint8_t>  m_eepromDefault; // (Super 22: the game's defaults, MAME's "eeprom" region; empty if none)
  uint16_t m_tilemapAttr[8] = {};

  // Super System 22 only
  std::vector<uint8_t>  m_spriteROM;    // 16 MB, 32x32 8-bit sprite tiles
  std::vector<uint8_t>  m_workRAM;      // 256 KB at E00000
  std::vector<uint8_t>  m_spriteRAM;    // 32 KB at 980000 (C374)
  std::vector<uint8_t>  m_attributeRAM; // 0xA00 at 9A0000
  std::vector<uint8_t>  m_vicsData;     // 64 KB at 900000
  std::vector<uint8_t>  m_vicsControl;  // 0x80 at 940000
  std::vector<uint16_t> m_spotRAM;      // 0x800 words (through the port at 860000)
  int      m_spotRAMEnable = 0, m_spotRAMAddress = 0;
  uint16_t m_czAttr[8] = {};            // 810000
  std::vector<uint16_t> m_czBank[4];    // 4 x 0x100 words (810200, written to the banks czattr 4 enables)
  uint32_t m_czWritten[4] = { 1, 1, 1, 1 };   // (MAME's m_cz_was_written: the bank's table needs recalculating)
  int      m_chipselect = 0;
  uint8_t  m_mcuIOControl = 0, m_mcuOutData = 0;
  int      m_startLampBit = -1;           // Super 22: the MCU output of the start lamp (MAME's mcuout table), -1 if none
  // Alpine Racer's step-lock motor (MAME's alpine_state): 0 moving, 1 the
  // steps free, 2 locked; a move takes half a second (m_motorFrames)
  int32_t  m_motorStatus = 2, m_motorNext = 2, m_motorFrames = 0;
  uint32_t m_romBank = 0;               // Alpine Surfer: the bank at 200000 (0-2)
  uint16_t m_superInputs = 0xFFFF;      // MAME's INPUTS (active low)
  uint16_t m_gunX = 0, m_gunY = 0;      // Time Crisis's gun (0, 0: off screen)
  uint16_t m_adc[4] = {};
  // Prop Cycle's pedal and Armadillo Racing's trackball: optical sensors
  // whose pulses clock the MCU's timers A2/A3 as event counters (MAME's
  // pedal_update/trackball_update: the rates are read every 20 ms)
  struct OpticalTimer
  {
    double  period = 0.0;      // (us between pulses, 0 = stopped)
    double  remaining = 0.0;   // (us to the next pulse)
    int32_t param = 0;         // (MAME's: the timer and its up/down pin)
  } m_optical[2];
  double   m_opticalUpdate = 20000.0;  // (us to the next 20 ms read)
  int      m_pedal = 0;                // Prop Cycle: -127 (backward) to 127 (forward)
  double   m_trackX = 0.0, m_trackY = 0.0;   // Armadillo Racing: the ball's speed, -1 to 1

  // System controller and interrupts
  uint8_t  m_syscontrol[0x20] = {};
  unsigned m_irqState = 0, m_irqEnabled = 0;
  bool     m_levelAsserted[8] = {};
  int      m_irqLevel = 0;                // the level the 68020 sees
  bool     m_inRun = false;               // (the 68020 is running: a level change waits for the instruction to end)
  int      m_posIRQLine = -1;             // the line of the position interrupt, -1 = none

  // Keycus and the I/O board
  uint32_t m_random = 0x9D14ABD7;         // MAME's running_machine rand seed
  uint16_t m_keycusRNG = 0;
  int      m_keycusOffset = -1;           // the protection id's offset (-1 = none)
  uint16_t m_keycusID = 0;
  int      m_oldCoinState = 0;
  uint32_t m_credits1 = 0, m_credits2 = 0;
  uint16_t m_inputFlags = 0xFFFF;
  bool     m_testSwitch = false;          // the test switch (a slide switch: the Test key flips it)
  bool     m_testKeyWas = false;
  uint16_t m_steer = 0x800, m_gas = 0, m_brake = 0;
  // the driving games' A/D ranges and the offsets added for the shared RAM
  // (MAME's ADC ports and handle_driving_io; Ridge Racer's by default)
  struct DrivingSetup
  {
    uint16_t steerMin, steerMax, gasMax, brakeMax;
    uint16_t steerAdd, gasAdd, brakeAdd;
  } m_driving = { 0x280, 0xD80, 0x610, 0x610, 0x160, 884, 809 };

  // The DSPs
  // The sound MCU and the C352
  CMCUBus  m_mcuBus { *this };
  CM37710  m_mcu;
  CC352    m_c352;
  double   m_mcuFrac = 0.0;
  std::vector<float> m_snd[4];            // the C352's samples, from sample m_sndBase
  uint64_t m_sndBase = 0;
  uint64_t m_outCount = 0;                // samples output
  double   m_outRate = 0.0, m_sampleRemainder = 0.0;
  std::vector<float> m_outL, m_outR, m_outRL, m_outRR;
  uint8_t  m_volControl = 0;              // the MB87078 (Super 22)
  uint16_t m_volLatch[4] = { 0x7F, 0x7F, 0x7F, 0x7F };
  float    m_outputGain[4] = { 1.0f, 1.0f, 1.0f, 1.0f };   // the C352's outputs
  float    m_output2Speaker = 0.0f;       // the level of the cabinet's own speaker on output 2 (0: none)
  float    m_output3Speaker = 0.0f;       // and on output 3

  CMasterDSPBus m_masterBus { *this };
  CSlaveDSPBus  m_slaveBus { *this };
  CTMS32025 m_master, m_slave;
  bool     m_dspsPresent = false;         // (the C71 ROM was found)
  bool     m_masterOn = false, m_slaveOn = false;   // (out of reset)
  bool     m_dspIRQEnabled = false;
  std::vector<uint16_t> m_masterDataRAM;  // data 1000-3FFF
  std::vector<uint16_t> m_masterExtRAM;   // program and data 4000-7FFF
  std::vector<uint16_t> m_slaveExtRAM;    // program and data 8000-9FFF
  std::vector<uint32_t> m_pointRAM;       // 128K words of 24 bits (point address F00000)
  uint16_t m_dspMasterBioz = 0;
  uint32_t m_pointAddress = 0, m_pointData = 0;
  uint16_t m_dspRAMBank = 0, m_dspRAM16Latch = 0;
  enum { UPLOAD_READY, UPLOAD_DEST, UPLOAD_DATA };
  int      m_uploadState = UPLOAD_READY;
  uint16_t m_uploadDest = 0;
  uint16_t m_pdpBase = 0;
  uint64_t m_pdpFrame = 0;
  bool     m_pdpRenderDone = false;
  // The PDP waits on a "goto self" until its target is changed (the master DSP adds to
  // the list as the PDP goes)
  bool     m_pdpWaiting = false;
  uint16_t m_pdpWaitAt = 0;               // (the goto's address)
  uint32_t m_pdpTable = 0;                // (FFF8: the point address of FFF9's destinations)
  bool     m_renderRefresh = false;       // (the master's port 8 written: a new frame of direct quads)
  uint16_t m_serialSlaveToMasterNext = 0, m_serialSlaveToMasterCurrent = 0;
  unsigned m_renderBufSize = 0;
  uint16_t m_renderBuf[0x1C] = {};        // (the master's direct polygons: not drawn yet)
  double   m_masterFrac = 0.0, m_slaveFrac = 0.0;
  int64_t  m_serialClock = 0;             // DSP clocks to the next serial pulse

  // Timing
  int      m_line = 0;
  double   m_68kFrac = 0.0;
  uint64_t m_frameNumber = 0;
  uint64_t m_screenFrame = 0;             // MAME's screen frame number: counts up at the end of vblank

  // Video output
  bool m_softwareRender = false;          // SoftwareRendering: drawn in software (MAME's renderer: the reference)
  std::vector<uint32_t> m_image;          // (software)
  NamcoSystem22::GPUFrame m_gpuFrame;          // (the GPU)
  bool m_frameValid = false;
};

#endif  // INCLUDED_NAMCOSYSTEM22_H
