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
 * System32.h
 *
 * Sega System 32: NEC V60 main CPU, Z80 sound CPU with two YM3438s and an
 * RF5C68, tilemap generator, sprite engine drawing into a double-buffered
 * frame buffer, mixer. See System32.cpp.
 *
 * Sega System Multi 32 (Game::Stepping::SYSTEM32_MULTI): the same board with
 * a V70, one YM3438 and a MultiPCM, and two screens: a second I/O chip,
 * palette, mixer and set of sprite frame buffers.
 *
 * Dual-board games (F1 Exhaust Note): two System 32 boards joined by shared
 * RAM, one screen each. This board runs the second one (m_sub) beside it.
 */

#ifndef INCLUDED_SYSTEM32_H
#define INCLUDED_SYSTEM32_H

#include "Supermodel.h"
#include "Model3/IEmulator.h"
#include "Model3/93C46.h"
#include "CPU/Bus.h"
#include "CPU/V60/V60.h"
#include "CPU/Z80/Z80.h"
#include "CPU/V25/V25.h"
#include "System32/RF5C68.h"
#include "System32/System32Comm.h"
#include "System32/System32Video.h"
#include "Graphics/System32Render.h"
#include "Game.h"
#include "Util/NewConfig.h"
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

class CInputs;
class COutputs;
class CYM3438;   // (ymfm: included in System32.cpp, before windows.h and its min/max)
class CMultiPCM;

class CSystem32: public IEmulator, public IBus
{
public:
  // IEmulator
  void SaveState(CBlockFile *SaveState) override;
  void LoadState(CBlockFile *SaveState) override;
  bool SupportsSaveStates(void) const override { return true; }
  void SaveNVRAM(CBlockFile *NVRAM) override;
  void LoadNVRAM(CBlockFile *NVRAM) override;
  void ClearNVRAM(void) override;
  void RunFrame(void) override;
  void RenderFrame(void) override;
  void Reset(void) override;
  const Game &GetGame(void) const override { return m_game; }
  void AttachRenderers(IRender2D *Render2DPtr, IRender3D *Render3DPtr, SuperAA *superAA) override;
  Result Init(const Game &game, const ROMSet &rom_set) override;
  bool PauseThreads(void) override { return true; }
  bool ResumeThreads(void) override { return true; }

  // V60 program space (IBus)
  UINT8 Read8(UINT32 addr) override;
  UINT16 Read16(UINT32 addr) override;
  void Write8(UINT32 addr, UINT8 data) override;
  void Write16(UINT32 addr, UINT16 data) override;

  CSystem32(Util::Config::Node &config, CInputs *inputs, COutputs *outputs, std::shared_ptr<CNetServer> server = nullptr);
  ~CSystem32(void);

private:
  // The sound Z80's memory and I/O spaces
  class CSoundBus: public IBus
  {
  public:
    CSystem32 *board = nullptr;
    UINT8 Read8(UINT32 addr) override;
    void Write8(UINT32 addr, UINT8 data) override;
    UINT8 IORead8(UINT32 addr) override;
    void IOWrite8(UINT32 addr, UINT8 data) override;
  };

  // The V25 protection CPU's memory (Golden Axe 2): its ROM, and the MB8421
  // dual-port RAM it shares with the V60
  class CProtectionBus: public IBus
  {
  public:
    CSystem32 *board = nullptr;
    UINT8 Read8(UINT32 addr) override;
    void Write8(UINT32 addr, UINT8 data) override;
  };

  // Sega 315-5296 I/O chip: ports A-H (inputs, or output latches), the
  // 'SEGA' signature, CNT outputs, direction register
  struct IOChip
  {
    uint8_t outputLatch[8] = {};
    uint8_t dir = 0;
    uint8_t cnt = 0;
  };

  // 16-bit access with a byte lane mask, as MAME's handlers see it
  uint16_t ReadWord(uint32_t addr, uint16_t mask);
  void WriteWord(uint32_t addr, uint16_t data, uint16_t mask);

