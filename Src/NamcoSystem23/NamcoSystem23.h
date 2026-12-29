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
 * NamcoSystem23.h
 *
 * Namco System 23 (Time Crisis II): an R4650 main CPU, an H8/3002 sub CPU
 * (sound, the C352, and the JVS I/O), the C361 text layer, the C404 mixer and
 * the 3D chips (C417, C412, C421, C435); and System 22.5 (Final Furlong), the
 * board before it, with Super System 22's sprites. The port follows MAME's
 * namco/namcos23.cpp. See NamcoSystem23.cpp.
 *
 * Based on original work by R. Belmont, Ryan Holtz, Phil Stroffolino and
 * Olivier Galibert in MAME. Portions Copyright (c) R. Belmont, Ryan Holtz,
 * Phil Stroffolino and Olivier Galibert, used under the BSD 3-Clause License:
 * see Docs/README.txt.
 */

#ifndef INCLUDED_NAMCOSYSTEM23_H
#define INCLUDED_NAMCOSYSTEM23_H

#include "Supermodel.h"
#include "Model3/IEmulator.h"
#include "CPU/MIPS3/R4650.h"
#include "CPU/H8/H83002.h"
#include "Sound/C352.h"
#include "NamcoSystem23/NamcoSystem23Poly.h"
#include "NamcoSystem23/NamcoTSSIO.h"
#include "NamcoSystem23/NamcoAMC.h"
#include "NamcoSystem23/NamcoFCA1.h"
#include "NamcoSystem23/NamcoGMEN.h"
#include "NamcoSystem23/NamcoSTR.h"
#include "NamcoSystem23/MC6850.h"
#include "NamcoSystem22/NamcoSystem22Link.h"
#include "NamcoSystem22/NamcoWheelMotor.h"
#include "Game.h"
#include "Util/NewConfig.h"
#include <cstdint>
#include <memory>
#include <vector>

class CInputs;
class COutputs;
class CNamcoSystem23Render;
class CNetServer;

class CNamcoSystem23: public IEmulator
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
  // (paused, or closing: the handlebar isn't held)
  bool PauseThreads(void) override
  {
    m_wheelMotor.Stop();
    return true;
  }
  bool ResumeThreads(void) override { return true; }

  CNamcoSystem23(Util::Config::Node &config, CInputs *inputs, COutputs *outputs, std::shared_ptr<CNetServer> server = nullptr);
  ~CNamcoSystem23(void);

  // The screen: 25.6 MHz pixel clock, 814 x 525 (MAME's)
  static constexpr int TOTAL_LINES = 525, VISIBLE_LINES = 480;
  static constexpr double FRAME_HZ = 25600000.0 / (814.0 * 525.0);
  static constexpr int MAIN_CLOCK = 16934400 * 2 * 5;   // 169.344 MHz (MAME's BUSCLOCK * 5)
  static constexpr int SUB_CLOCK = 16934400;            // the H8/3002 (MAME's H8CLOCK)

