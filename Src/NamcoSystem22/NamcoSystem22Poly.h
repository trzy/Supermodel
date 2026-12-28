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
 * NamcoSystem22Poly.h
 *
 * Namco System 22 polygons: the slave DSP's work (the display list into
 * transformed, lit quads: MAME simulates it) and the render device (quads
 * sorted by depth, drawn back to front with texture, fog and shading), in
 * software or as lists for the GPU renderer. See NamcoSystem22Poly.cpp.
 *
 * Based on original work by Phil Stroffolino, hap and R. Belmont in MAME.
 * Portions Copyright (c) Phil Stroffolino, hap and R. Belmont, used under the
 * BSD 3-Clause License: see Docs/README.txt.
 */

#ifndef INCLUDED_NAMCOSYSTEM22POLY_H
#define INCLUDED_NAMCOSYSTEM22POLY_H

#include "NamcoSystem22/NamcoSystem22Video.h"
#include <cstdint>
#include <functional>
#include <vector>

namespace NamcoSystem22
{
  class CPolygons
  {
  public:
    struct Memory
    {
      const uint32_t *polygonRAM = nullptr;   // 0x8000 words of 24 bits (sign-extended)
      const uint8_t *textile = nullptr;       // 16 MB: 16x16 8-bit tiles
      const uint8_t *textilemap = nullptr;    // 0x280000: the texture tilemap (LE words), its attributes at 200000
      const uint8_t *mixer = nullptr;         // the mixer, in the 68020's byte order
      const uint8_t *czRAM = nullptr;         // the depth cueing tables, in the 68020's byte order
      const uint8_t *paletteRAM = nullptr;    // red, green, blue planes of 0x8000
      std::function<int32_t(uint32_t)> pointRead;   // the point ROM/RAM (24 bits, sign-extended)
      bool alpineRacer2 = false;              // Alpine Racer 2: FFF8 entries in the list (PDP commands) skipped
      bool remapTiles = false;                // Ridge Racer, Ridge Racer 2, Ace Driver, Cyber Commando

      // Super System 22
      bool super = false;
      const uint16_t *czAttr = nullptr;       // 8 words
      const uint16_t *czBank[4] = {};         // 0x100 words each
      uint32_t *czWritten = nullptr;          // 4: a bank's table needs recalculating (cleared here)
      const uint8_t *spriteROM = nullptr;     // 16 MB: 32x32 8-bit tiles
      const uint8_t *spriteRAM = nullptr;     // 0x8000, the 68020's byte order
      const uint8_t *attributeRAM = nullptr;  // 0xA00, the 68020's byte order
    };

    void Attach(const Memory &memory);

    // A quad the master DSP sends the render device directly (0x1C words)
    void AddDirect(const uint16_t *src);

    // The slave DSP's work: the display list in polygon RAM into quads
    void SimulateSlave();

    // Super 22: the sprites into the scene (MAME's draw_sprites)
    void AddSprites();

    // Super 22: the depth cueing lookup tables (saved: they depend on what
    // was written before, as MAME's)
    uint8_t *RecalcCZData() { return &m_recalcCZ[0][0]; }
    static constexpr uint32_t RECALC_CZ_SIZE = 4 * 0x2000;

    // Draws the quads, back to front, and empties the scene. image: the
    // frame's RGB (before the mixer's fade and gamma); pri: bit 0 set where
    // a polygon is over the text layer
    void Render(uint32_t *image, uint8_t *pri, const uint8_t *spotLight = nullptr);   // (spotLight: CVideo::DrawFrameSuper's)

    // For the GPU renderer instead: the quads as vertices (back to front), the
    // pens, texture tiles and tilemap; empties the scene
    void BuildGPU(GPUFrame &gpu);

