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
 * NamcoSystem21Render.cpp
 *
 * The Namco System 21 renderer. See NamcoSystem21Render.h. The per pixel work
 * follows MAME's (src/mame/namco/namcos21_3d.cpp, namcos21_c67.cpp), as
 * NamcoSystem21Video's software renderer does.
 *
 * Based on original work by Phil Stroffolino, David Haywood and Bryan McPhail
 * in MAME. Portions Copyright (c) Phil Stroffolino, David Haywood and Bryan
 * McPhail, used under the BSD 3-Clause License: see Docs/README.txt.
 */

#include "NamcoSystem21Render.h"
#include "OSD/Logger.h"
#include "Util/BMPFile.h"
#include <algorithm>
#include <cstddef>
#include <memory>
#include <string>

static const char s_imageVertexShader[] = R"glsl(
#version 410 core

out vec2 fsTexCoord;

void main(void)
{
  const vec2 corners[4] = vec2[](vec2(-1.0, -1.0), vec2(1.0, -1.0), vec2(-1.0, 1.0), vec2(1.0, 1.0));
  vec2 p = corners[gl_VertexID % 4];
  gl_Position = vec4(p, 0.0, 1.0);
  fsTexCoord = vec2(p.x * 0.5 + 0.5, 0.5 - p.y * 0.5);  // row 0 of the image is the top
}
)glsl";

// SoftwareRendering: the image, unfiltered
static const char s_imageFragmentShader[] = R"glsl(
#version 410 core

uniform sampler2D tex;

in vec2 fsTexCoord;
out vec4 fragColor;

void main(void)
{
  fragColor = vec4(texture(tex, fsTexCoord).rgb, 1.0);
}
)glsl";

// The polygons: the corners in native pixels (y down), moved half a pixel so
// that the GPU's pixel centres fall where MAME's scan lines sample (its spans
// start at the pixel the edge is in); the depth is the quad's zsort / 65536
static const char s_polyVertexShader[] = R"glsl(
#version 410 core

layout(location = 0) in vec2 inPos;
layout(location = 1) in uvec2 inData;   // pen, zsort

uniform vec2 screenSize;                // 496, 480
uniform vec2 xMap;                      // the 4:3 screen's place in the frame buffer, scale and offset (1, 0 without wide screen)

flat out uvec2 data;

void main(void)
{
  vec2 p = inPos + vec2(0.5);
  float x = (2.0 * p.x / screenSize.x - 1.0) * xMap.x + xMap.y;
  gl_Position = vec4(x, 1.0 - 2.0 * p.y / screenSize.y, float(min(inData.y, 65535u)) / 32768.0 - 1.0, 1.0);
  data = inData;
}
)glsl";

static const char s_polyFragmentShader[] = R"glsl(
#version 410 core

flat in uvec2 data;
out uvec2 fragData;

void main(void)
{
  fragData = data;
}
)glsl";

// The mixing (MAME's screen_update, sprite_mix_callback, mix_layer0_sprites)
static const char s_mixFragmentShader[] = R"glsl(
#version 410 core

uniform usampler2D polys;     // pen, zsort (the output's resolution)
uniform usampler2D sprites;   // the C355 layer (native: pri << 12 | pen, FFFF none)
uniform sampler2D palette;    // 256 x 128
uniform usampler2D lines;     // (Winning Run: 1 x 480, the background pen; the mode | the enable << 8)
uniform ivec2 polyOrigin;     // the viewport's origin (the polygons' frame buffer starts there)
uniform vec2 screenMap;       // from the viewport's x to the 4:3 screen's, both 0 to 1, scale and offset (1, 0 without wide screen)
uniform int mixLayer0;
uniform int enabled;
uniform int winRun;
uniform int driverEyes;    // (Driver's Eyes: sprites 14, the polygons, sprites 15)
uniform uint priTable[16];

in vec2 fsTexCoord;
out vec4 fragColor;

