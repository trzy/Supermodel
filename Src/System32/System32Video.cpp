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
 * System32Video.cpp
 *
 * Sega System 32 video. See System32Video.h.
 *
 * Based on original work by Aaron Giles in MAME. Portions Copyright (c) Aaron
 * Giles, used under the BSD 3-Clause License: see Docs/README.txt.
 *
 * Ported to Supermodel from MAME (src/mame/sega/segas32_v.cpp), simplified:
 *  - Tile pixels are fetched from video RAM and the tile ROM as each line is
 *    drawn, instead of through MAME's tilemap cache, pixmaps and gfx decoding.
 *  - Clip windows are a per-pixel mask built for each line, instead of the
 *    sorted extents lists.
 *  - Each layer is drawn a line at a time into a line buffer and mixed at
 *    once; there are no full-screen layer bitmaps (only the two sprite frame
 *    buffers, which the hardware has).
 *  - The sprite pixel macros are one routine.
 * The results are meant to be the same as MAME's.
 *
 * Video RAM registers (words at 31FF00, byte offsets 1FF00 here): see the
 * notes at the top of MAME's segas32_v.cpp.
 *
 * Layer pixels are palette indices: (palette << 4) | pen for 4 bpp, 0 is
 * transparent. Sprite frame buffer pixels are 0xFFFF where nothing is drawn.
 */

#include "System32/System32Video.h"
#include "Supermodel.h"
#include <algorithm>
#include <cstring>
#include <unordered_map>

namespace
{
  inline bool BIT(unsigned v, unsigned n) { return ((v >> n) & 1) != 0; }

  // MAME's util::sext: sign extend the low n bits
  inline int32_t sext(uint32_t v, int n)
  {
    const uint32_t m = 1u << (n - 1);
    v &= (1u << n) - 1;
    return int32_t((v ^ m) - m);
  }

  // The 16x16 4 bpp tile layout (MAME's bgcharlayout): bit offset of each
  // pixel's nibble within its 8 byte row, most significant bit first
  const uint8_t s_tileXOffset[16] = { 0, 4, 16, 20, 8, 12, 24, 28, 32, 36, 48, 52, 40, 44, 56, 60 };
}


/******************************************************************************
 Setup
******************************************************************************/

void CSystem32Video::Attach(const Memory &memory)
{
  m_mem = memory;
}

void CSystem32Video::Reset()
{
  for (auto &screen : m_sprites)
    for (auto &b : screen)
      b.assign(size_t(MAX_WIDTH) * HEIGHT, 0);
  for (auto &screen : m_spriteBlend)
    for (auto &b : screen)
      b.assign(size_t(MAX_WIDTH) * HEIGHT, 0);
  m_front = 0;
  m_list = SpriteList();
  m_resync[0] = m_resync[1] = true;
  ClearRecords();
}

void CSystem32Video::ClearRecords()
{
  for (int s = 0; s < 2; s++)
  {
    m_ops[s].clear();
    m_records[s].clear();
    m_rowEnds[s].clear();
    m_ramWords[s].clear();
  }
}


/******************************************************************************
 Clip windows
******************************************************************************/

// draw[x] for line y: inside any of the clip windows in clipmask (windows 2
// and 3 may take their X extents per line from a table) is drawn unless
// clipout; outside is drawn if clipout. Disabled: everything is drawn.
void CSystem32Video::ClipLine(int y, int width, bool enable, bool clipout, int clipmask, bool *draw) const
{
  if (!enable)
  {
    std::fill_n(draw, width, true);
    return;
  }

  const bool flip = BIT(VRAM(0x1FF00), 9);
  const bool perline[2] = { BIT(VRAM(0x1FF04), 4), BIT(VRAM(0x1FF04), 5) };
  const unsigned tableBase = unsigned(VRAM(0x1FF04) >> 10) * 0x800;   // byte offset
  const int right = width - 1, bottom = HEIGHT - 1;

  std::fill_n(draw, width, clipout);
  for (int i = 0; i < 5; i++)
  {
    if (!BIT(clipmask, i))
      continue;
    int x1 = VRAM(0x1FF60 + i * 8) & 0x1FF, x2 = VRAM(0x1FF64 + i * 8) & 0x1FF;
    int y1 = VRAM(0x1FF62 + i * 8) & 0x0FF, y2 = VRAM(0x1FF66 + i * 8) & 0x0FF;
    if (flip)
    {
      std::swap(x1, x2);
      x1 = right - x1; x2 = right - x2;
      std::swap(y1, y2);
      y1 = bottom - y1; y2 = bottom - y2;
    }
    if (y < y1 || y > y2)
      continue;

    // per-line X extents: window 2 at table +000 (min) / +200 (max), window 3 at +100 / +300
    if ((i == 2 && perline[0]) || (i == 3 && perline[1]))
    {
      const int line = flip ? bottom - y : y;
      const unsigned t = tableBase + (i == 2 ? 0 : 0x200) + line * 2;
      const uint16_t minx = VRAM(t), maxx = VRAM(t + 0x400);
      if (minx == 0xFFFF || maxx == 0xFFFF)
        continue;
      x1 = minx & 0x1FF;
      x2 = maxx & 0x1FF;
      if (flip)
      {
        std::swap(x1, x2);
        x1 = right - x1; x2 = right - x2;
      }
    }

    for (int x = std::max(x1, 0); x <= std::min(x2, right); x++)
      draw[x] = !clipout;
  }
}


/******************************************************************************
 Tilemaps (NBG0-3)
******************************************************************************/

void CSystem32Video::TilemapFlips(int bgnum, bool &flipx, bool &flipy) const
{
  const bool globalFlip = BIT(VRAM(0x1FF00), 9);
  const bool layerFlip = BIT(VRAM(0x1FF00), bgnum);
  const bool prohibitFlipY = BIT(VRAM(0x1FF00), 8);
  flipx = layerFlip ? !globalFlip : globalFlip;
  flipy = (layerFlip && !prohibitFlipY) ? !globalFlip : globalFlip;
}

// A pixel of a tilemap page (32x16 tiles of 16x16, 512x256 pixels); bit13 (if
// given) receives bit 13 of the tile's name word (see NBGPixel)
uint16_t CSystem32Video::TilePixel(unsigned page, unsigned bank, int x, int y, bool *bit13) const
{
  x &= 0x1FF;
  y &= 0xFF;
  const uint16_t data = m_mem.videoRAM[((page & 0x7F) << 9) | ((y >> 4) << 5) | (x >> 4)];
  if (bit13)
    *bit13 = BIT(data, 13);
  const unsigned code = (bank << 13) | (data & 0x1FFF);
  int px = x & 15, py = y & 15;
  if (BIT(data, 14))
    px = 15 - px;
  if (BIT(data, 15))
    py = 15 - py;
  const unsigned bit = s_tileXOffset[px];
  const size_t byte = (size_t(code) * 128 + py * 8 + (bit >> 3)) % m_mem.tileROMSize;
  const uint8_t b = m_mem.tileROM[byte];
  const unsigned pen = (bit & 4) ? (b & 0x0F) : (b >> 4);
  return uint16_t((((data >> 4) & 0x1FF) << 4) | pen);   // pen 0 is transparent, unless the layer is opaque
}

// The four pages of a layer (upper left, upper right, lower left, lower right)
// and its tile bank (the Multi 32: two bits of the external bank per layer)
void CSystem32Video::GetPages(int bgnum, uint8_t tilebankExternal, unsigned pages[4], unsigned &bank) const
{
  const uint16_t *vram = m_mem.videoRAM;
  if (m_mem.multi32)
    bank = (tilebankExternal >> (2 * bgnum)) & 3;
  else
    bank = ((tilebankExternal & 1) << 1) | ((vram[0x1FF00 / 2] & 0x400) >> 10);
  const uint16_t a = vram[0x1FF40 / 2 + 2 * bgnum + 0], b = vram[0x1FF40 / 2 + 2 * bgnum + 1];
  pages[0] = a & 0x7F;
  pages[1] = (a >> 8) & 0x7F;
  pages[2] = b & 0x7F;
  pages[3] = (b >> 8) & 0x7F;
}

