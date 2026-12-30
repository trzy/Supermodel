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
 * NamcoSystem23Render.h
 *
 * The Namco System 23 renderer. The GPU draws the polygons at the output
 * resolution, into one of two frame buffers: CNamcoSystem23Poly sorts them (back
 * to front, no depth buffer) and clips them, and the fragment shader does what
 * its software rasterizer does per pixel (the span along the scan line, texture
 * tiles, stencil, colour modes, shading, the poly fade, alpha). The buffers keep
 * their pixels from frame to frame but for the parts that the frame clears (see
 * CNamcoSystem23Poly::FindCleared). Another shader shows the buffer, with the
 * fog's colour and the fade. Then the text layer, drawn by CNamcoSystem23 at the native resolution (its
 * fade and alpha done), goes over them. Alpha blends in the GPU's arithmetic
 * (rounded, not truncated), so a translucent pixel can be 1 off the software
 * renderer's.
 *
 * With SoftwareRendering, the frame is drawn in software and shown as an
 * image (the reference).
 *
 * It implements IRender2D so that the OSD layer can create it like the other
 * 2D renderers; CNamcoSystem23 calls DrawFrame() for the drawing.
 */

#ifndef INCLUDED_NAMCOSYSTEM23RENDER_H
#define INCLUDED_NAMCOSYSTEM23RENDER_H

#include "IRender2D.h"
#include "New3D/GLSLShader.h"
#include "NamcoSystem23/NamcoSystem23Poly.h"
#include <GL/glew.h>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

class CNamcoSystem23Render: public IRender2D
{
public:
  static constexpr unsigned WIDTH = 640, HEIGHT = 480;

  // A frame for the GPU
  struct GPUFrame
  {
    const NamcoSystem23GPUList *polygons = nullptr;
    uint64_t number = 0;                      // the emulated frame: the same one again is only shown again
    const uint32_t *textLayer = nullptr;      // 640 x 480, 0xAARRGGBB (A: 0 clear, FF opaque, else its weight)
    const uint32_t *pens = nullptr;           // 0x8000: 0xRRGGBB (the palette)
    const uint16_t *stencil = nullptr;        // 0x20000: the C412's SRAM
    const uint8_t *textile = nullptr;         // the texture tiles (don't change)
    size_t textileSize = 0;
    const std::vector<uint32_t> *tilemap = nullptr;   // CNamcoSystem23Poly::GPUTilemap (doesn't change)
    uint32_t tileIdMask = 0;
    const uint8_t *spriteROM = nullptr;       // System 22.5's sprite tiles (don't change), or none
    size_t spriteROMSize = 0;
    const uint16_t *gamma = nullptr;          // the C404's gamma RAM: red, green, blue, 0x100 each (the low byte)
  };

  // Draws the software image (640 x 480, 0x00RRGGBB)
  void DrawFrame(const uint32_t *image);

  // Draws a frame on the GPU
  void DrawFrame(const GPUFrame &frame);

  // Debugging aid: writes the viewable area of the next frame drawn to a BMP file
  void RequestDump(const std::string &file) { m_dumpFile = file; }

  // Wide screen (as Model 3's WideScreen): the polygons are drawn over the
  // whole width of the window instead of the 4:3 area (the GPU renderer
  // only); the text layer stays 4:3. The emulation widens the viewports at
  // the screen's left and right edges by WideExtension() native pixels
  // (CNamcoSystem23Poly::SetWideExtension), so polygons there aren't clipped away.
  void SetWideScreen(bool wideScreen) { m_wideScreen = wideScreen; }
  float WideExtension() const { return (m_wideScreen && m_xPixels) ? float(m_xOffset) * float(WIDTH) / float(m_xPixels) : 0.0f; }

  // The half blend's checkerboard (the Transparency setting, as Model 1's):
  // every other pixel of the output, a 1x1 pixel checkerboard at any
  // resolution (Original), or every other pixel of the native 640x480 grid,
  // scaled with the resolution (Moire). The GPU renderer only: the software
  // one draws at 640x480, where the two are the same.
  void SetNativeCheckerboard(bool native) { m_nativeChecker = native; }

  // IRender2D
  Result Init(unsigned xOffset, unsigned yOffset, unsigned xRes, unsigned yRes, unsigned totalXRes, unsigned totalYRes, unsigned aaTarget, UpscaleMode upscaleMode) override;
  void BeginFrame(void) override {}
  void PreRenderFrame(void) override {}
  void RenderFrameBottom(void) override {}
  void RenderFrameTop(void) override {}
  void EndFrame(void) override {}

