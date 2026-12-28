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
 * NamcoSystem21Video.cpp
 *
 * See NamcoSystem21Video.h.
 *
 * Based on original work by Phil Stroffolino, David Haywood and Bryan McPhail
 * in MAME. Portions Copyright (c) Phil Stroffolino, David Haywood and Bryan
 * McPhail, used under the BSD 3-Clause License: see Docs/README.txt.
 */

#include "NamcoSystem21/NamcoSystem21Video.h"
#include "BlockFile.h"
#include <algorithm>
#include <cstring>
#include <utility>

namespace NamcoSystem21
{
  namespace
  {
    constexpr size_t FRAME_PIXELS = size_t(SCREEN_WIDTH) * SCREEN_HEIGHT;
    inline bool BIT(unsigned v, unsigned n) { return ((v >> n) & 1) != 0; }
    inline int SignExtend(int v, int bits) { return int(unsigned(v) << (32 - bits)) >> (32 - bits); }
  }

  /****************************************************************************
   The polygons (namcos21_3d.cpp)
  ****************************************************************************/

  void CPolygons::Init(int numPalettes, bool rasterize, bool depthReverse)
  {
    m_numPalettes = numPalettes;
    m_penMask = numPalettes == 0x20 ? 0x1F00 : 0x1E00;
    m_depthReverse = depthReverse;
    m_rasterize = rasterize;
    for (int i = 0; i < 2; i++)
    {
      m_pens[i].assign(FRAME_PIXELS, 0);
      m_z[i].assign(FRAME_PIXELS, Z_CLEAR);
      m_quads[i].clear();
    }
  }

  void CPolygons::Swap()
  {
    std::swap(m_pens[0], m_pens[1]);
    std::swap(m_z[0], m_z[1]);
    std::swap(m_quads[0], m_quads[1]);
    std::fill(m_z[0].begin(), m_z[0].end(), Z_CLEAR);
    std::fill(m_pens[0].begin(), m_pens[0].end(), uint16_t(0));
    m_quads[0].clear();
  }

  void CPolygons::RenderScanline(const Edge *e1, const Edge *e2, int sy, uint16_t color, int zsort)
  {
    if (e1->x > e2->x)
      std::swap(e1, e2);
    uint16_t *dest = &m_pens[0][size_t(sy) * SCREEN_WIDTH];
    uint16_t *zbuf = &m_z[0][size_t(sy) * SCREEN_WIDTH];
    int x0 = int(e1->x);
    int x1 = int(e2->x);
    if (x1 - x0)
    {
      x0 = std::max(x0, 0);
      x1 = std::min(x1, SCREEN_WIDTH);
      for (int x = x0; x < x1; x++)
      {
        if (zsort < zbuf[x])
        {
          dest[x] = color;
          zbuf[x] = uint16_t(zsort);
        }
      }
    }
  }

  void CPolygons::RenderTri(const Vertex *v0, const Vertex *v1, const Vertex *v2, uint16_t color, int zsort)
  {
    // sorted so that v0->y <= v1->y <= v2->y
    for (;;)
    {
      if (v0->y > v1->y)
        std::swap(v0, v1);
      else if (v1->y > v2->y)
        std::swap(v1, v2);
      else
        break;
    }
    int ystart = int(v0->y);
    int yend = int(v2->y);
    int dy = yend - ystart;
    if (!dy)
      return;
    Edge e1, e2;    // the short edge (top and bottom), the long one
    const double dx2dy = (v2->x - v0->x) / dy;
    const double dz2dy = (v2->z - v0->z) / dy;
    e2.x = v0->x;
    e2.z = v0->z;
    int crop = -ystart;
    if (crop > 0)
    {
      e2.x += dx2dy * crop;
      e2.z += dz2dy * crop;
    }
    for (int half = 0; half < 2; half++)
    {
      const Vertex *a = half ? v1 : v0;
      const Vertex *b = half ? v2 : v1;
      ystart = int(a->y);
      yend = int(b->y);
      dy = yend - ystart;
      if (!dy)
        continue;
      e1.x = a->x;
      e1.z = a->z;
      const double dx1dy = (b->x - a->x) / dy;
      const double dz1dy = (b->z - a->z) / dy;
      crop = -ystart;
      if (crop > 0)
      {
        e1.x += dx1dy * crop;
        e1.z += dz1dy * crop;
        ystart = 0;
      }
      yend = std::min(yend, SCREEN_HEIGHT);
      for (int y = ystart; y < yend; y++)
      {
        RenderScanline(&e1, &e2, y, color, zsort);
        e2.x += dx2dy;
        e2.z += dz2dy;
        e1.x += dx1dy;
        e1.z += dz1dy;
      }
    }
  }

