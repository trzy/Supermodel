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
 * NamcoSystem23Render.cpp
 *
 * The Namco System 23 renderer. See NamcoSystem23Render.h.
 *
 * Based on original work by R. Belmont, Ryan Holtz, Phil Stroffolino and
 * Olivier Galibert in MAME. Portions Copyright (c) R. Belmont, Ryan Holtz,
 * Phil Stroffolino and Olivier Galibert, used under the BSD 3-Clause License:
 * see Docs/README.txt.
 *
 * The fragment shader follows CNamcoSystem23Poly::DrawSpan (MAME's
 * namcos23_renderer::render_scanline), in the same integer arithmetic.
 */

#include "NamcoSystem23Render.h"
#include "OSD/Logger.h"
#include "Util/BMPFile.h"
#include <algorithm>
#include <cstddef>
#include <memory>
#include <vector>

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

// The software image (opaque), or the text layer (its alpha)
static const char s_imageFragmentShader[] = R"glsl(
#version 410 core

uniform sampler2D tex;
uniform bool useAlpha;

in vec2 fsTexCoord;
out vec4 fragColor;

void main(void)
{
  vec4 c = texture(tex, fsTexCoord);
  fragColor = vec4(c.rgb, useAlpha ? c.a : 1.0);
}
)glsl";

// The C404's gamma: the picture drawn (copied to a texture, from the
// viewport's corner) through the table
static const char s_gammaFragmentShader[] = R"glsl(
#version 410 core

uniform sampler2D picture;
uniform sampler2D table;      // 256 x 1: the red, green and blue tables
uniform ivec2 origin;         // the viewport's corner in the frame buffer

out vec4 fragColor;

void main(void)
{
  ivec3 i = ivec3(texelFetch(picture, ivec2(gl_FragCoord.xy) - origin, 0).rgb * 255.0 + 0.5);
  fragColor = vec4(texelFetch(table, ivec2(i.r, 0), 0).r, texelFetch(table, ivec2(i.g, 0), 0).g, texelFetch(table, ivec2(i.b, 0), 0).b, 1.0);
}
)glsl";

/*
 * The polygons: triangles that cover them, in native screen coordinates. The
 * fragment shader works out the native position it's at, where the scan line
 * there crosses the polygon's left and right edges, and the values between
 * them, and does the perspective division itself (as the software rasterizer;
 * at a higher resolution than 640x480 there are scan lines in between).
 */

static const char s_polyVertexShader[] = R"glsl(
#version 410 core

layout(location = 0) in vec2  inPos;      // native x, y (y down)
layout(location = 1) in vec3  inBase;     // u, v, intensity at the first corner
layout(location = 2) in vec4  inClip;     // viewport x1, y1, x2, y2 (native; x2, y2 out)
layout(location = 3) in uvec4 inData;     // colour set up (CNamcoSystem23Poly::EmitGPU)
layout(location = 4) in uvec2 inCorners;  // the polygon's first corner, and how many

uniform vec2 xMap;   // the 4:3 area's x in the viewport drawn: scale, offset (1, 0 without wide screen)

flat out vec3  fsBase;
flat out vec4  fsClip;
flat out uvec4 fsData;
flat out uvec2 fsCorners;

void main(void)
{
  // the depth: its place in the drawing order, for System 22.5's sprites
  float place = 1.0 - float(inCorners.x + 1u) / 1048576.0;
  gl_Position = vec4((inPos.x / 320.0 - 1.0) * xMap.x + xMap.y, 1.0 - inPos.y / 240.0, place * 2.0 - 1.0, 1.0);
  fsBase = inBase;
  fsClip = inClip;
  fsData = inData;
  fsCorners = inCorners;
}
)glsl";

static const char s_polyFragmentShader[] = R"glsl(
#version 410 core

uniform usampler2D textile;   // 4096 bytes a row
uniform usampler2D tilemap;   // 2048 a row: tile address | attributes << 29
uniform usampler2D pens;      // 256 a row: 0xRRGGBB
uniform usampler2D stencil;   // 512 a row
uniform sampler2D  corners;   // 1024 a row, two a corner: (x, y), (1/z, u, v, intensity: - base, over z)
uniform uint textileSize;
uniform uint tileIdMask;
uniform vec4 area;            // the frame buffer's x, y, width, height of the 640 x 480 picture
uniform bool nativeChecker;   // the half blend's checkerboard: on the native pixels, else on the output's

flat in vec3  fsBase;
flat in vec4  fsClip;
flat in uvec4 fsData;
flat in uvec2 fsCorners;

layout(location = 0, index = 0) out vec4 fragColor;
layout(location = 0, index = 1) out vec4 fragAlpha;   // how much of it (the fog's part blends too, so it can't be in the colour)

uint Fetch(usampler2D s, uint index, uint shift)
{
  return texelFetch(s, ivec2(int(index & ((1u << shift) - 1u)), int(index >> shift)), 0).r;
}

vec4 Corner(uint corner, uint texel)
{
  uint index = 2u * (fsCorners.x + corner) + texel;
  return texelFetch(corners, ivec2(int(index & 1023u), int(index >> 10)), 0);
}

// The values at the native position n: where its scan line crosses the polygon's
// left and right edges (linear along each edge), then linear between them
//
// OpenGL decides which pixels a convex polygon covers, so the position is kept
// within it, edges included: a pixel's centre can be exactly on an edge (at 4K
// there are 4.5 pixels a line). The triangles of one that isn't convex are the
// rectangle around it, and what's outside the spans is left out here: a scan
// line on its bottom edge isn't in it.
vec4 SpanValues(vec2 n)
{
  bool notConvex = (fsData.x & (1u << 29)) != 0u;
  if (!notConvex)
  {
    float top = Corner(0u, 0u).y;
    float bottom = top;
    for (uint i = 1u; i < fsCorners.y; i++)
    {
      float y = Corner(i, 0u).y;
      top = min(top, y);
      bottom = max(bottom, y);
    }
    n.y = clamp(n.y, top, bottom);
  }

  float left = 1e30;
  float right = -1e30;
  vec4 pLeft = vec4(0.0);
  vec4 pRight = vec4(0.0);

  uint last = fsCorners.y - 1u;
  vec2 a = Corner(last, 0u).xy;
  vec4 pa = Corner(last, 1u);
  for (uint i = 0u; i < fsCorners.y; i++)
  {
    vec2 b = Corner(i, 0u).xy;
    vec4 pb = Corner(i, 1u);
    float upper = min(a.y, b.y);
    float lower = max(a.y, b.y);
    if (upper < lower && n.y >= upper && (n.y < lower || (!notConvex && n.y == lower)))
    {
      float t = (n.y - a.y) / (b.y - a.y);
      float x = a.x + t * (b.x - a.x);
      vec4 p = pa + t * (pb - pa);
      if (x < left) { left = x; pLeft = p; }
      if (x > right) { right = x; pRight = p; }
    }
    a = b;
    pa = pb;
  }

  if (left > right || (notConvex && (n.x < left || n.x >= right)))
    discard;
  return (right > left) ? pLeft + clamp((n.x - left) / (right - left), 0.0, 1.0) * (pRight - pLeft) : pLeft;
}