  // Main board (segas32.cpp). The I/O chip, palette and mixer: 0, or 1 for
  // the Multi 32's second screen
  void UpdateIRQState();
  void SignalV60IRQ(int which);
  int IRQAcknowledge();
  uint8_t IntControlRead(unsigned offset);
  void IntControlWrite(unsigned offset, uint8_t data);
  uint8_t IOChipRead(int chip, unsigned offset);
  void IOChipWrite(int chip, unsigned offset, uint8_t data);
  void IOPortOutput(int chip, unsigned port, uint8_t data);
  void IOCntOutput(int chip, uint8_t cnt);
  uint8_t IOPortInput(int chip, unsigned port);
  void PaletteWrite(int screen, unsigned offset, uint16_t data, uint16_t mask);
  uint16_t PaletteRead(int screen, unsigned offset);

  // Sprite control (segas32_v.cpp)
  uint8_t SpriteControlRead(unsigned offset);
  void UpdateSprites();
  void SpriteSwapBuffers();

  // Sound (segas32.cpp)
  void UpdateSoundIRQState();
  void SignalSoundIRQ(int which);
  void ClearSoundIRQ(int which);
  static int SoundIRQCallback(CZ80 *z80);
  void SetSoundReset(bool held);
  void YMSync();
  void SetPCMBank(uint8_t data);

  // Scheduling
  void LineEvents();
  void RunSlice();
  void RunTimers(int v60Cycles);
  void UpdateInputs();
  void BuildVideoFrame();

  // ROM regions
  bool LoadROMs(const ROMSet &rom_set);

  Util::Config::Node &m_config;
  CInputs   *m_inputs;
  COutputs  *m_outputs;
  std::shared_ptr<CNetServer> m_server;   // (the network: the communication board's link)
  Game      m_game;

  // Devices
  CV60          m_v60;
  CZ80          m_z80;
  CSystem32Comm m_comm;           // the communication board (on every board, as MAME; linked in a few games)
  CSoundBus     m_soundBus;
  CV25          m_v25;
  CProtectionBus m_protectionBus;
  bool          m_hasV25 = false;
  bool          m_has4Player = false;   // the 8255 with players 3 and 4 at C00060
  std::unique_ptr<CYM3438> m_ym[2];     // (the Multi 32 has one)
  CRF5C68       m_rf5c68;
  std::unique_ptr<CMultiPCM> m_multiPCM;  // the Multi 32's
  CSystem32Video m_videoChip;
  C93C46        m_eeprom;
  IOChip        m_io[2];                // (the Multi 32's second screen: the second)
  CSystem32Render *m_render = nullptr;
  SuperAA       *m_superAA = nullptr;

  // ROMs (MAME's region layouts)
  std::vector<uint8_t> m_maincpu;       // 2 MB, V60 program and data
  std::vector<uint8_t> m_soundROM;      // 4 MB, Z80 program (0-9FFF) and banks (8 KB at A000)
  std::vector<uint8_t> m_tileROM;       // 4 MB
  std::vector<uint8_t> m_spriteROM;     // 16 MB
  std::vector<uint8_t> m_mcuROM;        // 64 KB, V25 program (address lines unscrambled)
  std::vector<uint8_t> m_pcmROM;        // 4 MB, MultiPCM samples (Multi 32)
  std::vector<uint16_t> m_eepromDefault;  // the EEPROM's default contents (region "eeprom"), if any

  // RAM
  std::vector<uint8_t>  m_workRAM;      // 64 KB (Multi 32: 128 KB)
  std::vector<uint16_t> m_videoRAM;     // 128 KB
  std::vector<uint16_t> m_spriteRAM;    // 128 KB
  std::vector<uint16_t> m_paletteRAM[2];  // 0x4000 words each, stored xBBBBBGGGGGRRRRR
  std::vector<uint8_t>  m_sharedRAM;    // 8 KB, Z80 E000-FFFF and V60 700000
  uint16_t m_mixerControl[2][0x40] = {};
  uint8_t  m_dualPortRAM[0x800] = {};   // MB8421, V25 10000 and V60 A00000 (low bytes)

