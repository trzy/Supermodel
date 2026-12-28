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
 * NamcoSystem22Video.h
 *
 * Namco System 22 video: the text layer (a 64x64 tilemap of 16x16 4-bit
 * tiles in character RAM), the palette, and the mixer (background colour,
 * shadow pens, fade, gamma). See NamcoSystem22Video.cpp.
 *
 * Based on original work by Phil Stroffolino, hap and R. Belmont in MAME.
 * Portions Copyright (c) Phil Stroffolino, hap and R. Belmont, used under the
 * BSD 3-Clause License: see Docs/README.txt.
 */

#ifndef INCLUDED_NAMCOSYSTEM22VIDEO_H
#define INCLUDED_NAMCOSYSTEM22VIDEO_H

#include <cstddef>
#include <cstdint>
#include <functional>
#include <vector>

class CBlockFile;

namespace NamcoSystem22
{
  constexpr int SCREEN_WIDTH = 640;
  constexpr int SCREEN_HEIGHT = 480;

  // A polygon corner for the GPU renderer (CNamcoSystem22Render): quads, 4 corners
  // each, in the order drawn (back to front)
  struct GPUVertex
  {
    float x, y;             // native screen position (y down)
    float base[3];          // u, v and brightness at the polygon's first corner
    float clip[4];          // the viewport: x1, y1, x2, y2 (native, inclusive)
    uint32_t data[4];       // the polygon's colour set up (see CPolygons::QuadState)
    uint32_t corners[2];    // its first corner in GPUFrame::corners, and how many
  };

  // A frame for the GPU renderer
  struct GPUFrame
  {
    std::vector<GPUVertex> vertices;        // triangles that cover the polygons
    std::vector<float> corners;             // the polygons' corners, 8 each: x, y, 0, 0, 1/z, and u, v and
                                            // brightness less the first corner's, over z
    uint32_t bgColor = 0;                   // 0xRRGGBB
    std::vector<uint16_t> textPens;         // 640 x 480: the text layer's pen, 0xFFFF where transparent
    const uint32_t *pens = nullptr;         // 0x8000: 0xRRGGBB (the palette)
    const uint8_t *textile = nullptr;       // 16 MB: the texture tiles (doesn't change)
    const uint32_t *tilemap = nullptr;      // 0x100000: tile | attribute << 16 (doesn't change)
    const uint8_t *gammaPROMs = nullptr;    // 0x300
    bool shadowEnabled = false;
    int shadow[3][3] = {};                  // pens FC-FE: RGB factors
    int fade[3] = { 0x100, 0x100, 0x100 };

    // Super System 22 (the sprites are quads after the polygons, from
    // spriteStart, the last in the sprite list first: they make a layer of
    // their own, mixed with the polygons per pixel by depth; the text layer is
    // mixed under the scene, then over what isn't over it). The gamma tables
    // are the mixer's (gammaPROMs points there)
    bool super = false;
    bool priorityClasses = false;           // the polygons and sprites under the text layer, then the ones over it
    size_t overTextStart = 0;               // (vertices) the polygons over the text layer, after the ones under it
    size_t spriteStart = 0;                 // (vertices)
    const uint8_t *spriteROM = nullptr;     // 16 MB: 32x32 8-bit tiles (doesn't change)
    // the polygons and sprites: the global fade (0xFF - factor: FF = none),
    // the polygon fade (0xRRGGBB, if a quad's bit is set), the alpha pen
    int invFade = 0xFF;
    uint32_t fadeColor = 0;
    uint32_t polyFade = 0xFFFFFF;
    int alphaPen = 0;
    // the text layer's mix
    bool spotEnabled = false;
    const uint16_t *spotRAM = nullptr;      // 0x400 words used
    int spotFactor = 0, spotPalBase = 0, textPalBase = 0;
    int spotLight = -1;                     // the spot light without the spot RAM (CVideo::SpotLightFactor; -1: off)
    int textAlphaFactor = 0, alphaCheck12 = 0, alphaCheck13 = 0, alphaMask = 0;
    int textInvFade = 0xFF;
  };

  class CVideo
  {
  public:
    // The board's memory, in the 68020's byte order (big-endian: byte n is
    // the byte at address base + n)
    struct Memory
    {
      const uint8_t *cgram = nullptr;       // 0x20000: character RAM, the text tilemap at 1E000
      const uint8_t *paletteRAM = nullptr;  // 0x18000: red at 0, green at 8000, blue at 10000 (0x8000 pens)
      const uint8_t *mixer = nullptr;       // 0x8000: the mixer (C305)
      const uint16_t *tilemapAttr = nullptr;  // 8 words: the text layer's registers
      const uint8_t *gammaPROMs = nullptr;  // 0x300: red, green, blue
    };