  ~CNamcoSystem23Render();

private:
  bool InitGPU();
  void BeginDraw(bool wide);
  void EndDraw();
  void DrawImage(const uint32_t *image, bool blend);
  void ApplyGamma(const uint16_t *gamma);
  bool InitScene();
  void DrawPolygons(const GPUFrame &frame);
  void SetXMap(GLint location) const;
  void ClearFrame(const NamcoSystem23GPUList &list);
  void ShowFrame(const NamcoSystem23GPUList &list);
  bool InitSprites(const GPUFrame &frame);
  void DrawSprites(const NamcoSystem23GPUList &list, bool overText);

  unsigned m_xOffset = 0, m_yOffset = 0, m_xPixels = 0, m_yPixels = 0;
  unsigned m_totalXPixels = 0, m_totalYPixels = 0;
  bool m_wideScreen = false;
  bool m_nativeChecker = false;
  // The area of the window drawn in this frame: x, width (with wide screen
  // the whole width, else the 4:3 area)
  int m_wideX = 0, m_wideW = 0;
  GLuint m_aaTarget = 0;
  bool m_ready = false;
  std::string m_dumpFile;
  GLboolean m_scissorEnabled = GL_FALSE;
  GLint m_scissorBox[4] = {};
  GLuint m_imageVAO = 0;                  // (no attributes: the shaders make a quad covering the viewport)
  GLSLShader m_imageShader;
  GLuint m_texture = 0;                   // the software image, or the text layer

  // The polygons: the program, its vertices; the board's memory: texture
  // tiles (4096 bytes a row), the decoded tilemap (2048 a row), the pens
  // (256 a row) and the stencil SRAM (512 a row); and the polygons' corners
  // (two texels each, 1024 texels a row)
  bool m_gpuTried = false, m_gpuReady = false;
  GLSLShader m_polyShader;
  GLuint m_polyVAO = 0, m_polyVBO = 0;
  enum { UNIT_TEXTILE = 1, UNIT_TILEMAP = 2, UNIT_PENS = 3, UNIT_STENCIL = 4, UNIT_CORNERS = 5 };
  GLuint m_textile = 0, m_tilemap = 0, m_pens = 0, m_stencil = 0, m_corners = 0;
  const uint8_t *m_textileSource = nullptr;   // (uploaded once: the ROMs don't change)
  const std::vector<uint32_t> *m_tilemapSource = nullptr;
  size_t m_textileSize = 0;
  std::vector<float> m_cornerRows;

  // The board's two frame buffers, one drawn into in each frame. Their colour is
  // as CNamcoSystem23Poly::FramePixel (the fog's part in the alpha), 1.0 for
  // 0xFFFF. Their stencil buffer has the pixels where a polygon that goes over the
  // text layer is seen, and the ones that the sprites have taken; the depth buffer,
  // for the sprites, the polygons' places in the drawing order (the nearer, the
  // later).
  // The board has neither as far as we know: STENCIL_OVER_TEXT stands in for a bit
  // it probably keeps with each pixel's colour, for the mixer to choose between the
  // 3D and the text
  static constexpr GLuint STENCIL_OVER_TEXT = 0x80;
  static constexpr GLuint STENCIL_SPRITES = 0x7F;
  bool m_sceneTried = false;
  bool m_sceneReady = false;
  GLuint m_polyFBO[2] = {};
  GLuint m_polyColor[2] = {};
  GLuint m_polyDepth[2] = {};
  int m_frame = 0;                        // the one drawn into last
  bool m_frameDrawn = false;
  uint64_t m_frameNumber = 0;             // the emulated frame in it
  GLSLShader m_clearShader;
  GLuint m_clearVAO = 0;
  GLuint m_clearVBO = 0;
  GLSLShader m_showShader;

  // The picture: the frame buffer shown, then the sprites and the text over it
  GLuint m_sceneFBO[2] = {};              // (the same colour, with the depth and stencil of each)
  GLuint m_sceneColor = 0;
  GLuint m_target = 0;                    // the frame buffer drawn in: one of those or m_aaTarget

  // System 22.5's sprites: the program, its vertices, the tiles (4096 bytes a
  // row)
  bool m_spritesTried = false, m_spritesReady = false;
  GLSLShader m_spriteShader;
  GLuint m_spriteVAO = 0, m_spriteVBO = 0, m_spriteTiles = 0;

  // The C404's gamma, last: the picture copied to a texture and drawn back
  // through the table (256 x 1, RGB)
  GLSLShader m_gammaShader;
  GLuint m_gammaTable = 0, m_gammaCopy = 0;
  int m_gammaCopyW = 0, m_gammaCopyH = 0;
};

#endif  // INCLUDED_NAMCOSYSTEM23RENDER_H