  void CPolygons::BlitSingleQuad(int sx[4], int sy[4], int zcode[4], uint16_t color)
  {
    // back face culling
    const int64_t cross1 = int64_t(sx[1] - sx[0]) * (sy[2] - sy[0]) - int64_t(sy[1] - sy[0]) * (sx[2] - sx[0]);
    const int64_t cross2 = int64_t(sx[3] - sx[2]) * (sy[0] - sy[2]) - int64_t(sy[3] - sy[2]) * (sx[0] - sx[2]);
    if (cross1 >= 0 && cross2 >= 0)
      return;

    // the polygons' pens start at 0x2000; with 0x10 palettes (0x200 each), the
    // high bit comes from the colour's bit 9
    const uint8_t code = uint8_t(color >> 8);
    color = uint16_t(0x2000 | (m_depthReverse ? 0 : m_penMask) | (color & 0xFF));
    if (m_numPalettes == 0x10 && !BIT(code, 1))
      color |= 0x100;

    // the depth cue
    int zsort = 0;
    for (int i = 0; i < 4; i++)
      zsort += zcode[i];
    zsort /= 4;
    zsort = std::max(zsort, 0);
    const int depth = (zsort >> 2) & m_penMask;
    color = uint16_t(m_depthReverse ? color + depth : color - depth);

    Quad q;
    for (int i = 0; i < 4; i++)
    {
      q.x[i] = int16_t(SCREEN_WIDTH / 2 + sx[i]);
      q.y[i] = int16_t(SCREEN_HEIGHT / 2 + sy[i]);
    }
    q.pen = color;
    q.zsort = uint16_t(std::min(zsort, 0xFFFF));
    m_quads[0].push_back(q);

    if (m_rasterize)
    {
      Vertex v[4];
      for (int i = 0; i < 4; i++)
      {
        v[i].x = SCREEN_WIDTH / 2 + sx[i];
        v[i].y = SCREEN_HEIGHT / 2 + sy[i];
        v[i].z = zcode[i];
      }
      RenderTri(&v[0], &v[1], &v[2], color, zsort);
      RenderTri(&v[2], &v[3], &v[0], color, zsort);
    }
  }

  void CPolygons::DrawDirectQuad(const uint16_t *source, uint16_t color)
  {
    int sx[4], sy[4], zcode[4];
    for (int i = 0; i < 4; i++)
    {
      sx[i] = int16_t(*source++);
      sy[i] = int16_t(*source++);
      zcode[i] = int16_t(*source++);
    }
    BlitSingleQuad(sx, sy, zcode, color);
  }

  int CPolygons::DrawQuads(const uint16_t *source, const uint8_t *pointRAM, uint32_t ptramSize, uint32_t quadIndex)
  {
    const uint32_t mask = ptramSize - 1;
    quadIndex = (quadIndex * 6) & mask;
    int sx[4], sy[4], zcode[4];
    int maxVI = -1;
    for (uint32_t count = 0; count < ptramSize / 6; count++)
    {
      const uint8_t code = pointRAM[quadIndex];
      quadIndex = (quadIndex + 1) & mask;
      const uint16_t color = uint16_t(pointRAM[quadIndex] | (code << 8));
      quadIndex = (quadIndex + 1) & mask;
      for (int i = 0; i < 4; i++)
      {
        const uint8_t vi = pointRAM[quadIndex];
        quadIndex = (quadIndex + 1) & mask;
        sx[i] = int16_t(source[vi * 3 + 0]);
        sy[i] = int16_t(source[vi * 3 + 1]);
        zcode[i] = int16_t(source[vi * 3 + 2]);
        maxVI = std::max(maxVI, int(vi));
      }
      BlitSingleQuad(sx, sy, zcode, color & 0x7FFF);
      if (code & 0x80)
        break;    // the end of the quad list
    }
    return (maxVI + 1) * 3;
  }

  void CPolygons::SaveState(CBlockFile *file)
  {
    file->NewBlock("Namco System 21 polygons", __FILE__);
    for (int i = 0; i < 2; i++)
    {
      file->Write(m_pens[i].data(), uint32_t(m_pens[i].size() * 2));
      file->Write(m_z[i].data(), uint32_t(m_z[i].size() * 2));
      const uint32_t n = uint32_t(m_quads[i].size());
      file->Write(&n, sizeof(n));
      if (n)
        file->Write(m_quads[i].data(), uint32_t(n * sizeof(Quad)));
    }
  }

