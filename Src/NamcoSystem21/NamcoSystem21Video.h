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
 * NamcoSystem21Video.h
 *
 * Namco System 21's video (C67 DSP board): the polygon frame buffers (flat
 * shaded quads, a z-buffer, double buffered), the C355 sprites and the mixing
 * of the two. Ported from MAME's namcos21_3d.cpp, namco_c355spr.cpp and
 * namcos21_c67.cpp (screen_update).
 *
 * Based on original work by Phil Stroffolino, David Haywood and Bryan McPhail
 * in MAME. Portions Copyright (c) Phil Stroffolino, David Haywood and Bryan
 * McPhail, used under the BSD 3-Clause License: see Docs/README.txt.
 *
 * CPolygons keeps the quads of each frame buffer as a list (what the GPU
 * renderer draws) and, for the software renderer, also rasterizes them as
 * MAME does. The mixing (Mix) works on pens; the colours come from the
 * palette at the end.
 */

#ifndef INCLUDED_NAMCOSYSTEM21VIDEO_H
#define INCLUDED_NAMCOSYSTEM21VIDEO_H

#include <cstdint>
#include <cstddef>
#include <vector>

class CBlockFile;

namespace NamcoSystem21
{
  constexpr int SCREEN_WIDTH = 496;
  constexpr int SCREEN_HEIGHT = 480;
  constexpr int NUM_PENS = 0x8000;
  constexpr uint16_t Z_CLEAR = 0x8000;    // the z-buffer's clear value (nearer: smaller)

  // A quad as the rasterizer gets it: screen coordinates (the frame buffer's
  // origin top left), its pen and depth (the mean of the corners' z: the whole
  // quad's, as MAME's rasterizer)
  struct Quad
  {
    int16_t x[4], y[4];
    uint16_t pen;
    uint16_t zsort;
  };

  class CPolygons
  {
  public:
    // numPalettes: 0x10 (most games) or 0x20 (Solvalou, Winning Run);
    // depthReverse: the depth cue adds to the pen (Winning Run) instead of
    // subtracting from the palette's top
    void Init(int numPalettes, bool rasterize, bool depthReverse = false);
    void Swap();                          // the work buffer becomes the visible one; the new work buffer is cleared
    void DrawDirectQuad(const uint16_t *source, uint16_t color);
    int DrawQuads(const uint16_t *source, const uint8_t *pointRAM, uint32_t ptramSize, uint32_t quadIndex);

    const std::vector<Quad> &VisibleQuads() const { return m_quads[1]; }
    const uint16_t *VisiblePens() const { return m_pens[1].data(); }
    const uint16_t *VisibleZ() const { return m_z[1].data(); }

    void SaveState(CBlockFile *file);
    void LoadState(CBlockFile *file);

  private:
    struct Vertex { double x, y, z; };
    struct Edge { double x, z; };
    void BlitSingleQuad(int sx[4], int sy[4], int zcode[4], uint16_t color);
    void RenderTri(const Vertex *v0, const Vertex *v1, const Vertex *v2, uint16_t color, int zsort);
    void RenderScanline(const Edge *e1, const Edge *e2, int sy, uint16_t color, int zsort);

    int m_numPalettes = 0x10;
    int m_penMask = 0x1E00;
    bool m_depthReverse = false;
    bool m_rasterize = true;
    std::vector<Quad> m_quads[2];         // [0] the work buffer's, [1] the visible one's
    std::vector<uint16_t> m_pens[2], m_z[2];
  };

  // The C355 sprites: the sprite list drawn into a layer of pens (MAME's
  // render bitmap: pri << 12 | pen & 0xFFF, 0xFFFF where there are none)
  class CSprites
  {
  public:
    void Attach(const uint8_t *rom, size_t romSize, const uint16_t *ram, const uint16_t *position);
    void Render(uint16_t *layer) const;   // SCREEN_WIDTH x SCREEN_HEIGHT

  private:
    struct Rect { int minX, maxX, minY, maxY; };
    void DrawTile(uint16_t *layer, const Rect &clip, uint32_t code, uint32_t color, bool flipX, bool flipY,
                  int hpos, int vpos, int hsize, int vsize, uint8_t pri, int screenW, int screenH) const;
    const uint8_t *m_rom = nullptr;
    size_t m_tiles = 0;
    const uint16_t *m_ram = nullptr;      // 0x10000 words
    const uint16_t *m_position = nullptr; // 4 words
  };

  // The final frame's pens (MAME's screen_update): spriteLayer from CSprites,
  // polygon pens and z from CPolygons (the visible buffer); pri1 the palette
  // extension's first word, bits 8-10. Writes SCREEN_WIDTH x SCREEN_HEIGHT pens.
  void Mix(uint16_t *out, const uint16_t *spriteLayer, const uint16_t *polyPens, const uint16_t *polyZ, int pri1);

  // Driver's Eyes' frame (MAME's namcos21_de.cpp screen_update): the sprites
  // of priority 14, the polygons, the sprites of priority 15
  void MixDriverEyes(uint16_t *out, const uint16_t *spriteLayer, const uint16_t *polyPens);

  // Winning Run's frame (MAME's namcos21.cpp screen_update, bitmap_draw):
  // bitmapLayer from the GPU (base | pen, 0xFFFF where transparent), lineInfo
  // two words a line (the background pen; the mixing mode | the video enable
  // << 8), polygon pens from CPolygons. Writes SCREEN_WIDTH x SCREEN_HEIGHT
  // pens, 0xFFFF where the video is disabled (black).
  void MixWinRun(uint16_t *out, const uint16_t *bitmapLayer, const uint16_t *lineInfo, const uint16_t *polyPens);

  // The priority table the mixing of the layer 0 sprites uses (MAME's: "not
  // accurate"), the sprites' pen bits 8-11 to a depth
  void SpritePriorityTable(uint16_t table[16]);
}

#endif  // INCLUDED_NAMCOSYSTEM21VIDEO_H