uint MixSprite(uint dest, uint s, uint pri, uint priMask)
{
  if (s == 0xFFFFu || ((s >> 12) & priMask) != pri)
    return dest;
  uint src = (s & 0xFFFu) ^ 0xF00u;
  uint low = src & 0xFFu;
  if (low == 0xFFu)
    return dest == 0xFFu ? ((src & 0xF00u) | 0xFFu) : dest;
  if (low == 0x00u)
    return dest != 0xFFu ? (0x4000u | (dest & 0x1FFFu)) : (src & 0xF00u);
  if (low == 0x01u)
    return dest != 0xFFu ? (0x6000u | (dest & 0x1FFFu)) : ((src & 0xF00u) | 0x01u);
  return 0x1000u | src;
}

// Winning Run's bitmap layer (MAME's namcos21.cpp bitmap_draw): pens 0 and 1
// shadow what's under them, unless that's the background
uint MixBitmap(uint dest, uint b, uint bg)
{
  if (b == 0xFFFFu)
    return dest;
  uint pen = b & 0xFFu, base = b & 0x1F00u;
  if (pen == 0x00u)
    return dest != bg ? (0x4000u | (dest & 0x1FFFu)) : (base & 0xF00u);
  if (pen == 0x01u)
    return dest != bg ? (0x6000u | (dest & 0x1FFFu)) : ((base & 0xF00u) | 0x01u);
  return b;
}

void main(void)
{
  if (enabled == 0)
  {
    fragColor = vec4(0.0, 0.0, 0.0, 1.0);
    return;
  }
  vec2 screenPos = vec2(fsTexCoord.x * screenMap.x + screenMap.y, fsTexCoord.y);
  ivec2 n = clamp(ivec2(screenPos * vec2(496.0, 480.0)), ivec2(0), ivec2(495, 479));
  bool inScreen = screenPos.x >= 0.0 && screenPos.x < 1.0;
  uint s = inScreen ? texelFetch(sprites, n, 0).r : 0xFFFFu;   // (none at the sides of a wide screen)
  uvec2 p = texelFetch(polys, ivec2(gl_FragCoord.xy) - polyOrigin, 0).rg;
  if (winRun != 0)
  {
    uvec2 info = texelFetch(lines, ivec2(0, n.y), 0).rg;
    if ((info.g & 0x100u) == 0u)
    {
      fragColor = vec4(0.0, 0.0, 0.0, 1.0);
      return;
    }
    uint mode = info.g & 7u, bg = info.r;
    uint d = bg;
    if (mode == 5u)
    {
      d = MixBitmap(d, s, bg);
      if (p.r != 0u)
        d = p.r;
    }
    else if (mode == 0u)
      d = MixBitmap(d, s, bg);
    else
    {
      if (p.r != 0u)
        d = p.r;
      d = MixBitmap(d, s, bg);
    }
    d &= 0x7FFFu;
    fragColor = vec4(texelFetch(palette, ivec2(int(d & 255u), int(d >> 8)), 0).rgb, 1.0);
    return;
  }
  uint dest = 0xFFu;
  if (driverEyes != 0)
  {
    dest = MixSprite(dest, s, 14u, 15u);
    if (p.r != 0u)
      dest = p.r;
    dest = MixSprite(dest, s, 15u, 15u) & 0x7FFFu;
    fragColor = vec4(texelFetch(palette, ivec2(int(dest & 255u), int(dest >> 8)), 0).rgb, 1.0);
    return;
  }
  dest = MixSprite(dest, s, 2u, 3u);
  if (p.r != 0u)
    dest = p.r;
  if (mixLayer0 == 0)
    dest = MixSprite(dest, s, 0u, 3u);
  else
  {
    uint src = MixSprite(dest, s, 0u, 3u);
    if (((src & 0x5000u) != 0u && priTable[(src >> 8) & 15u] <= p.g) || src < 0x1000u)
      dest = src;
  }
  dest = MixSprite(dest, s, 3u, 3u) & 0x7FFFu;
  fragColor = vec4(texelFetch(palette, ivec2(int(dest & 255u), int(dest >> 8)), 0).rgb, 1.0);
}
)glsl";