// Opaque NBG layers (1FF8E bits 8-11, NBG0-3; MAME doesn't draw them). Pen 0
// of a tile with bit 13 of its name word set is an ordinary pixel, palette
// entry 0 of the tile's colour, at its layer's priority (as the MiSTer core,
// and mahoneyt944's mame2003-plus). Pen 0 of the other tiles stays transparent.
//  - Rad Mobile, raining (Round 4 and 7): the windscreen's wiper sweep. The
//    PCB shows the scenery hazy through it, the opaque pen 0 blending with
//    the layers below, not the clear scenery of a pen 0 that only replaced
//    the background colour.
//  - Rad Rally's course select sets $200: NBG1's pen 0 fills holes in the
//    pictures and hides NBG3's message (below the scrolling one) in the night
//    picture's sky. It sets $800 while driving (the mirror).
//  - Title Fight sets $C00: its stats screen's black background is value 0
//    pixels (colour 0, pen 0).
//  - Dark Edge sets $800, but the sky of its snowy night stage (NBG3 pen 0,
//    dark grey) has no tiles with bit 13: the PCB shows the light background
//    there, around the skyline and the airship.
//  - SegaSonic's how to play screen sets $A00: the PCB shows the background
//    in the top left, where NBG1 is pen 0 (palette entry 0 is orange) in tiles
//    without bit 13. Its island map sets $B00: where NBG0 and NBG1 are both pen
//    0 the PCB shows the (brown) background, not specks of NBG1's debug green;
//    no tile of either has bit 13.
//  - Dragon Ball Z sets $400/$C00, and Hard Dunk $F00 (its title text boxes
//    are NBG0-1 pen 0).
uint16_t CSystem32Video::NBGPixel(int bgnum, uint16_t pix, bool bit13) const
{
  if (pix & 0x0F)
    return pix;
  return (bit13 && BIT(VRAM(0x1FF8E), 8 + bgnum)) ? uint16_t(pix | OPAQUE_PEN0) : 0;
}

// NBG0/1: zoom (MAME's update_tilemap_zoom), source coordinates in 12.20
void CSystem32Video::DrawZoomLine(int bgnum, int y, int width, uint8_t tilebankExternal, uint16_t *dst)
{
  const uint16_t *vram = m_mem.videoRAM;
  unsigned pages[4], bank;
  GetPages(bgnum, tilebankExternal, pages, bank);
  bool flipx, flipy;
  TilemapFlips(bgnum, flipx, flipy);

  bool draw[MAX_WIDTH];
  ClipLine(y, width, BIT(VRAM(0x1FF02), 11 + bgnum), BIT(VRAM(0x1FF02), 6 + bgnum), (VRAM(0x1FF06) >> (4 * bgnum)) & 0x0F, draw);

  // the X/Y step values (in destination space), clamped
  int dstxstep = vram[0x1FF50 / 2 + 2 * bgnum] & 0xFFF;
  int dstystep = BIT(VRAM(0x1FF00), 14) ? (vram[0x1FF52 / 2 + 2 * bgnum] & 0xFFF) : dstxstep;
  dstxstep = std::max(dstxstep, 0x80);
  dstystep = std::max(dstystep, 0x80);
  uint32_t srcxstep = (0x200u << 20) / unsigned(dstxstep);
  uint32_t srcystep = (0x200u << 20) / unsigned(dstystep);

  // fractional scroll offsets, then the destination centre (9 bits, 10 when zoomed)
  uint32_t srcx = uint32_t(vram[0x1FF12 / 2 + 4 * bgnum] & 0x3FF) << 20;
  srcx += uint32_t(vram[0x1FF10 / 2 + 4 * bgnum] & 0xFF00) << 4;
  uint32_t srcy = uint32_t(vram[0x1FF16 / 2 + 4 * bgnum] & 0x1FF) << 20;
  srcy += uint32_t(vram[0x1FF14 / 2 + 4 * bgnum] & 0xFE00) << 4;
  srcx -= uint32_t(sext(vram[0x1FF30 / 2 + 2 * bgnum], (dstxstep != 0x200) ? 10 : 9)) * srcxstep;
  srcy -= uint32_t(sext(vram[0x1FF32 / 2 + 2 * bgnum], (dstystep != 0x200) ? 10 : 9)) * srcystep;

  if (flipy)
  {
    srcy += uint32_t(HEIGHT - 1) * srcystep;
    srcystep = uint32_t(-int32_t(srcystep));
  }
  if (flipx)
  {
    srcx += uint32_t(width - 1) * srcxstep;
    srcxstep = uint32_t(-int32_t(srcxstep));
  }
  srcy += uint32_t(y) * srcystep;

  const int row = (srcy >> 20) & 0x1FF;
  const unsigned *rowPages = &pages[(row >> 8) & 1 ? 2 : 0];
  for (int x = 0; x < width; x++, srcx += srcxstep)
  {
    if (!draw[x])
    {
      dst[x] = 0;
      continue;
    }
    const int col = (srcx >> 20) & 0x3FF;
    bool bit13 = false;
    const uint16_t pix = TilePixel(rowPages[(col >> 9) & 1], bank, col, row, &bit13);
    dst[x] = NBGPixel(bgnum, pix, bit13);
  }
}

// NBG2/3: row scroll and row select (MAME's update_tilemap_rowscroll)
void CSystem32Video::DrawRowscrollLine(int bgnum, int y, int width, uint8_t tilebankExternal, uint16_t *dst)
{
  const uint16_t *vram = m_mem.videoRAM;
  unsigned pages[4], bank;
  GetPages(bgnum, tilebankExternal, pages, bank);
  bool flipx, flipy;
  TilemapFlips(bgnum, flipx, flipy);

  bool draw[MAX_WIDTH];
  ClipLine(y, width, BIT(VRAM(0x1FF02), 11 + bgnum), BIT(VRAM(0x1FF02), 6 + bgnum), (VRAM(0x1FF06) >> (4 * bgnum)) & 0x0F, draw);

  bool rowscroll = BIT(VRAM(0x1FF04), bgnum - 2);
  bool rowselect = BIT(VRAM(0x1FF04), bgnum);
  if (BIT(VRAM(0x1FF04), bgnum + 2))
    rowscroll = rowselect = false;
  const uint16_t *table = &vram[(VRAM(0x1FF04) >> 10) * 0x400];

  const int xscroll = (vram[0x1FF12 / 2 + 4 * bgnum] & 0x3FF) - (vram[0x1FF30 / 2 + 2 * bgnum] & 0x1FF);
  const int yscroll = vram[0x1FF16 / 2 + 4 * bgnum] & 0x1FF;

  int srcx = flipx ? (width - 1) + xscroll : xscroll;
  const int srcxstep = flipx ? -1 : 1;
  const int ylookup = flipy ? (HEIGHT - 1 - y) : y;
  int srcy = yscroll + ylookup;
  if (rowscroll)
    srcx += table[0x000 + 0x100 * (bgnum - 2) + ylookup] & 0x3FF;
  if (rowselect)
    srcy = (yscroll + table[0x200 + 0x100 * (bgnum - 2) + ylookup]) & 0x1FF;

  const unsigned *rowPages = &pages[((srcy >> 8) & 1) ? 2 : 0];
  for (int x = 0; x < width; x++, srcx += srcxstep)
  {
    if (!draw[x])
    {
      dst[x] = 0;
      continue;
    }
    bool bit13 = false;
    const uint16_t pix = TilePixel(rowPages[(srcx >> 9) & 1], bank, srcx, srcy, &bit13);
    dst[x] = NBGPixel(bgnum, pix, bit13);
  }
}


/******************************************************************************
 Text, bitmap and background layers
******************************************************************************/

// 64x32 tiles of 8x8, 4 bpp, the tiles themselves in video RAM (packed, most
// significant nibble first, in memory byte order)
void CSystem32Video::DrawTextLine(int y, int width, uint16_t *dst) const
{
  const uint16_t *vram = m_mem.videoRAM;
  const bool flip = BIT(VRAM(0x1FF00), 9);
  const uint16_t control = VRAM(0x1FF5C);
  const unsigned page = ((control >> 4) & 0x1F) << 11;
  const unsigned tileBank = (control & 7) << 9;
  const int ty = flip ? (HEIGHT - 1 - y) : y;
  for (int x = 0; x < width; x++)
  {
    const int tx = flip ? (width - 1 - x) : x;
    const uint16_t data = vram[page | ((ty >> 3) << 6) | ((tx >> 3) & 0x3F)];
    const unsigned code = tileBank | (data & 0x1FF);
    const unsigned byte = code * 32 + (ty & 7) * 4 + ((tx & 7) >> 1);
    const uint16_t word = vram[(byte >> 1) & 0xFFFF];
    const uint8_t b = (byte & 1) ? uint8_t(word >> 8) : uint8_t(word);
    const unsigned pen = (tx & 1) ? (b & 0x0F) : (b >> 4);
    dst[x] = pen ? uint16_t((((data >> 9) & 0x7F) << 4) | pen) : 0;
  }
}

