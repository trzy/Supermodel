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
 * NamcoSystem21Render.h
 *
 * The Namco System 21 renderer. The GPU draws the polygons (the visible
 * frame buffer's quads, flat shaded) at the output resolution into a frame
 * buffer of pens and depths, with a depth buffer: each quad has one depth,
 * the mean of its corners' (the hardware's z-buffer, MAME's zsort), the
 * nearer (smaller) winning, the first drawn on a tie. A second pass mixes them
 * with the C355 sprites (a layer of pens at the native resolution, drawn by
 * CSprites) as MAME's screen_update does, and looks the pens up in the
 * palette.
 *
 * With SoftwareRendering, the frame is drawn in software (MAME's
 * renderer) and shown as an image.
 *
 * It implements IRender2D so that the OSD layer can create it like the other
 * 2D renderers; CNamcoSystem21 calls DrawFrame() for the drawing.
 */

#ifndef INCLUDED_NAMCOSYSTEM21RENDER_H
#define INCLUDED_NAMCOSYSTEM21RENDER_H

#include "IRender2D.h"
#include "New3D/GLSLShader.h"
#include "NamcoSystem21/NamcoSystem21Video.h"
#include <GL/glew.h>
#include <cstdint>
#include <string>
#include <vector>

class CNamcoSystem21Render: public IRender2D
{
public:
  struct VideoFrame
  {
    bool valid = false;
    bool enabled = false;                         // the video enable (else black)
    const std::vector<uint32_t> *softwareImage = nullptr;   // the complete image (496 x 480, 0xAARRGGBB), or
    const std::vector<NamcoSystem21::Quad> *quads = nullptr;     // what the GPU draws
    const uint16_t *spriteLayer = nullptr;        // (496 x 480; Winning Run: the bitmap layer)
    const uint32_t *palette = nullptr;            // (0x8000 colours, 0x00RRGGBB)
    int pri1 = 0;                                 // the mixing mode (the palette extension's word 0, bits 8-10)
    bool winRun = false;                          // Winning Run's board (MAME's namcos21.cpp mixing)
    bool driverEyes = false;                      // Driver's Eyes (MAME's namcos21_de.cpp mixing)
    const uint16_t *lineInfo = nullptr;           // (Winning Run: per line, the background pen; the mode | the enable << 8)
  };

  void DrawFrame(const VideoFrame &frame);

  // Wide screen (as Model 3's WideScreen): the polygons are drawn over the
  // whole width of the window. The games send those beyond the 4:3 screen's
  // sides too. The sprites, and Winning Run's bitmap layer, keep to the 4:3
  // screen in the middle. GPU renderer only.
  void SetWideScreen(bool wideScreen) { m_wideScreen = wideScreen; }

  // Debugging aid: writes the viewable area of the next frame drawn to a BMP file
  void RequestDump(const std::string &file) { m_dumpFile = file; }

  // IRender2D
  Result Init(unsigned xOffset, unsigned yOffset, unsigned xRes, unsigned yRes, unsigned totalXRes, unsigned totalYRes, unsigned aaTarget, UpscaleMode upscaleMode) override;
  void BeginFrame(void) override {}
  void PreRenderFrame(void) override {}
  void RenderFrameBottom(void) override {}
  void RenderFrameTop(void) override {}
  void EndFrame(void) override {}

  ~CNamcoSystem21Render();

private:
  bool InitGPU();
  void DrawGPUFrame(const VideoFrame &frame);
  void DrawSoftwareImage(const VideoFrame &frame);

  unsigned m_xOffset = 0, m_yOffset = 0, m_xPixels = 0, m_yPixels = 0;
  unsigned m_totalXPixels = 0, m_totalYPixels = 0;
  GLuint m_aaTarget = 0;
  bool m_ready = false, m_gpuReady = false;
  bool m_wideScreen = false;

  // The area drawn, in the output: the 4:3 screen, or with wide screen the
  // window's whole width
  int m_wideX = 0;
  int m_wideW = 0;
  std::string m_dumpFile;
  GLuint m_imageVAO = 0;                  // (no attributes: the shaders make a quad covering the viewport)

  // SoftwareRendering: the image
  GLSLShader m_imageShader;
  GLuint m_softwareTexture = 0;

  // The polygons: their program, vertices, and the frame buffer they're drawn
  // in (pen, depth as integers; and a depth buffer)
  GLSLShader m_polyShader;
  GLuint m_polyVAO = 0, m_polyVBO = 0;
  GLuint m_polyFBO = 0, m_polyTarget = 0, m_polyDepth = 0;
  struct Vertex
  {
    float x, y;                           // native pixels, y down
    uint32_t pen, z;
  };
  std::vector<Vertex> m_vertices;

  // The mixing pass: the sprite layer (R16UI, native), the palette (256 x 128)
  GLSLShader m_mixShader;
  GLuint m_spriteTexture = 0, m_paletteTexture = 0, m_lineTexture = 0;
  enum { UNIT_POLYS = 1, UNIT_SPRITES = 2, UNIT_PALETTE = 3, UNIT_LINES = 4 };
};

#endif  // INCLUDED_NAMCOSYSTEM21RENDER_H
