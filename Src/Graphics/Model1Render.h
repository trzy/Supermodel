/**
 ** Supermodel
 ** A Sega Model Series Arcade Emulator.
 ** Copyright 2003-2026 The Supermodel Team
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
 * Model1Render.h
 *
 * The Sega Model 1 renderer: draws the 2D tilemap layers and the 3D quads
 * that the geometrizer simulation produces (Model1::CGeometry).
 *
 * The 3D quads are drawn as the hardware draws them: flat colored, in the
 * sorted order (painter's algorithm, no depth buffer), clipped to their
 * viewport. Only the rasterization is done by the GPU, at the output
 * resolution instead of 496x384. The tilemap layers are drawn by the CPU at
 * the native resolution and scaled.
 *
 * It implements IRender2D so that the OSD layer can create it like the other
 * 2D renderers; CModel1 calls DrawFrame() for the actual drawing.
 *
 * Model 2 uses it too: the same tilemap layers, and its own 3D pass, textured
 * polygons drawn as MAME's rasterizer draws them (see DrawModel2()).
 */

#ifndef INCLUDED_MODEL1RENDER_H
#define INCLUDED_MODEL1RENDER_H

#include "IRender2D.h"
#include "New3D/GLSLShader.h"
#include "Model1/Model1Geometry.h"
#include "Model2/Model2Video.h"
#include <GL/glew.h>
#include <string>
#include <vector>

class CModel1Render: public IRender2D
{
public:
  // A frame to draw. The images are 496x384 pixels, 0xAARRGGBB.
  // System 32 (CSystem32Video): the tilemap layers in colour at the native
  // size, the sprite frame buffer, and the mixer's set up for the shader
  struct System32GPUFrame
  {
    enum { NUM_LAYERS = 7, BACKGROUND_SLICE = 6, SPRITES = 7 };
    enum { SPRITE_RECORD_INTS = 32, SPRITE_RAM_WORDS = 0x8000 };
    int width = 320;                      // 320 or 416, x 224
    bool displayEnable = false;
    std::vector<uint32_t> layers;         // NUM_LAYERS slices of width x 224, 0xAARRGGBB (5 bit colours << 3), alpha 0 = transparent
    const uint16_t *palette = nullptr;    // 0x4000 entries

    // The sprite engine, drawn by the GPU into its own pair of frame buffers
    // at the output resolution: the commands since the last frame (sprites
    // as records: see CSystem32Video::DrawOneSprite()), or, to start over
    // (resync), the engine's frame buffers as they are now
    struct SpriteOp
    {
      enum Type { ERASE, SWAP, DRAW } type;
      int first = 0, count = 0;           // DRAW: records
      int ramBase = 0;                    // DRAW: its snapshot in spriteRAMWords
    };
    uint32_t serial = 0;                  // frame number: the commands are run once
    bool spriteResync = true;
    std::vector<SpriteOp> spriteOps;
    std::vector<int32_t>  spriteRecords;  // SPRITE_RECORD_INTS per sprite
    std::vector<uint16_t> spriteRowEnds;  // per source row: the last word drawn (end codes), 0xFFFF = all
    std::vector<uint32_t> spriteRAMWords; // sprite RAM as graphics (SPRITE_RAM_WORDS per DRAW)
    std::vector<uint16_t> spriteBuffers[2];   // 416 x 224 each, the engine's frame buffers
    int spriteFront = 0;                  // the visible one
    const uint8_t *spriteROM = nullptr;   // big-endian 32-bit words
    size_t spriteROMSize = 0;
    bool spriteFilter = true;             // bilinear, with pixel dilate, above the native resolution
    int order[16 * 8][4] = {};            // per sprite group from the top: slice (SPRITES for the sprites), palette base,
                                          // mixshift | coloroffs << 4 | sprblendmask << 8, blendmask
    int numEntries = 0;
    int groupShift = 15, groupMask = 1, shadowMask = 0, pixMask = 0, shadow = 0;
    int rgbOffs[3][3] = {};
    int blendFactor = 0;
    bool spriteFlipX = false, spriteFlipY = false;
  };

  struct VideoFrame
  {
    bool                  valid = false;
    bool                  software = false;   // draw softwareImage only (MAME's rasterizer)
    Model1::Frame         geometry;
    std::vector<uint32_t> back;           // tilemap layers below the 3D, opaque
    std::vector<uint32_t> hud;            // tilemap layers above the 3D, alpha 0 where nothing is drawn
    std::vector<uint32_t> softwareImage;  // the complete image, for software mode
    unsigned softwareWidth = 0, softwareHeight = 0;   // its size (0: 496x384)
    const System32GPUFrame *system32 = nullptr;       // System 32: drawn instead of everything else
    // Model 2: the 3D (drawn instead of geometry, between back and hud) and
    // the memory its textures and colours come from
    const std::vector<Model2::GPUVertex> *model2 = nullptr;
    const Model2::CVideo::Memory *model2Memory = nullptr;
    bool model2Quads = false;             // model2 is quads (GL_LINES_ADJACENCY), not triangles
  };

