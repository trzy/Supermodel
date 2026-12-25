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
 * System32Video.h
 *
 * Sega System 32 video, drawn in software: the tilemap generator (NBG0-3,
 * text, bitmap, background), the sprite engine drawing into its double
 * buffered frame buffer, and the mixer. See System32Video.cpp.
 */

#ifndef INCLUDED_SYSTEM32VIDEO_H
#define INCLUDED_SYSTEM32VIDEO_H

#include "BlockFile.h"
#include "Graphics/System32Render.h"
#include <cstdint>
#include <string>
#include <vector>

class CSystem32Video
{
public:
  static constexpr int MAX_WIDTH = 416;
  static constexpr int HEIGHT = 224;
  using System32GPUFrame = CSystem32Render::GPUFrame;

  // The board's memory (must stay valid). The System Multi 32 has two
  // screens, each with its palette, mixer and sprite frame buffers; the
  // sprites go to one or the other (bit 11 of their fourth word)
  struct Memory
  {
    bool            multi32 = false;
    const uint16_t *videoRAM = nullptr;           // 0x10000 words
    const uint16_t *spriteRAM = nullptr;          // 0x10000 words
    const uint16_t *paletteRAM[2] = {};           // 0x4000 words each, xBBBBBGGGGGRRRRR
    const uint16_t *mixerControl[2] = {};         // 0x40 words each
    const uint8_t  *spriteControlLatched = nullptr;   // 8 registers
    const uint8_t  *tileROM = nullptr;
    size_t          tileROMSize = 0;
    const uint8_t  *spriteROM = nullptr;          // big-endian 32-bit words
    size_t          spriteROMSize = 0;
  };

  void Attach(const Memory &memory);
  void Reset();

  // Sprite engine commands (segas32_v.cpp update_sprites)
  void EraseSpriteBuffer();       // the visible buffer
  void SwapSpriteBuffers();
  void RenderSpriteList();        // into the drawing buffer
  void PollSpriteList();          // each line: a list waiting on a jump to itself goes on once it's changed
  bool SelectedBufferB() const { return m_front != 0; }

  // GPU sprites: the commands are recorded as well (as the sprites drawn),
  // for the renderer to draw them again at the output resolution; DrawFrame()
  // hands them over with the frame
  void RecordSpriteCommands(bool on) { m_record = on; m_resync[0] = m_resync[1] = true; }

  // Draws a screen's frame (0, or 1 on the Multi 32) into image (0xAARRGGBB,
  // width x HEIGHT); width is 320 or 416. With gpu, the layers and the mixer
  // set up go there instead, for the renderer to mix (image is not touched).
  void DrawFrame(int screen, std::vector<uint32_t> &image, int &width, bool displayEnable, uint8_t tilebankExternal, System32GPUFrame *gpu = nullptr);

  // prefix: before the block names (a second board's: "Sub ")
  void SaveState(CBlockFile *StateFile, const std::string &prefix = "");
  void LoadState(CBlockFile *StateFile, const std::string &prefix = "");

private:
  enum Layer { TEXT = 0, NBG0, NBG1, NBG2, NBG3, BITMAP, SPRITES, BACKGROUND, NUM_LAYERS };

  uint16_t VRAM(unsigned byteOffset) const { return m_mem.videoRAM[(byteOffset >> 1) & 0xFFFF]; }

  // Tilemap generator, one line of each layer (palette index, 0 = transparent;
  // an opaque pen 0 of an NBG is its palette index with OPAQUE_PEN0 set)
  static constexpr uint16_t OPAQUE_PEN0 = 0x8000;
  void ClipLine(int y, int width, bool enable, bool clipout, int clipmask, bool *draw) const;
  uint16_t TilePixel(unsigned page, unsigned bank, int x, int y, bool *bit13 = nullptr) const;
  void GetPages(int bgnum, uint8_t tilebankExternal, unsigned pages[4], unsigned &bank) const;
  void DrawZoomLine(int bgnum, int y, int width, uint8_t tilebankExternal, uint16_t *dst);
  void DrawRowscrollLine(int bgnum, int y, int width, uint8_t tilebankExternal, uint16_t *dst);
  uint16_t NBGPixel(int bgnum, uint16_t pix, bool bit13) const;
  void DrawTextLine(int y, int width, uint16_t *dst) const;
  void DrawBitmapLine(int y, int width, uint16_t *dst) const;
  uint16_t BackgroundColor(int y) const;
  void TilemapFlips(int bgnum, bool &flipx, bool &flipy) const;

