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
#include "Graphics/Model1Render.h"
#include <cstdint>
#include <vector>

class CSystem32Video
{
public:
  static constexpr int MAX_WIDTH = 416;
  static constexpr int HEIGHT = 224;
  using System32GPUFrame = CModel1Render::System32GPUFrame;

  // The board's memory (must stay valid)
  struct Memory
  {
    const uint16_t *videoRAM = nullptr;           // 0x10000 words
    const uint16_t *spriteRAM = nullptr;          // 0x10000 words
    const uint16_t *paletteRAM = nullptr;         // 0x4000 words, xBBBBBGGGGGRRRRR
    const uint16_t *mixerControl = nullptr;       // 0x40 words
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
  bool SelectedBufferB() const { return m_front != 0; }

  // GPU sprites: the commands are recorded as well (as the sprites drawn),
  // for the renderer to draw them again at the output resolution; DrawFrame()
  // hands them over with the frame
  void RecordSpriteCommands(bool on) { m_record = on; m_resync = true; }

  // Draws the frame into image (0xAARRGGBB, width x HEIGHT); width is 320 or
  // 416. With gpu, the layers and the mixer set up go there instead, for the
  // renderer to mix (image is not touched).
  void DrawFrame(std::vector<uint32_t> &image, int &width, bool displayEnable, uint8_t tilebankExternal, System32GPUFrame *gpu = nullptr);

  void SaveState(CBlockFile *StateFile);
  void LoadState(CBlockFile *StateFile);

private:
  enum Layer { TEXT = 0, NBG0, NBG1, NBG2, NBG3, BITMAP, SPRITES, BACKGROUND, NUM_LAYERS };

  uint16_t VRAM(unsigned byteOffset) const { return m_mem.videoRAM[(byteOffset >> 1) & 0xFFFF]; }

  // Tilemap generator, one line of each layer (palette index, 0 = transparent)
  void ClipLine(int y, int width, bool enable, bool clipout, int clipmask, bool *draw) const;
  uint16_t TilePixel(unsigned page, unsigned bank, int x, int y) const;
  void DrawZoomLine(int bgnum, int y, int width, uint8_t tilebankExternal, uint16_t *dst);
  void DrawRowscrollLine(int bgnum, int y, int width, uint8_t tilebankExternal, uint16_t *dst);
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
  };
  struct Mixer
  {
    MixerLayer order[16][8];    // per sprite group, from the top
    int numEntries;             // in each order
    int groupShift, groupMask, shadowMask, pixMask, shadow;
    int rgboffs[3][3];
    int blendfactor;
  };
  void ComputeMixer(uint8_t enablemask, Mixer &m) const;
  uint16_t LayerColor(const MixerLayer &l, int pix) const;
  void MixLine(int y, int width, const uint16_t *const layers[NUM_LAYERS], const Mixer &m, uint32_t *dest) const;

  Memory m_mem;
  int m_width = 320;              // the visible width of the frame being drawn
  std::vector<uint16_t> m_sprites[2];   // MAX_WIDTH x HEIGHT each, 0xFFFF = transparent
  int m_front = 0;                // the visible sprite buffer

  // recorded sprite commands (System32GPUFrame), since the last frame
  void RecordSprite(const uint16_t *data, int left, int top, int clipIn[4], int clipOut[4], int color, int transmask,
                    const uint16_t indtable[16], unsigned bank, uint32_t addr, int hzoom, int vzoom);
  bool m_record = false;
  bool m_resync = true;           // the renderer starts over from the engine's buffers
  uint32_t m_serial = 0;
  std::vector<System32GPUFrame::SpriteOp> m_ops;
  std::vector<int32_t>  m_records;
  std::vector<uint16_t> m_rowEnds;
  std::vector<uint32_t> m_ramWords;
};

#endif  // INCLUDED_SYSTEM32VIDEO_H
