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
 * NamcoSystem22Video.cpp
 *
 * Namco System 22 video: the text layer and the mixer.
 *
 * Based on original work by Phil Stroffolino, hap and R. Belmont in MAME.
 * Portions Copyright (c) Phil Stroffolino, hap, R. Belmont, used under the
 * BSD 3-Clause License: see Docs/README.txt.
 *
 * Ported to Supermodel from MAME (src/mame/namco/namcos22_v.cpp:
 * get_text_tile_info, update_text_rowscroll, apply_text_scroll,
 * namcos22_mix_text_layer, update_palette, update_mixer,
 * screen_update_namcos22).
 *
 * The text layer: 64x64 tiles of 16x16 pixels (1024x1024), each a word at
 * character RAM 1E000 + 2 * index:
 *
 *  xxxx---- --------   colour (16 pens each, from the mixer's text palette base)
 *  ----x--- --------   flip y
 *  -----x-- --------   flip x
 *  ------xx xxxxxxxx   tile: 128 bytes at character RAM tile * 128, 8 bytes
 *                      per row, pixel x in byte x / 2 (high nibble first)
 *
 * Pen 15 is transparent. The x scroll can change mid-frame: each line uses
 * the value it had when the beam reached it (four lines late, as MAME).
 *
 * The mixer (C305, System 22 only; Super System 22 has its own):
 *
 *  00-01   flags (bit 8: shadow pens FC-FE on)
 *  04      background colour: palette base (pen base | FF)
 *  07      text layer palette base
 *  08-10   the shadow pens' RGB factors (FC, FD, FE)
 *  11-16   global fade factor red, green, blue (16 bits each, 100 = 1.0)
 *
 * The final pixel goes through the gamma PROMs.
 */

#include "NamcoSystem22/NamcoSystem22Video.h"
#include "BlockFile.h"
#include <algorithm>
#include <cstring>

namespace NamcoSystem22
{
  namespace
  {
    inline bool BIT(unsigned v, unsigned n) { return ((v >> n) & 1) != 0; }
    constexpr uint16_t TRANSPARENT = 0xFFFF;
  }

  void CVideo::Reset()
  {
    std::fill(std::begin(m_rowScroll), std::end(m_rowScroll), uint16_t(0));
    m_lastRow = 0;
    m_rowScrollFrame = 0;
  }

  CVideo::Mixer CVideo::ReadMixer() const
  {
    const uint8_t *m = m_mem.mixer;
    Mixer mixer;
    mixer.flags = m[0x00] << 8 | m[0x01];
    mixer.bgPalBase = (m[0x04] << 8) & 0x7F00;
    mixer.textPalBase = (m[0x07] << 8) & 0x7F00;
    mixer.fadeR = m[0x11] << 8 | m[0x12];
    mixer.fadeG = m[0x13] << 8 | m[0x14];
    mixer.fadeB = m[0x15] << 8 | m[0x16];
    return mixer;
  }

  uint32_t CVideo::Pen(int pen) const
  {
    pen &= 0x7FFF;
    const uint8_t *p = m_mem.paletteRAM;
    return uint32_t(p[pen]) << 16 | uint32_t(p[0x8000 + pen]) << 8 | p[0x10000 + pen];
  }

  void CVideo::UpdateRowScroll(int line, uint64_t frame)
  {
    if (frame != m_rowScrollFrame)
    {
      m_rowScrollFrame = frame;
      m_lastRow = 0;
    }
    const uint16_t scrollX = uint16_t((m_mem.tilemapAttr[0] - 0x35C) & 0x3FF);
    const int y = std::min(line, SCREEN_HEIGHT);
    for (int i = m_lastRow; i < y; i++)
      m_rowScroll[i] = scrollX;
    m_lastRow = std::max(m_lastRow, y);
  }

  void CVideo::DrawTextLayer(std::vector<uint16_t> &pens, const Mixer &mixer)
  {
    const int scrollY = m_mem.tilemapAttr[1] & 0x3FF;
    const uint8_t *cgram = m_mem.cgram;
    for (int y = 0; y < SCREEN_HEIGHT; y++)
    {
      const int sy = (y + scrollY) & 0x3FF;
      const int scrollX = (y >= 4) ? m_rowScroll[y - 4] : m_rowScroll[0];
      uint16_t *dst = &pens[size_t(y) * SCREEN_WIDTH];
      for (int x = 0; x < SCREEN_WIDTH; x++)
      {
        const int sx = (x + scrollX) & 0x3FF;
        const unsigned index = unsigned(sy >> 4) * 64 + unsigned(sx >> 4);
        const unsigned data = unsigned(cgram[0x1E000 + index * 2]) << 8 | cgram[0x1E000 + index * 2 + 1];
        const unsigned tile = data & 0x3FF;
        int tx = sx & 15, ty = sy & 15;
        if (BIT(data, 10))
          tx = 15 - tx;
        if (BIT(data, 11))
          ty = 15 - ty;
        const uint8_t b = cgram[tile * 128 + unsigned(ty) * 8 + unsigned(tx >> 1)];
        const unsigned pix = (tx & 1) ? (b & 0x0F) : (b >> 4);
        dst[x] = (pix == 0xF) ? TRANSPARENT : uint16_t(mixer.textPalBase + (data >> 12) * 16 + pix);
      }
    }
  }

  void CVideo::DrawFrame(std::vector<uint32_t> &image, uint64_t frame, const std::function<void(uint32_t *image, uint8_t *pri)> &drawPolygons)
  {
    const Mixer mixer = ReadMixer();
    image.resize(size_t(SCREEN_WIDTH) * SCREEN_HEIGHT);
    m_textPens.resize(image.size());
    m_pri.assign(image.size(), 0);

    // the background colour, then the 3D
    std::fill(image.begin(), image.end(), Pen(mixer.bgPalBase | 0xFF));
    if (drawPolygons)
      drawPolygons(image.data(), m_pri.data());

    // the text layer, its x scroll up to the end of the frame
    UpdateRowScroll(SCREEN_HEIGHT, frame);
    DrawTextLayer(m_textPens, mixer);

    const uint8_t *m = m_mem.mixer;
    const bool shadowEnabled = BIT(unsigned(mixer.flags), 8);
    const int shadow[3][3] =
    {
      { m[0x08], m[0x09], m[0x0A] },  // pen FC
      { m[0x0B], m[0x0C], m[0x0D] },  // pen FD
      { m[0x0E], m[0x0F], m[0x10] }   // pen FE
    };
    const bool fadeEnabled = mixer.fadeR != 0x100 || mixer.fadeG != 0x100 || mixer.fadeB != 0x100;
    const uint32_t fadeRAdd = mixer.fadeR > 0x100 ? 1u << 16 : 0;
    const uint32_t fadeGAdd = mixer.fadeG > 0x100 ? 1u << 8 : 0;
    const uint32_t fadeBAdd = mixer.fadeB > 0x100 ? 1u : 0;
    const bool fadeWhite = fadeRAdd || fadeGAdd || fadeBAdd;
    const uint8_t *rlut = &m_mem.gammaPROMs[0x000];
    const uint8_t *glut = &m_mem.gammaPROMs[0x100];
    const uint8_t *blut = &m_mem.gammaPROMs[0x200];
    auto scale = [](uint32_t c, int f) { return uint32_t(std::min(255, int(c * unsigned(f)) >> 8)); };

    for (size_t i = 0; i < image.size(); i++)
    {
      uint32_t pixel = image[i] & 0xFFFFFF;
      const uint16_t pen = m_textPens[i];
      if (pen != TRANSPARENT && !(m_pri[i] & 1))
      {
        const uint8_t low = uint8_t(pen);
        if (shadowEnabled && low >= 0xFC && low <= 0xFE)
        {
          const int *f = shadow[low - 0xFC];
          pixel = scale(pixel >> 16 & 0xFF, f[0]) << 16 | scale(pixel >> 8 & 0xFF, f[1]) << 8 | scale(pixel & 0xFF, f[2]);
        }
        else
          pixel = Pen(pen);
      }
      if (fadeEnabled)
      {
        if (fadeWhite)
        {
          // (blacks must be able to scale up)
          if (!(pixel & 0xFF0000)) pixel += fadeRAdd;
          if (!(pixel & 0x00FF00)) pixel += fadeGAdd;
          if (!(pixel & 0x0000FF)) pixel += fadeBAdd;
        }
        pixel = scale(pixel >> 16 & 0xFF, mixer.fadeR) << 16 | scale(pixel >> 8 & 0xFF, mixer.fadeG) << 8 | scale(pixel & 0xFF, mixer.fadeB);
      }
      image[i] = 0xFF000000u | uint32_t(rlut[pixel >> 16 & 0xFF]) << 16 | uint32_t(glut[pixel >> 8 & 0xFF]) << 8 | blut[pixel & 0xFF];
    }
  }

  /*
   * Super System 22 (MAME's namcos22s_state::screen_update_namcos22s,
   * namcos22s_mix_text_layer, update_mixer). The mixer:
   *
   *  00-02   polygon fade RGB (FFFFFF: off)    0F      polygon alpha colour
   *  05-07   fog RGB                           10      polygon alpha pen
   *  08-0A   background RGB                    11      polygon alpha factor
   *  0D-0E   spot factor (little-endian)       12-13   text alpha pen range
   *  14      text alpha pen mask               15      text alpha factor
   *  16-18   fade RGB                          19      fade factor
   *  1A      fade targets (bit 0: polygons and the background, bit 1: the
   *          text layer and sprites)           1B      text palette base
   *  1F      layers on (bit 0 polygons, 1 sprites, 2 the text layer)
   *  100-3FF gamma tables, red, green, blue
   *
   * The text layer is mixed twice: first under everything (priority 4),
   * then over the polygons and sprites that aren't over it (priority 6).
   */
  namespace
  {
    inline uint32_t BlendRGB(uint32_t a, uint32_t b, int factor)   // a * factor + b * (256 - factor), as rgbaint_t::blend
    {
      const int f2 = 256 - factor;
      const uint32_t r = ((a >> 16 & 0xFF) * unsigned(factor) + (b >> 16 & 0xFF) * unsigned(f2)) >> 8;
      const uint32_t g = ((a >> 8 & 0xFF) * unsigned(factor) + (b >> 8 & 0xFF) * unsigned(f2)) >> 8;
      const uint32_t bl = ((a & 0xFF) * unsigned(factor) + (b & 0xFF) * unsigned(f2)) >> 8;
      return r << 16 | g << 8 | bl;
    }
  }

  int CVideo::SpotLightFactor(const Spot &spot) const
  {
    const int raw = m_mem.mixer[0x0E] << 8 | m_mem.mixer[0x0D];
    return (raw >= 0x100 && !spot.enabled) ? (raw & 0xFF) : -1;
  }

  void CVideo::MixTextSuper(uint32_t *image, int prival, int textPalBase, const Spot &spot)
  {
    const bool spotLight = SpotLightFactor(spot) >= 0;
    const uint8_t *m = m_mem.mixer;
    const uint8_t alphaCheck12 = m[0x12], alphaCheck13 = m[0x13];
    const uint8_t alphaMask = m[0x14] & 0xF;
    const uint8_t alphaFactor = m[0x15];
    const int spotFactorRaw = m[0x0E] << 8 | m[0x0D];
    const int spotFactor = spotFactorRaw < 0x100 ? 0 : spotFactorRaw & 0xFF;
    const int spotPalBase = textPalBase >> 8 & 3;
    const int fadeFactor = m[0x19];
    const bool fadeEnabled = BIT(m[0x1A], 1) && fadeFactor;
    const uint32_t fadeColor = uint32_t(m[0x16]) << 16 | uint32_t(m[0x17]) << 8 | m[0x18];
    for (size_t i = 0; i < m_textPens.size(); i++)
    {
      if (m_pri[i] != prival)
        continue;
      const uint16_t src = m_textPens[i];
      if (spotLight && (src & 0xF0) == 0xF0)
        continue;   // (a spot light level, the polygons' already)
      uint32_t rgb;
      int pen;
      if (spot.enabled)
      {
        pen = spot.ram[(unsigned(src) << 2 | unsigned(spotPalBase)) & 0x3FF] & 0xFF;   // (the high byte isn't the pen: Dirt Dash's HUD has 02xx)
        if (pen < 0x80)
          rgb = Pen(pen | textPalBase);
        else if (prival != 6)
          continue;
        else
          rgb = 0;
      }
      else
      {
        rgb = Pen(src);
        pen = src & 0xFF;   // (the alpha checks see the pen without the palette base)
      }
      if (spot.enabled && pen >= 0x80)
      {
        // the spot's pen is a brightness factor on what's under it
        const int factor = (spotFactor * (pen & 0x7F)) >> 7;
        const int s = 0x100 - factor;
        const uint32_t d = image[i];
        auto ch = [s](uint32_t c) { return uint32_t(std::clamp(int(c * unsigned(s)) >> 8, 0, 255)); };
        rgb = ch(d >> 16 & 0xFF) << 16 | ch(d >> 8 & 0xFF) << 8 | ch(d & 0xFF);
      }
      else
      {
        if (fadeEnabled)
          rgb = BlendRGB(rgb, fadeColor, 0xFF - fadeFactor);
        if (alphaFactor && ((pen & 0xF) == alphaMask || (pen >= alphaCheck12 && pen <= alphaCheck13)))
          rgb = BlendRGB(rgb, image[i], 0xFF - alphaFactor);
      }
      image[i] = rgb;
    }
  }

  void CVideo::DrawFrameSuper(std::vector<uint32_t> &image, uint64_t frame, const Spot &spot,
                              const std::function<void(uint32_t *image, uint8_t *pri, int layers, const uint8_t *spotLight)> &drawScene)
  {
    const uint8_t *m = m_mem.mixer;
    image.resize(size_t(SCREEN_WIDTH) * SCREEN_HEIGHT);
    m_textPens.resize(image.size());
    m_pri.assign(image.size(), 0);

    // the background colour
    uint32_t bg = uint32_t(m[0x08]) << 16 | uint32_t(m[0x09]) << 8 | m[0x0A];
    if (BIT(m[0x1A], 0) && m[0x19])
      bg = BlendRGB(bg, uint32_t(m[0x16]) << 16 | uint32_t(m[0x17]) << 8 | m[0x18], 0xFF - m[0x19]);
    std::fill(image.begin(), image.end(), bg);

    const int layers = m[0x1F];
    const int textPalBase = (m[0x1B] << 8) & 0x7F00;
    if (BIT(unsigned(layers), 2))
    {
      // the text layer, under everything (priority 4 where it's opaque)
      Mixer mixer;
      mixer.textPalBase = textPalBase;
      UpdateRowScroll(SCREEN_HEIGHT, frame);
      DrawTextLayer(m_textPens, mixer);
      for (size_t i = 0; i < m_textPens.size(); i++)
        if (m_textPens[i] != TRANSPARENT)
          m_pri[i] = 4;
      MixTextSuper(image.data(), 4, textPalBase, spot);
    }
    const int spotFactor = SpotLightFactor(spot);
    if (spotFactor >= 0)
    {
      m_spotLight.resize(image.size());
      const bool text = BIT(unsigned(layers), 2);
      for (size_t i = 0; i < m_spotLight.size(); i++)
        m_spotLight[i] = uint8_t(SpotLightDarkening(text ? m_textPens[i] : 0xFFFF, spotFactor));
    }
    if (drawScene)
      drawScene(image.data(), m_pri.data(), layers, spotFactor >= 0 ? m_spotLight.data() : nullptr);
    if (BIT(unsigned(layers), 2))
      MixTextSuper(image.data(), 6, textPalBase, spot);   // (over the polygons and sprites not over it)

    // gamma
    const uint8_t *rlut = &m[0x100], *glut = &m[0x200], *blut = &m[0x300];
    for (uint32_t &p : image)
      p = 0xFF000000u | uint32_t(rlut[p >> 16 & 0xFF]) << 16 | uint32_t(glut[p >> 8 & 0xFF]) << 8 | blut[p & 0xFF];
  }

  void CVideo::BuildGPUFrame(GPUFrame &gpu, uint64_t frame)
  {
    const Mixer mixer = ReadMixer();
    gpu.bgColor = Pen(mixer.bgPalBase | 0xFF);
    gpu.textPens.resize(size_t(SCREEN_WIDTH) * SCREEN_HEIGHT);
    UpdateRowScroll(SCREEN_HEIGHT, frame);
    DrawTextLayer(gpu.textPens, mixer);
    const uint8_t *m = m_mem.mixer;
    gpu.shadowEnabled = BIT(unsigned(mixer.flags), 8);
    for (int i = 0; i < 3; i++)
      for (int c = 0; c < 3; c++)
        gpu.shadow[i][c] = m[0x08 + i * 3 + c];
    gpu.fade[0] = mixer.fadeR;
    gpu.fade[1] = mixer.fadeG;
    gpu.fade[2] = mixer.fadeB;
    gpu.gammaPROMs = m_mem.gammaPROMs;
    gpu.super = false;
  }

  // As DrawFrameSuper and MixTextSuper, for the GPU renderer's mixer shader
  void CVideo::BuildGPUFrameSuper(GPUFrame &gpu, uint64_t frame, const Spot &spot)
  {
    const uint8_t *m = m_mem.mixer;
    gpu.super = true;
    uint32_t bg = uint32_t(m[0x08]) << 16 | uint32_t(m[0x09]) << 8 | m[0x0A];
    if (BIT(m[0x1A], 0) && m[0x19])
      bg = BlendRGB(bg, uint32_t(m[0x16]) << 16 | uint32_t(m[0x17]) << 8 | m[0x18], 0xFF - m[0x19]);
    gpu.bgColor = bg;

    const int textPalBase = (m[0x1B] << 8) & 0x7F00;
    gpu.textPens.resize(size_t(SCREEN_WIDTH) * SCREEN_HEIGHT);
    if (BIT(unsigned(m[0x1F]), 2))
    {
      Mixer mixer;
      mixer.textPalBase = textPalBase;
      UpdateRowScroll(SCREEN_HEIGHT, frame);
      DrawTextLayer(gpu.textPens, mixer);
    }
    else
      std::fill(gpu.textPens.begin(), gpu.textPens.end(), TRANSPARENT);

    gpu.spotEnabled = spot.enabled && spot.ram;
    gpu.spotRAM = spot.ram;
    const int spotFactorRaw = m[0x0E] << 8 | m[0x0D];
    gpu.spotFactor = spotFactorRaw < 0x100 ? 0 : spotFactorRaw & 0xFF;
    gpu.spotPalBase = textPalBase >> 8 & 3;
    gpu.spotLight = SpotLightFactor(spot);
    gpu.textPalBase = textPalBase;
    gpu.alphaCheck12 = m[0x12];
    gpu.alphaCheck13 = m[0x13];
    gpu.alphaMask = m[0x14] & 0xF;
    gpu.textAlphaFactor = m[0x15];
    gpu.textInvFade = BIT(m[0x1A], 1) && m[0x19] ? 0xFF - m[0x19] : 0xFF;
    gpu.fadeColor = uint32_t(m[0x16]) << 16 | uint32_t(m[0x17]) << 8 | m[0x18];
    gpu.gammaPROMs = &m[0x100];
    gpu.shadowEnabled = false;
    gpu.fade[0] = gpu.fade[1] = gpu.fade[2] = 0x100;
  }

  void CVideo::SaveState(CBlockFile *file)
  {
    file->NewBlock("Namco System 22 Video", __FILE__);
    file->Write(m_rowScroll);
    file->Write(m_lastRow);
    file->Write(m_rowScrollFrame);
  }

  void CVideo::LoadState(CBlockFile *file)
  {
    if (file->FindBlock("Namco System 22 Video") != Result::OKAY)
      return;
    file->Read(m_rowScroll);
    file->Read(m_lastRow);
    file->Read(m_rowScrollFrame);
  }
}