void main(void)
{
  // the native pixel (y down), for the viewport's clip
  vec2 n = (gl_FragCoord.xy - area.xy) * vec2(640.0, 480.0) / area.zw;
  n.y = 480.0 - n.y;
  if (n.x < fsClip.x || n.x >= fsClip.z || n.y < fsClip.y || n.y >= fsClip.w)
    discard;

  vec4 p = SpanValues(n);
  float ooz = 1.0 / p.x;
  uint tx = uint(int(fsBase.x + p.y * ooz));
  uint ty = uint(int(fsBase.y + p.z * ooz));
  uint d0 = fsData.x;

  // the stencil (C412 SRAM): a clear bit is a hole
  if ((d0 & (1u << 25)) != 0u)
  {
    uint bit = (tx & 15u) ^ 15u;
    uint offs = ((ty << 6) | (tx >> 4)) & 0x1FFFFu;
    if (((Fetch(stencil, offs, 9u) >> bit) & 1u) == 0u)
      discard;
  }

  // texture_lookup
  ty += ((d0 >> 20) & 31u) << 12;
  uint tileId = ((tx >> 4) & 0xFFu) | ((ty << 4) & tileIdMask);
  uint tile = Fetch(tilemap, tileId, 11u);
  uint attr = tile >> 29;
  if ((attr & 1u) != 0u) ty = ~ty;
  if ((attr & 2u) != 0u) tx = ~tx;
  if ((attr & 4u) != 0u) { uint t = tx; tx = ty; ty = t; }
  uint texAddr = (tile & 0x1FFFFFFFu) | ((ty << 4) & 0xF0u) | (tx & 0x0Fu);
  uint pen = (texAddr < textileSize) ? Fetch(textile, texAddr, 12u) : 0xFFu;

  // the colour mode: 8, 4 or 2 bits a pixel
  uint palBase = d0 & 0x7FFFu;
  uint cmode = (d0 >> 16) & 7u;
  uint penMask = 0xFFu, penShift = 0u;
  if ((cmode & 4u) != 0u)
  {
    palBase += 0xECu;
    penMask = 0x03u;
    penShift = 2u * (~cmode & 3u);
  }
  else if ((cmode & 2u) != 0u)
  {
    palBase += 0xE0u;
    penMask = 0x0Fu;
    penShift = 4u * (~cmode & 1u);
  }
  uint rgb = Fetch(pens, palBase + ((pen >> penShift) & penMask), 8u);
  ivec3 c = ivec3(int((rgb >> 16) & 0xFFu), int((rgb >> 8) & 0xFFu), int(rgb & 0xFFu));

  // shading (six fractional bits: 0x40 is unity)
  int shade = clamp(int(fsBase.z + p.w * ooz), 0, 255);
  c = min((c * shade) >> 6, ivec3(255));

  // the poly fade
  uint d1 = fsData.y;
  if ((d0 & (1u << 26)) != 0u)
    c = (c * ivec3(int(d1 & 0xFFu), int((d1 >> 8) & 0xFFu), int((d1 >> 16) & 0xFFu))) >> 8;

  // the fog's part. Its colour, and the fade, come as the frame is shown
  int fog = int(fsData.z & 0xFFu);
  vec4 color = (fog != 0) ? vec4(vec3(c * (0xFF - fog)), float(0xFF * (fog + 1))) : vec4(vec3(c * 0x100), 0.0);

  // alpha (the poly alpha; the alpha pen), or the half blend: a checkerboard
  // of the native pixels, the polygon on every other one
  int alpha = int(fsData.w & 0xFFu);
  float a = 1.0;
  if (alpha != 0xFF && ((d0 & (1u << 27)) != 0u || pen == (d1 >> 24)))
    a = float(alpha) / 256.0;
  else if ((d0 & (1u << 28)) != 0u)
  {
    // on the native 640x480 grid, scaled with the resolution (Moire), or on
    // the output's pixels from the picture's top left (Original; at 640x480
    // the same)
    ivec2 c = nativeChecker ? ivec2(floor(n))
                            : ivec2(int(floor(gl_FragCoord.x - area.x)), int(area.w) - 1 - int(floor(gl_FragCoord.y - area.y)));
    if (((c.x ^ c.y) & 1) != 0)
      discard;
  }
  fragColor = color / 65535.0;
  fragAlpha = vec4(a);
}
)glsl";

/*
 * What a frame clears first (NamcoSystem23GPUList::clears), and how the frame
 * buffer is shown: CNamcoSystem23Poly::ShowFrame
 */
static const char s_clearVertexShader[] = R"glsl(
#version 410 core

layout(location = 0) in vec2 inPos;   // native x, y (y down)

uniform vec2 xMap;   // as the polygons'

void main(void)
{
  gl_Position = vec4((inPos.x / 320.0 - 1.0) * xMap.x + xMap.y, 1.0 - inPos.y / 240.0, 0.0, 1.0);
}
)glsl";

static const char s_clearFragmentShader[] = R"glsl(
#version 410 core

uniform vec4 color;

out vec4 fragColor;

void main(void)
{
  fragColor = color;
}
)glsl";

static const char s_showFragmentShader[] = R"glsl(
#version 410 core

uniform sampler2D frame;
uniform ivec3 fogColor;
uniform ivec3 fadeColor;
uniform int fadeFactor;       // 0xFF: no fade

out vec4 fragColor;