  // Interrupts and timers (main)
  uint8_t  m_v60IRQControl[16] = {};
  int64_t  m_timer[2] = { -1, -1 };     // V60 cycles to the timer interrupt, -1 = off

  // Sprites
  uint8_t  m_spriteControl[8] = {};
  uint8_t  m_spriteControlLatched[8] = {};
  int      m_spriteRenderCount = 0;

  // Sound
  uint8_t  m_soundIRQControl[4] = {};
  uint8_t  m_soundIRQInput = 0;
  uint8_t  m_soundIRQVector = 0;
  uint8_t  m_soundDummy = 0;
  unsigned m_soundBank = 0;
  bool     m_soundResetHeld = true;
  uint64_t m_z80Cycles = 0;             // Z80 cycles run (the YM3438s' time base)
  uint8_t  m_pcmBank = 0;               // MultiPCM sample banks (Multi 32)
  std::vector<uint8_t> m_pcmBanked;     // its 1 MB at 100000: the low and the high bank

  // Sound output: each chip's samples at its own rate (MAME's sound streams),
  // brought up to date before the Z80 changes the chip, and resampled to the
  // output rate at the end of each frame
  struct AudioStream
  {
    std::vector<float> l, r;
    uint64_t base = 0;                  // sample number of l[0] and r[0]
    uint64_t num = 1, den = 1;          // samples per Z80 cycle
    uint64_t Generated() const { return base + l.size(); }
  };
  enum { STREAM_YM1, STREAM_YM2, STREAM_PCM, NUM_STREAMS };   // PCM: the RF5C68 (System 32) or the MultiPCM (Multi 32)
  void GenerateTo(int stream, uint64_t sampleCount);
  void UpdateStream(int stream);
  void ResetAudio();
  void GenerateAudio(int numSamples);
  void MixAudio();
  AudioStream m_streams[NUM_STREAMS];
  std::vector<float> m_outL, m_outR, m_outRL, m_outRR;
  uint64_t m_outCount = 0;              // output samples since power on (from m_z80Cycles after a state load)
  double   m_outRate = 44100.0;         // output samples per second of emulated time (44.1 kHz x 60 / RefreshRate)
  double   m_sampleRemainder = 0.0;
  float    m_peak[2] = {};              // SUPERMODEL_SYSTEM32_LOG: loudest sample this second (left, right)

  // I/O
  uint8_t  m_displayEnable[2] = {};
  uint8_t  m_tilebankExternal = 0;
  uint8_t  m_adcShift = 0;              // MSM6253 shift register
  uint8_t  m_inputPorts[2][8] = {};     // each I/O chip's ports A-H as read (active low)
  uint8_t  m_analog[8] = { 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80 };   // A/D inputs (Multi 32: 4-7 in the second bank)
  uint8_t  m_analogBank = 0;            // Multi 32: channels 2 and 3 from the second bank
  uint32_t m_random = 0x9D14ABD7;       // MAME's running_machine rand seed

  // The 315-5385's memory timing registers (E00000-E0000F): a 2-bit code per
  // address megabyte, the length of the V60's bus cycles there
  uint8_t  m_memTiming[16] = {};
  void     SetMemTiming(unsigned megabyte, uint8_t code);
  uint8_t  m_ppiControl = 0x9B;         // 8255 (4-player board): all ports input
  uint8_t  m_ppiOutput[3] = { 0, 0, 0 }; // 8255: the output latches of ports A-C
  uint8_t  m_extraPorts[3] = { 0xFF, 0xFF, 0xFF };   // EXTRA1-3 (active low)

