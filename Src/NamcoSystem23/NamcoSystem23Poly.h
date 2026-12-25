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
 * namco/namcos23.cpp (c435_*, render_*, namcos23_renderer; BSD-3-Clause,
 * Ville Linde, Olivier Galibert, R. Belmont and others), with its own
 * rasterizer in place of MAME's poly_manager.
 */

#ifndef INCLUDED_NAMCOSYSTEM23POLY_H
#define INCLUDED_NAMCOSYSTEM23POLY_H

#include <cstdint>
#include <memory>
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
  uint32_t data[4];     // the colour set up (CNamcoSystem23Poly::EmitGPU)
  uint32_t corners[2];  // the polygon's first corner in NamcoSystem23GPUList::corners, and how many
};

struct NamcoSystem23GPUList
{
  std::vector<NamcoSystem23GPUVertex> vertices;   // triangles
  uint32_t fogColor = 0;                     // 0xRRGGBB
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
            const uint16_t *c412SRAM, const uint16_t *c404);
  void Reset();

  // The C435's ports
  void PIOWrite(uint16_t data);             // 02000000 (and the DMA)
  void ClearBufferPos() { m_bufferPos = 0; }
  void StateReset() { m_bufferPos = 0; }    // 0C800010
  void StatePIOWrite(uint16_t data);        // 0C800016
  void DirectBufStart(uint16_t data);       // 0CC00002
  void DirectBufWrite(uint16_t data);       // 0CC00000
  void CtlDirectPolyWrite(uint16_t data);   // 0D00000C

  // Draws the render list made since the last call into image (640 x 480,
  // 0x00RRGGBB), with the palette's colours (pens), then starts a new list.
  // With gpu, makes the triangles for the GPU renderer there instead (image
  // and pens aren't used).
  void Render(uint32_t *image, const uint32_t *pens, NamcoSystem23GPUList *gpu = nullptr);

  // For the GPU renderer: each texture tile id's tile address | attributes
  // << 29 (MAME's decoded tilemap), and the tile id's mask for the v part
  const std::vector<uint32_t> &GPUTilemap() const { return m_gpuTilemap; }
  uint32_t TileIdMask() const { return m_tileIdMask; }

  // The fog of the frame about to be drawn: the C412's table in use (256
  // distances), or nullptr for none
  void SetFog(const uint16_t *distances) { m_fogDistances = distances; }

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

  struct RenderEntry
  {
    int type;
    uint16_t absolutePriority, tx, ty, modelBlendFactor, lightPower, lightAmbient;
    bool bit13;       // the model command's bit 13 (not a mirror: see RenderCommand)
    bool scroll;      // the model command's bit 9: tx and ty are in use
    uint8_t polyFadeR, polyFadeG, polyFadeB, polyAlphaColor, polyAlphaPen, polyAlpha;
    uint8_t screenFadeR, screenFadeG, screenFadeB, screenFadeFactor, fadeFlags;
    int16_t vpSizeX, vpSizeY, vpOffsetX, vpOffsetY;
    uint8_t layer;    // the viewport's layer (0 in front, 7 at the back)
    float vpFov;
    struct { uint16_t model, model2; int16_t m[9]; int32_t v[3]; float scaling; bool transpose; int32_t lightVector[3]; } model;
    uint16_t direct[28];
    struct { uint32_t type, h, pal, zbias, i[4], u[4], v[4], x[4], y[4], z[4]; } immediate;
  };

  // The clip window (state packet 00C8): its four side planes as lines on the
  // screen, a, b, c: in where a sx + b sy + c <= 0, in pixels from the
  // projection centre (sx right, sy up). The default is the 640x480 screen.
  struct ClipWindow
  {
    float line[4][3] = { { 1, 0, -320 }, { -1, 0, -320 }, { 0, 1, -240 }, { 0, -1, -240 } };
  };

  struct RenderData
  {
    float intensityBase;
    float uBase, vBase;   // texture coordinates are interpolated from these
    uint32_t palBase;
    int tbase;
    uint8_t cmode;
    bool stencil, shade, blend, alphaEnabled;
    int32_t fadeFactor, fadeFactorInv, fadeR, fadeG, fadeB;
    bool polyFade;
    int32_t polyR, polyG, polyB;
    int32_t alpha, alphaInv;
    uint8_t alphaPen;
    uint8_t fog;          // how much of the fog colour: 0 none, 0xFF all
  };

  // A polygon's 15 corners at most (4 bits in its header) and one more from each
  // of the five planes that clip it, with room to spare
  static constexpr int MAX_CORNERS = 24;

  struct Poly
  {
    RenderData rd;
    int vertexCount;
    int layer;        // within one priority, drawn by layer (7 first), then by zkey
    int zkey;
    int index;
    Vertex pv[MAX_CORNERS];
  };

  // C435
  int16_t *GetMatrix(uint16_t id);
  int32_t *GetVector(uint16_t id);
  static float F24ToF32(uint32_t v);
  static int StateEntrySize(uint16_t type);
  RenderEntry *NewEntry(int type);
  static float SortDepth(const Vertex *pv, int n, uint32_t header);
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
  void AddDirect(bool viewportDefaults);

  // the renderer
  void ApplyTransform(int32_t xi, int32_t yi, int32_t zi, const RenderEntry &re, float &x, float &y, float &z) const;
  static void ApplyMatRot(int32_t xi, int32_t yi, int32_t zi, const RenderEntry &re, float &x, float &y, float &z);
  static void Project(Vertex &v, const RenderEntry &re);
  static int Clip(int n, const Vertex *in, Vertex *out, const ClipWindow &w, float fov);
  ClipWindow WideWindow(const ClipWindow &w, int vpOffsetX) const;
  void FillCommon(RenderData &rd, const RenderEntry &re);
  void MakeFogTable();
  void RenderModel(const RenderEntry &re);
  void RenderImmediate(const RenderEntry &re);
  void RenderDirect(const RenderEntry &re);
  void EmitGPU(const Poly &p);
  void DrawPolygon(const Poly &p);
  void DrawSpan(const Poly &p, int y, int x0, int x1, const double *pStart, const double *dpdx);
  bool StencilLookup(uint32_t x, uint32_t y) const;

  INamcoSystem23PolyHost *m_host = nullptr;
  const uint32_t *m_pointROM = nullptr;
  size_t m_pointWords = 0;
  const uint8_t *m_texROM = nullptr;
  size_t m_texSize = 0;
  const uint16_t *m_c412SRAM = nullptr;
  const uint16_t *m_c404 = nullptr;
  const uint16_t *m_fogDistances = nullptr;   // see SetFog()
  uint8_t m_fogTable[0x2000] = {};            // from m_fogDistances: the fog at each distance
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
  uint16_t m_scaling = 0x4000, m_tx = 0, m_ty = 0, m_absolutePriority = 0, m_modelBlendFactor = 0, m_lightPower = 0, m_lightAmbient = 0;
  int16_t m_vpSizeX = 320, m_vpSizeY = 240;   // (only for the save state's layout: m_window is the window)
  int16_t m_vpOffsetX = 0, m_vpOffsetY = 0;
  uint8_t m_vpLayer = 0;   // (not saved: the games set it again before each group of models)
  int m_wideExtension = 0;     // see SetWideExtension()
  int32_t m_depthOffset = 0;   // state packet 0009: added to the sort keys
  int32_t m_curDepthOffset = 0;   // the entry being drawn's
  float m_clipData[24] = {};
  int m_clipDataLine = 0;
  ClipWindow m_window;      // from m_clipData
  ClipWindow m_curWindow;   // the entry being drawn's
  bool m_warnedPlaneDistance = false;
  uint16_t m_directBuf[28] = {};
  int m_directBufPos = 0;
  bool m_directBufOpen = false;
  bool m_directBufNonEmpty = false;

  // the render list (being made) and the polygons
  std::vector<RenderEntry> m_entries;   // the list being built
  int m_entryCount = 0;
  std::vector<RenderEntry> m_shown;     // the list built in the frame before
  std::vector<int32_t> m_entryDepthOffset, m_shownDepthOffset;   // each entry's m_depthOffset
  std::vector<ClipWindow> m_entryWindow, m_shownWindow;           // and m_window
  int m_shownCount = 0;
  std::vector<Poly> m_polys;
  std::vector<const Poly *> m_order;
  int m_polyCount = 0;

  // while drawing
  uint32_t *m_image = nullptr;
  const uint32_t *m_pens = nullptr;
  NamcoSystem23GPUList *m_gpu = nullptr;
};

#endif  // INCLUDED_NAMCOSYSTEM23POLY_H