void main(void)
{
  ivec4 pixel = ivec4(texelFetch(frame, ivec2(gl_FragCoord.xy), 0) * 65535.0 + 0.5);
  ivec3 c = (pixel.rgb * 0xFF + fogColor * pixel.a) / 0xFF00;
  if (fadeFactor != 0xFF)
    c = (c * fadeFactor + fadeColor * (0x100 - fadeFactor)) >> 8;
  fragColor = vec4(vec3(c) / 255.0, 1.0);
}
)glsl";

/*
 * System 22.5's sprites (see CNamcoSystem23Poly::EmitGPUSprite). They come with
 * the top one first. Each takes the pixels it covers, seen or not, so that none
 * after it shows there (the stencil test), and shows where the polygon already
 * drawn is behind it (the depth test).
 */
static const char s_spriteVertexShader[] = R"glsl(
#version 410 core

layout(location = 0) in vec2  inPos;      // native x, y (y down)
layout(location = 1) in vec2  inTexel;
layout(location = 2) in vec4  inClip;     // x1, y1, x2, y2 (native; x2, y2 out)
layout(location = 3) in uvec4 inData;

uniform vec2 xMap;   // as the polygons'

out vec2 fsTexel;
flat out vec4  fsClip;
flat out uvec4 fsData;

void main(void)
{
  // between the last polygon behind it and the next
  float place = 1.0 - (float(inData.w) + 0.5) / 1048576.0;
  gl_Position = vec4((inPos.x / 320.0 - 1.0) * xMap.x + xMap.y, 1.0 - inPos.y / 240.0, place * 2.0 - 1.0, 1.0);
  fsTexel = inTexel;
  fsClip = inClip;
  fsData = inData;
}
)glsl";

static const char s_spriteFragmentShader[] = R"glsl(
#version 410 core

uniform usampler2D tiles;     // 4096 bytes a row
uniform usampler2D pens;      // 256 a row: 0xRRGGBB
uniform vec4 area;            // the frame buffer's x, y, width, height of the 640 x 480 picture
uniform ivec3 fogColor;
uniform ivec3 fadeColor;
uniform uint overText;        // the sprites to draw: under (0) or over (1) the text layer

in vec2 fsTexel;
flat in vec4  fsClip;
flat in uvec4 fsData;

out vec4 fragColor;

void main(void)
{
  vec2 n = (gl_FragCoord.xy - area.xy) * vec2(640.0, 480.0) / area.zw;
  n.y = 480.0 - n.y;
  if (n.x < fsClip.x || n.x >= fsClip.z || n.y < fsClip.y || n.y >= fsClip.w)
    discard;

  ivec2 texel = clamp(ivec2(fsTexel), ivec2(0), ivec2(31));
  uint index = (fsData.y << 10) | uint(texel.y << 5) | uint(texel.x);
  uint pen = texelFetch(tiles, ivec2(int(index & 4095u), int(index >> 12)), 0).r;
  if (pen == 0xFFu)
    discard;

  uint penIndex = (fsData.x & 0x7FFFu) | pen;
  uint rgb = texelFetch(pens, ivec2(int(penIndex & 0xFFu), int(penIndex >> 8)), 0).r;
  ivec3 c = ivec3(int((rgb >> 16) & 0xFFu), int((rgb >> 8) & 0xFFu), int(rgb & 0xFFu));

  int fog = int(fsData.z & 0xFFu);
  if (fog != 0)
    c = (c * (0xFF - fog) + fogColor * (fog + 1)) >> 8;
  int fade = int(fsData.z >> 24);
  if (fade != 0xFF)
    c = (c * fade + fadeColor * (0x100 - fade)) >> 8;

  int alpha = int((fsData.z >> 8) & 0xFFu);
  float a = 1.0;
  if (alpha != 0xFF && ((fsData.x & (1u << 17)) != 0u || pen >= ((fsData.z >> 16) & 0xFFu)))
    a = float(alpha) / 256.0;

  // (one of the other kind only takes its pixels)
  if (((fsData.x >> 16) & 1u) != overText)
    a = 0.0;
  fragColor = vec4(vec3(c) / 255.0, a);
}
)glsl";

void CNamcoSystem23Render::BeginDraw(bool wide)
{
  m_wideX = wide ? 0 : int(m_xOffset);
  m_wideW = wide ? int(m_totalXPixels) : int(m_xPixels);
  glBindFramebuffer(GL_FRAMEBUFFER, m_target);
  m_scissorEnabled = glIsEnabled(GL_SCISSOR_TEST);
  glGetIntegerv(GL_SCISSOR_BOX, m_scissorBox);
  glDisable(GL_SCISSOR_TEST);
  glDisable(GL_DEPTH_TEST);
  glDisable(GL_CULL_FACE);
  glDisable(GL_BLEND);
  glDepthMask(GL_FALSE);
  glViewport(0, 0, m_totalXPixels, m_totalYPixels);
  glClearColor(0.0f, 0.0f, 0.0f, 0.0f);
  glClearDepth(1.0);
  glClearStencil(0);
  glClear(GL_COLOR_BUFFER_BIT);
  glViewport(GLint(m_xOffset), GLint(m_yOffset), GLsizei(m_xPixels), GLsizei(m_yPixels));
}

void CNamcoSystem23Render::EndDraw()
{
  glDisable(GL_BLEND);
  if (!m_dumpFile.empty())
  {
    // the viewable area (with wide screen, the whole width)
    const unsigned dumpW = unsigned(m_wideW);
    std::shared_ptr<uint8_t> pixels(new uint8_t[size_t(dumpW) * m_yPixels * 4], std::default_delete<uint8_t[]>());
    glReadPixels(m_wideX, m_yOffset, dumpW, m_yPixels, GL_RGBA, GL_UNSIGNED_BYTE, pixels.get());
    Util::WriteSurfaceToBMP<Util::RGBA8>(m_dumpFile, pixels.get(), dumpW, m_yPixels, true);
    m_dumpFile.clear();
  }

  if (m_target != m_aaTarget)
  {
    glBindFramebuffer(GL_READ_FRAMEBUFFER, m_target);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, m_aaTarget);
    glBlitFramebuffer(0, 0, m_totalXPixels, m_totalYPixels, 0, 0, m_totalXPixels, m_totalYPixels, GL_COLOR_BUFFER_BIT, GL_NEAREST);
    glBindFramebuffer(GL_FRAMEBUFFER, m_aaTarget);
  }

  // Leave the state as the OSD layer expects it
  glViewport(0, 0, m_totalXPixels, m_totalYPixels);
  glScissor(m_scissorBox[0], m_scissorBox[1], m_scissorBox[2], m_scissorBox[3]);
  if (m_scissorEnabled)
    glEnable(GL_SCISSOR_TEST);
  else
    glDisable(GL_SCISSOR_TEST);
  glDepthMask(GL_TRUE);
  if (m_aaTarget)
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
}