  void CPolygons::LoadState(CBlockFile *file)
  {
    if (file->FindBlock("Namco System 21 polygons") != Result::OKAY)
      return;
    for (int i = 0; i < 2; i++)
    {
      file->Read(m_pens[i].data(), uint32_t(m_pens[i].size() * 2));
      file->Read(m_z[i].data(), uint32_t(m_z[i].size() * 2));
      uint32_t n = 0;
      file->Read(&n, sizeof(n));
      m_quads[i].resize(n);
      if (n)
        file->Read(m_quads[i].data(), uint32_t(n * sizeof(Quad)));
    }
  }

  /****************************************************************************
   The C355 sprites (namco_c355spr.cpp; System 21's configuration: colour base
   0x1000, 16 colours, scroll offsets 0, 0x20, not buffered, the list built and
   drawn once a frame by the driver)
  ****************************************************************************/

  void CSprites::Attach(const uint8_t *rom, size_t romSize, const uint16_t *ram, const uint16_t *position)
  {
    m_rom = rom;
    m_tiles = romSize / 256;
    m_ram = ram;
    m_position = position;
  }

  void CSprites::DrawTile(uint16_t *layer, const Rect &clip, uint32_t code, uint32_t color, bool flipX, bool flipY,
                          int hpos, int vpos, int hsize, int vsize, uint8_t pri, int screenW, int screenH) const
  {
    if (!hsize || !vsize || !m_tiles || !screenW || !screenH)
      return;
    const uint32_t pal = 0x1000 + 256 * (color % 16);
    const uint8_t *base = m_rom + size_t(code % m_tiles) * 256;
    int dx = (16 << 16) / screenW;
    int dy = (16 << 16) / screenH;
    int ex = hpos + screenW;
    int ey = vpos + screenH;
    int xIndexBase = 0, yIndex = 0;
    if (flipX)
    {
      xIndexBase = (screenW - 1) * dx;
      dx = -dx;
    }
    if (flipY)
    {
      yIndex = (screenH - 1) * dy;
      dy = -dy;
    }
    if (hpos < clip.minX)
    {
      const int pixels = clip.minX - hpos;
      hpos += pixels;
      xIndexBase += pixels * dx;
    }
    if (vpos < clip.minY)
    {
      const int pixels = clip.minY - vpos;
      vpos += pixels;
      yIndex += pixels * dy;
    }
    if (ex > clip.maxX + 1)
      ex = clip.maxX + 1;
    if (ey > clip.maxY + 1)
      ey = clip.maxY + 1;
    if (ex <= hpos)
      return;
    for (int y = vpos; y < ey; y++)
    {
      const uint8_t *source = base + (yIndex >> 16) * 16;
      uint16_t *dest = layer + size_t(y) * SCREEN_WIDTH;
      int xIndex = xIndexBase;
      for (int x = hpos; x < ex; x++)
      {
        const uint8_t c = source[xIndex >> 16];
        if (c != 0xFF)
          dest[x] = uint16_t(((pri & 0xF) << 12) | ((pal + c) & 0xFFF));
        xIndex += dx;
      }
      yIndex += dy;
    }
  }