static GLuint CreateTexture(GLint internalFormat, int w, int h, GLenum format, GLenum type)
{
  GLuint t = 0;
  glGenTextures(1, &t);
  glBindTexture(GL_TEXTURE_2D, t);
  glTexImage2D(GL_TEXTURE_2D, 0, internalFormat, w, h, 0, format, type, nullptr);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
  glBindTexture(GL_TEXTURE_2D, 0);
  return t;
}

bool CNamcoSystem21Render::InitGPU()
{
  if (!m_polyShader.LoadShaders(s_polyVertexShader, s_polyFragmentShader))
  {
    ErrorLog("Namco System 21 renderer: unable to compile the polygon shaders.");
    return false;
  }
  m_polyShader.GetUniformLocationMap("screenSize");
  m_polyShader.GetUniformLocationMap("xMap");
  if (!m_mixShader.LoadShaders(s_imageVertexShader, s_mixFragmentShader))
  {
    ErrorLog("Namco System 21 renderer: unable to compile the mixer shaders.");
    return false;
  }
  m_mixShader.GetUniformLocationMap("polyOrigin");
  m_mixShader.GetUniformLocationMap("screenMap");
  m_mixShader.GetUniformLocationMap("mixLayer0");
  m_mixShader.GetUniformLocationMap("enabled");
  m_mixShader.GetUniformLocationMap("winRun");
  m_mixShader.GetUniformLocationMap("driverEyes");
  m_mixShader.EnableShader();
  glUniform1i(m_mixShader.GetUniformLocation("polys"), UNIT_POLYS);
  glUniform1i(m_mixShader.GetUniformLocation("sprites"), UNIT_SPRITES);
  glUniform1i(m_mixShader.GetUniformLocation("palette"), UNIT_PALETTE);
  glUniform1i(m_mixShader.GetUniformLocation("lines"), UNIT_LINES);
  uint16_t table[16];
  NamcoSystem21::SpritePriorityTable(table);
  GLuint utable[16];
  for (int i = 0; i < 16; i++)
    utable[i] = table[i];
  glUniform1uiv(m_mixShader.GetUniformLocation("priTable"), 16, utable);
  m_mixShader.DisableShader();

  glGenVertexArrays(1, &m_polyVAO);
  glGenBuffers(1, &m_polyVBO);
  glBindVertexArray(m_polyVAO);
  glBindBuffer(GL_ARRAY_BUFFER, m_polyVBO);
  glEnableVertexAttribArray(0);
  glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, sizeof(Vertex), (const void *) offsetof(Vertex, x));
  glEnableVertexAttribArray(1);
  glVertexAttribIPointer(1, 2, GL_UNSIGNED_INT, sizeof(Vertex), (const void *) offsetof(Vertex, pen));
  glBindVertexArray(0);
  glBindBuffer(GL_ARRAY_BUFFER, 0);

  // the polygons' frame buffer: the window's width, for wide screen
  m_polyTarget = CreateTexture(GL_RG16UI, int(m_totalXPixels), int(m_yPixels), GL_RG_INTEGER, GL_UNSIGNED_SHORT);
  glGenRenderbuffers(1, &m_polyDepth);
  glBindRenderbuffer(GL_RENDERBUFFER, m_polyDepth);
  glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH_COMPONENT32F, GLsizei(m_totalXPixels), GLsizei(m_yPixels));
  glBindRenderbuffer(GL_RENDERBUFFER, 0);
  glGenFramebuffers(1, &m_polyFBO);
  glBindFramebuffer(GL_FRAMEBUFFER, m_polyFBO);
  glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, m_polyTarget, 0);
  glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, m_polyDepth);
  const GLenum status = glCheckFramebufferStatus(GL_FRAMEBUFFER);
  glBindFramebuffer(GL_FRAMEBUFFER, 0);
  if (status != GL_FRAMEBUFFER_COMPLETE)
  {
    ErrorLog("Namco System 21 renderer: the polygons' frame buffer is incomplete (%X).", unsigned(status));
    return false;
  }

  m_spriteTexture = CreateTexture(GL_R16UI, NamcoSystem21::SCREEN_WIDTH, NamcoSystem21::SCREEN_HEIGHT, GL_RED_INTEGER, GL_UNSIGNED_SHORT);
  m_paletteTexture = CreateTexture(GL_RGBA8, 256, NamcoSystem21::NUM_PENS / 256, GL_BGRA, GL_UNSIGNED_INT_8_8_8_8_REV);
  m_lineTexture = CreateTexture(GL_RG16UI, 1, NamcoSystem21::SCREEN_HEIGHT, GL_RG_INTEGER, GL_UNSIGNED_SHORT);
  return true;
}