// The 640 x 480 image (0xAARRGGBB) over the picture area, unfiltered: opaque,
// or blended by its alpha
void CNamcoSystem23Render::DrawImage(const uint32_t *image, bool blend)
{
  glActiveTexture(GL_TEXTURE0);
  glBindTexture(GL_TEXTURE_2D, m_texture);
  glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
  glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
  glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, WIDTH, HEIGHT, GL_BGRA, GL_UNSIGNED_INT_8_8_8_8_REV, image);
  if (blend)
  {
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
  }
  else
    glDisable(GL_BLEND);
  m_imageShader.EnableShader();
  glUniform1i(m_imageShader.uniformLocMap["tex"], 0);
  glUniform1i(m_imageShader.uniformLocMap["useAlpha"], blend ? 1 : 0);
  glBindVertexArray(m_imageVAO);
  glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
  glBindVertexArray(0);
  m_imageShader.DisableShader();
  glBindTexture(GL_TEXTURE_2D, 0);
}

void CNamcoSystem23Render::DrawFrame(const uint32_t *image)
{
  if (!m_ready)
    return;
  m_target = m_aaTarget;
  BeginDraw(false);
  if (image)
    DrawImage(image, false);
  EndDraw();
}

void CNamcoSystem23Render::DrawFrame(const GPUFrame &frame)
{
  if (!m_ready)
    return;
  if (!m_gpuTried)
  {
    m_gpuTried = true;
    m_gpuReady = InitGPU();
  }
  const bool ready = m_gpuReady && frame.polygons && InitScene();
  const bool sprites = ready && frame.spriteROM && InitSprites(frame);
  const bool drawn = m_frameDrawn && m_frameNumber == frame.number;
  if (!drawn)
    m_frame ^= 1;
  m_target = ready ? m_sceneFBO[m_frame] : m_aaTarget;
  BeginDraw(m_wideScreen && ready);
  if (!ready)
  {
    EndDraw();
    return;
  }
  if (!drawn)
    DrawPolygons(frame);
  m_frameDrawn = true;
  m_frameNumber = frame.number;
  ShowFrame(*frame.polygons);

  if (sprites)
    DrawSprites(*frame.polygons, false);
  // the text layer, but for where what is seen goes over it
  if (frame.textLayer)
  {
    glEnable(GL_STENCIL_TEST);
    glStencilMask(0);
    glStencilFunc(GL_EQUAL, 0, STENCIL_OVER_TEXT);
    DrawImage(frame.textLayer, true);
    glDisable(GL_STENCIL_TEST);
    glStencilMask(0xFF);
  }
  if (sprites)
    DrawSprites(*frame.polygons, true);
  if (frame.gamma)
    ApplyGamma(frame.gamma);
  EndDraw();
}

// Where a native x is in the viewport drawn. With wide screen that is the whole
// width, and the 4:3 area is m_xOffset - m_wideX into it, m_xPixels wide
void CNamcoSystem23Render::SetXMap(GLint location) const
{
  const float x43 = float(int(m_xOffset) - m_wideX);
  glUniform2f(location, float(m_xPixels) / float(m_wideW), (2.0f * x43 + float(m_xPixels)) / float(m_wideW) - 1.0f);
}

// Clears the parts of the frame buffer that the frame does: to the background's
// colour, under the text layer
void CNamcoSystem23Render::ClearFrame(const NamcoSystem23GPUList &list)
{
  // (0xRR00 and so on, 1.0 for 0xFFFF)
  const float r = float((list.bgColor >> 8) & 0xFF00) / 65535.0f;
  const float g = float(list.bgColor & 0xFF00) / 65535.0f;
  const float b = float((list.bgColor << 8) & 0xFF00) / 65535.0f;

  glStencilMask(0xFF);
  glDepthMask(GL_TRUE);
  glClear(GL_DEPTH_BUFFER_BIT);
  if (list.clearAll)
  {
    glClearColor(r, g, b, 0.0f);
    glClear(GL_COLOR_BUFFER_BIT | GL_STENCIL_BUFFER_BIT);
    return;
  }
  if (list.clears.empty())
    return;

  glBindBuffer(GL_ARRAY_BUFFER, m_clearVBO);
  glBufferData(GL_ARRAY_BUFFER, GLsizeiptr(list.clears.size() * sizeof(float)), list.clears.data(), GL_STREAM_DRAW);
  glBindBuffer(GL_ARRAY_BUFFER, 0);
  glDisable(GL_BLEND);
  glDisable(GL_DEPTH_TEST);
  glEnable(GL_STENCIL_TEST);
  glStencilFunc(GL_ALWAYS, 0, 0xFF);
  glStencilOp(GL_KEEP, GL_KEEP, GL_REPLACE);
  m_clearShader.EnableShader();
  glUniform4f(m_clearShader.uniformLocMap["color"], r, g, b, 0.0f);
  SetXMap(m_clearShader.uniformLocMap["xMap"]);
  glBindVertexArray(m_clearVAO);
  glDrawArrays(GL_TRIANGLES, 0, GLsizei(list.clears.size() / 2));
  glBindVertexArray(0);
  m_clearShader.DisableShader();
  glDisable(GL_STENCIL_TEST);
}