    // The textures: the pen at x (0-FFF), y (0-FFF, | bank << 12), through the tilemap
    uint8_t TexturePen(uint32_t x, uint32_t y) const
    {
      const uint32_t tileId = (y << 4 & 0xFFF00) | (x >> 4);
      const uint32_t pixel = m_ayxToPixel[uint32_t(m_tileAttr[tileId]) << 8 | (y << 4 & 0xF0) | (x & 0xF)];
      return m_mem.textile[size_t(m_tilemap[tileId]) << 8 | pixel];
    }

    // Each 16x16 pixels' tile | attributes << 16
    const std::vector<uint32_t> &Tilemap() const { return m_tileCombined; }

    // Wide screen (the GPU renderer): viewports at the screen's left or right
    // edge reach this many native pixels further (CNamcoSystem22Render::WideExtension)
    void SetWideExtension(int nativePixels) { m_wideExtension = nativePixels; }

  private:
    int m_wideExtension = 0;
    // A clip window's left and right as BuildGPU draws it (widened at the edges with wide screen)
    float WideLeft(int left) const { return (m_wideExtension > 0 && left <= 0) ? float(left - m_wideExtension) : float(left); }
    float WideRight(int right) const { return (m_wideExtension > 0 && right >= SCREEN_WIDTH - 1) ? float(right + m_wideExtension) : float(right); }

    struct Vertex { float x, y, z; int u, v; int bri; };   // (u, v: 0-FFF; bri: 0-FF)

    // (a quad, and one more for each side of the window and the near plane)
    static constexpr int MAX_CORNERS = 4 + 5;

    // A corner in view space, after clipping
    struct ClippedCorner
    {
      double x;
      double y;
      double z;
      double u;
      double v;
      double bri;
    };

    // A corner on the screen. p: 1/z, and u, v and brightness less the first
    // corner's (Quad::base), over z
    struct ScreenCorner
    {
      float x;
      float y;
      float p[4];
    };

    struct Quad
    {
      uint32_t zsort;
      uint32_t seq;           // (equal depths: the last one first, as MAME's)
      int cmode, textureBank, color;
      int czValue, czType, czAdjust, objectFlags;
      int corners;
      ScreenCorner corner[MAX_CORNERS];
      float base[3];          // u, v and brightness (+ 0.5, as MAME's) at the quad's first corner
      int vx, vy, vu, vd, vl, vr;   // the viewport
      int sprite;             // (Super 22) >= 0: not a quad but m_sprites[sprite]
    };
    struct Sprite
    {
      int tile, flipx, flipy, cols, rows, linktype;
      int xpos, ypos, sizex, sizey;
      int cxMin, cxMax, cyMin, cyMax;
      int alpha, color, cz, prioverchar;
      bool fadeEnabled;
    };

    // Super 22's mixer settings for the polygons and sprites
    struct SuperMixer
    {
      uint32_t polyFade, fog, fade;   // RGB
      bool polyFadeEnabled;
      int fadeFactor, flags;
      int alphaColor, alphaPen, alphaFactor;
    };
    SuperMixer ReadSuperMixer() const;
    void RecalcCZ();
    void DrawSprite(const Sprite &s, const SuperMixer &mix, uint32_t depth);
    void AddGPUPolygon(GPUFrame &gpu, GPUVertex &gv, const ScreenCorner *corner, int corners);
    void AddGPUSprite(GPUFrame &gpu, const Sprite &s, const SuperMixer &mix, uint32_t depth);
    uint16_t SpriteWord(unsigned index) const { return uint16_t(m_mem.spriteRAM[index * 2] << 8 | m_mem.spriteRAM[index * 2 + 1]); }
    uint16_t AttrWord(unsigned index) const { return uint16_t(m_mem.attributeRAM[index * 2] << 8 | m_mem.attributeRAM[index * 2 + 1]); }