void CSystem32Video::DrawBitmapLine(int y, int width, uint16_t *dst) const
{
  const uint16_t *vram = m_mem.videoRAM;
  const int bpp = BIT(VRAM(0x1FF00), 11) ? 8 : 4;

  bool draw[MAX_WIDTH];
  ClipLine(y, width, BIT(VRAM(0x1FF02), 15), BIT(VRAM(0x1FF02), 10), 0x10, draw);

  const int xscroll = VRAM(0x1FF88) & 0x1FF;
  const int yscroll = VRAM(0x1FF8A) & 0x1FF;
  const int color = (VRAM(0x1FF8C) << 4) & 0x1FF0 & ~((1 << bpp) - 1);   // (a 9-bit palette select)
  for (int x = 0; x < width; x++)
  {
    if (!draw[x])
    {
      dst[x] = 0;
      continue;
    }
    const int effx = (x + xscroll) & 0x1FF;
    int pix;
    if (bpp == 8)
    {
      const unsigned byte = 512 * ((y + yscroll) & 0xFF) + effx;
      const uint16_t word = vram[byte >> 1];
      pix = ((byte & 1) ? (word >> 8) : (word & 0xFF)) + color;
      if ((pix & 0xFF) == 0)
        pix = 0;
    }
    else
    {
      const uint16_t word = vram[512 / 4 * ((y + yscroll) & 0x1FF) + effx / 4];
      pix = ((word >> (4 * (effx & 3))) & 0x0F) + color;
      if ((pix & 0x0F) == 0)
        pix = 0;
    }
    dst[x] = uint16_t(pix);
  }
}

uint16_t CSystem32Video::BackgroundColor(int y) const
{
  const uint16_t reg = VRAM(0x1FF5E);
  if (BIT(reg, 15))   // per line (the bank wraps at 511)
    return uint16_t((reg & 0x1E00) + ((reg + y) & 0x1FF));
  return uint16_t(reg & 0x1E00);
}


/******************************************************************************
 Sprites
******************************************************************************/

void CSystem32Video::EraseSpriteBuffer()
{
  for (int s = 0; s < Screens(); s++)
  {
    std::fill(m_sprites[s][m_front].begin(), m_sprites[s][m_front].end(), 0xFFFF);
    std::fill(m_spriteBlend[s][m_front].begin(), m_spriteBlend[s][m_front].end(), 0);
    if (m_record)
      m_ops[s].push_back({ System32GPUFrame::SpriteOp::ERASE });
  }
}

void CSystem32Video::SwapSpriteBuffers()
{
  FinishSpriteList();
  m_front ^= 1;
  if (m_record)
    for (int s = 0; s < Screens(); s++)
      m_ops[s].push_back({ System32GPUFrame::SpriteOp::SWAP });
}

// A sprite as the GPU draws it (the record layout: s_s32SpriteVertexShader).
// End codes are found here: for each source row, the last word drawn.
void CSystem32Video::RecordSprite(int screen, const uint16_t *data, int left, int top, int clipIn[4], int clipOut[4], int color, int transmask,
                                  const uint16_t indtable[16], unsigned bank, uint32_t addr, int hzoom, int vzoom)
{
  std::vector<uint16_t> &rowEndsList = m_rowEnds[screen];
  System32GPUFrame::SpriteOp &op = m_ops[screen].back();
  const bool bpp8 = BIT(data[0], 9);
  const bool fromRAM = BIT(data[0], 10);
  const int transp = BIT(data[0], 8) ? 0 : (bpp8 ? 0xFF : 0x0F);
  const int srch = data[1] >> 8;
  const int srcw = bpp8 ? (data[1] & 0x3F) : ((data[1] >> 1) & 0x3F);
  const int flags = (BIT(data[0], 6) ? 1 : 0) | (BIT(data[0], 7) ? 2 : 0) | (bpp8 ? 4 : 0) | (fromRAM ? 8 : 0) |
                    (BIT(data[0], 13) ? 16 : 0) | ((BIT(data[0], 11) && BIT(m_mem.spriteControlLatched[5], 0)) ? 32 : 0);

  int rowEnds = -1;
  if (transp != 0)
  {
    rowEnds = int(rowEndsList.size());
    const unsigned pixMask = bpp8 ? 0xFF : 0x0F;
    for (int r = 0; r < srch; r++)
    {
      uint16_t end = 0xFFFF;
      for (int w = 0; w <= srcw; w++)
        if (int(SpriteWord(fromRAM, bank, addr + uint32_t(r * srcw + w)) & pixMask) == transp)
        {
          end = uint16_t(w);
          break;
        }
      rowEndsList.push_back(end);
    }
  }

  auto Pair = [](const uint16_t *t, int i) { return int32_t(uint32_t(t[i]) | (uint32_t(t[i + 1]) << 16)); };
  const int32_t rec[System32GPUFrame::SPRITE_RECORD_INTS] =
  {
    left, top, data[3] & 0x3FF, data[2] & 0x3FF,
    flags, transp, hzoom, vzoom,
    srcw, srch, int32_t(addr), int32_t(bank),
    clipIn[0], clipIn[1], clipIn[2], clipIn[3],
    clipOut[0], clipOut[1], clipOut[2], clipOut[3],
    color, transmask, rowEnds, op.ramBase,
    Pair(indtable, 0), Pair(indtable, 2), Pair(indtable, 4), Pair(indtable, 6),
    Pair(indtable, 8), Pair(indtable, 10), Pair(indtable, 12), Pair(indtable, 14),
    -1, -1, -1, -1, -1, -1, -1, -1    // the sprites it joins (LinkSprites)
  };
  m_records[screen].insert(m_records[screen].end(), rec, rec + System32GPUFrame::SPRITE_RECORD_INTS);
  op.count++;
}

// Sprite graphics: 32-bit words, most significant pixel first; from the ROM
// (4 MB banks) or from sprite RAM (each 16-bit word byte swapped)
uint32_t CSystem32Video::SpriteWord(bool fromRAM, unsigned bank, uint32_t index) const
{
  if (fromRAM)
  {
    const uint16_t *ram = m_mem.spriteRAM;
    index &= (0x20000 / 4) - 1;
    const uint16_t hi = ram[index * 2], lo = ram[index * 2 + 1];
    return (uint32_t(uint16_t((hi << 8) | (hi >> 8))) << 16) | uint16_t((lo << 8) | (lo >> 8));
  }
  const size_t byte = ((size_t(bank) << 20) | (index & 0xFFFFF)) * 4;
  if (byte + 3 >= m_mem.spriteROMSize)
    return 0;
  const uint8_t *p = &m_mem.spriteROM[byte];
  return (uint32_t(p[0]) << 24) | (uint32_t(p[1]) << 16) | (uint32_t(p[2]) << 8) | p[3];
}

/*
 * Sprite list entries (8 words):
 *  +0  cc------ --------  command (00 sprite, 01 clip, 02 jump, 03 end)
 *      --i----- --------  indirect palette    ---l---- --------  ...inline
 *      ----s--- --------  shadow              -----r-- --------  graphics from sprite RAM
 *      ------8- --------  8 bpp               -------o --------  opaque
 *      -------- yx------  flip Y, X           -------- --YX----  offsets from the last jump
 *      -------- ----aaAA  Y, X alignment (00 centre, 10 start, 01 end)
 *  +2  source height (high byte), width (low byte)
 *  +4  rrrr---- --------  bank low bits        -----hhh hhhhhhhh  height on screen
 *  +6  -5--4--- --------  bank bits 5, 4       -----www wwwwwwww  width on screen
 *  +8  Y, +A X (12 bit signed), +C offset in the bank, +E palette (and priority)
 */