// The frame buffer, with the fog's colour and the fade, into the picture
void CNamcoSystem23Render::ShowFrame(const NamcoSystem23GPUList &list)
{
  auto setColor = [this](const char *name, uint32_t rgb)
  {
    glUniform3i(m_showShader.uniformLocMap[name], GLint((rgb >> 16) & 0xFF), GLint((rgb >> 8) & 0xFF), GLint(rgb & 0xFF));
  };

  glBindFramebuffer(GL_FRAMEBUFFER, m_target);
  glViewport(GLint(m_wideX), GLint(m_yOffset), GLsizei(m_wideW), GLsizei(m_yPixels));
  glDisable(GL_BLEND);
  glActiveTexture(GL_TEXTURE0);
  glBindTexture(GL_TEXTURE_2D, m_polyColor[m_frame]);
  m_showShader.EnableShader();
  glUniform1i(m_showShader.uniformLocMap["frame"], 0);
  setColor("fogColor", list.fogColor);
  setColor("fadeColor", list.fadeColor);
  glUniform1i(m_showShader.uniformLocMap["fadeFactor"], list.fadeFactor);
  glBindVertexArray(m_imageVAO);
  glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
  glBindVertexArray(0);
  m_showShader.DisableShader();
  glBindTexture(GL_TEXTURE_2D, 0);
  glViewport(GLint(m_xOffset), GLint(m_yOffset), GLsizei(m_xPixels), GLsizei(m_yPixels));
}

// The frame's polygons, into its frame buffer
void CNamcoSystem23Render::DrawPolygons(const GPUFrame &frame)
{
  glBindFramebuffer(GL_FRAMEBUFFER, m_polyFBO[m_frame]);
  glViewport(GLint(m_wideX), GLint(m_yOffset), GLsizei(m_wideW), GLsizei(m_yPixels));
  ClearFrame(*frame.polygons);
  if (frame.spriteROM)
  {
    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_ALWAYS);
  }

  // the board's memory: the ROMs once, the pens and the stencil each frame
  glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
  glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
  if (frame.textile && (frame.textile != m_textileSource || frame.textileSize != m_textileSize))
  {
    m_textileSource = frame.textile;
    m_textileSize = frame.textileSize;
    const GLsizei rows = GLsizei((frame.textileSize + 4095) / 4096);
    std::vector<uint8_t> padded(size_t(rows) * 4096, 0xFF);
    std::copy(frame.textile, frame.textile + frame.textileSize, padded.begin());
    glActiveTexture(GL_TEXTURE0 + UNIT_TEXTILE);
    glBindTexture(GL_TEXTURE_2D, m_textile);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_R8UI, 4096, rows, 0, GL_RED_INTEGER, GL_UNSIGNED_BYTE, padded.data());
  }
  if (frame.tilemap && frame.tilemap != m_tilemapSource)
  {
    m_tilemapSource = frame.tilemap;
    const GLsizei rows = GLsizei((frame.tilemap->size() + 2047) / 2048);
    std::vector<uint32_t> padded(size_t(rows) * 2048, 0);
    std::copy(frame.tilemap->begin(), frame.tilemap->end(), padded.begin());
    glActiveTexture(GL_TEXTURE0 + UNIT_TILEMAP);
    glBindTexture(GL_TEXTURE_2D, m_tilemap);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_R32UI, 2048, rows, 0, GL_RED_INTEGER, GL_UNSIGNED_INT, padded.data());
  }
  glActiveTexture(GL_TEXTURE0 + UNIT_PENS);
  glBindTexture(GL_TEXTURE_2D, m_pens);
  glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 256, 0x8000 / 256, GL_RED_INTEGER, GL_UNSIGNED_INT, frame.pens);
  glActiveTexture(GL_TEXTURE0 + UNIT_STENCIL);
  glBindTexture(GL_TEXTURE_2D, m_stencil);
  glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 512, 0x20000 / 512, GL_RED_INTEGER, GL_UNSIGNED_SHORT, frame.stencil);
  glActiveTexture(GL_TEXTURE0 + UNIT_TEXTILE);
  glBindTexture(GL_TEXTURE_2D, m_textile);
  glActiveTexture(GL_TEXTURE0 + UNIT_TILEMAP);
  glBindTexture(GL_TEXTURE_2D, m_tilemap);

  // the polygons, in order (blending keeps the order of the primitives)
  if (!frame.polygons->vertices.empty())
  {
    const std::vector<NamcoSystem23GPUVertex> &vertices = frame.polygons->vertices;
    // (whole rows: the list grows to the end of its last one)
    m_cornerRows.assign(frame.polygons->corners.begin(), frame.polygons->corners.end());
    const size_t rows = (m_cornerRows.size() + 4095) / 4096;
    m_cornerRows.resize(rows * 4096);
    glActiveTexture(GL_TEXTURE0 + UNIT_CORNERS);
    glBindTexture(GL_TEXTURE_2D, m_corners);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA32F, 1024, GLsizei(rows), 0, GL_RGBA, GL_FLOAT, m_cornerRows.data());
    glBindBuffer(GL_ARRAY_BUFFER, m_polyVBO);
    glBufferData(GL_ARRAY_BUFFER, GLsizeiptr(vertices.size() * sizeof(NamcoSystem23GPUVertex)), vertices.data(), GL_STREAM_DRAW);
    glBindBuffer(GL_ARRAY_BUFFER, 0);
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC1_ALPHA, GL_ONE_MINUS_SRC1_ALPHA);
    m_polyShader.EnableShader();
    glUniform1i(m_polyShader.uniformLocMap["textile"], UNIT_TEXTILE);
    glUniform1i(m_polyShader.uniformLocMap["tilemap"], UNIT_TILEMAP);
    glUniform1i(m_polyShader.uniformLocMap["pens"], UNIT_PENS);
    glUniform1i(m_polyShader.uniformLocMap["stencil"], UNIT_STENCIL);
    glUniform1i(m_polyShader.uniformLocMap["corners"], UNIT_CORNERS);
    glUniform1ui(m_polyShader.uniformLocMap["textileSize"], GLuint(frame.textileSize));
    glUniform1ui(m_polyShader.uniformLocMap["tileIdMask"], GLuint(frame.tileIdMask));
    glUniform4f(m_polyShader.uniformLocMap["area"], float(m_xOffset), float(m_yOffset), float(m_xPixels), float(m_yPixels));
    glUniform1i(m_polyShader.uniformLocMap["nativeChecker"], m_nativeChecker ? 1 : 0);
    SetXMap(m_polyShader.uniformLocMap["xMap"]);
    glBindVertexArray(m_polyVAO);
    // (each marks its pixels, or takes the mark off them)
    glEnable(GL_STENCIL_TEST);
    glStencilMask(STENCIL_OVER_TEXT);
    glStencilOp(GL_KEEP, GL_KEEP, GL_REPLACE);
    size_t first = 0;
    for (const NamcoSystem23GPUList::Run &run : frame.polygons->runs)
    {
      glStencilFunc(GL_ALWAYS, run.overText ? STENCIL_OVER_TEXT : 0, STENCIL_OVER_TEXT);
      glDrawArrays(GL_TRIANGLES, GLint(first), GLsizei(run.end - first));
      first = run.end;
    }
    glDisable(GL_STENCIL_TEST);
    glStencilMask(0xFF);
    glBindVertexArray(0);
    m_polyShader.DisableShader();
  }
  for (int unit : { UNIT_TEXTILE, UNIT_TILEMAP, UNIT_PENS, UNIT_STENCIL, UNIT_CORNERS })
  {
    glActiveTexture(GL_TEXTURE0 + unit);
    glBindTexture(GL_TEXTURE_2D, 0);
  }

  glDisable(GL_DEPTH_TEST);
  glDepthMask(GL_FALSE);
}