    // the slave's commands
    void HandleViewport(const int32_t *src);       // bb0003
    void HandleRenderOptions(const int32_t *src);  // 233002
    void HandleViewTransform(const int32_t *src);  // 300000
    void HandlePrimitive(const int32_t *src, int code);  // 200002
    void BlitPolyObject(int code, float m[4][4]);
    void BlitQuads(int addr, int len, float m[4][4]);
    int ClipToWindow(const Vertex (&v)[4], int wideExtension, ClippedCorner *out) const;
    void BlitSingleQuad(uint32_t color, uint32_t addr, float m[4][4], int polyshift, int flags, int packetFormat);
    void RegisterNormals(int addr, float m[4][4]);
    void ApplyReflection(float m[4][4]) const;

    // the render device: a quad's colour set up, and its clip
    struct QuadState
    {
      int penBase;          // the pen is penBase + (texel >> penShift & penMask)
      int penShift, penMask;
      bool texture, shade;
      int invFog;           // FF: no fog
      uint32_t fogColor;
      int prioverchar;      // 1: over the text layer (Super 22: | 2)
      int bank;             // texture bank * 0x1000
      int cx, cy;           // the viewport's centre
      int clipLeft, clipRight, clipTop, clipBottom;   // (inclusive; left > right: nothing)
      // Super 22
      int invFade = 0xFF;   // FF: no fade
      uint32_t fadeColor = 0;
      bool polyFade = false;
      uint32_t polyColor = 0;
      int invAlpha = 0xFF;  // FF: no alpha
      bool alphaEnabled = false;
      int alphaPen = 0;
      bool spotLight = false;   // the spot light darkens it (its fog isn't cancelled)
    };
    QuadState GetQuadState(const Quad &q, const SuperMixer *mix = nullptr) const;
    void SortScene();
    void UpdatePens();
    void DrawQuad(const Quad &q, uint32_t *image, uint8_t *pri, const SuperMixer *mix, const uint8_t *spotLight = nullptr);

    Memory m_mem;
    std::vector<Sprite> m_sprites;
    uint8_t m_recalcCZ[4][0x2000] = {};   // (Super 22: the depth cueing compare tables as lookups)
    std::vector<uint16_t> m_tilemap;    // 0x100000 tiles
    std::vector<uint8_t>  m_tileAttr;   // 0x100000 attributes (4 bits)
    std::vector<uint32_t> m_tileCombined;   // tile | attribute << 16, for the GPU
    uint8_t  m_ayxToPixel[16 * 16 * 16] = {};
    uint32_t m_pens[0x8000] = {};

    std::vector<Quad> m_scene;
    // Super 22: the polygons' depth for each pixel, and the sprite layer (one
    // pixel deep: its colour, alpha (FF: none), depth and priority bits, 0:
    // empty), mixed per pixel after the polygons
    std::vector<uint32_t> m_polyDepth, m_spriteRGB, m_spriteDepth;
    std::vector<uint8_t> m_spriteAlpha, m_spritePri;
    uint32_t m_seq = 0;

    // the slave's state
    float m_viewMatrix[4][4] = {};
    float m_cameraZoom = 0, m_cameraLX = 0, m_cameraLY = 0, m_cameraLZ = 0;
    int   m_cameraVX = 0, m_cameraVY = 0, m_cameraVU = 0, m_cameraVD = 0, m_cameraVL = 0, m_cameraVR = 0;
    int   m_cameraAmbient = 0, m_cameraPower = 0;
    int   m_absolutePriority = 0, m_reflection = 0;
    bool  m_cullFlip = false;
    int   m_czAdjust = 0, m_objectShift = 0, m_objectFlags = 0;
    uint8_t m_litSurfaceInfo[0x80] = {};   // (MAME's: bytes)
    unsigned m_litSurfaceCount = 0, m_litSurfaceIndex = 0;
    int   m_litSurfaceWidth = 0;
    bool  m_litSurfaceGouraud = false, m_litSurfaceTriangles = false;
    int   m_litSurfaceIntensity = 0;
  };
}

#endif  // INCLUDED_NAMCOSYSTEM22POLY_H