int CSystem32Video::DrawOneSprite(const uint16_t *data, int xoffs, int yoffs, int clipIn[4], int clipOut[4])
{
  static const int transparencyMasks[4][4] =
  {
    { 0x7FFF, 0x3FFF, 0x1FFF, 0x0FFF },
    { 0x3FFF, 0x1FFF, 0x0FFF, 0x07FF },
    { 0x3FFF, 0x1FFF, 0x0FFF, 0x07FF },
    { 0x1FFF, 0x0FFF, 0x07FF, 0x03FF }
  };
  const uint8_t *ctrl = m_mem.spriteControlLatched;
  const int screen = (m_mem.multi32 && BIT(data[3], 11)) ? 1 : 0;   // the Multi 32's second screen
  const uint16_t *mixer = m_mem.mixerControl[screen];
  uint16_t *bitmap = m_sprites[screen][m_front ^ 1].data();
  uint8_t *blendmap = m_spriteBlend[screen][m_front ^ 1].data();
  const unsigned numBanks = unsigned(m_mem.spriteROMSize >> 22);

  const bool indirect = BIT(data[0], 13);
  const bool indlocal = BIT(data[0], 12);
  const bool shadow = BIT(data[0], 11) && BIT(ctrl[5], 0);
  const bool fromRAM = BIT(data[0], 10);
  const bool bpp8 = BIT(data[0], 9);
  const int transp = BIT(data[0], 8) ? 0 : (bpp8 ? 0xFF : 0x0F);
  const bool flipy = BIT(data[0], 7);
  const bool flipx = BIT(data[0], 6);
  const bool offsety = BIT(data[0], 5);
  const bool offsetx = BIT(data[0], 4);
  const int adjusty = (data[0] >> 2) & 3;
  const int adjustx = (data[0] >> 0) & 3;
  const int srch = data[1] >> 8;
  const int srcw = bpp8 ? (data[1] & 0x3F) : ((data[1] >> 1) & 0x3F);
  unsigned bank = m_mem.multi32 ? (((data[3] & 0x2000) >> 13) | ((data[3] & 0x8000) >> 14))
                                : (((data[3] & 0x0800) >> 11) | ((data[3] & 0x4000) >> 13));
  const int dsth = data[2] & 0x3FF;
  const int dstw = data[3] & 0x3FF;
  int ypos = sext(data[4], 12);
  int xpos = sext(data[5], 12);
  uint32_t addr = data[6] | ((data[2] & 0xF000) << 4);
  int color = data[7] & (bpp8 ? 0x7F00 : 0x7FF0);
  const int consumed = (indirect && indlocal) ? 2 : 0;   // an inline indirect palette takes 2 entries

  if (srcw == 0 || srch == 0 || dstw == 0 || dsth == 0)
    return consumed;

  // sprite group modes 0-3 take the top group bit from palette bit 15, the other modes use pixel bit 15 for shadows
  color |= ((mixer[0x4C / 2] & 0x0C) == 0) ? (data[7] & 0x8000) : 0x8000;

  // the palette bits above the group field clear (bit 15, and bit 14 in group modes C-F): the sprite
  // blends with a layer under it that asks for its priority (SpriteAbove)
  const uint16_t aboveGroup = ((mixer[0x4C / 2] & 0x0C) == 0x0C) ? 0xC000 : 0x8000;
  const uint8_t blendAbove = (data[7] & aboveGroup) ? 0 : 1;

  int transmask = transparencyMasks[ctrl[4] & 3][ctrl[5] & 3];
  if (bpp8)
    transmask &= 0xFFF0;

  uint16_t indtable[16] = {};
  if (indirect)
  {
    const uint16_t *src = indlocal ? &data[8] : &m_mem.spriteRAM[8 * (data[7] & 0x1FFF)];
    for (int i = 0; i < 16; i++)
      indtable[i] = uint16_t((src[i] & (bpp8 ? 0xFFF0 : 0xFFFF)) | (BIT(ctrl[5], 0) ? 0x8000 : 0));
  }

  if (!fromRAM && numBanks)
    bank %= numBanks;

  const int hzoom = (((bpp8 ? 4 : 8) * srcw) << 16) / dstw;
  const int vzoom = (srch << 16) / dsth;

  if (offsetx)
    xpos += xoffs;
  switch (adjustx)
  {
  case 0: case 3: xpos -= (dstw - 1) / 2; break;
  case 1: xpos -= dstw - 1; break;
  }
  if (offsety)
    ypos += yoffs;
  switch (adjusty)
  {
  case 0: case 3: ypos -= (dsth - 1) / 2; break;
  case 1: ypos -= dsth - 1; break;
  }
  const int left = xpos, top = ypos;

  int xdelta = 1, ydelta = 1;
  if (flipx)
  {
    xpos += dstw - 1;
    xdelta = -1;
  }
  if (flipy)
  {
    ypos += dsth - 1;
    ydelta = -1;
  }
  int xtarget = xpos + xdelta * dstw;
  const int ytarget = ypos + ydelta * dsth;

  // clip the X target
  if (xdelta > 0 && xtarget > clipIn[1])
  {
    xtarget = clipIn[1] + 1;
    if (xpos >= xtarget)
      return consumed;
  }
  if (xdelta < 0 && xtarget < clipIn[0])
  {
    xtarget = clipIn[0] - 1;
    if (xpos <= xtarget)
      return consumed;
  }
  if (m_record)
    RecordSprite(screen, data, left, top, clipIn, clipOut, color | (blendAbove << 16), transmask, indtable, bank, addr, hzoom, vzoom);

  const int pixelsPerWord = bpp8 ? 4 : 8;
  const int bits = bpp8 ? 8 : 4;
  const unsigned pixMask = bpp8 ? 0xFF : 0x0F;
  int yacc = 0;
  for (int y = ypos; y != ytarget; y += ydelta)
  {
    if (y >= clipIn[2] && y <= clipIn[3])
    {
      const bool doClipOut = y >= clipOut[2] && y <= clipOut[3];
      uint16_t *dest = &bitmap[size_t(y) * MAX_WIDTH];
      uint8_t *destBlend = &blendmap[size_t(y) * MAX_WIDTH];
      int xacc = 0;
      uint32_t curaddr = addr - 1;
      unsigned pix = 0;
      for (int x = xpos; x != xtarget; )
      {
        const uint32_t pixels = SpriteWord(fromRAM, bank, ++curaddr);
        for (int p = 0; p < pixelsPerWord; p++)
        {
          pix = (pixels >> (32 - bits * (p + 1))) & pixMask;
          // the first and last pixel of a word may be the transparent (end) value
          const int trans = (p == 0 || p == pixelsPerWord - 1) ? transp : 0;
          while (xacc < 0x10000 && x != xtarget)
          {
            // draw if on screen, outside the exclusive clip, and not transparent
            if (x >= clipIn[0] && x <= clipIn[1] && !(doClipOut && x >= clipOut[0] && x <= clipOut[1]) && int(pix) != trans)
            {
              if (!indirect)
              {
                if (pix != 0)
                {
                  dest[x] = shadow ? uint16_t(dest[x] & 0x7FFF) : uint16_t(color | pix);
                  if (!shadow)
                    destBlend[x] = blendAbove;
                }
              }
              else
              {
                const int indpix = bpp8 ? (indtable[pix >> 4] | (pix & 0x0F)) : indtable[pix];
                if ((indpix & transmask) != transmask)
                {
                  dest[x] = shadow ? uint16_t(dest[x] & 0x7FFF) : uint16_t(indpix);
                  if (!shadow)
                    destBlend[x] = blendAbove;
                }
              }
            }
            x += xdelta;
            xacc += hzoom;
          }
          xacc -= 0x10000;
        }
        // end code
        if (transp != 0 && int(pix) == transp)
          break;
      }
    }

    // accumulate the zoom; a carry into the high bits skips rows
    yacc += vzoom;
    addr += srcw * (yacc >> 16);
    yacc &= 0xFFFF;
  }
  return consumed;
}

void CSystem32Video::RenderSpriteList()
{
  // the X/Y offsets are kept from the last list (Air Rescue's title: every
  // other list doesn't set them, its helicopters are off screen otherwise)
  FinishSpriteList();
  const uint8_t *ctrl = m_mem.spriteControlLatched;
  const int right = BIT(ctrl[6], 0) ? 415 : 319;
  const int32_t xoffs = m_list.xoffs, yoffs = m_list.yoffs;
  m_list = SpriteList();
  m_list.xoffs = xoffs;
  m_list.yoffs = yoffs;
  m_list.clipIn[1] = right;
  m_list.clipIn[3] = HEIGHT - 1;
  m_list.clipOut[1] = m_list.clipOut[3] = -1;
  if (RunSpriteList(false) && m_record)
    for (int s = 0; s < Screens(); s++)
      LinkSprites(s);
}