void CNamcoSystem23Render::DrawSprites(const NamcoSystem23GPUList &list, bool overText)
{
  if (list.sprites.empty())
    return;

  glActiveTexture(GL_TEXTURE0 + UNIT_TEXTILE);
  glBindTexture(GL_TEXTURE_2D, m_spriteTiles);
  glActiveTexture(GL_TEXTURE0 + UNIT_PENS);
  glBindTexture(GL_TEXTURE_2D, m_pens);
  if (!overText)
  {
    glBindBuffer(GL_ARRAY_BUFFER, m_spriteVBO);
    glBufferData(GL_ARRAY_BUFFER, GLsizeiptr(list.sprites.size() * sizeof(NamcoSystem23GPUSpriteVertex)), list.sprites.data(), GL_STREAM_DRAW);
    glBindBuffer(GL_ARRAY_BUFFER, 0);
  }

  // A pixel no sprite has taken yet has 0 in STENCIL_SPRITES. One that shows the
  // sprite loses the polygons' mark; one behind the polygons keeps it.
  glStencilMask(STENCIL_SPRITES);
  glClear(GL_STENCIL_BUFFER_BIT);
  glStencilMask(0xFF);
  glEnable(GL_STENCIL_TEST);
  glStencilFunc(GL_GREATER, 1, STENCIL_SPRITES);
  glStencilOp(GL_KEEP, GL_INCR, GL_REPLACE);
  glEnable(GL_DEPTH_TEST);
  glDepthFunc(GL_LESS);
  glEnable(GL_BLEND);
  glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);

  m_spriteShader.EnableShader();
  glUniform1i(m_spriteShader.uniformLocMap["tiles"], UNIT_TEXTILE);
  glUniform1i(m_spriteShader.uniformLocMap["pens"], UNIT_PENS);
  glUniform4f(m_spriteShader.uniformLocMap["area"], float(m_xOffset), float(m_yOffset), float(m_xPixels), float(m_yPixels));
  auto setColor = [this](const char *name, uint32_t rgb)
  {
    glUniform3i(m_spriteShader.uniformLocMap[name], GLint((rgb >> 16) & 0xFF), GLint((rgb >> 8) & 0xFF), GLint(rgb & 0xFF));
  };
  setColor("fogColor", list.fogColor);
  setColor("fadeColor", list.fadeColor);
  glUniform1ui(m_spriteShader.uniformLocMap["overText"], overText ? 1 : 0);
  glUniform2f(m_spriteShader.uniformLocMap["xMap"], 1.0f, 0.0f);   // (they stay in the 4:3 area)
  glBindVertexArray(m_spriteVAO);
  glDrawArrays(GL_TRIANGLES, 0, GLsizei(list.sprites.size()));
  glBindVertexArray(0);
  m_spriteShader.DisableShader();

  glDisable(GL_STENCIL_TEST);
  glDisable(GL_DEPTH_TEST);
  glDepthFunc(GL_LESS);
  for (int unit : { UNIT_TEXTILE, UNIT_PENS })
  {
    glActiveTexture(GL_TEXTURE0 + unit);
    glBindTexture(GL_TEXTURE_2D, 0);
  }
}

// The C404 maps the mixed picture (the 3D, the text and the background)
// through its gamma RAM, as MAME's screen update does. Time Crisis II's table
// lifts the dark colours (1 -> 0x21, 0x38 -> 0x84, 0xFF -> 0xFE), and
// captures of the board match it: a 1440 x 1080 capture of Stage 1's
// opening scene follows the table from the dark grey up (green within a few
// steps from 0x20). Another capture, with its black level lower (by about
// 0x3C, the darkest steps cut to black), looked like no table at all.
void CNamcoSystem23Render::ApplyGamma(const uint16_t *gamma)
{
  if (!m_gammaTable)
  {
    if (!m_gammaShader.LoadShaders(s_imageVertexShader, s_gammaFragmentShader))
    {
      ErrorLog("Namco System 23 renderer: unable to compile the gamma shaders.");
      return;
    }
    m_gammaShader.GetUniformLocationMap("picture");
    m_gammaShader.GetUniformLocationMap("table");
    m_gammaShader.GetUniformLocationMap("origin");
    glGenTextures(1, &m_gammaTable);
    glBindTexture(GL_TEXTURE_2D, m_gammaTable);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 256, 1, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glGenTextures(1, &m_gammaCopy);
  }
  uint8_t table[256 * 4];
  for (int i = 0; i < 256; i++)
  {
    table[4 * i + 0] = uint8_t(gamma[i]);
    table[4 * i + 1] = uint8_t(gamma[0x100 + i]);
    table[4 * i + 2] = uint8_t(gamma[0x200 + i]);
    table[4 * i + 3] = 0xFF;
  }
  glActiveTexture(GL_TEXTURE1);
  glBindTexture(GL_TEXTURE_2D, m_gammaTable);
  glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
  glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 256, 1, GL_RGBA, GL_UNSIGNED_BYTE, table);

  // the area drawn: with wide screen the whole width
  glActiveTexture(GL_TEXTURE0);
  glBindTexture(GL_TEXTURE_2D, m_gammaCopy);
  if (m_gammaCopyW != m_wideW || m_gammaCopyH != int(m_yPixels))
  {
    m_gammaCopyW = m_wideW;
    m_gammaCopyH = int(m_yPixels);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, m_gammaCopyW, m_gammaCopyH, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
  }
  glCopyTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, GLint(m_wideX), GLint(m_yOffset), GLsizei(m_wideW), GLsizei(m_yPixels));

  glDisable(GL_BLEND);
  glViewport(GLint(m_wideX), GLint(m_yOffset), GLsizei(m_wideW), GLsizei(m_yPixels));
  m_gammaShader.EnableShader();
  glUniform1i(m_gammaShader.uniformLocMap["picture"], 0);
  glUniform1i(m_gammaShader.uniformLocMap["table"], 1);
  glUniform2i(m_gammaShader.uniformLocMap["origin"], m_wideX, int(m_yOffset));
  glBindVertexArray(m_imageVAO);
  glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
  glBindVertexArray(0);
  m_gammaShader.DisableShader();
  glActiveTexture(GL_TEXTURE1);
  glBindTexture(GL_TEXTURE_2D, 0);
  glActiveTexture(GL_TEXTURE0);
  glBindTexture(GL_TEXTURE_2D, 0);
  glViewport(GLint(m_xOffset), GLint(m_yOffset), GLsizei(m_xPixels), GLsizei(m_yPixels));
}

