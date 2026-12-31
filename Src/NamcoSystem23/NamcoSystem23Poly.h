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
 * NamcoSystem23Poly.h
 *
 * Namco System 23's 3D: the C435 (geometry: matrices, vectors, the render
 * list) and the polygon renderer (the C417/C412/C421 side: point ROM models,
 * texture tiles, Gouraud shading, the depth sort). A port of MAME's
 * namco/namcos23.cpp (c435_*, render_*, namcos23_renderer), with its own
 * rasterizer in place of MAME's poly_manager.
 *
 * Based on original work by R. Belmont, Ryan Holtz, Phil Stroffolino and
 * Olivier Galibert in MAME. Portions Copyright (c) R. Belmont, Ryan Holtz,
 * Phil Stroffolino and Olivier Galibert, used under the BSD 3-Clause License:
 * see Docs/README.txt.
 */

#ifndef INCLUDED_NAMCOSYSTEM23POLY_H
#define INCLUDED_NAMCOSYSTEM23POLY_H

#include <cstddef>
#include <cstdint>
#include <memory>
#include <utility>
#include <vector>

class CBlockFile;

// The polygons for the GPU renderer (CNamcoSystem23Render), clipped, in the order
// drawn (back to front). The triangles only cover each polygon's pixels: the
// fragment shader finds the values at a pixel from the polygon's corners, as
// CNamcoSystem23Poly::DrawPolygon does, then does what DrawSpan does.
struct NamcoSystem23GPUVertex
{
  float x, y;           // native screen position (pixels, y down)
  float base[3];        // u, v and intensity at the polygon's first corner
  float clip[4];        // the viewport: x1, y1, x2, y2 (native; x2, y2 not in it)
  uint32_t data[3];     // the colour set up (CNamcoSystem23Poly::EmitGPU)
  uint32_t corners[2];  // the polygon's first corner in NamcoSystem23GPUList::corners, and how many
};

// System 22.5's sprites, a quad for each 32 x 32 tile
struct NamcoSystem23GPUSpriteVertex
{
  float x, y;           // native screen position
  float u, v;           // in the tile, 0 to 32
  float clip[4];        // x1, y1, x2, y2 (native; x2, y2 not in it)
  uint32_t data[4];     // see CNamcoSystem23Poly::EmitGPUSprite
};

struct NamcoSystem23GPUList
{
  std::vector<NamcoSystem23GPUVertex> vertices;   // triangles

  // The vertices in runs, in order: the polygons of a run all go over the text
  // layer, or all under it
  struct Run
  {
    size_t end;       // the vertex after its last
    bool overText;
  };
  std::vector<Run> runs;

  bool clear = false;                        // the frame buffer first
  uint32_t bgColor = 0;                      // 0xRRGGBB

  std::vector<NamcoSystem23GPUSpriteVertex> sprites;   // triangles, the sprite on top first
  uint32_t fogColor = 0;                     // 0xRRGGBB
  uint32_t fadeColor = 0;                    // 0xRRGGBB
  int fadeFactor = 0xFF;                     // how much of the 3D the fade leaves (0xFF: no fade)
  int alpha = 0;                             // how much of the background shows through the 3D (0 none, 0xFF all)
  std::vector<float> corners;                // 8 a corner: x, y, 0, 0, then 1/z and (u, v, intensity) - base, over z (Vertex::p)
};

class INamcoSystem23PolyHost
{
public:
  virtual void C435IRQ(bool on) = 0;
  virtual void FlushIRQ(bool on) = 0;     // the c command (MAME: the C451's interrupt, bit 13)
  virtual ~INamcoSystem23PolyHost() {}
};

class CNamcoSystem23Poly
{
public:
  // ROMs: point ROM (32-bit words), texture tiles, the texture tilemap (16-bit
  // words, little-endian file) and its attributes; the C412's SRAM (stencil
  // tiles) and the C404's registers (read at each command)
  void Init(INamcoSystem23PolyHost *host, const uint32_t *pointROM, size_t pointWords, const uint8_t *texROM, size_t texSize,
            const uint8_t *tilemapL, size_t tilemapLSize, const uint8_t *tilemapH, size_t tilemapHSize,
            const uint16_t *c412SRAM, const uint16_t *c404, bool superSystem23);
  void Reset();