// The sprite engine reads the list as it draws: a jump to itself makes it wait
// there until the CPU changes that entry (Air Rescue's title: it builds a list
// behind a jump to itself and lets the engine go on a frame later, the
// helicopters flicker otherwise). It goes on from there into the same buffer,
// at its drawing speed: the CPU writes the rest of the list behind it (Air
// Rescue writes the helicopter's body a line after its rotor, which lets the
// engine go on; read at once, the body is the last one, out of step with the
// rotor). Lists are drawn at once otherwise.
void CSystem32Video::PollSpriteList()
{
  if (m_list.state == ListState::WaitingForCPU)
  {
    const uint16_t *entry = &m_mem.spriteRAM[8 * (m_list.spritenum & 0x1FFF)];
    if ((entry[0] >> 14) == 2 && (entry[0] & 0x1FFF) == (m_list.spritenum & 0x1FFF))
      return;
    m_list.budget = 0;
  }
  else if (m_list.state != ListState::Drawing)
    return;
  // Draw for a line, or wait until there's time again
  m_list.budget += SPRITE_PIXELS_PER_LINE;
  m_list.state = ListState::Running;
  if (RunSpriteList(true) && m_record)
    for (int s = 0; s < Screens(); s++)
      LinkSprites(s);
}

// A list still drawing goes on to its end at once (before the next list, or
// before its buffer is shown)
void CSystem32Video::FinishSpriteList()
{
  if (m_list.state != ListState::Drawing)
    return;
  m_list.state = ListState::Running;
  if (RunSpriteList(false) && m_record)
    for (int s = 0; s < Screens(); s++)
      LinkSprites(s);
}

// The sprites of the list just drawn that join another exactly, edge to edge
// (a big character drawn in pieces): the same zoom, flips and shadow, one's
// bottom edge on the other's top edge (or right on left), and overlapping
// along it. The renderer filters across these edges, so that the pieces blend
// as one picture, instead of each piece only within itself (a line at each
// join when upscaled)
void CSystem32Video::LinkSprites(int screen)
{
  constexpr int INTS = System32GPUFrame::SPRITE_RECORD_INTS;
  constexpr int LINKS = 32, MAX_LINKS = System32GPUFrame::MAX_SPRITE_NEIGHBOURS;
  if (m_ops[screen].empty() || m_ops[screen].back().type != System32GPUFrame::SpriteOp::DRAW)
    return;
  const System32GPUFrame::SpriteOp &op = m_ops[screen].back();
  int32_t *rec = m_records[screen].data();
  auto R = [&](int i) { return rec + size_t(i) * INTS; };
  auto Key = [&](int i, int edge) { const int32_t *r = R(i); return (int64_t(edge) << 32) | uint32_t((r[4] & 0x23) | (r[6] << 8)); };
  auto Same = [&](int a, int b) { const int32_t *x = R(a), *y = R(b); return (x[4] & 0x23) == (y[4] & 0x23) && x[6] == y[6] && x[7] == y[7] && !(x[4] & 0x20); };
  auto Add = [&](int a, int b)
  {
    int32_t *l = R(a) + LINKS;
    for (int k = 0; k < MAX_LINKS; k++)
      if (l[k] < 0)
      {
        l[k] = b;
        return;
      }
  };

  // by the edge below (top + height) and to the right (left + width)
  std::unordered_multimap<int64_t, int> below, right;
  for (int i = op.first; i < op.first + op.count; i++)
  {
    const int32_t *r = R(i);
    if (r[2] <= 0 || r[3] <= 0)
      continue;
    below.emplace(Key(i, r[1] + r[3]), i);
    right.emplace(Key(i, r[0] + r[2]), i);
  }
  for (int i = op.first; i < op.first + op.count; i++)
  {
    const int32_t *r = R(i);
    if (r[2] <= 0 || r[3] <= 0)
      continue;
    // a sprite above this one: its bottom on this one's top, overlapping in X
    auto up = below.equal_range(Key(i, r[1]));
    for (auto it = up.first; it != up.second; ++it)
    {
      const int j = it->second;
      const int32_t *o = R(j);
      if (j != i && Same(i, j) && o[0] < r[0] + r[2] && r[0] < o[0] + o[2])
      {
        Add(i, j);
        Add(j, i);
      }
    }
    // to the left: its right edge on this one's left
    auto left = right.equal_range(Key(i, r[0]));
    for (auto it = left.first; it != left.second; ++it)
    {
      const int j = it->second;
      const int32_t *o = R(j);
      if (j != i && Same(i, j) && o[1] < r[1] + r[3] && r[1] < o[1] + o[3])
      {
        Add(i, j);
        Add(j, i);
      }
    }
  }
}

// The recorded sprites that follow, with sprite RAM as it is now, for the
// sprites drawn from it (each screen's commands are drawn on their own)
void CSystem32Video::OpenSpriteOp()
{
  for (int s = 0; s < Screens(); s++)
  {
    System32GPUFrame::SpriteOp op = { System32GPUFrame::SpriteOp::DRAW };
    op.first = int(m_records[s].size() / System32GPUFrame::SPRITE_RECORD_INTS);
    op.ramBase = int(m_ramWords[s].size());
    m_ops[s].push_back(op);
    for (uint32_t i = 0; i < System32GPUFrame::SPRITE_RAM_WORDS; i++)
      m_ramWords[s].push_back(SpriteWord(true, 0, i));
  }
}

// Runs the list from where it got to; timed, only as far as the time left
// for this line (m_list.budget) allows
bool CSystem32Video::RunSpriteList(bool timed)
{
  const uint16_t *ram = m_mem.spriteRAM;
  const uint8_t *ctrl = m_mem.spriteControlLatched;
  const int outer[4] = { 0, BIT(ctrl[6], 0) ? 415 : 319, 0, 223 };   // left, right, top, bottom
  int *const clipIn = m_list.clipIn, *const clipOut = m_list.clipOut;
  int &xoffs = m_list.xoffs, &yoffs = m_list.yoffs;
  uint32_t &spritenum = m_list.spritenum;
  bool opened = false;    // a recorded DRAW op for the sprites of this run

  for (; m_list.numentries < 0x20000 / 16; m_list.numentries++)
  {
    if (timed && m_list.budget <= 0)   // out of time for this line (PollSpriteList)
    {
      m_list.state = ListState::Drawing;
      return opened;
    }
    const uint16_t *sprite = &ram[8 * (spritenum & 0x1FFF)];
    switch (sprite[0] >> 14)
    {
    case 0:   // draw a sprite
      if (timed)
        m_list.budget -= int32_t(sprite[2] & 0x3FF) * int32_t(sprite[3] & 0x3FF);
      if (m_record && !opened)
      {
        OpenSpriteOp();
        opened = true;
      }
      spritenum += 1 + DrawOneSprite(sprite, xoffs, yoffs, clipIn, clipOut);
      break;
    case 1:   // clipping
      if (BIT(sprite[0], 12))   // the inclusive clip, within the screen
      {
        clipIn[0] = std::max(sext(sprite[2], 12), outer[0]);
        clipIn[1] = std::min(sext(sprite[3], 12), outer[1]);
        clipIn[2] = std::max(sext(sprite[0], 12), outer[2]);
        clipIn[3] = std::min(sext(sprite[1], 12), outer[3]);
      }
      if (BIT(sprite[0], 13))   // the exclusive clip
      {
        clipOut[0] = sext(sprite[6], 12);
        clipOut[1] = sext(sprite[7], 12);
        clipOut[2] = sext(sprite[4], 12);
        clipOut[3] = sext(sprite[5], 12);
      }
      spritenum++;
      break;
    case 2:   // jump, and set the X/Y offsets
      if (BIT(sprite[0], 13))
      {
        yoffs = sext(sprite[1], 12);
        xoffs = sext(sprite[2], 12);
      }
      if ((sprite[0] & 0x1FFF) == (spritenum & 0x1FFF))   // to itself: wait (PollSpriteList)
      {
        m_list.state = ListState::WaitingForCPU;
        return opened;
      }
      spritenum = sprite[0] & 0x1FFF;
      break;
    case 3:   // end
      return opened;
    }
  }
  return opened;
}


/******************************************************************************
 Mixer (MAME's mix_all_layers)
******************************************************************************/

namespace
{
  uint8_t ColorOffsets(const uint16_t *mixer, int layerbit, int layerflag)
  {
    const int mode = ((mixer[0x3E / 2] & 0x8000) >> 14) | (layerbit & 1);
    switch (mode)
    {
    case 1: return 2;   // MAME: "fix me -- these are grayscale modes"
    case 2: return layerflag ? 0 : 2;
    default: return layerflag ? 0 : 1;
    }
  }