void CNamcoSystem21Render::DrawGPUFrame(const VideoFrame &frame)
{
  // where the 4:3 screen is in the area drawn
  const float screenX = float(int(m_xOffset) - m_wideX);
  const float screenW = float(m_xPixels);
  const float wideW = float(m_wideW);

  // the polygons
  m_vertices.clear();
  if (frame.quads)
  {
    m_vertices.reserve(frame.quads->size() * 6);
    for (const NamcoSystem21::Quad &q: *frame.quads)
    {
      static const int order[6] = { 0, 1, 2, 2, 3, 0 };   // (MAME: the triangles 0 1 2 and 2 3 0)
      for (int i: order)
        m_vertices.push_back({ float(q.x[i]), float(q.y[i]), q.pen, q.zsort });
    }
  }
  glBindFramebuffer(GL_FRAMEBUFFER, m_polyFBO);
  glViewport(0, 0, GLsizei(m_wideW), GLsizei(m_yPixels));
  const GLuint clearData[4] = { 0, NamcoSystem21::Z_CLEAR, 0, 0 };
  glClearBufferuiv(GL_COLOR, 0, clearData);
  glDepthMask(GL_TRUE);
  glClearDepth(double(NamcoSystem21::Z_CLEAR) / 65536.0);   // (MAME's clear value: a quad that far isn't drawn)
  glClear(GL_DEPTH_BUFFER_BIT);
  if (!m_vertices.empty())
  {
    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_LESS);
    m_polyShader.EnableShader();
    glUniform2f(m_polyShader.uniformLocMap["screenSize"], float(NamcoSystem21::SCREEN_WIDTH), float(NamcoSystem21::SCREEN_HEIGHT));
    glUniform2f(m_polyShader.uniformLocMap["xMap"], screenW / wideW, (2.0f * screenX + screenW) / wideW - 1.0f);
    glBindVertexArray(m_polyVAO);
    glBindBuffer(GL_ARRAY_BUFFER, m_polyVBO);
    glBufferData(GL_ARRAY_BUFFER, GLsizeiptr(m_vertices.size() * sizeof(Vertex)), m_vertices.data(), GL_STREAM_DRAW);
    glDrawArrays(GL_TRIANGLES, 0, GLsizei(m_vertices.size()));
    glBindBuffer(GL_ARRAY_BUFFER, 0);
    glBindVertexArray(0);
    m_polyShader.DisableShader();
    glDisable(GL_DEPTH_TEST);
  }
  glDepthMask(GL_FALSE);
  glBindFramebuffer(GL_FRAMEBUFFER, m_aaTarget);

  // the sprites and the palette
  glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
  glPixelStorei(GL_UNPACK_ALIGNMENT, 2);
  glActiveTexture(GL_TEXTURE0 + UNIT_SPRITES);
  glBindTexture(GL_TEXTURE_2D, m_spriteTexture);
  if (frame.spriteLayer)
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, NamcoSystem21::SCREEN_WIDTH, NamcoSystem21::SCREEN_HEIGHT, GL_RED_INTEGER, GL_UNSIGNED_SHORT, frame.spriteLayer);
  if (frame.winRun && frame.lineInfo)
  {
    glActiveTexture(GL_TEXTURE0 + UNIT_LINES);
    glBindTexture(GL_TEXTURE_2D, m_lineTexture);
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 1, NamcoSystem21::SCREEN_HEIGHT, GL_RG_INTEGER, GL_UNSIGNED_SHORT, frame.lineInfo);
  }
  glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
  glActiveTexture(GL_TEXTURE0 + UNIT_PALETTE);
  glBindTexture(GL_TEXTURE_2D, m_paletteTexture);
  if (frame.palette)
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 256, NamcoSystem21::NUM_PENS / 256, GL_BGRA, GL_UNSIGNED_INT_8_8_8_8_REV, frame.palette);
  glActiveTexture(GL_TEXTURE0 + UNIT_POLYS);
  glBindTexture(GL_TEXTURE_2D, m_polyTarget);

  // the mixing, into the viewport
  glViewport(GLint(m_wideX), GLint(m_yOffset), GLsizei(m_wideW), GLsizei(m_yPixels));
  m_mixShader.EnableShader();
  glUniform2i(m_mixShader.uniformLocMap["polyOrigin"], GLint(m_wideX), GLint(m_yOffset));
  glUniform2f(m_mixShader.uniformLocMap["screenMap"], wideW / screenW, -screenX / screenW);
  glUniform1i(m_mixShader.uniformLocMap["mixLayer0"], (frame.pri1 == 0 || frame.pri1 == 2) ? 0 : 1);
  glUniform1i(m_mixShader.uniformLocMap["enabled"], frame.enabled ? 1 : 0);
  glUniform1i(m_mixShader.uniformLocMap["winRun"], frame.winRun ? 1 : 0);
  glUniform1i(m_mixShader.uniformLocMap["driverEyes"], frame.driverEyes ? 1 : 0);
  glBindVertexArray(m_imageVAO);
  glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
  glBindVertexArray(0);
  m_mixShader.DisableShader();
  for (int unit: { UNIT_POLYS, UNIT_SPRITES, UNIT_PALETTE, UNIT_LINES })
  {
    glActiveTexture(GL_TEXTURE0 + unit);
    glBindTexture(GL_TEXTURE_2D, 0);
  }
  glActiveTexture(GL_TEXTURE0);
}