  // The trackball board (SegaSonic): three uPD4701A counters at C00040-C00057
  // in place of the A/D converter, 12 bits each. A read returns the count
  // since the last reset, a write resets both axes
  struct Trackball
  {
    int16_t x = 0, y = 0;               // counters
    int16_t startX = 0, startY = 0;     // their values at the last reset
  };
  bool      m_hasTrackball = false;
  bool      m_sonicProtection = false;  // SegaSonic rev. C: the level loading (MAME's sonic_level_load_protection)
  bool      m_brivalProtection = false; // Burning Rival: MAME's brival_protection_r
  bool      m_darkedgeProtection = false; // Dark Edge: MAME's darkedge_fd1149_vblank
  bool      m_spidman = false;          // Spider-Man: its controls
  bool      m_dbzvrvsProtection = false; // Dragon Ball Z V.R.V.S.: MAME's dbzvrvs_protection_w
  bool      m_jleagueProtection = false; // The J.League 1994: MAME's jleague_protection_w
  bool      m_usCoins = false;          // the US sets of the 4-player games: coins 1 and 2 on the 8255's port C
  bool      m_radm = false;             // Rad Mobile: its outputs
  bool      m_f1lap = false;            // F1 Super Lap: its controls and lamps
  bool      m_f1lapProtection = false;  // F1 Super Lap (not the unprotected set): MAME's f1lap_fd1149_vblank
  bool      m_scross = false;           // Stadium Cross: its MultiPCM bank register and controls
  bool      m_alien3 = false;           // Alien3: its guns' two buttons and its coin inputs
  bool      m_radr = false;             // Rad Rally: its gear change (a toggle) and lamps
  bool      m_slipstrm = false;         // Slip Stream: its controls (Rad Rally's; no lamps)
  bool      m_highGear = false;         // Rad Rally's gear: Shift Up selects high, Shift Down low
  void      DarkEdgeVblank();
  uint8_t   PPIRead(unsigned port) const;
  void      PPIWrite(unsigned port, uint8_t data);
  void      F1LapVblank();
  Trackball m_trackball[3];
  int       m_trackballAxis[2][2] = {};    // the analog axes' values last frame (players 1-2, X/Y)
  bool      m_trackballAxisValid = false; // (not after a reset or a state load: no jump)
  uint8_t   TrackballRead(unsigned offset) const;
  void      SonicLevelLoad();

  // Two boards joined by a sub-board of shared RAM under the ROM boards, one
  // screen each (MAME's sega_system32_dual_direct: F1 Exhaust Note). This
  // board is the main one and runs the sub board beside it, a slice at a
  // time: its screen to the right, its sound mixed in. MAME's 4 KB of shared
  // RAM at 810000, and at 818000 which board each is
  std::unique_ptr<CSystem32> m_sub;
  const CSystem32 *m_mainBoard = nullptr;   // (the sub board's: its sprite ROM is the main board's, uploaded once)
  int        m_dualRole = -1;           // -1: one board; 0: the main board; 1: the sub board
  std::vector<uint16_t> m_dualCommsRAM; // (the main board's; 0x800 words)
  uint16_t  *m_dualComms = nullptr;     // both boards': the main board's
  std::string m_blockPrefix;            // save states and NVRAM: the sub board's block names start "Sub "
  std::string Block(const char *name) const { return m_blockPrefix + name; }
  void      AddSubScreen();

  // Air Rescue: the main board's 837-8341 DSP board at A00000, as MAME's
  // simulation of it (arescue_dsp_r/w: four words, two commands), and the
  // flight stick's third axis (Z) as a lever moved by Throttle Up/Down
  bool      m_arescue = false;
  bool      m_arescueDSP = false;
  uint16_t  m_arescueDSPIO[4] = {};
  int       m_throttleLever = 0x80;

  // The board: System 32 or Multi 32, and its clocks
  bool     m_multi32 = false;
  double   m_v60Hz = 0.0, m_z80Hz = 0.0, m_timer0Hz = 0.0;

  // Timing
  int      m_line = 0;
  double   m_v60Frac = 0.0, m_z80Frac = 0.0, m_v25Frac = 0.0;   // cycle credit, in 1/SLICES_PER_SECOND of a cycle (whole numbers)
  uint64_t m_v60Cycles = 0;             // V60 cycles run since power on (with GetRunCycles(), the EEPROM's clock)
  uint64_t m_frameNumber = 0;

  // Video output: the frame drawn by m_videoChip
  CSystem32Render::VideoFrame m_video;
  CSystem32Render::GPUFrame m_gpuFrame[2];
  bool m_softwareRender = false;        // System32SoftwareRender: mixed in software (the reference)
};

#endif  // INCLUDED_SYSTEM32_H
