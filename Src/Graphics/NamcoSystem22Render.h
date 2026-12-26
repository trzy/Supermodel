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
 * NamcoSystem22Render.h
 *
 * The Namco System 22 renderer. The GPU draws the polygons (sorted back to
 * front by CPolygons, no depth buffer) at the output resolution into a frame
 * buffer of its own, over the background colour, with the render device's
 * texturing, fog and shading in the fragment shader; then the text layer
 * (drawn by CVideo at the native resolution) and the mixer (shadow pens, fade,
 * gamma) in a second pass. The polygons are drawn as System 23's
 * (NamcoSystem23Render.cpp): the shader interpolates along each scan line,
 * between the polygon's left and right edges.
 *
 * Super System 22: the frame buffer starts as the background with the text
 * layer mixed under everything (a pass of the mixer shader); the polygons
 * write their depth (CPolygons' MixerDepth) to the depth buffer, the last
 * drawn's; the sprites are quads (a tile each, from the sprite ROM) drawn
 * into a layer of their own (colour, alpha, depth; each pixel the last
 * drawn's), then mixed over the polygons where nearer (a full screen pass);
 * alpha is dual source blending (the colour's weight in a second output); the frame
 * buffer's alpha records what's there (0 nothing, 0.5 a polygon or sprite,
 * 1.0 one over the text layer), and the mixer then puts the text layer over
 * what isn't over it, the spot RAM's pens darkening what's below, and applies
 * the mixer's gamma. Alpha blends in the GPU's arithmetic (rounded, not
 * truncated as MAME's), so a translucent pixel can be 1 off the software
 * renderer's.
 *
 * With
 * SoftwareRendering, the frame is drawn in software (MAME's renderer)
 * and shown as an image.
 *
 * It implements IRender2D so that the OSD layer can create it like the other
 * 2D renderers; CNamcoSystem22 calls DrawFrame() for the actual drawing.
 */

#ifndef INCLUDED_NAMCOSYSTEM22RENDER_H
#define INCLUDED_NAMCOSYSTEM22RENDER_H

#include "IRender2D.h"
#include "New3D/GLSLShader.h"
#include "NamcoSystem22/NamcoSystem22Video.h"
#include <GL/glew.h>
#include <cstdint>
#include <string>
#include <vector>

class CNamcoSystem22Render: public IRender2D
{
public:
  struct VideoFrame
  {
    bool valid = false;
    const NamcoSystem22::GPUFrame *gpu = nullptr;    // drawn by the GPU, or
    std::vector<uint32_t> softwareImage;        // the complete image (640 x 480, 0xAARRGGBB)
  };

  void DrawFrame(const VideoFrame &frame);

  // Debugging aid: writes the viewable area of the next frame drawn to a BMP file
  void RequestDump(const std::string &file) { m_dumpFile = file; }

  // Wide screen (as Model 3's WideScreen): the polygons and Super 22's sprites
  // are drawn over the whole width of the window instead of the 4:3 area (the
  // GPU renderer only); the text layer stays 4:3. The emulation widens the
  // viewports at the screen's left and right edges by WideExtension() native
  // pixels (CPolygons::SetWideExtension), so polygons there aren't clipped away.
  void SetWideScreen(bool wideScreen) { m_wideScreen = wideScreen; }
  float WideExtension() const { return (m_wideScreen && m_xPixels) ? float(m_xOffset) * float(NamcoSystem22::SCREEN_WIDTH) / float(m_xPixels) : 0.0f; }

  // IRender2D
  Result Init(unsigned xOffset, unsigned yOffset, unsigned xRes, unsigned yRes, unsigned totalXRes, unsigned totalYRes, unsigned aaTarget, UpscaleMode upscaleMode) override;
  void BeginFrame(void) override {}
  void PreRenderFrame(void) override {}
  void RenderFrameBottom(void) override {}
  void RenderFrameTop(void) override {}
  void EndFrame(void) override {}

  ~CNamcoSystem22Render();

private:
  bool InitGPU();
  void DrawGPUFrame(const NamcoSystem22::GPUFrame &frame);
  void DrawSoftwareImage(const VideoFrame &frame);
  void SetPolyUniforms(GLSLShader &shader, const NamcoSystem22::GPUFrame &frame);

  unsigned m_xOffset = 0, m_yOffset = 0, m_xPixels = 0, m_yPixels = 0;
  unsigned m_totalXPixels = 0, m_totalYPixels = 0;
  bool m_wideScreen = false;
  // The area of the window drawn in this frame: x, width (with wide screen the
  // whole width, else the 4:3 area); our frame buffers hold it from x = 0 (they
  // are the window's width), the 4:3 area at m_xOffset - m_wideX
  int m_wideX = 0, m_wideW = 0;
  GLuint m_aaTarget = 0;
  bool m_ready = false;
  std::string m_dumpFile;
  GLuint m_imageVAO = 0;                  // (no attributes: the shaders make a quad covering the viewport)

  // SoftwareRendering: the image
  GLSLShader m_imageShader;
  GLuint     m_softwareTexture = 0;

  // The polygons: the shader, its vertices and the texture of their corners, and
  // the frame buffer they are drawn in
  bool m_gpuReady = false;
  GLSLShader m_polyShader;
  GLuint m_corners = 0;
  std::vector<float> m_cornerRows;
  GLuint m_polyVAO = 0, m_polyVBO = 0;
  GLuint m_polyFBO = 0, m_polyColor = 0, m_polyDepth = 0;
  // Super 22's sprite layer: the shader (the polygons', writing the layer), its
  // frame buffer, and the pass mixing it into the polygons'
  GLSLShader m_spriteShader;
  GLuint m_spriteFBO = 0, m_spriteLayer = 0, m_spriteMixFBO = 0;
  GLSLShader m_spriteMixShader;
  // The mixer pass (and Super 22's text layer under the scene)
  GLSLShader m_mixShader;
  void SetMixUniforms(const NamcoSystem22::GPUFrame &frame, int superPass, float x, float y, float polyX, float polyY);
  // The board's memory: texture tiles (4096 x 4096 bytes), texture tilemap
  // (1024 x 1024, tile | attribute << 16), pens and gamma (buffer textures),
  // the text layer's pens (640 x 480); Super 22's sprite tiles (4096 x 4096
  // bytes) and spot RAM (a buffer texture)
  enum { UNIT_TEXTILE = 2, UNIT_TILEMAP = 3, UNIT_PENS = 4, UNIT_GAMMA = 5, UNIT_TEXT = 6, UNIT_POLYS = 7, UNIT_SPRITES = 8, UNIT_SPOT = 9,
         UNIT_SPRITE_LAYER = 10, UNIT_POLY_DEPTH = 11, UNIT_CORNERS = 12 };
  GLuint m_textile = 0, m_tilemap = 0, m_pens = 0, m_pensBuffer = 0, m_gamma = 0, m_gammaBuffer = 0, m_textPens = 0;
  GLuint m_spriteTiles = 0, m_spot = 0, m_spotBuffer = 0;
  const uint8_t  *m_textileSource = nullptr;   // (uploaded once: the ROMs don't change)
  const uint32_t *m_tilemapSource = nullptr;
  const uint8_t  *m_spriteSource = nullptr;
};

#endif  // INCLUDED_NAMCOSYSTEM22RENDER_H