  uint16_t SpriteBlend(uint8_t encoding)
  {
    const int value = encoding & 0xF;
    switch ((encoding >> 4) & 3)
    {
    case 0: return uint16_t(1 << value);                          // priority == value
    case 1: return uint16_t((1 << value) | ((1 << value) - 1));   // priority <= value
    case 2: return uint16_t(~((1 << value) - 1) & 0xFFFF);        // priority >= value
    default: return 0xFFFF;                                       // always
    }
  }

  // Sprites above a layer that blend with it (MAME doesn't draw this): a layer
  // that blends with the sprites (blend register bit 12) by a comparison
  // (bits 4-5 = 0-2: priority ==, <= or >= the value) also blends with the
  // sprites above it whose priority passes it, the sprite's colour mixed with
  // the layer's as when the layer is on top; but only sprites whose palette
  // word (sprite entry +E) has the bits above the sprite group field clear:
  // bit 15, and in group modes C-F (4C bits 2-3 set; the group ends at bit 13)
  // bit 14 too. The sprite list documents call those bits unused. "Always"
  // (bits 4-5 = 3) never does. Returns 1 if the layer blends with sprites
  // above it (their priorities in sprblendmask), or 0.
  //  - Rad Mobile's title (reg 100E, priority == E, the logo's bit 15 clear):
  //    the logo flies in translucent over the street, as on the PCB.
  //  - Dark Edge's title (100E): the logo zooms in translucent, as on the PCB.
  //    In the fights (NBG3 521A, priority <= A, 4C mode D) the distant
  //    airship and towers, sprites with bit 14 clear, are misty against the
  //    sky, as on the PCB; the Statue of Liberty and the city on the same
  //    stage, the same group with bit 14 set, are solid (PCB: YouTube
  //    riO1yb95z7s); the fighters, at a higher priority, stay solid.
  //  - Dragon Ball Z V.R.V.S.'s title (NBG2 102B, priority >= B): the dragon
  //    is solid until the game clears its sprites' bit 15 and ramps the blend
  //    factor up, and then fades out over a second, as on the PCB.
  //  - "Always" doesn't count, whatever mixer 4C bit 15: Alien 3's title (NBG2
  //    103C, 4C bit 15 set) has dark blocks under the title with bit 15 clear,
  //    and F1 Super Lap's title (1030, 4C bit 15 clear) a chrome logo with bit
  //    15 clear that flies in over the car; both solid on the PCB, as is F1
  //    Super Lap's car above the road in its attract. (Counted, the SegaSonic
  //    prototype's INSERT COIN and some of the players' HUD icons would go
  //    translucent and others not.)
  uint8_t SpriteAbove(bool blendenable, uint16_t reg)
  {
    return blendenable && BIT(reg, 12) && ((reg >> 4) & 3) != 3;
  }
}

// The mixer's set up for the frame: for each sprite group, the layers from
// the top down with the sprites inserted at their priority
void CSystem32Video::ComputeMixer(uint8_t enablemask, Mixer &m) const
{
  const uint16_t *mixer = m_mem.mixerControl[m_screen];
  const bool blendenable = BIT(mixer[0x4E / 2], 11);
  m.blendfactor = (mixer[0x4E / 2] >> 8) & 7;
  m.penPriority = BIT(mixer[0x4E / 2], 12);

  for (int i = 0; i < 3; i++)
  {
    m.rgboffs[0][i] = sext(mixer[0x40 / 2 + i], 6);
    m.rgboffs[1][i] = sext(mixer[0x46 / 2 + i], 6);
    m.rgboffs[2][i] = 0;
  }

  static const uint8_t groupShift[16] = { 15, 14, 13, 12, 14, 13, 12, 11, 14, 13, 12, 11, 13, 12, 11, 10 };
  static const uint8_t groupMask[16] = { 1, 3, 7, 15, 1, 3, 7, 15, 1, 3, 7, 15, 1, 3, 7, 15 };
  m.groupShift = groupShift[mixer[0x4C / 2] & 0xF];
  m.groupMask = groupMask[mixer[0x4C / 2] & 0xF];
  m.shadowMask = BIT(mixer[0x4C / 2], 2) ? 0x8000 : 0x0000;
  m.pixMask = ((1 << m.groupShift) - 1) & 0x3FFF;
  m.shadow = 0x7FFE & m.pixMask;

  // TEXT, NBG0-3 and BITMAP, then the background, sorted by priority
  MixerLayer layersort[8];
  int numlayers = 0;
  for (int laynum = TEXT; laynum <= BITMAP; laynum++)
  {
    const uint16_t reg = mixer[0x20 / 2 + laynum];
    const int priority = reg & 0x0F;
    const uint16_t blendreg = mixer[0x30 / 2 + laynum];
    if (BIT(enablemask, laynum) && priority != 0)
    {
      MixerLayer &l = layersort[numlayers++];
      l.index = uint8_t(laynum);
      l.effpri = uint8_t((priority << 3) | (6 - laynum));
      l.palbase = uint16_t((reg & 0x00F0) << 6);
      l.mixshift = (reg >> 8) & 3;
      l.blendmask = blendenable ? uint8_t((blendreg >> 6) & 0xFF) : 0;
      l.sprblendmask = SpriteBlend(blendreg & 0x3F);
      l.sprabove = SpriteAbove(blendenable, blendreg);
      l.coloroffs = ColorOffsets(mixer, BIT(mixer[0x3E / 2], laynum), BIT(blendreg, 14));
    }
  }
  {
    MixerLayer &l = layersort[numlayers++];
    l.index = BACKGROUND;
    l.effpri = (1 << 3) | 0;
    l.palbase = uint16_t((mixer[0x2C / 2] & 0x00F0) << 6);
    l.mixshift = (mixer[0x2C / 2] >> 8) & 3;
    l.blendmask = 0;
    l.sprblendmask = 0;
    l.sprabove = 0;
    l.coloroffs = ColorOffsets(mixer, BIT(mixer[0x3E / 2], 8), BIT(mixer[0x3E / 2], 14));
  }
  std::stable_sort(layersort, layersort + numlayers, [](const MixerLayer &a, const MixerLayer &b) { return a.effpri > b.effpri; });
  m.numEntries = numlayers + 1;

  for (int group = 0; group <= m.groupMask; group++)
  {
    const int priority = mixer[group] & 0x0F;
    const int effpri = (priority << 3) | 7;
    int sprindex = numlayers, dstnum = 0;
    for (int laynum = 0; laynum < numlayers; laynum++)
    {
      if (effpri > layersort[laynum].effpri && sprindex == numlayers)
        sprindex = dstnum++;
      m.order[group][dstnum++] = layersort[laynum];
    }
    MixerLayer &s = m.order[group][sprindex];
    s.index = SPRITES;
    s.effpri = uint8_t(effpri);
    s.palbase = uint16_t((((mixer[0x4C / 2] & 3) != 3) ? (mixer[group] & 0x00F0) : (mixer[0x4C / 2] & 0x00F0)) << 6);
    s.mixshift = (mixer[group] >> 8) & 3;
    s.blendmask = 0;
    s.sprblendmask = 0;
    s.sprabove = uint8_t(priority);
    s.coloroffs = ColorOffsets(mixer, BIT(mixer[0x3E / 2], 6), BIT(mixer[0x4C / 2], 15));
  }
}

// A layer pixel (palette index) through the layer's palette base and shift
uint16_t CSystem32Video::LayerColor(const MixerLayer &l, int pix) const
{
  return m_mem.paletteRAM[m_screen][(l.palbase + ((pix >> l.mixshift) & 0xFFF0) + (pix & 0x0F)) & 0x3FFF];
}