  // The C435's ports
  void PIOWrite(uint16_t data);             // 02000000 (and the DMA)
  void ClearBufferPos() { m_bufferPos = 0; }
  void StateReset() { m_bufferPos = 0; }    // 0C800010
  void StatePIOWrite(uint16_t data);        // 0C800016
  void DirectBufStart(uint16_t data);       // 0CC00002
  void DirectBufWrite(uint16_t data);       // 0CC00000
  void CtlDirectPolyWrite(uint16_t data);   // 0D00000C

  // Draws the render list made since the last call with the palette's colours
  // (pens), into the next of the two frame buffers, and what is then in that one
  // into image (640 x 480, 0x00RRGGBB). Then starts a new list. With gpu, makes the
  // triangles for the GPU renderer there instead (image and pens aren't used).
  void Render(uint32_t *image, const uint32_t *pens, NamcoSystem23GPUList *gpu = nullptr);

  // For the GPU renderer: each texture tile id's tile address | attributes
  // << 29 (MAME's decoded tilemap), and the tile id's mask for the v part
  const std::vector<uint32_t> &GPUTilemap() const { return m_gpuTilemap; }
  uint32_t TileIdMask() const { return m_tileIdMask; }

  // The textures: the pen at x (0-FFF), y (the polygon's bank included),
  // through the tilemap
  uint8_t TexturePen(uint32_t x, uint32_t y) const
  {
    const uint32_t tileId = ((x >> 4) & 0xFF) | ((y << 4) & m_tileIdMask);
    const uint32_t tile = m_tileDecoded[tileId];
    const uint8_t attr = m_tileAttr[tileId];
    if (attr & 1)
      y = ~y;
    if (attr & 2)
      x = ~x;
    if (attr & 4)
      std::swap(x, y);
    const uint32_t texAddr = tile | ((y << 4) & 0xF0) | (x & 0x0F);
    return texAddr < m_texSize ? m_texROM[texAddr] : 0xFF;
  }

  // The fog of the list that Render() draws next: the C412's table in use (256
  // distances), or nullptr for none
  void SetFog(const uint16_t *distances);

  // System 22.5: Super System 22's fog. There are four tables, and four types
  // of polygon that each choose one in the registers
  void SetFogBanks(const uint16_t banks[4][0x100], const uint16_t registers[8]);

  // System 22.5's sprites. Their list is in the C435, written through its word
  // port in sprite mode; attributes: four words each, in the C404
  void InitSprites(const uint8_t *rom, size_t romSize, const uint16_t *attributes);
  void SetSpriteMode(bool on);              // 0100005C
  // (the software renderer) after the text layer: the sprites that go over it
  void DrawSpritesOverText(uint32_t *image);
  static constexpr int MAX_SPRITES = 0x280;

  // (the software renderer) whether what is seen of the 3D at a pixel goes over
  // the text layer
  bool OverText(int x, int y) const { return m_overText[size_t(y) * WIDTH + size_t(x)] != 0; }

  // Wide screen (the GPU renderer): viewports at the screen's left and right
  // edges reach this many native pixels further (CNamcoSystem23Render::WideExtension)
  void SetWideExtension(int nativePixels) { m_wideExtension = nativePixels; }

  void SaveState(CBlockFile *file);
  void LoadState(CBlockFile *file);

  static constexpr int WIDTH = 640, HEIGHT = 480;

private:
  enum { MODEL, IMMEDIATE, DIRECT };
  static constexpr int MAX_ENTRIES = 4000, MAX_POLYS = 40000;

  struct Vertex
  {
    float x, y;
    float p[4];   // 1/z, u/z, v/z, intensity/z (before projection: z, u, v, i)
  };