  void DrawFrame(const VideoFrame &frame);

  // How far polygons are grown outward, in native pixels, to cover like the
  // hardware's rasterizer (0 = exact shape). With crack filling, the grown
  // polygons are drawn first and the exact ones over them (see DrawBatches());
  // without, only the grown ones are drawn.
  void SetEdgeExpand(float nativePixels, bool crackFill) { m_edgeExpand = nativePixels; m_crackFill = crackFill; }

  // Wide screen (as Model 3's WideScreen/WideBackground): the 3D is drawn over
  // the whole width of the window instead of the 4:3 area, the tilemap layers
  // stay 4:3 (the bottom one stretched with wideBackground). The emulation
  // widens the viewports at the screen's left and right edges by
  // WideExtension() native pixels, so polygons there aren't clipped away.
  void SetWideScreen(bool wideScreen, bool wideBackground) { m_wideScreen = wideScreen; m_wideBackground = wideBackground; }
  float WideExtension() const { return (m_wideScreen && m_xPixels) ? float(m_xOffset) * float(Model1::SCREEN_WIDTH) / float(m_xPixels) : 0.0f; }

  // How the hardware's translucency (Model 1 moire quads, Model 2 checkerboard
  // polygons) is drawn (the Transparency setting): every other pixel of the
  // output, a 1x1 pixel checkerboard (Original; at 496x384 the hardware's);
  // every other pixel of the native 496x384 grid, scaled with the resolution
  // (Moire); or blended 50% with what is behind (Blend)
  enum class Transparency { Original = 0, Moire = 1, Blend = 2 };
  void SetTransparency(Transparency mode);

  // Debugging aid: writes the viewable area of the next frame drawn to a BMP file
  void RequestDump(const std::string &file) { m_dumpFile = file; }

  // IRender2D
  Result Init(unsigned xOffset, unsigned yOffset, unsigned xRes, unsigned yRes, unsigned totalXRes, unsigned totalYRes, unsigned aaTarget, UpscaleMode upscaleMode) override;
  void BeginFrame(void) override;
  void PreRenderFrame(void) override;
  void RenderFrameBottom(void) override;
  void RenderFrameTop(void) override;
  void EndFrame(void) override;

  ~CModel1Render();

private:
  struct Vertex
  {
    float     x, y;
    uint32_t  color;    // 0x00BBGGRR (bytes R, G, B, A in memory)
    float     moire;
  };

  void DrawImage(GLuint texture, const uint32_t *pixels, int mode, unsigned width = Model1::SCREEN_WIDTH, unsigned height = Model1::SCREEN_HEIGHT);
  void DrawBatches(const Model1::Frame &frame, const std::vector<Model1::Batch> &batches);
  void AddQuad(const Model1::ScreenQuad &q, float expand);
  void SetScissor(int x1, int y1, int x2, int y2);
  void BeginTransparency();

  // The frame is drawn in our own frame buffer, with a stencil buffer (the
  // window's has none), and copied to the target at the end (falling back to
  // drawing in the target if it can't be created). Transparency::Blend:
  // overlapping translucent polygons must blend a pixel once (the hardware's
  // checkerboard draws the same pixels again): an opaque polygon clears a
  // pixel's stencil, a translucent one only blends where it is clear and sets
  // it. The stencil state can't change within a draw, so the polygons are
  // drawn in runs of the same kind.
  struct Run { GLint first; GLsizei count; bool translucent; };
  void CreateFrameTarget();
  void DestroyFrameTarget();
  void DrawRuns(GLenum mode, const std::vector<Run> &runs, size_t begin, size_t end);
  void SnapshotFrameBuffer();
  bool InitModel2();
  bool InitSystem32();
  void DrawSystem32(const System32GPUFrame &frame);
  void DrawModel2(const std::vector<Model2::GPUVertex> &vertices, const Model2::CVideo::Memory &memory, bool quads);

  unsigned m_xOffset = 0, m_yOffset = 0, m_xPixels = 0, m_yPixels = 0;
  unsigned m_totalXPixels = 0, m_totalYPixels = 0;
  GLuint m_aaTarget = 0;

  GLSLShader  m_quadShader;
  GLSLShader  m_imageShader;
  GLint       m_quadScreenSizeLoc = -1, m_quadViewportLoc = -1, m_quadXMapLoc = -1, m_quadTransparencyLoc = -1;
  GLint       m_imageModeLoc = -1, m_imageTexLoc = -1, m_imageSnapshotLoc = -1;
  GLuint      m_vao = 0, m_vbo = 0, m_imageVAO = 0;
  GLuint      m_backTexture = 0, m_hudTexture = 0, m_softwareTexture = 0, m_snapshotTexture = 0;
  unsigned    m_softwareWidth = Model1::SCREEN_WIDTH, m_softwareHeight = Model1::SCREEN_HEIGHT;   // m_softwareTexture's size
  std::vector<Vertex> m_vertices;