// The board's two frame buffers, and the one the picture is made in
bool CNamcoSystem23Render::InitScene()
{
  if (m_sceneTried)
    return m_sceneReady;
  m_sceneTried = true;

  if (!m_clearShader.LoadShaders(s_clearVertexShader, s_clearFragmentShader) || !m_showShader.LoadShaders(s_imageVertexShader, s_showFragmentShader))
  {
    ErrorLog("Namco System 23 renderer: unable to compile the frame buffer shaders.");
    return false;
  }
  m_clearShader.GetUniformLocationMap("color");
  m_clearShader.GetUniformLocationMap("xMap");
  m_showShader.GetUniformLocationMap("frame");
  m_showShader.GetUniformLocationMap("fogColor");
  m_showShader.GetUniformLocationMap("fadeColor");
  m_showShader.GetUniformLocationMap("fadeFactor");

  glGenVertexArrays(1, &m_clearVAO);
  glGenBuffers(1, &m_clearVBO);
  glBindVertexArray(m_clearVAO);
  glBindBuffer(GL_ARRAY_BUFFER, m_clearVBO);
  glEnableVertexAttribArray(0);
  glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 2 * sizeof(float), nullptr);
  glBindVertexArray(0);
  glBindBuffer(GL_ARRAY_BUFFER, 0);

  auto makeColor = [this](GLuint &texture, GLint internalFormat, GLenum type)
  {
    glGenTextures(1, &texture);
    glBindTexture(GL_TEXTURE_2D, texture);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexImage2D(GL_TEXTURE_2D, 0, internalFormat, GLsizei(m_totalXPixels), GLsizei(m_totalYPixels), 0, GL_RGBA, type, nullptr);
    glBindTexture(GL_TEXTURE_2D, 0);
  };
  auto makeFrameBuffer = [](GLuint &fbo, GLuint color, GLuint depth)
  {
    glGenFramebuffers(1, &fbo);
    glBindFramebuffer(GL_FRAMEBUFFER, fbo);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, color, 0);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT, GL_RENDERBUFFER, depth);
    return glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
  };

  const GLboolean scissorEnabled = glIsEnabled(GL_SCISSOR_TEST);
  glDisable(GL_SCISSOR_TEST);
  glActiveTexture(GL_TEXTURE0);
  makeColor(m_sceneColor, GL_RGBA8, GL_UNSIGNED_BYTE);
  bool complete = true;
  for (int i = 0; i < 2; i++)
  {
    makeColor(m_polyColor[i], GL_RGBA16, GL_UNSIGNED_SHORT);
    glGenRenderbuffers(1, &m_polyDepth[i]);
    glBindRenderbuffer(GL_RENDERBUFFER, m_polyDepth[i]);
    glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH24_STENCIL8, GLsizei(m_totalXPixels), GLsizei(m_totalYPixels));
    glBindRenderbuffer(GL_RENDERBUFFER, 0);
    complete = makeFrameBuffer(m_polyFBO[i], m_polyColor[i], m_polyDepth[i]) && complete;
    // (nothing to keep yet)
    glClearColor(0.0f, 0.0f, 0.0f, 0.0f);
    glClearStencil(0);
    glStencilMask(0xFF);
    glClear(GL_COLOR_BUFFER_BIT | GL_STENCIL_BUFFER_BIT);
    complete = makeFrameBuffer(m_sceneFBO[i], m_sceneColor, m_polyDepth[i]) && complete;
  }
  glBindFramebuffer(GL_FRAMEBUFFER, 0);
  if (scissorEnabled)
    glEnable(GL_SCISSOR_TEST);
  if (!complete)
  {
    ErrorLog("Namco System 23 renderer: unable to make the frame buffers.");
    return false;
  }
  m_sceneReady = true;
  return true;
}

bool CNamcoSystem23Render::InitSprites(const GPUFrame &frame)
{
  if (m_spritesTried)
    return m_spritesReady;
  m_spritesTried = true;

  if (!m_spriteShader.LoadShaders(s_spriteVertexShader, s_spriteFragmentShader))
  {
    ErrorLog("Namco System 23 renderer: unable to compile the sprite shaders.");
    return false;
  }
  m_spriteShader.GetUniformLocationMap("tiles");
  m_spriteShader.GetUniformLocationMap("pens");
  m_spriteShader.GetUniformLocationMap("area");
  m_spriteShader.GetUniformLocationMap("overText");
  m_spriteShader.GetUniformLocationMap("xMap");
  m_spriteShader.GetUniformLocationMap("fogColor");
  m_spriteShader.GetUniformLocationMap("fadeColor");

  glActiveTexture(GL_TEXTURE0);
  glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
  glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
  glGenTextures(1, &m_spriteTiles);
  glBindTexture(GL_TEXTURE_2D, m_spriteTiles);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
  glTexImage2D(GL_TEXTURE_2D, 0, GL_R8UI, 4096, GLsizei(frame.spriteROMSize / 4096), 0, GL_RED_INTEGER, GL_UNSIGNED_BYTE, frame.spriteROM);

  glGenVertexArrays(1, &m_spriteVAO);
  glGenBuffers(1, &m_spriteVBO);
  glBindVertexArray(m_spriteVAO);
  glBindBuffer(GL_ARRAY_BUFFER, m_spriteVBO);
  const GLsizei stride = sizeof(NamcoSystem23GPUSpriteVertex);
  glEnableVertexAttribArray(0);
  glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, stride, reinterpret_cast<const void *>(offsetof(NamcoSystem23GPUSpriteVertex, x)));
  glEnableVertexAttribArray(1);
  glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, stride, reinterpret_cast<const void *>(offsetof(NamcoSystem23GPUSpriteVertex, u)));
  glEnableVertexAttribArray(2);
  glVertexAttribPointer(2, 4, GL_FLOAT, GL_FALSE, stride, reinterpret_cast<const void *>(offsetof(NamcoSystem23GPUSpriteVertex, clip)));
  glEnableVertexAttribArray(3);
  glVertexAttribIPointer(3, 4, GL_UNSIGNED_INT, stride, reinterpret_cast<const void *>(offsetof(NamcoSystem23GPUSpriteVertex, data)));
  glBindVertexArray(0);
  glBindBuffer(GL_ARRAY_BUFFER, 0);
  m_spritesReady = true;
  return true;
}