    void Attach(const Memory &memory) { m_mem = memory; }
    void Reset();

    // The text layer's x scroll per line (MAME's update_text_rowscroll):
    // called before a write to the x scroll register, with the beam's line
    // (0-524, 480 = the start of vblank) and the frame number (which counts
    // up at the start of vblank)
    void UpdateRowScroll(int line, uint64_t frame);

    // Draws the frame (at the start of vblank), 0xFFRRGGBB. drawPolygons
    // draws the 3D over the background (RGB) and sets bit 0 of the priority
    // where a polygon goes over the text layer
    void DrawFrame(std::vector<uint32_t> &image, uint64_t frame, const std::function<void(uint32_t *image, uint8_t *pri)> &drawPolygons);

    // Super System 22's (MAME's screen_update_namcos22s): the mixer at
    // mixer RAM 0-1F, gamma tables at 100-3FF. drawScene draws the sprites
    // (if layers bit 1) and polygons (bit 0), setting the priority to
    // (pri & ~1) | 2 | (1 if over the text layer). spotLight (null if off)
    // is each pixel's spot light darkening for the polygons (see
    // SpotLightFactor)
    struct Spot
    {
      const uint16_t *ram = nullptr;   // 0x800 words
      bool enabled = false;            // (spot RAM enable bit 0, and chip select C000)
    };
    void DrawFrameSuper(std::vector<uint32_t> &image, uint64_t frame, const Spot &spot,
                        const std::function<void(uint32_t *image, uint8_t *pri, int layers, const uint8_t *spotLight)> &drawScene);

    // Super 22's spot light without the spot RAM (Alpine Surfer's name
    // entry): the mixer's spot factor (0D) if it's on (0E non-zero) and the spot RAM
    // isn't; else -1. Text palette F's pixels 0-E are then light levels (0:
    // fully lit), and any other text pixel, or none, is level F: a polygon
    // under level L is darkened by factor * L / 15 after its fog, unless its
    // fog is cancelled (czAdjust bit 23). Those text pixels aren't drawn.
    int SpotLightFactor(const Spot &spot) const;
    static int SpotLightDarkening(uint16_t textPen, int factor)
    {
      const int level = (textPen != 0xFFFF && (textPen & 0xF0) == 0xF0) ? textPen & 0xF : 0xF;
      return (factor * (level << 3 | level >> 1)) >> 7;   // (the level as the spot RAM's 7 bits)
    }

    // The same for the GPU renderer: the background colour, the text layer
    // and the mixer's set up (the polygons are the caller's)
    void BuildGPUFrame(GPUFrame &gpu, uint64_t frame);

    // Super 22's for the GPU renderer: the background, the text layer and
    // the mixer's set up for the text layer (the scene is the caller's)
    void BuildGPUFrameSuper(GPUFrame &gpu, uint64_t frame, const Spot &spot);

    // Super 22: the layers on (mixer 1F: bit 0 polygons, 1 sprites, 2 text)
    int SuperLayers() const { return m_mem.mixer[0x1F]; }

    void SaveState(CBlockFile *file);
    void LoadState(CBlockFile *file);

  private:
    struct Mixer
    {
      int flags = 0;
      int bgPalBase = 0, textPalBase = 0;
      int fadeR = 0x100, fadeG = 0x100, fadeB = 0x100;
    };
    Mixer ReadMixer() const;
    uint32_t Pen(int pen) const;
    void DrawTextLayer(std::vector<uint16_t> &pens, const Mixer &mixer);
    void MixTextSuper(uint32_t *image, int prival, int textPalBase, const Spot &spot);

    Memory   m_mem;
    uint16_t m_rowScroll[SCREEN_HEIGHT] = {};
    int      m_lastRow = 0;
    uint64_t m_rowScrollFrame = 0;
    std::vector<uint16_t> m_textPens;
    std::vector<uint8_t>  m_pri;        // per pixel: bit 0 = a polygon over the text layer   // per pixel: the text layer's pen, or 0xFFFF where transparent
    std::vector<uint8_t>  m_spotLight;  // per pixel: the spot light's darkening (SpotLightFactor)
  };
}

#endif  // INCLUDED_NAMCOSYSTEM22VIDEO_H