  // Model 2 3D pass: shader, vertex buffer, and textures holding the board's
  // texture RAM 0/1 (2D, a mip level per hardware mip level: see
  // UploadModel2Sheet()), and luma RAM, colour tables, palette and gamma table
  // (buffer textures)
  enum { M2_TEXRAM0, M2_TEXRAM1, M2_LUMA, M2_XLAT, M2_PALETTE, M2_GAMMA, M2_NUM_BUFFERS };
  enum { M2_SHEET_LEVELS = 9 };   // mip levels 1-9 (level 9: 4x2 texels)
  void        UploadModel2Sheet(GLuint texture, const uint32_t *ram);
  GLSLShader  m_m2Shader;
  GLint       m_m2ScreenSizeLoc = -1, m_m2ViewportLoc = -1, m_m2XMapLoc = -1, m_m2TransparencyLoc = -1;
  GLuint      m_m2QuadProgram = 0;      // quads: vertex + geometry + fragment shaders
  GLint       m_m2QuadScreenSizeLoc = -1, m_m2QuadViewportLoc = -1, m_m2QuadXMapLoc = -1, m_m2QuadTransparencyLoc = -1;
  GLuint      m_m2VAO = 0, m_m2VBO = 0;
  GLuint      m_m2Buffers[M2_NUM_BUFFERS] = { };
  GLuint      m_m2Textures[M2_NUM_BUFFERS] = { };
  bool        m_m2Ready = false;

  // System 32: the mixer shader, the tilemap layers (2D array texture), the
  // sprite frame buffer (R16UI) and the palette (buffer texture)
  enum { S32_UNIT_LAYERS = 10, S32_UNIT_SPRITES = 11, S32_UNIT_PALETTE = 12, S32_UNIT_RECORDS = 13, S32_UNIT_ROM = 14,
         S32_UNIT_RAM = 15, S32_UNIT_ROWENDS = 16, S32_UNIT_TAPS = 17, S32_UNIT_WEIGHTS = 18 };
  GLSLShader  m_s32Shader;
  GLuint      m_s32Layers = 0, m_s32Sprites = 0, m_s32Palette = 0, m_s32PaletteBuffer = 0;
  int         m_s32LayersWidth = 320;
  bool        m_s32Ready = false;
  // the sprite frame buffers: per output pixel the four source pixels around
  // it (RGBA16UI) and the bilinear weights between them (RG16)
  enum { S32_RECORDS, S32_ROM, S32_RAM, S32_ROWENDS, S32_NUM_BUFFERS };
  void        S32SpriteTargets(int width);
  void        S32SpriteCommands(const System32GPUFrame &f);
  GLSLShader  m_s32SpriteShader, m_s32CopyShader;
  GLuint      m_s32SprFBO[2] = {}, m_s32SprTaps[2] = {}, m_s32SprWeights[2] = {};
  GLuint      m_s32Buffers[S32_NUM_BUFFERS] = {}, m_s32BufferTex[S32_NUM_BUFFERS] = {};
  int         m_s32SprW = 0, m_s32SprH = 0, m_s32SprWidth = 0;   // the targets' size, for this frame width
  float       m_s32SprScale[2] = { 1.0f, 1.0f };                // output pixels per native pixel
  int         m_s32SprFront = 0;
  bool        m_s32SprValid = false;
  uint32_t    m_s32Serial = 0;
  const uint8_t *m_s32ROMSource = nullptr;
  int         m_s32ROMWords = 0;
  bool        m_m2SheetValid[2] = { false, false };   // texture RAM 0/1 uploaded (to these textures)
  const uint32_t *m_m2SheetRAM[2] = { nullptr, nullptr }; // (another board's memory: upload again)
  bool        m_ready = false;
  UpscaleMode m_upscaleMode = UpscaleMode::Nearest;   // tilemap layer filtering, as CRender2D
  float       m_edgeExpand = 0.5f;
  bool        m_crackFill = true;
  std::string m_dumpFile;
  bool        m_wideScreen = false, m_wideBackground = false;
  Transparency m_transparency = Transparency::Original;
  GLuint      m_frameFBO = 0, m_frameColor = 0, m_frameDepthStencil = 0;
  bool        m_blendStencil = false;   // Transparency::Blend with the stencil (m_frameFBO)
  std::vector<Run> m_runs;
  float       m_xMap[2] = { 2.0f / 496.0f, -1.0f };   // native x to clip space x (see DrawFrame())
};

#endif  // INCLUDED_MODEL1RENDER_H