  void CSprites::Render(uint16_t *layer) const
  {
    std::fill(layer, layer + FRAME_PIXELS, uint16_t(0xFFFF));
    if (!m_ram)
      return;
    const uint16_t *table = m_ram;                  // 0x0000: the sprites' attributes
    const uint16_t *list = m_ram + 0x2000 / 2;      // the list
    const uint16_t *clips = m_ram + 0x2400 / 2;     // the windows
    const uint16_t *format = m_ram + 0x4000 / 2;
    const uint16_t *tiles = m_ram + 0x8000 / 2;
    const Rect screen = { 0, SCREEN_WIDTH - 1, 0, SCREEN_HEIGHT - 1 };

    // (the scroll: 10 bits as MAME's "medium resolution" screens over 384 lines)
    const int xscroll = SignExtend(m_position[1] & 0x3FF, 10) + 0;
    const int yscroll = SignExtend(m_position[0] & 0x1FF, 9) + 0x20;

    for (int i = 0; i < 256; i++)
    {
      const uint16_t which = list[i];
      const unsigned s = which & 0xFF;
      const uint16_t *attr = &table[s << 3];
      const uint16_t palette = attr[6];
      const int priority = (palette >> 4) & 0xF;
      const uint16_t formatOffset = attr[0] & 0x7FF;
      const uint16_t offset = attr[1];
      int hpos = attr[2] - xscroll;
      int vpos = attr[3] - yscroll;
      uint16_t hsize = attr[4];
      uint16_t vsize = attr[5];
      const unsigned clipEntry = (palette >> 8) & 0xF;
      Rect clip = { clips[clipEntry * 4 + 0] - xscroll, clips[clipEntry * 4 + 1] - xscroll,
                    clips[clipEntry * 4 + 2] - yscroll, clips[clipEntry * 4 + 3] - yscroll };
      clip.minX = std::max(clip.minX, screen.minX);
      clip.maxX = std::min(clip.maxX, screen.maxX);
      clip.minY = std::max(clip.minY, screen.minY);
      clip.maxY = std::min(clip.maxY, screen.maxY);
      hpos = SignExtend(hpos & 0x7FF, 11);
      vpos = SignExtend(vpos & 0x7FF, 11);

      int tileIndex = format[formatOffset * 4 + 0];
      const uint16_t fmt = format[formatOffset * 4 + 1];
      const int dx = format[formatOffset * 4 + 2] & 0x1FF;
      const int dy = format[formatOffset * 4 + 3] & 0x1FF;
      int numCols = (fmt >> 4) & 0xF;
      int numRows = fmt & 0xF;
      if (numCols == 0)
        numCols = 16;
      if (numRows == 0)
        numRows = 16;
      const bool flipX = (hsize & 0x8000) != 0;
      const bool flipY = (vsize & 0x8000) != 0;
      hsize &= 0x3FF;
      vsize &= 0x3FF;
      if (hsize && vsize)
      {
        uint32_t zoomx = (uint32_t(hsize) << 16) / uint32_t(numCols * 16);
        int32_t dxZoomed = int32_t(((dx & 0xFF) * zoomx + 0x8000) >> 16);
        if (dx & 0x100)
          dxZoomed = -dxZoomed;
        hpos += flipX ? dxZoomed : -dxZoomed;
        uint32_t zoomy = (uint32_t(vsize) << 16) / uint32_t(numRows * 16);
        int32_t dyZoomed = int32_t(((dy & 0xFF) * zoomy + 0x8000) >> 16);
        if (dy & 0x100)
          dyZoomed = -dyZoomed;
        vpos += flipY ? dyZoomed : -dyZoomed;

        uint32_t sourceHeightLeft = uint32_t(numRows * 16);
        uint32_t screenHeightLeft = vsize;
        int y = vpos;
        for (int row = 0; row < numRows; row++)
        {
          const int tileScreenHeight = int(16 * screenHeightLeft / sourceHeightLeft);
          zoomy = (screenHeightLeft << 16) / sourceHeightLeft;
          if (flipY)
            y -= tileScreenHeight;
          uint32_t sourceWidthLeft = uint32_t(numCols * 16);
          uint32_t screenWidthLeft = hsize;
          int x = hpos;
          for (int col = 0; col < numCols; col++)
          {
            const int tileScreenWidth = int(16 * screenWidthLeft / sourceWidthLeft);
            zoomx = (screenWidthLeft << 16) / sourceWidthLeft;
            if (flipX)
              x -= tileScreenWidth;
            const int ti = tileIndex++;
            const uint16_t tile = ti < 0xC000 ? tiles[ti] : 0xFFFF;   // (the tile table runs to the end of the sprite RAM)
            if ((tile & 0x8000) == 0 && clip.minX <= clip.maxX && clip.minY <= clip.maxY)
            {
              const int w = int((zoomx * 16 + 0x8000) >> 16);
              const int h = int((zoomy * 16 + 0x8000) >> 16);
              DrawTile(layer, clip, uint32_t(tile + offset), palette & 15, flipX, flipY, x, y, int(zoomx), int(zoomy), uint8_t(priority), w, h);
            }
            if (!flipX)
              x += tileScreenWidth;
            screenWidthLeft -= uint32_t(tileScreenWidth);
            sourceWidthLeft -= 16;
          }
          if (!flipY)
            y += tileScreenHeight;
          screenHeightLeft -= uint32_t(tileScreenHeight);
          sourceHeightLeft -= 16;
        }
      }
      if (which & 0x100)
        break;
    }
  }

  /****************************************************************************
   The mixing (namcos21_c67.cpp: screen_update, sprite_mix_callback,
   mix_layer0_sprites)
  ****************************************************************************/