  // The clip window (state packet 00C8): its four side planes as lines on the
  // screen, a, b, c: in where a sx + b sy + c <= 0, in pixels from the
  // projection centre (sx right, sy up). The default is the 640x480 screen.
  struct ClipWindow
  {
    float line[4][3] = { { 1, 0, -320 }, { -1, 0, -320 }, { 0, 1, -240 }, { 0, -1, -240 } };
  };

  // Where a viewport is on the screen
  struct Area
  {
    ClipWindow window;
    int16_t offsetX = 0;
    int16_t offsetY = 0;
    bool flipX = false;   // mirrored
    bool flipY = false;
  };

  // A pixel of a frame buffer, as the polygon drew it: the C404 does the rest as it
  // is shown (see ShowFrame)
  struct FramePixel
  {
    uint8_t r = 0;
    uint8_t g = 0;
    uint8_t b = 0;
    uint8_t fog = 0;        // how much of the fog's colour: 0 none, 0xFF all
    bool alpha = false;     // the C404's alpha applies
    bool overText = false;
    bool empty = true;      // nothing drawn: the background's colour
  };

  struct RenderEntry
  {
    int type;
    uint16_t absolutePriority;
    int16_t tx;       // added to the texture coordinates, or the one texel (see RenderCommand)
    int16_t ty;
    uint16_t modelBlendFactor;
    uint16_t lightPower;
    uint16_t lightAmbient;
    bool bit13;       // the model command's bit 13 (not a mirror: see RenderCommand)
    bool oneTexel;    // the model command's bit 10: all in the texel at tx, ty
    bool ownPalette;  // the model command's bit 11, clear: else it's drawn in palette
    uint8_t palette;
    uint8_t polyFadeR, polyFadeG, polyFadeB, polyAlphaColor, polyAlphaPen;
    Area area;             // the viewport's
    int32_t depthOffset;   // added to the sort keys (state packet 0009)
    uint8_t layer;    // the viewport's layer (0 in front, 7 at the back)
    uint8_t depthShift;    // the viewport's: 1 or 2 for a half or a quarter of the depth (see SortDepth)
    float vpFov;
    struct
    {
      uint16_t model, model2;
      int16_t m[9];
      int32_t v[3];
      int16_t scale[3];   // along the model's own x, y and z: 0x4000 for 1
      bool transpose;
      int32_t lightVector[3];
    } model;
    uint16_t direct[28];
    struct { uint32_t type, h, pal, zbias, i[4], u[4], v[4], x[4], y[4], z[4]; } immediate;
  };

  struct RenderData
  {
    float intensityBase;
    float uBase, vBase;   // texture coordinates are interpolated from these
    uint32_t palBase;
    int tbase;
    uint8_t cmode;
    bool stencil, shade, blend, alphaEnabled;
    bool polyFade;
    int32_t polyR, polyG, polyB;
    uint8_t alphaPen;
    uint8_t fog;          // how much of the fog colour: 0 none, 0xFF all
    int fogDistance;      // 0 to MAX_FOG_DISTANCE
    bool background;      // clears: see IsBackground()
  };

  static constexpr int MAX_FOG_DISTANCE = 0x1FFF;

  // A polygon's 15 corners at most (4 bits in its header) and one more from each
  // of the five planes that clip it, with room to spare
  static constexpr int MAX_CORNERS = 24;

  struct Poly
  {
    RenderData rd;
    int vertexCount;
    int zkey;         // its place in the drawing order (see PlaceKey)
    int index;
    Vertex pv[MAX_CORNERS];
  };

  struct Sprite
  {
    int x, y;                 // the first tile's corner
    int sizeX, sizeY;         // a tile's, negative if flipped
    int width, height;        // the same as drawn
    int rows, cols;
    bool flipX, flipY;
    int tile;
    int link;                 // 0xFF: the tiles follow on, else from the link table
    uint32_t palBase;
    uint8_t fog, alpha;       // alpha: 0xFF opaque
    bool alphaEnabled;        // for every pen, not just the last ones (from the C404's alpha pen up)
    bool fade;
    bool overText;
    int clip[4];              // x1, y1, x2, y2 (x2, y2 not in it)
    int polysBehind;          // how many of the frame's polygons are farther
  };