private:
  // Writes the texture banks and the sprite tiles as BMP files (DumpTextures)
  void DumpTextures(void) const;

  // The main CPU's address space
  class CMainBus: public IR4650Bus
  {
  public:
    CMainBus(CNamcoSystem23 &board): b(board) {}
    uint8_t Read8(uint32_t addr) override;
    uint16_t Read16(uint32_t addr) override { return b.Read16(addr); }
    uint32_t Read32(uint32_t addr) override;
    void Write8(uint32_t addr, uint8_t data) override;
    void Write16(uint32_t addr, uint16_t data) override { b.Write16(addr, data, 0xFFFF); }
    void Write32(uint32_t addr, uint32_t data) override;
    bool IsSteady(uint32_t addr) override;
  private:
    CNamcoSystem23 &b;
  };
  uint16_t Read16(uint32_t addr);
  void Write16(uint32_t addr, uint16_t data, uint16_t mask);
  // Super System 23 Evolution 2 (Crisis Zone): its registers, then the rest
  // of its map, which is System 23's 0x10000000 up
  bool Evo2Read16(uint32_t addr, uint16_t &data);
  bool Evo2Write16(uint32_t addr, uint16_t data, uint16_t mask);
  // System 22.5 (the Gorgon; Final Furlong): the sprites' and the fog's
  // registers, then the rest of its map, which is System 23's at other addresses
  bool GorgonRead16(uint32_t addr, uint16_t &data);
  bool GorgonWrite16(uint32_t addr, uint16_t data, uint16_t mask);
  static uint32_t GorgonToSystem23(uint32_t addr);
  uint32_t Read32Slow(uint32_t addr);
  uint16_t DMARead16(uint32_t addr);
  void RunC435DMA();
  void Write32Slow(uint32_t addr, uint32_t data);
  void LogUnmapped(const char *what, uint32_t addr, uint32_t data);

  // Interrupts (MAME's irq_update): the causes and the CPU lines they drive
  // (IRQ_C450, IRQ_C451: Evolution 2's DMA done, the C435's flush)
  enum : uint32_t { IRQ_VBLANK = 1, IRQ_C361 = 2, IRQ_SUBCPU = 4, IRQ_C435 = 8, IRQ_C422 = 0x10, IRQ_RS232 = 0x20, IRQ_C450 = 0x40, IRQ_C451 = 0x80 };
  // The C361's own flag for its line interrupt, kept with the causes but on no
  // interrupt line: the game reads it at 0682000C after it has acknowledged the
  // interrupt itself, which must leave it set
  static constexpr uint32_t C361_LINE_FLAG = 0x100;
  void SetCause(uint32_t cause, bool on);
  void UpdateIRQs();

  // The sub CPU's side of the board (the H8/3002's pins and external bus)
  class CSubHost: public IH83002Host
  {
  public:
    CSubHost(CNamcoSystem23 &board): b(board) {}
    uint8_t ExtRead8(uint32_t addr) override { return b.SubRead8(addr); }
    uint16_t ExtRead16(uint32_t addr) override { return b.SubRead16(addr); }
    void ExtWrite8(uint32_t addr, uint8_t data) override { b.SubWrite16(addr & ~1u, uint16_t(data << ((addr & 1) ? 0 : 8)), (addr & 1) ? 0x00FF : 0xFF00); }
    void ExtWrite16(uint32_t addr, uint16_t data) override { b.SubWrite16(addr, data, 0xFFFF); }
    uint8_t PortRead(int port) override { return b.SubPortRead(port); }
    void PortWrite(int port, uint8_t data, uint8_t ddr) override { b.SubPortWrite(port, data, ddr); }
    void SCITransmit(int ch, uint8_t data) override { b.SubSCITransmit(ch, data); }
    uint8_t SCISync(int ch, int tx) override { return b.SubSCISync(ch, tx); }
    uint16_t ADCInput(int ch) override { (void) ch; return 0; }
  private:
    CNamcoSystem23 &b;
  };
  uint8_t SubRead8(uint32_t addr);
  uint16_t SubRead16(uint32_t addr);
  void SubWrite16(uint32_t addr, uint16_t data, uint16_t mask);
  uint8_t SubPortRead(int port);
  void SubPortWrite(int port, uint8_t data, uint8_t ddr);
  void SubSCITransmit(int ch, uint8_t data);
  uint8_t SubSCISync(int ch, int tx);
  void RunSub(double states);
  void SubChipEnables();

  // The RTC4543 and the settings chip, on the sub CPU's SCI1 (clocked)
  bool m_rtcCE = false, m_settingsCE = false;
  int m_rtcBit = 0;
  uint8_t m_rtcRegs[7] = {};
  int m_settingsBit = 0;
  uint8_t m_settingsAddr = 0, m_settingsValue = 0;
  void UpdateInputs();

  // The TSS-I/O board, on the sub CPU's SCI0 (JVS)
  class CIOHost: public INamcoTSSIOHost
  {
  public:
    CIOHost(CNamcoSystem23 &board): b(board) {}
    void JVSFromIO(uint8_t data) override
    {
      if (!(b.m_subPortB & 1)) b.m_sub.SCIReceive(0, data);
      if (b.m_amcPresent) b.m_amc.JVSToIO(data);
    }
  private:
    CNamcoSystem23 &b;
  };
  CIOHost m_ioHost{ *this };
  CNamcoTSSIO m_io;
  bool m_ioPresent = false;
  // The AMC board, after m_io on the bus: every board hears the others
  class CAMCHost: public INamcoTSSIOHost
  {
  public:
    CAMCHost(CNamcoSystem23 &board): b(board) {}
    void JVSFromIO(uint8_t data) override
    {
      if (!(b.m_subPortB & 1)) b.m_sub.SCIReceive(0, data);
      if (b.m_ioPresent) b.m_io.JVSToIO(data);
    }
  private:
    CNamcoSystem23 &b;
  };
  CAMCHost m_amcHost{ *this };
  CNamcoAMC m_amc;
  CNamcoWheelMotor m_wheelMotor;    // (ForceFeedback) its motor
  std::vector<uint8_t> m_amcROM;
  bool m_amcPresent = false;
  double m_amcOwed = 0;

  // Race On!'s steering wheel motor board, on the RS-232 port: only with force
  // feedback on, and its ROM there
  CNamcoSTR m_str;
  CMC6850 m_rs232;
  std::vector<uint8_t> m_strROM;
  bool m_strPresent = false;
  double m_strOwed = 0;
  double m_strReplyOwed = 0;
  static constexpr uint16_t STR_POWER_LINE = 0x0080;    // of the I/O board's outputs (its 0008 is a lamp)
  CNamcoFCA1 m_fca;           // (in place of m_io)
  bool m_fcaPresent = false;
  void UpdateFCA1Inputs();
  double m_ioOwed = 0;
  bool m_testSwitch = false, m_testKeyWas = false;
  static constexpr unsigned kReelCountsPerFrame = 8;   // Angler King's reel at full speed (a guess)
  uint16_t m_reelCount = 0;               // its encoder
  static constexpr int REST_FRAMES = 900; // some games' controls (see UpdateInputs) stay in the middle for this long after a reset
  int m_restFrames = 0;
  bool m_asca3 = false;       // the I/O board is an ASCA-3 (Downhill Bikers)
  double m_pedalCount = 0;    // (the ASCA-3) the pedal's rotary encoder
  // (the encoder's counts a frame with the accelerator full down: MAME's key
  // speed for it, not a measured pedalling rate)
  static constexpr double kPedalCountsPerFrame = 8.0;

  bool LoadROMs(const ROMSet &rom_set);
  void RunLine(int line);
  void MakeImage();
  void WriteDump();

  Util::Config::Node &m_config;
  CInputs *m_inputs;
  COutputs *m_outputs;
  std::shared_ptr<CNetServer> m_server;
  Game m_game;
  CNamcoSystem23Render *m_render = nullptr;
  SuperAA *m_superAA = nullptr;

  // ROMs (as native 32-bit words of the big-endian space; see R4650.h)
  std::vector<uint32_t> m_programROM, m_dataROM;
  std::vector<uint8_t> m_subROM, m_c352ROM, m_textureROM, m_tilemapLROM, m_tilemapHROM, m_ioROM, m_spriteROM;
  std::vector<uint32_t> m_pointROM;
  std::vector<uint32_t> m_defaultNVRAM;  // the game's NVRAM when cleared (its "nvram" region; else zeros)

  // RAM (native 32-bit words)
  std::vector<uint32_t> m_mainRAM, m_sharedRAM, m_nvram, m_textRAM, m_paletteRAM;
  uint16_t m_c404[0x400] = {};            // the C404's registers and gamma RAM (0x800 bytes)
  bool m_linkRight = false;   // the cabinet's side: Left/Red (false) or Right/Blue (the NamcoSystem23LinkRight option)
  NamcoSystem22::CLink m_link;     // the C422, the link (System 22's C139; its buffer is here)
  std::vector<uint16_t> m_c417RAM, m_c412SDRAMA, m_c412SDRAMB, m_c412SRAM, m_c412PCZ, m_c421DRAMA, m_c421DRAMB, m_c421SRAM;
  uint32_t m_c412Addr = 0, m_c421Addr = 0;
  uint16_t m_c417Addr = 0;
  uint32_t m_c417PointAddr = 0;
  bool m_c417TestMode = false;
  uint16_t m_c412Status = 0;
  uint16_t m_c412Control = 0;             // bit 2: the fog table in use
  uint16_t m_c412Flags = 0;               // bit 0: fog on
  // System 22.5's: Super System 22's sprite attributes and fog
  uint16_t m_spriteAttr[CNamcoSystem23Poly::MAX_SPRITES][4] = {};   // the C404's: depth (2 words), colour, fog
  uint16_t m_spriteAttrIndex = 0;         // the next word written
  uint16_t m_czAttr[8] = {};              // see CNamcoSystem23Poly::SetFogBanks()
  uint16_t m_czRAM[4][0x100] = {};
  uint32_t m_c435DMAAddr = 0;
  uint32_t m_c435DMASize = 0;
  uint32_t m_c435DMAPos = 0;              // the DMA running: how far it is, in bytes
  uint32_t m_c435DMAEnd = 0;              // and where it ends (0: none running)
  bool m_c435Interrupted = false;         // the C435 has raised its interrupt
  bool m_evo2 = false;                    // Super System 23 Evolution 2
  bool m_gorgon = false;                  // System 22.5
  bool m_gmen = false;                    // the game has a GMEN (camera) board: Gunmen Wars, Race On!, Final Furlong 2
  bool m_raceOn = false;
  bool m_motocross = false;               // Motocross Go!: it has an AMC board too
  bool m_horse = false;                   // the Final Furlongs' controls
  bool m_raft = false;                    // Rapid River: the paddle, and the seat's motion base
  static constexpr int RAFT_CORNERS = 4;
  uint16_t m_raftPressure[RAFT_CORNERS] = {};   // the base's sensors, 16 bits
  int m_raftLines = 0;                    // lines since they last changed
  void RunSteeringBoard();
  void UpdateRaft();
  CNamcoGMEN m_gmenBoard;                 // (only Race On! uses it)
  int m_mainClock = MAIN_CLOCK;

  // The main CPU
  CMainBus m_mainBus{ *this };
  CR4650 m_main;
  uint32_t m_irqCause = 0;
  bool m_vblankActive = false;            // (MAME's m_ctl_vbl_active)
  int m_c361Line = 0;                     // the C361's interrupt line (0x1FF: none)
  bool m_c361Armed = false;
  uint16_t m_c361XScroll = 0, m_c361YScroll = 0;
  uint16_t m_rowScroll[VISIBLE_LINES] = {};
  uint8_t m_ctlLED = 0;
  bool m_subRunning = false;

  // The 3D
  class CPolyHost: public INamcoSystem23PolyHost
  {
  public:
    CPolyHost(CNamcoSystem23 &board): b(board) {}
    void C435IRQ(bool on) override
    {
      if (b.m_evo2)
        return;
      b.SetCause(IRQ_C435, on);
      b.m_c435Interrupted = on;
    }
    void FlushIRQ(bool on) override { if (b.m_evo2) b.SetCause(IRQ_C451, on); }
  private:
    CNamcoSystem23 &b;
  };
  CPolyHost m_polyHost{ *this };
  CNamcoSystem23Poly m_poly;
  std::vector<uint32_t> m_pens;           // the palette's colours (0x8000)

  // The sub CPU
  CSubHost m_subHost{ *this };
  CH83002 m_sub;
  CC352 m_c352;
  double m_subOwed = 0;
  uint64_t m_subTime = 0;                 // the sub CPU's states since power on (held in reset as well)
  uint64_t SubNow() const { return m_subTime + uint64_t(m_sub.Elapsed()); }

  // Sound: the C352's samples (88.2 kHz, 192 sub CPU states each), resampled
  // to the output rate each frame
  static constexpr int SUB_STATES_PER_SAMPLE = 192;     // MAME's C352CLOCK / C352DIV = 25.4016 MHz / 288
  void UpdateSound();
  void GenerateSound(size_t n);
  void ResetAudio();
  void MixAudio();
  std::vector<float> m_snd[4];            // the C352's samples, from sample m_sndBase
  uint64_t m_sndBase = 0;
  uint64_t m_outCount = 0;                // samples output
  double m_outRate = 44100.0;
  double m_sampleRemainder = 0;
  std::vector<float> m_outL, m_outR, m_outRL, m_outRR;
  uint8_t m_subPort8 = 0x02, m_subPortA = 0, m_subPortB = 0x50;
  unsigned m_subUnmappedLogs = 0;

  int m_line = 0;
  uint64_t m_frameNumber = 0;
  std::vector<uint32_t> m_image;          // the software picture (640 x 480, 0x00RRGGBB)
  // The GPU renderer's frame (made at vblank, drawn at the end of the frame)
  bool m_softwareRender = false;          // SoftwareRendering: drawn in software (the reference)
  NamcoSystem23GPUList m_gpuList;
  std::vector<uint32_t> m_textLayer;      // 640 x 480, 0xAARRGGBB (A: 0 clear, FF opaque, else its weight)
  std::vector<uint16_t> m_gpuStencil;     // the C412's SRAM at vblank
  uint32_t m_bgColor = 0;
  unsigned m_unmappedLogs = 0;
};

#endif  // INCLUDED_NAMCOSYSTEM23_H