void CSystem32Video::MixLine(int y, int width, const uint16_t *const layers[NUM_LAYERS], const Mixer &m, uint32_t *dest) const
{
  const uint8_t *ctrl = m_mem.spriteControlLatched;

  // the sprite frame buffer is scanned in the direction of the sprite flip bits
  const int sprxStart = BIT(ctrl[2], 0) ? width - 1 : 0;
  const int sprdx = BIT(ctrl[2], 0) ? -1 : 1;
  const int spry = BIT(ctrl[2], 1) ? (HEIGHT - 1 - y) : y;
  const uint16_t *sprites = &m_sprites[m_screen][m_front][size_t(spry) * MAX_WIDTH];
  const uint8_t *spriteBlend = &m_spriteBlend[m_screen][m_front][size_t(spry) * MAX_WIDTH];

  // the topmost non-transparent pixel at or below a layer
  auto findPixel = [&](const MixerLayer *from, int x, int sprpix, int &pix, int &shadow) -> const MixerLayer *
  {
    for (const MixerLayer *l = from; ; l++)
    {
      if (l->index != SPRITES)
      {
        pix = layers[l->index][x] & 0x1FFF;
        if (pix != 0 || (layers[l->index][x] & OPAQUE_PEN0) || l->index == BACKGROUND)
          return l;
      }
      else
      {
        pix = sprpix;
        shadow = ~pix & m.shadowMask;
        if ((pix & 0x7FFF) != 0x7FFF)
        {
          pix &= m.pixMask;
          if ((pix & 0x7FFE) != m.shadow)
            return l;
          shadow = 1;
        }
      }
    }
  };

  for (int x = 0, sprx = sprxStart; x < width; x++, sprx += sprdx)
  {
    const int sprpix = sprites[sprx];
    const int sprgroup = (sprpix >> m.groupShift) & m.groupMask;
    int firstpix = 0, shadow = 0;
    const MixerLayer *first = findPixel(&m.order[sprgroup][0], x, sprpix, firstpix, shadow);

    // Pen priority (mixer 4E bit 12; MAME doesn't draw it): a tilemap layer's
    // pens 8-F beat the sprites of its own priority, which otherwise win the
    // tie. Rad Mobile sets it while driving: its mirror is NBG0, the frame and
    // buttons pens 8-F and the glass pen 1, at the priority of the cars seen in
    // it (group 0), and the cars are clipped to a rectangle that takes in the
    // frame's top edge and the buttons. On the PCB the rounded frame covers the
    // cars. No other game sets the bit in its attract mode.
    if (m.penPriority && first->index == SPRITES)
    {
      int lp = 0, ls = 0;
      const MixerLayer *l = findPixel(first + 1, x, sprpix, lp, ls);
      if (l->index < SPRITES && (l->effpri >> 3) == (first->effpri >> 3) && (lp & 8))
      {
        first = l;
        firstpix = lp;
      }
    }

    firstpix = LayerColor(*first, firstpix);
    const int *rgbdelta = m.rgboffs[first->coloroffs];
    int r = ((firstpix >> 0) & 0x1F) + rgbdelta[0];
    int g = ((firstpix >> 5) & 0x1F) + rgbdelta[1];
    int b = ((firstpix >> 10) & 0x1F) + rgbdelta[2];

    // blending with the next layer down
    if (first->blendmask != 0)
    {
      int secondpix = 0;
      const MixerLayer *second = findPixel(first + 1, x, sprpix, secondpix, shadow);
      const int laynum = second->index;
      // A sprite below is compared by its group, as MAME draws it, though a
      // sprite above is compared by its priority (SpriteAbove) and MAME's
      // hardware notes say priority for both. Unconfirmed: in the attract
      // modes the two differ only in one frame of Air Rescue (map markers).
      if (BIT(first->blendmask, laynum) && (laynum != SPRITES || BIT(first->sprblendmask, sprgroup)))
      {
        secondpix = LayerColor(*second, secondpix);
        rgbdelta = m.rgboffs[second->coloroffs];
        r = (r * (7 - m.blendfactor) + (((secondpix >> 0) & 0x1F) + rgbdelta[0]) * (m.blendfactor + 1)) >> 3;
        g = (g * (7 - m.blendfactor) + (((secondpix >> 5) & 0x1F) + rgbdelta[1]) * (m.blendfactor + 1)) >> 3;
        b = (b * (7 - m.blendfactor) + (((secondpix >> 10) & 0x1F) + rgbdelta[2]) * (m.blendfactor + 1)) >> 3;
      }
    }
    else if (first->index == SPRITES && spriteBlend[sprx])
    {
      // a sprite above a layer that blends with sprites of its priority (SpriteAbove)
      int secondpix = 0;
      const MixerLayer *second = findPixel(first + 1, x, sprpix, secondpix, shadow);
      if (second->index < SPRITES && second->sprabove && BIT(second->sprblendmask, first->sprabove))
      {
        secondpix = LayerColor(*second, secondpix);
        rgbdelta = m.rgboffs[second->coloroffs];
        r = (r * (7 - m.blendfactor) + (((secondpix >> 0) & 0x1F) + rgbdelta[0]) * (m.blendfactor + 1)) >> 3;
        g = (g * (7 - m.blendfactor) + (((secondpix >> 5) & 0x1F) + rgbdelta[1]) * (m.blendfactor + 1)) >> 3;
        b = (b * (7 - m.blendfactor) + (((secondpix >> 10) & 0x1F) + rgbdelta[2]) * (m.blendfactor + 1)) >> 3;
      }
    }

    if (shadow)
    {
      r >>= 1;
      g >>= 1;
      b >>= 1;
    }
    r = std::clamp(r, 0, 31);
    g = std::clamp(g, 0, 31);
    b = std::clamp(b, 0, 31);
    dest[x] = 0xFF000000 | (uint32_t(r << 3) << 16) | (uint32_t(g << 3) << 8) | uint32_t(b << 3);
  }
}


/******************************************************************************
 Frame
******************************************************************************/