void CNamcoSystem21Render::DrawSoftwareImage(const VideoFrame &frame)
{
  const unsigned w = NamcoSystem21::SCREEN_WIDTH, h = NamcoSystem21::SCREEN_HEIGHT;
  if (!frame.softwareImage || frame.softwareImage->size() < size_t(w) * h)
    return;
  glViewport(GLint(m_xOffset), GLint(m_yOffset), GLsizei(m_xPixels), GLsizei(m_yPixels));
  glActiveTexture(GL_TEXTURE0);
  glBindTexture(GL_TEXTURE_2D, m_softwareTexture);
  glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
  glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, w, h, GL_BGRA, GL_UNSIGNED_INT_8_8_8_8_REV, frame.softwareImage->data());
  m_imageShader.EnableShader();
  glUniform1i(m_imageShader.uniformLocMap["tex"], 0);
  glBindVertexArray(m_imageVAO);
  glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
  glBindVertexArray(0);
  m_imageShader.DisableShader();
  glBindTexture(GL_TEXTURE_2D, 0);
}

void CNamcoSystem21Render::DrawFrame(const VideoFrame &frame)
{
  if (!m_ready)
    return;

  glBindFramebuffer(GL_FRAMEBUFFER, m_aaTarget);

  GLboolean scissorEnabled = glIsEnabled(GL_SCISSOR_TEST);
  GLint scissorBox[4];
  glGetIntegerv(GL_SCISSOR_BOX, scissorBox);

  glDisable(GL_SCISSOR_TEST);
  glDisable(GL_DEPTH_TEST);
  glDisable(GL_CULL_FACE);
  glDisable(GL_BLEND);
  glDepthMask(GL_FALSE);
  glViewport(0, 0, m_totalXPixels, m_totalYPixels);
  glClearColor(0.0f, 0.0f, 0.0f, 0.0f);
  glClear(GL_COLOR_BUFFER_BIT);

  // the area drawn: with wide screen (the GPU renderer) the whole width
  const bool wide = m_wideScreen && frame.valid && !frame.softwareImage && m_gpuReady;
  m_wideX = wide ? 0 : int(m_xOffset);
  m_wideW = wide ? int(m_totalXPixels) : int(m_xPixels);

  if (frame.valid)
  {
    if (frame.softwareImage)
      DrawSoftwareImage(frame);
    else if (m_gpuReady)
      DrawGPUFrame(frame);
  }

  if (!m_dumpFile.empty())
  {
    // the viewable area (with wide screen, the whole width)
    const unsigned dumpW = unsigned(m_wideW);
    std::shared_ptr<uint8_t> pixels(new uint8_t[size_t(dumpW) * m_yPixels * 4], std::default_delete<uint8_t[]>());
    glReadPixels(m_wideX, m_yOffset, dumpW, m_yPixels, GL_RGBA, GL_UNSIGNED_BYTE, pixels.get());
    Util::WriteSurfaceToBMP<Util::RGBA8>(m_dumpFile, pixels.get(), dumpW, m_yPixels, true);
    m_dumpFile.clear();
  }

  // Leave the state as the OSD layer expects it
  glViewport(0, 0, m_totalXPixels, m_totalYPixels);
  glScissor(scissorBox[0], scissorBox[1], scissorBox[2], scissorBox[3]);
  if (scissorEnabled)
    glEnable(GL_SCISSOR_TEST);
  else
    glDisable(GL_SCISSOR_TEST);
  glDepthMask(GL_TRUE);

  if (m_aaTarget)
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
}