  // C435
  int16_t *GetMatrix(uint16_t id);
  int32_t *GetVector(uint16_t id);
  static float F24ToF32(uint32_t v);
  static int StateEntrySize(uint16_t type);
  RenderEntry *NewEntry(int type);
  static float SortDepth(const Vertex *pv, int n, uint32_t header, const RenderEntry &re);
  static int PlaceKey(int layer, int key);
  static float FarthestDepth(const Vertex *pv, int n);
  bool ClipAndProject(Poly &p, int n, const Vertex *pv, uint32_t header, const RenderEntry &re, int &depth);
  void MatrixMatrixMul();
  void MatrixVectorMul();
  void MatrixMatrixImmedMul();
  void MatrixVectorImmedMul();
  void MatrixSet();
  void VectorSet();
  void StateSet(uint16_t type, const uint16_t *param);
  void StateSet();
  void SetClipDataLine(const uint16_t *param);
  void SetClipWindow();
  void RenderCommand();
  void AddDirect();

  // the renderer
  void ApplyTransform(int32_t xi, int32_t yi, int32_t zi, const RenderEntry &re, float &x, float &y, float &z) const;
  static void ApplyMatRot(int32_t xi, int32_t yi, int32_t zi, const RenderEntry &re, float &x, float &y, float &z);
  static void Project(Vertex &v, const RenderEntry &re);
  static int Clip(int n, const Vertex *in, Vertex *out, const ClipWindow &w, float fov);
  ClipWindow WideWindow(const Area &area) const;
  void FillCommon(RenderData &rd, const RenderEntry &re);
  static constexpr int C404_FOG_COLOR = 0x05;
  static constexpr int C404_BACKGROUND = 0x08;
  static constexpr int C404_FADE_COLOR = 0x16;
  // The colour in three of the C404's registers, from the given one: 0xRRGGBB
  uint32_t C404Color(int reg) const { return uint32_t(((m_c404[reg] & 0xFF) << 16) | ((m_c404[reg + 1] & 0xFF) << 8) | (m_c404[reg + 2] & 0xFF)); }
  // How much of the 3D the C404's fade leaves (0xFF: no fade)
  int FadeFactor() const { return (m_c404[0x1A] & 1) ? 0xFF - (m_c404[0x19] & 0xFF) : 0xFF; }
  uint8_t Fog(int type, int distance) const { return m_fogOn[type] ? m_fogTable[type][distance] : uint8_t(0); }
  void RenderModel(const RenderEntry &re);
  void RenderImmediate(const RenderEntry &re);
  void RenderDirect(const RenderEntry &re);
  // clearing and showing a frame buffer
  void ClearFrame();
  void ShowFrame(uint32_t *image);
  void EmitGPU(const Poly &p);
  static bool OverText(const RenderData &rd);
  static bool IsBackground(const Poly &p);
  void DrawPolygon(const Poly &p);
  void DrawSpan(const Poly &p, int y, int x0, int x1, const double *pStart, const double *dpdx);
  // the sprites
  uint16_t SpriteWord(unsigned n) const { return m_spriteData[(2 * n) & 0xFFFF]; }
  void ReadSprites();
  int SpriteTile(const Sprite &s, int n) const;
  void DrawSpriteLayer();
  void DrawSprite(const Sprite &s);
  void MixSprites(uint32_t *image, bool overText);
  void EmitGPUSprite(const Sprite &s);
  static bool DrawnBefore(const Poly &l, const Poly &r);
  bool StencilLookup(uint32_t x, uint32_t y) const;