void CSystem32Video::DrawFrame(int screen, std::vector<uint32_t> &image, int &width, bool displayEnable, uint8_t tilebankExternal, System32GPUFrame *gpu)
{
  m_screen = screen;
  width = BIT(VRAM(0x1FF00), 15) ? 416 : 320;
  m_width = width;
  if (gpu)
  {
    gpu->width = width;
    gpu->displayEnable = displayEnable;

    // the sprite commands since the last frame, and the buffers as they are now
    gpu->serial = ++m_serial[screen];
    gpu->spriteResync = m_resync[screen];
    m_resync[screen] = false;
    gpu->spriteOps.swap(m_ops[screen]);
    gpu->spriteRecords.swap(m_records[screen]);
    gpu->spriteRowEnds.swap(m_rowEnds[screen]);
    gpu->spriteRAMWords.swap(m_ramWords[screen]);
    m_ops[screen].clear();
    m_records[screen].clear();
    m_rowEnds[screen].clear();
    m_ramWords[screen].clear();
    gpu->spriteBuffers[0] = m_sprites[screen][0];
    gpu->spriteBuffers[1] = m_sprites[screen][1];
    gpu->spriteBlend[0] = m_spriteBlend[screen][0];
    gpu->spriteBlend[1] = m_spriteBlend[screen][1];
    gpu->spriteFront = m_front;
    gpu->spriteROM = m_mem.spriteROM;
    gpu->spriteROMSize = m_mem.spriteROMSize;
  }
  else
    image.assign(size_t(width) * HEIGHT, 0xFF000000);
  if (!displayEnable)
    return;

  // layer enables
  const uint16_t r00 = VRAM(0x1FF00), r02 = VRAM(0x1FF02), r8E = VRAM(0x1FF8E);
  const bool enable[6] =
  {
    !BIT(r02, 4) && !BIT(r8E, 0),                     // text
    !BIT(r02, 0) && !BIT(r8E, 1),                     // NBG0
    !BIT(r02, 1) && !BIT(r8E, 2),                     // NBG1
    !BIT(r02, 2) && !BIT(r8E, 3) && !BIT(r00, 12),    // NBG2
    !BIT(r02, 3) && !BIT(r8E, 4) && !BIT(r00, 13),    // NBG3
    !BIT(r02, 5) && !BIT(r8E, 5)                      // bitmap
  };
  uint8_t enablemask = 0;
  for (int i = 0; i < 6; i++)
    enablemask |= enable[i] ? (1 << i) : 0;

  Mixer mixer;
  ComputeMixer(enablemask, mixer);

  // GPU: each layer (TEXT..BITMAP, BACKGROUND) in colour through its palette
  // base, alpha 0 where transparent; the sprites and the mixing in the shader
  const MixerLayer *layerInfo[NUM_LAYERS] = {};
  if (gpu)
  {
    for (int i = 0; i < mixer.numEntries; i++)
      if (mixer.order[0][i].index != SPRITES)
        layerInfo[mixer.order[0][i].index] = &mixer.order[0][i];
    gpu->layers.assign(size_t(System32GPUFrame::NUM_SLICES) * width * HEIGHT, 0);
  }

  static uint16_t lines[NUM_LAYERS][MAX_WIDTH];
  const bool flip = BIT(r00, 9);
  for (int y = 0; y < HEIGHT; y++)
  {
    uint16_t *layers[NUM_LAYERS] = {};
    if (enable[TEXT])
    {
      DrawTextLine(y, width, lines[TEXT]);
      layers[TEXT] = lines[TEXT];
    }
    for (int bg = 0; bg < 4; bg++)
      if (enable[NBG0 + bg])
      {
        if (bg < 2)
          DrawZoomLine(bg, y, width, tilebankExternal, lines[NBG0 + bg]);
        else
          DrawRowscrollLine(bg, y, width, tilebankExternal, lines[NBG0 + bg]);
        layers[NBG0 + bg] = lines[NBG0 + bg];
      }
    if (enable[BITMAP])
    {
      DrawBitmapLine(y, width, lines[BITMAP]);
      layers[BITMAP] = lines[BITMAP];
    }
    std::fill_n(lines[BACKGROUND], width, BackgroundColor(flip ? HEIGHT - 1 - y : y));
    layers[BACKGROUND] = lines[BACKGROUND];

    if (!gpu)
    {
      MixLine(y, width, layers, mixer, &image[size_t(y) * width]);
      continue;
    }
    for (int laynum = 0; laynum < NUM_LAYERS; laynum++)
    {
      if (!layers[laynum] || !layerInfo[laynum])
        continue;
      const int slice = (laynum == BACKGROUND) ? System32GPUFrame::BACKGROUND_SLICE : laynum;
      uint32_t *dst = &gpu->layers[(size_t(slice) * HEIGHT + y) * width];
      uint32_t *penflags = &gpu->layers[(size_t(System32GPUFrame::PENFLAGS_SLICE) * HEIGHT + y) * width];
      for (int x = 0; x < width; x++)
      {
        const int pix = layers[laynum][x] & 0x1FFF;
        if (pix == 0 && !(layers[laynum][x] & OPAQUE_PEN0) && laynum != BACKGROUND)
          continue;
        const uint16_t c = LayerColor(*layerInfo[laynum], pix);
        dst[x] = 0xFF000000 | (uint32_t((c & 0x1F) << 3) << 16) | (uint32_t(((c >> 5) & 0x1F) << 3) << 8) | uint32_t(((c >> 10) & 0x1F) << 3);
        if (laynum != BACKGROUND && (pix & 8))
          penflags[x] |= (1u << slice) << 16;   // (red)
      }
    }
  }

  if (gpu)
  {
    // transparent pixels take an opaque neighbour's colour (alpha stays 0),
    // so the upscaling filters don't pull in black at the layers' edges
    std::vector<uint32_t> prev;
    for (int slice = 0; slice < System32GPUFrame::BACKGROUND_SLICE; slice++)
    {
      uint32_t *img = &gpu->layers[size_t(slice) * width * HEIGHT];
      for (int pass = 0; pass < 2; pass++)
      {
        prev.assign(img, img + size_t(width) * HEIGHT);
        for (int y = 0; y < HEIGHT; y++)
          for (int x = 0; x < width; x++)
          {
            uint32_t &d = img[size_t(y) * width + x];
            if (prev[size_t(y) * width + x] & 0xFF000000)
              continue;
            static const int nb[8][2] = { { -1, 0 }, { 1, 0 }, { 0, -1 }, { 0, 1 }, { -1, -1 }, { 1, -1 }, { -1, 1 }, { 1, 1 } };
            for (const auto &o : nb)
            {
              const int nx = x + o[0], ny = y + o[1];
              if (nx < 0 || ny < 0 || nx >= width || ny >= HEIGHT)
                continue;
              const uint32_t c = prev[size_t(ny) * width + nx];
              if (pass == 0 ? (c & 0xFF000000) != 0 : (c & 0x00FFFFFF) != 0)
              {
                d = c & 0x00FFFFFF;
                break;
              }
            }
          }
      }
    }

    const uint8_t *ctrl = m_mem.spriteControlLatched;
    gpu->palette = m_mem.paletteRAM[screen];
    gpu->numEntries = mixer.numEntries;
    for (int group = 0; group < 16; group++)
      for (int i = 0; i < 8; i++)
      {
        const MixerLayer &l = mixer.order[group][i];
        const bool valid = group <= mixer.groupMask && i < mixer.numEntries;
        int *o = gpu->order[group * 8 + i];
        o[0] = valid ? (l.index == BACKGROUND ? System32GPUFrame::BACKGROUND_SLICE : l.index == SPRITES ? System32GPUFrame::SPRITES : l.index) : System32GPUFrame::BACKGROUND_SLICE;
        o[1] = valid ? l.palbase : 0;
        o[2] = valid ? (l.mixshift | (l.coloroffs << 4) | (l.sprblendmask << 8) | (l.sprabove << 24)) : 0;
        // pen priority applies to the layers at the priority of the group's sprites
        int sprpri = -1;
        for (int j = 0; j < mixer.numEntries; j++)
          if (mixer.order[group][j].index == SPRITES)
            sprpri = mixer.order[group][j].effpri >> 3;
        const bool penpri = mixer.penPriority && l.index < SPRITES && (l.effpri >> 3) == sprpri;
        o[3] = valid ? (l.blendmask | (penpri ? 0x100 : 0)) : 0;
      }
    gpu->groupShift = mixer.groupShift;
    gpu->groupMask = mixer.groupMask;
    gpu->shadowMask = mixer.shadowMask;
    gpu->pixMask = mixer.pixMask;
    gpu->shadow = mixer.shadow;
    for (int i = 0; i < 3; i++)
      for (int j = 0; j < 3; j++)
        gpu->rgbOffs[i][j] = mixer.rgboffs[i][j];
    gpu->blendFactor = mixer.blendfactor;
    gpu->spriteFlipX = BIT(ctrl[2], 0);
    gpu->spriteFlipY = BIT(ctrl[2], 1);
  }
}


/******************************************************************************
 Save states
******************************************************************************/

void CSystem32Video::SaveState(CBlockFile *StateFile, const std::string &prefix)
{
  StateFile->NewBlock((prefix + "System 32 video").c_str(), __FILE__);
  StateFile->Write(m_front);
  for (auto &b : m_sprites[0])
    StateFile->Write(b.data(), uint32_t(b.size() * sizeof(uint16_t)));
  if (m_mem.multi32)
  {
    StateFile->NewBlock((prefix + "System Multi 32 video").c_str(), __FILE__);
    for (auto &b : m_sprites[1])
      StateFile->Write(b.data(), uint32_t(b.size() * sizeof(uint16_t)));
  }
  StateFile->NewBlock((prefix + "System 32 sprite list").c_str(), __FILE__);
  StateFile->Write(m_list);
  StateFile->NewBlock((prefix + "System 32 sprite blend").c_str(), __FILE__);
  for (int s = 0; s < Screens(); s++)
    for (auto &b : m_spriteBlend[s])
      StateFile->Write(b.data(), uint32_t(b.size()));
}

void CSystem32Video::LoadState(CBlockFile *StateFile, const std::string &prefix)
{
  if (Result::OKAY != StateFile->FindBlock((prefix + "System 32 video").c_str()))
  {
    ErrorLog("Unable to load System 32 video state. Save state file is corrupt.");
    return;
  }
  StateFile->Read(m_front);
  for (auto &b : m_sprites[0])
    StateFile->Read(b.data(), uint32_t(b.size() * sizeof(uint16_t)));
  if (m_mem.multi32 && Result::OKAY == StateFile->FindBlock((prefix + "System Multi 32 video").c_str()))
    for (auto &b : m_sprites[1])
      StateFile->Read(b.data(), uint32_t(b.size() * sizeof(uint16_t)));
  // (older states don't have it: not waiting)
  m_list = SpriteList();
  if (Result::OKAY == StateFile->FindBlock((prefix + "System 32 sprite list").c_str()))
    StateFile->Read(m_list);
  if (m_list.state != ListState::Drawing)
    m_list.budget = 0;
  // (older states don't have it: no sprite blends until the buffers are drawn again)
  for (auto &screen : m_spriteBlend)
    for (auto &b : screen)
      std::fill(b.begin(), b.end(), 0);
  if (Result::OKAY == StateFile->FindBlock((prefix + "System 32 sprite blend").c_str()))
    for (int s = 0; s < Screens(); s++)
      for (auto &b : m_spriteBlend[s])
        StateFile->Read(b.data(), uint32_t(b.size()));
  m_resync[0] = m_resync[1] = true;
  ClearRecords();
}