Result CNamcoSystem21Render::Init(unsigned xOffset, unsigned yOffset, unsigned xRes, unsigned yRes, unsigned totalXRes, unsigned totalYRes, unsigned aaTarget, UpscaleMode upscaleMode)
{
  (void) upscaleMode;
  m_xPixels = xRes;
  m_yPixels = yRes;
  m_xOffset = xOffset;
  m_yOffset = yOffset;
  m_totalXPixels = totalXRes;
  m_totalYPixels = totalYRes;
  m_aaTarget = aaTarget;

  glGenVertexArrays(1, &m_imageVAO);
  if (!m_imageShader.LoadShaders(s_imageVertexShader, s_imageFragmentShader))
  {
    ErrorLog("Namco System 21 renderer: unable to compile the image shaders.");
    return Result::FAIL;
  }
  m_imageShader.GetUniformLocationMap("tex");
  m_softwareTexture = CreateTexture(GL_RGBA8, NamcoSystem21::SCREEN_WIDTH, NamcoSystem21::SCREEN_HEIGHT, GL_BGRA, GL_UNSIGNED_INT_8_8_8_8_REV);
  m_gpuReady = InitGPU();   // (without it the software renderer still works)
  if (!m_gpuReady)
    ErrorLog("Namco System 21 renderer: the GPU renderer is unavailable; set SoftwareRendering.");
  m_ready = true;
  return Result::OKAY;
}

CNamcoSystem21Render::~CNamcoSystem21Render()
{
  for (GLuint t: { m_softwareTexture, m_polyTarget, m_spriteTexture, m_paletteTexture, m_lineTexture })
    if (t)
      glDeleteTextures(1, &t);
  if (m_polyDepth)
    glDeleteRenderbuffers(1, &m_polyDepth);
  if (m_polyVBO)
    glDeleteBuffers(1, &m_polyVBO);
  if (m_polyFBO)
    glDeleteFramebuffers(1, &m_polyFBO);
  if (m_polyVAO)
    glDeleteVertexArrays(1, &m_polyVAO);
  if (m_imageVAO)
    glDeleteVertexArrays(1, &m_imageVAO);
}
