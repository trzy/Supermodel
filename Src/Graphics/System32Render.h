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
 * System32Render.h
 *
 * The Sega System 32 renderer. The GPU draws the sprite engine into its own
 * frame buffers at the output resolution, and mixes them with the tilemap
 * layers (drawn by CSystem32Video at the native resolution and upscaled) in a
 * shader that does what the hardware's mixer does. With
 * System32SoftwareRender, CSystem32Video mixes the frame itself and it is
 * shown as an image.
 *
 * The System Multi 32's two screens are drawn side by side, each with its own
 * sprite frame buffers.
 *
 * It implements IRender2D so that the OSD layer can create it like the other
 * 2D renderers; CSystem32 calls DrawFrame() for the actual drawing.
 */

#ifndef INCLUDED_SYSTEM32RENDER_H
#define INCLUDED_SYSTEM32RENDER_H

#include "IRender2D.h"
#include "New3D/GLSLShader.h"
#include <GL/glew.h>
#include <cstdint>
#include <string>
#include <vector>

class CSystem32Render: public IRender2D
{
public:
  // A frame for the GPU (CSystem32Video): the tilemap layers in colour at the
  // native size, the sprite engine's commands, and the mixer's set up
  struct GPUFrame
  {
    enum { NUM_LAYERS = 7, BACKGROUND_SLICE = 6, SPRITES = 7, PENFLAGS_SLICE = 7, NUM_SLICES = 8 };
    enum { SPRITE_RECORD_INTS = 40, SPRITE_RAM_WORDS = 0x8000, MAX_SPRITE_NEIGHBOURS = 8 };
    int width = 320;                      // 320 or 416, x 224
    bool displayEnable = false;
    std::vector<uint32_t> layers;         // NUM_SLICES slices of width x 224, 0xAARRGGBB (5 bit colours << 3), alpha 0 = transparent;
                                          // PENFLAGS_SLICE: per pixel, bit n of red = slice n's pen is 8-F (pen priority)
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
    std::vector<uint8_t>  spriteBlend[2];     // ...and per pixel, 1 = the sprite blends with a layer under it (bit 16 of a sprite pixel)
    int spriteFront = 0;                  // the visible one
    const uint8_t *spriteROM = nullptr;   // big-endian 32-bit words
    size_t spriteROMSize = 0;
    int order[16 * 8][4] = {};            // per sprite group from the top: slice (SPRITES for the sprites), palette base,
                                          // mixshift | coloroffs << 4 | sprblendmask << 8 | sprabove << 24 (see MixerLayer),
                                          // blendmask | penpri << 8 (the layer's pens 8-F beat the group's sprites)
    int numEntries = 0;
    int groupShift = 15, groupMask = 1, shadowMask = 0, pixMask = 0, shadow = 0;
    int rgbOffs[3][3] = {};
    int blendFactor = 0;
    bool spriteFlipX = false, spriteFlipY = false;
  };

  struct VideoFrame
  {
    bool                  valid = false;
    int                   screens = 1;    // 2: the Multi 32's, side by side
    const GPUFrame       *gpu[2] = {};    // each screen drawn by the GPU, or
    std::vector<uint32_t> softwareImage;  // the complete image (System32SoftwareRender, both screens), 0xAARRGGBB
    unsigned softwareWidth = 320, softwareHeight = 224;
    bool flipY = false;                   // the picture upside down (MAME's ORIENTATION_FLIP_Y: Holosseum)
  };

  void DrawFrame(const VideoFrame &frame);

  // Debugging aid: writes the viewable area of the next frame drawn to a BMP file
  void RequestDump(const std::string &file) { m_dumpFile = file; }

  // IRender2D
  Result Init(unsigned xOffset, unsigned yOffset, unsigned xRes, unsigned yRes, unsigned totalXRes, unsigned totalYRes, unsigned aaTarget, UpscaleMode upscaleMode) override;
  void BeginFrame(void) override;
  void PreRenderFrame(void) override;
  void RenderFrameBottom(void) override;
  void RenderFrameTop(void) override;
  void EndFrame(void) override;

  ~CSystem32Render();

private:
  // A screen's sprite frame buffers: per output pixel the four source pixels
  // around it (RGBA16UI) and the bilinear weights between them (RG16)
  struct SpriteState
  {
    GLuint   fbo[2] = {}, taps[2] = {}, weights[2] = {};
    int      w = 0, h = 0, width = 0;           // the targets' size, for this frame width
    float    scale[2] = { 1.0f, 1.0f };         // output pixels per native pixel
    int      front = 0;
    bool     valid = false;
    uint32_t serial = 0;
  };

  bool InitGPU();
  void DrawGPUFrame(const GPUFrame &frame, SpriteState &s, bool flipY);
  void DrawSoftwareImage(const VideoFrame &frame);
  void SpriteTargets(SpriteState &s, int width, int viewW, int viewH);
  void SpriteCommands(SpriteState &s, const GPUFrame &f);

  unsigned m_xOffset = 0, m_yOffset = 0, m_xPixels = 0, m_yPixels = 0;
  unsigned m_totalXPixels = 0, m_totalYPixels = 0;
  GLuint m_aaTarget = 0;
  UpscaleMode m_upscaleMode = UpscaleMode::Nearest;   // tilemap layer and sprite filtering
  bool m_sharp = false;                   // UpscaleMode nearest: sharp (not SUPERMODEL_SYSTEM32_EXACT)
  bool m_ready = false;
  std::string m_dumpFile;
  GLuint m_imageVAO = 0;                  // (no attributes: the shaders make a quad covering the viewport)

  // System32SoftwareRender: the image
  GLSLShader m_imageShader;
  GLuint     m_softwareTexture = 0;
  unsigned   m_softwareWidth = 0, m_softwareHeight = 0;   // its size

  // The mixer shader, the tilemap layers (2D array texture), the sprite frame
  // buffer (R16UI) and the palette (buffer texture)
  enum { UNIT_LAYERS = 10, UNIT_SPRITES = 11, UNIT_PALETTE = 12, UNIT_RECORDS = 13, UNIT_ROM = 14,
         UNIT_RAM = 15, UNIT_ROWENDS = 16, UNIT_TAPS = 17, UNIT_WEIGHTS = 18 };
  GLSLShader  m_mixShader;
  GLuint      m_layers = 0, m_sprites = 0, m_palette = 0, m_paletteBuffer = 0;
  int         m_layersWidth = 320;

  // The sprites: the drawing shaders and their buffers, and each screen's frame buffers
  enum { BUF_RECORDS, BUF_ROM, BUF_RAM, BUF_ROWENDS, NUM_BUFFERS };
  GLSLShader  m_spriteShader, m_copyShader;
  GLuint      m_buffers[NUM_BUFFERS] = {}, m_bufferTex[NUM_BUFFERS] = {};
  SpriteState m_spr[2];
  const uint8_t *m_romSource = nullptr;
  int         m_romWords = 0;
};

#endif  // INCLUDED_SYSTEM32RENDER_H