  // Sprites
  int DrawOneSprite(const uint16_t *data, int xoffs, int yoffs, int clipIn[4], int clipOut[4]);
  uint32_t SpriteWord(bool fromRAM, unsigned bank, uint32_t index) const;

  // Mixer
  struct MixerLayer
  {
    uint16_t palbase;       // palette base from the control register
    uint16_t sprblendmask;  // sprite priorities this layer blends with
    uint8_t  blendmask;     // layers this layer blends with
    uint8_t  index;         // the layer
    uint8_t  effpri;        // effective priority = (priority << 3) | layer priority
    uint8_t  mixshift;      // shift from the control register
    uint8_t  coloroffs;     // colour offset index
    uint8_t  sprabove;      // a layer: 1 = it blends with the sprites above it of the priorities in sprblendmask (SpriteAbove); the sprites: their priority
  };
  struct Mixer
  {
    MixerLayer order[16][8];    // per sprite group, from the top
    int numEntries;             // in each order
    int groupShift, groupMask, shadowMask, pixMask, shadow;
    int rgboffs[3][3];
    int blendfactor;
    bool penPriority;           // a layer's pens 8-F beat sprites of its priority (MixLine)
  };
  void ComputeMixer(uint8_t enablemask, Mixer &m) const;
  uint16_t LayerColor(const MixerLayer &l, int pix) const;
  void MixLine(int y, int width, const uint16_t *const layers[NUM_LAYERS], const Mixer &m, uint32_t *dest) const;

  int Screens() const { return m_mem.multi32 ? 2 : 1; }

  Memory m_mem;
  int m_width = 320;              // the visible width of the frame being drawn
  int m_screen = 0;               // the screen being drawn (its mixer, palette and sprites)
  std::vector<uint16_t> m_sprites[2][2];  // per screen, MAX_WIDTH x HEIGHT each, 0xFFFF = transparent
  std::vector<uint8_t>  m_spriteBlend[2][2];  // per pixel of m_sprites: 1 = drawn by a sprite with palette bit 15 clear (SpriteAbove)
  int m_front = 0;                // the visible sprite buffer (of both screens)

  // recorded sprite commands (System32GPUFrame), per screen, since its last frame
  void RecordSprite(int screen, const uint16_t *data, int left, int top, int clipIn[4], int clipOut[4], int color, int transmask,
                    const uint16_t indtable[16], unsigned bank, uint32_t addr, int hzoom, int vzoom);
  void ClearRecords();
  void OpenSpriteOp();
  bool RunSpriteList(bool timed); // true if it recorded sprites
  void FinishSpriteList();
  void LinkSprites(int screen);

  // The sprite list's progress, kept while it waits on a jump to itself, and as it
  // goes on from there at the engine's speed (a guess, pixels drawn per line)
  static constexpr int32_t SPRITE_PIXELS_PER_LINE = 1024;
  enum class ListState : uint32_t   // the values are in save states
  {
    Running       = 0,            // drawn at once, or finished
    WaitingForCPU = 1,            // on a jump to itself, until the CPU changes that entry
    Drawing       = 2             // going on after such a wait, at the engine's speed
  };
  struct SpriteList
  {
    ListState state = ListState::Running;
    uint32_t spritenum = 0;       // the entry it waits on, or the next one
    uint32_t numentries = 0;      // entries processed
    int32_t clipIn[4] = {}, clipOut[4] = {};
    int32_t xoffs = 0, yoffs = 0;
    int32_t budget = 0;           // pixels it may draw this line (Drawing)
  } m_list;
  bool m_record = false;
  bool m_resync[2] = { true, true };  // the renderer starts over from the engine's buffers
  uint32_t m_serial[2] = {};
  std::vector<System32GPUFrame::SpriteOp> m_ops[2];
  std::vector<int32_t>  m_records[2];
  std::vector<uint16_t> m_rowEnds[2];
  std::vector<uint32_t> m_ramWords[2];
};

#endif  // INCLUDED_SYSTEM32VIDEO_H