bool CNamcoSystem23Render::InitGPU()
{
  if (!m_polyShader.LoadShaders(s_polyVertexShader, s_polyFragmentShader))
  {
    ErrorLog("Namco System 23 renderer: unable to compile the polygon shaders.");
    return false;
  }
  m_polyShader.GetUniformLocationMap("textile");
  m_polyShader.GetUniformLocationMap("tilemap");
  m_polyShader.GetUniformLocationMap("pens");
  m_polyShader.GetUniformLocationMap("stencil");
  m_polyShader.GetUniformLocationMap("corners");
  m_polyShader.GetUniformLocationMap("textileSize");
  m_polyShader.GetUniformLocationMap("tileIdMask");
  m_polyShader.GetUniformLocationMap("area");
  m_polyShader.GetUniformLocationMap("nativeChecker");
  m_polyShader.GetUniformLocationMap("xMap");
  auto makeTexture = [](GLuint &tex)
  {
    glGenTextures(1, &tex);
    glBindTexture(GL_TEXTURE_2D, tex);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
  };
  makeTexture(m_textile);
  makeTexture(m_tilemap);
  makeTexture(m_pens);
  glTexImage2D(GL_TEXTURE_2D, 0, GL_R32UI, 256, 0x8000 / 256, 0, GL_RED_INTEGER, GL_UNSIGNED_INT, nullptr);
  makeTexture(m_stencil);
  glTexImage2D(GL_TEXTURE_2D, 0, GL_R16UI, 512, 0x20000 / 512, 0, GL_RED_INTEGER, GL_UNSIGNED_SHORT, nullptr);
  makeTexture(m_corners);
  glBindTexture(GL_TEXTURE_2D, 0);

  glGenVertexArrays(1, &m_polyVAO);
  glGenBuffers(1, &m_polyVBO);
  glBindVertexArray(m_polyVAO);
  glBindBuffer(GL_ARRAY_BUFFER, m_polyVBO);
  const GLsizei stride = sizeof(NamcoSystem23GPUVertex);
  glEnableVertexAttribArray(0);
  glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, stride, reinterpret_cast<const void *>(offsetof(NamcoSystem23GPUVertex, x)));
  glEnableVertexAttribArray(1);
  glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, stride, reinterpret_cast<const void *>(offsetof(NamcoSystem23GPUVertex, base)));
  glEnableVertexAttribArray(2);
  glVertexAttribPointer(2, 4, GL_FLOAT, GL_FALSE, stride, reinterpret_cast<const void *>(offsetof(NamcoSystem23GPUVertex, clip)));
  glEnableVertexAttribArray(3);
  glVertexAttribIPointer(3, 4, GL_UNSIGNED_INT, stride, reinterpret_cast<const void *>(offsetof(NamcoSystem23GPUVertex, data)));
  glEnableVertexAttribArray(4);
  glVertexAttribIPointer(4, 2, GL_UNSIGNED_INT, stride, reinterpret_cast<const void *>(offsetof(NamcoSystem23GPUVertex, corners)));
  glBindVertexArray(0);
  glBindBuffer(GL_ARRAY_BUFFER, 0);
  return true;
}

Result CNamcoSystem23Render::Init(unsigned xOffset, unsigned yOffset, unsigned xRes, unsigned yRes, unsigned totalXRes, unsigned totalYRes, unsigned aaTarget, UpscaleMode upscaleMode)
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
    ErrorLog("Namco System 23 renderer: unable to compile the image shaders.");
    return Result::FAIL;
  }
  m_imageShader.GetUniformLocationMap("tex");
  m_imageShader.GetUniformLocationMap("useAlpha");
  glGenTextures(1, &m_texture);
  glBindTexture(GL_TEXTURE_2D, m_texture);
  glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, WIDTH, HEIGHT, 0, GL_BGRA, GL_UNSIGNED_INT_8_8_8_8_REV, nullptr);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
  glBindTexture(GL_TEXTURE_2D, 0);
  m_ready = true;
  return Result::OKAY;
}

CNamcoSystem23Render::~CNamcoSystem23Render()
{
  if (m_texture)
    glDeleteTextures(1, &m_texture);
  for (GLuint tex : { m_textile, m_tilemap, m_pens, m_stencil, m_corners, m_gammaTable, m_gammaCopy, m_spriteTiles, m_sceneColor, m_polyColor[0], m_polyColor[1] })
    if (tex)
      glDeleteTextures(1, &tex);
  for (GLuint fbo : { m_polyFBO[0], m_polyFBO[1], m_sceneFBO[0], m_sceneFBO[1] })
    if (fbo)
      glDeleteFramebuffers(1, &fbo);
  for (GLuint depth : m_polyDepth)
    if (depth)
      glDeleteRenderbuffers(1, &depth);
  if (m_clearVBO)
    glDeleteBuffers(1, &m_clearVBO);
  if (m_clearVAO)
    glDeleteVertexArrays(1, &m_clearVAO);
  if (m_spriteVBO)
    glDeleteBuffers(1, &m_spriteVBO);
  if (m_spriteVAO)
    glDeleteVertexArrays(1, &m_spriteVAO);
  if (m_polyVBO)
    glDeleteBuffers(1, &m_polyVBO);
  if (m_polyVAO)
    glDeleteVertexArrays(1, &m_polyVAO);
  if (m_imageVAO)
    glDeleteVertexArrays(1, &m_imageVAO);
}