  namespace
  {
    // MAME's sprite_mix_callback, for the sprites of priority pri (of the bits
    // in priMask)
    inline void MixSprite(uint16_t &dest, uint16_t layerPixel, int pri, int priMask = 3)
    {
      if (layerPixel == 0xFFFF)
        return;
      const int srcpri = (layerPixel >> 12) & 0xF;
      if ((srcpri & priMask) != pri)
        return;
      uint16_t src = uint16_t((layerPixel & 0xFFF) ^ 0xF00);
      switch (src & 0xFF)
      {
      case 0xFF:
        if (dest == 0xFF)
          dest = uint16_t((src & 0xF00) | 0xFF);
        break;
      case 0x00:
        dest = dest != 0xFF ? uint16_t(0x4000 | (dest & 0x1FFF)) : uint16_t((src & 0xF00) | 0x00);
        break;
      case 0x01:
        dest = dest != 0xFF ? uint16_t(0x6000 | (dest & 0x1FFF)) : uint16_t((src & 0xF00) | 0x01);
        break;
      default:
        dest = uint16_t(0x1000 | src);
        break;
      }
    }
  }

  void MixWinRun(uint16_t *out, const uint16_t *bitmapLayer, const uint16_t *lineInfo, const uint16_t *polyPens)
  {
    // (bitmap_draw: pens 0 and 1 shadow what's under them, unless that's
    // still the background)
    auto bitmap = [](uint16_t dest, uint16_t b, uint16_t bg) -> uint16_t
    {
      if (b == 0xFFFF)
        return dest;
      const uint16_t pen = b & 0xFF, base = b & 0x1F00;
      if (pen == 0x00)
        return dest != bg ? uint16_t(0x4000 | (dest & 0x1FFF)) : uint16_t(base & 0xF00);
      if (pen == 0x01)
        return dest != bg ? uint16_t(0x6000 | (dest & 0x1FFF)) : uint16_t((base & 0xF00) | 0x01);
      return b;
    };
    for (int y = 0; y < SCREEN_HEIGHT; y++)
    {
      const uint16_t bg = lineInfo[y * 2], pri = lineInfo[y * 2 + 1] & 7;
      const bool enabled = (lineInfo[y * 2 + 1] & 0x100) != 0;
      const size_t row = size_t(y) * SCREEN_WIDTH;
      for (int x = 0; x < SCREEN_WIDTH; x++)
      {
        const size_t i = row + x;
        if (!enabled)
        {
          out[i] = 0xFFFF;
          continue;
        }
        uint16_t dest = bg;
        const uint16_t b = bitmapLayer[i], p = polyPens[i];
        if (pri == 5)
        {
          dest = bitmap(dest, b, bg);
          if (p)
            dest = p;
        }
        else if (pri == 0)
          dest = bitmap(dest, b, bg);
        else
        {
          if (p)
            dest = p;
          dest = bitmap(dest, b, bg);
        }
        out[i] = dest & 0x7FFF;
      }
    }
  }

  void MixDriverEyes(uint16_t *out, const uint16_t *spriteLayer, const uint16_t *polyPens)
  {
    for (size_t i = 0; i < FRAME_PIXELS; i++)
    {
      uint16_t dest = 0xFF;
      MixSprite(dest, spriteLayer[i], 14, 0xF);
      if (polyPens[i])
        dest = polyPens[i];
      MixSprite(dest, spriteLayer[i], 15, 0xF);
      out[i] = dest;
    }
  }

  void SpritePriorityTable(uint16_t table[16])
  {
    for (int i = 0; i < 16; i++)
      table[i] = i == 0 ? 0x7FC0 : uint16_t(table[i - 1] / 1.24);
  }

  void Mix(uint16_t *out, const uint16_t *spriteLayer, const uint16_t *polyPens, const uint16_t *polyZ, int pri1)
  {
    uint16_t pri[16];
    SpritePriorityTable(pri);
    const bool mixLayer0 = !(pri1 == 0 || pri1 == 2);
    for (size_t i = 0; i < FRAME_PIXELS; i++)
    {
      uint16_t dest = 0xFF;
      const uint16_t s = spriteLayer[i];
      MixSprite(dest, s, 2);                      // the low priority sprites
      if (polyPens[i])
        dest = polyPens[i];                       // the polygons
      if (!mixLayer0)
        MixSprite(dest, s, 0);
      else
      {
        // the layer 0 sprites, into a copy, then over the polygons where
        // nearer (the sprites' pen bits 8-11 give their depth)
        uint16_t src = dest;
        MixSprite(src, s, 0);
        if (((src & 0x5000) && pri[(src >> 8) & 0xF] <= polyZ[i]) || src < 0x1000)
          dest = src;
      }
      MixSprite(dest, s, 3);                      // the high priority sprites
      out[i] = dest;
    }
  }
}