  INamcoSystem23PolyHost *m_host = nullptr;
  const uint32_t *m_pointROM = nullptr;
  size_t m_pointWords = 0;
  const uint8_t *m_texROM = nullptr;
  size_t m_texSize = 0;
  const uint16_t *m_c412SRAM = nullptr;
  const uint16_t *m_c404 = nullptr;
  bool m_superSystem23 = false;   // or its Evolution 2
  // The fog at each distance, for the four types of polygon (System 23: only 0)
  uint8_t m_fogTable[4][0x2000] = {};
  bool m_fogOn[4] = {};
  std::vector<uint32_t> m_tileDecoded;
  std::vector<uint8_t> m_tileAttr;
  std::vector<uint32_t> m_gpuTilemap;
  uint32_t m_tileIdMask = 0;

  // C435 state
  uint16_t m_buffer[256] = {};
  int m_bufferPos = 0;
  int16_t m_matrices[256][9] = {};
  int32_t m_vectors[256][3] = {};
  int16_t m_spm[9] = {};
  int32_t m_spv[3] = {};
  int32_t m_lightVector[3] = {};
  uint16_t m_absolutePriority = 0;    // command 4.1
  int16_t m_tx = 0;                   // 4.2: signed, as Downhill Bikers' riders look both ways
  int16_t m_ty = 0;                   // 4.3
  int16_t m_scaleX = 0x4000;          // 4.4: or the scale of all three axes
  int16_t m_scaleY = 0;               // 4.5
  int16_t m_scaleZ = 0;               // 4.9
  uint16_t m_scaleMode = 0;           // 4.A: bit 15, a scale for each axis (see RenderCommand)
  uint16_t m_modelBlendFactor = 0;    // 4.5 as well
  uint16_t m_palette = 0;             // 4.6
  uint16_t m_lightPower = 0;          // 4.7
  uint16_t m_lightAmbient = 0;        // 4.8
  Area m_area;                 // the viewport's (its window is from m_clipData)
  uint8_t m_vpLayer = 0;
  uint8_t m_vpDepthShift = 0;
  int m_wideExtension = 0;     // see SetWideExtension()
  int32_t m_depthOffset = 0;   // state packet 0009: added to the sort keys
  float m_clipData[24] = {};
  int m_clipDataLine = 0;
  bool m_warnedPlaneDistance = false;
  uint16_t m_directBuf[28] = {};
  int m_directBufPos = 0;
  bool m_directBufOpen = false;
  bool m_directBufNonEmpty = false;

  // System 22.5's sprites
  const uint8_t *m_spriteROM = nullptr;
  size_t m_spriteTiles = 0;
  const uint16_t *m_spriteAttr = nullptr;
  std::vector<uint16_t> m_spriteData;   // the list, in the C435
  bool m_spriteMode = false;            // the C435's words are for the list
  uint16_t m_spriteTarget = 0;          // where they go in it
  std::vector<Sprite> m_sprites;        // this frame's
  // the sprite layer of the software renderer, a pixel each
  struct SpritePixel
  {
    uint32_t rgb;
    uint8_t alpha;                      // 0xFF opaque
    bool used, overText;
    int polysBehind;
  };
  std::vector<SpritePixel> m_spriteLayer;
  std::vector<int> m_polyAtPixel;       // the polygon seen at each pixel: its place in the drawing order, from 1 (0: none)
  int m_drawing = 0;                    // the one being drawn

  std::vector<uint8_t> m_overText;      // see OverText()
  std::vector<FramePixel> m_frames[2];  // the software renderer's frame buffers
  int m_frame = 0;                      // the one drawn into last
  int m_framesToClear = 2;              // how many have nothing to keep

  // the render list (being made) and the polygons
  std::vector<RenderEntry> m_entries;   // the list being built
  int m_entryCount = 0;
  std::vector<RenderEntry> m_shown;     // the list built in the frame before
  int m_shownCount = 0;
  std::vector<Poly> m_polys;
  std::vector<const Poly *> m_order;
  int m_polyCount = 0;

  // while drawing
  const uint32_t *m_pens = nullptr;
  NamcoSystem23GPUList *m_gpu = nullptr;
};

#endif  // INCLUDED_NAMCOSYSTEM23POLY_H
