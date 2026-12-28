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
 * NamcoSystem22Render.cpp
 *
 * The Namco System 22 renderer. See NamcoSystem22Render.h.
 *
 * Based on original work by Phil Stroffolino, hap and R. Belmont in MAME.
 * Portions Copyright (c) Phil Stroffolino, hap and R. Belmont, used under the
 * BSD 3-Clause License: see Docs/README.txt.
 *
 * The per pixel work follows MAME's (src/mame/namco/namcos22_v.cpp:
 * renderscanline_poly, namcos22_mix_text_layer), as CPolygons' software
 * renderer does.
 */

#include "NamcoSystem22Render.h"
#include "OSD/Logger.h"
#include "Util/BMPFile.h"
#include <algorithm>
#include <cstddef>
#include <initializer_list>
#include <memory>
#include <string>

using NamcoSystem22::GPUVertex;
using NamcoSystem22::GPUFrame;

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


/*
 * The polygons, as System 23's (NamcoSystem23Render.cpp): triangles that cover
 * them, in native screen coordinates. The fragment shader works out the native
 * position it's at, where the scan line there crosses the polygon's left and
 * right edges, and the values between them, and does the perspective division
 * itself, as the software renderer (CPolygons' ScanConvert). At a higher
 * resolution than 640x480 there are scan lines in between.
 */

static const char s_polyVertexShader[] = R"glsl(
#version 410 core

layout(location = 0) in vec2  inPos;      // native x, y (y down)
layout(location = 1) in vec3  inBase;     // u, v, brightness at the first corner
layout(location = 2) in vec4  inClip;     // viewport x1, y1, x2, y2 (native, inclusive)
layout(location = 3) in uvec4 inData;     // colour set up
layout(location = 4) in uvec2 inCorners;  // the polygon's first corner, and how many

uniform vec2 screenSize;                  // 640, 480
uniform vec2 xMap;                        // the 4:3 clip x to the frame buffer's: scale, offset (wide screen; else 1, 0)

flat out vec3  fsBase;
flat out vec4  fsClip;
flat out uvec4 fsData;
flat out uvec2 fsCorners;

void main(void)
{
  float x43 = 2.0 * inPos.x / screenSize.x - 1.0;
  gl_Position = vec4(x43 * xMap.x + xMap.y, 1.0 - 2.0 * inPos.y / screenSize.y, 0.0, 1.0);
  fsBase = inBase;
  fsClip = inClip;
  fsData = inData;
  fsCorners = inCorners;
}
)glsl";

// (compiled twice, after a #version line: the polygons, and with SPRITE_LAYER
// the sprite layer)
static const char s_polyFragmentShader[] = R"glsl(
flat in vec3  fsBase;
flat in vec4  fsClip;
flat in uvec4 fsData;
flat in uvec2 fsCorners;

uniform vec2 screenSize;                  // 640, 480
uniform vec4 viewport;                    // the 4:3 area in the frame buffer: x, y, width, height (beyond it, wide screen)
uniform sampler2D      corners;           // 1024 a row, two a corner: (x, y), (1/z, u, v, brightness: - base, over z)
uniform usampler2D     textile;           // 4096 x 4096: the texture tiles (16 x 16 bytes each)
uniform usampler2D     tilemap;           // 1024 x 1024: tile | attribute << 16
uniform usamplerBuffer pens;              // 0x8000: 0xRRGGBB
uniform usampler2D     spriteTiles;       // 4096 x 4096: Super 22's sprite tiles (32 x 32 bytes each)
uniform int   invFade;                    // Super 22: the global fade (0xFF - factor; FF: none)
uniform ivec3 fadeColor;
uniform ivec3 polyFade;                   // the polygon fade (0x100 = 1.0)
uniform int   alphaPen;
uniform usampler2D     textPens;          // Super 22's spot light (CVideo::SpotLightFactor): 640 x 480, 0xffff = transparent
uniform int   spotLight;                  // the factor, -1: off

#ifdef SPRITE_LAYER
// Super 22's sprite layer: the colour | over the text layer << 24, the depth,
// 0xFF - the alpha factor (FF: none), 1 (a sprite here)
layout(location = 0) out uvec4 spriteOut;
#else
// the colour; and Super 22's alpha (the colour's weight over what's below:
// dual source blending); and the depth the mixer compares with the sprites'
layout(location = 0, index = 0) out vec4 fragColor;
layout(location = 0, index = 1) out vec4 blendFactor;
#endif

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
  bool notConvex = (fsData.z & (1u << 30)) != 0u;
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
      if (x < left)
      {
        left = x;
        pLeft = p;
      }
      if (x > right)
      {
        right = x;
        pRight = p;
      }
    }
    a = b;
    pa = pb;
  }

  if (left > right || (notConvex && (n.x < left || n.x >= right)))
    discard;
  if (right == left)
    return pLeft;
  return pLeft + clamp((n.x - left) / (right - left), 0.0, 1.0) * (pRight - pLeft);
}

ivec3 RGB(uint c)
{
  return ivec3(int(c >> 16) & 0xff, int(c >> 8) & 0xff, int(c) & 0xff);
}

void main(void)
{
  // the viewport's clip, in native pixels (y down)
  vec2 native = vec2(gl_FragCoord.x - viewport.x, viewport.w - (gl_FragCoord.y - viewport.y)) / viewport.zw * screenSize;
  if (native.x < fsClip.x || native.x >= fsClip.z + 1.0 || native.y < fsClip.y || native.y >= fsClip.w + 1.0)
    discard;

  vec4 span = SpanValues(native);
  vec3 P = fsBase + span.yzw / span.x;   // u, v, brightness
  uint d0 = fsData.x, d1 = fsData.y;
  int penBase = int(d0 & 0x7fffu);
  int penShift = int(d0 >> 16) & 0xf;
  int penMask = int(d0 >> 20) & 0xff;
  bool textured = (d0 & (1u << 28)) != 0u;
  bool shaded = (d0 & (1u << 29)) != 0u;
  float overText = (d0 & (1u << 30)) != 0u ? 1.0 : 0.0;
  int bank = int(d1 & 0xffffu);
  int invFog = int(d1 >> 16) & 0xff;
  uint d2 = fsData.z;
  bool super = (d2 & (1u << 24)) != 0u;

  // the texel: the tilemap's tile and attribute (flip x, flip y, swap), then
  // its pixel; or a sprite's (pen FF: transparent)
  int pen = 0;
  if ((d0 & (1u << 31)) != 0u)
  {
    int ix = clamp(int(P.x - float((d2 >> 28) & 1u)), 0, 31);
    int iy = clamp(int(P.y - float((d2 >> 29) & 1u)), 0, 31);
    int index = ((bank & 0x3fff) << 10) | (iy << 5) | ix;
    pen = int(texelFetch(spriteTiles, ivec2(index & 4095, index >> 12), 0).r);
    if (pen == 0xff)
      discard;
  }
  else if (textured)
  {
    int tx = int(P.x) & 0xfff;
    int ty = (int(P.y) & 0xfff) | bank;
    int to = ((ty << 4) & 0xfff00) | (tx >> 4);
    uint tm = texelFetch(tilemap, ivec2(to & 1023, to >> 10), 0).r;
    uint attr = tm >> 16;
    int ix = tx & 15, iy = ty & 15;
    if ((attr & 4u) != 0u) ix = 15 - ix;
    if ((attr & 2u) != 0u) iy = 15 - iy;
    if ((attr & 8u) != 0u) { int t = ix; ix = iy; iy = t; }
    int index = int((tm & 0xffffu) << 8) | (iy << 4) | ix;
    pen = int(texelFetch(textile, ivec2(index & 4095, index >> 12), 0).r);
  }
  ivec3 rgb = RGB(texelFetch(pens, (penBase + ((pen >> penShift) & penMask)) & 0x7fff).r);

  ivec3 fogColor = RGB(d2 & 0xffffffu);
  float factor = 1.0;
  int alphaOut = 0xff;
  if (!super)
  {
    // poly fog, then the shading
    if (invFog != 0xff)
      rgb = (rgb * invFog + fogColor * (256 - invFog)) >> 8;
    if (shaded)
    {
      int shade = int(P.z);
      rgb = clamp((rgb * (shade << 2)) >> 8, 0, 255);
    }
  }
  else
  {
    // shading, fog, the polygon fade, the global fade, alpha
    if (shaded)
    {
      int shade = int(P.z);
      rgb = clamp((rgb * (shade << 2)) >> 8, 0, 255);
    }
    if (invFog != 0xff)
      rgb = (rgb * invFog + fogColor * (256 - invFog)) >> 8;
    if (spotLight >= 0 && (d0 & (1u << 31)) == 0u && (d2 & (1u << 28)) != 0u)
    {
      // (CVideo::SpotLightDarkening; beyond the 4:3 area, level F)
      uint textPen = 0xffffu;
      if (native.x >= 0.0 && native.x < screenSize.x)
        textPen = texelFetch(textPens, ivec2(native), 0).r;
      int level = (textPen != 0xffffu && (textPen & 0xf0u) == 0xf0u) ? int(textPen & 0xfu) : 0xf;
      int darkening = (spotLight * ((level << 3) | (level >> 1))) >> 7;
      rgb = clamp((rgb * (256 - darkening)) >> 8, 0, 255);
    }
    if ((d2 & (1u << 27)) != 0u)
      rgb = min((rgb * polyFade) >> 8, 255);
    if ((d2 & (1u << 26)) != 0u && invFade != 0xff)
      rgb = (rgb * invFade + fadeColor * (256 - invFade)) >> 8;
    int invAlpha = int(d1 >> 24);
    if (invAlpha != 0xff && ((d2 & (1u << 25)) != 0u || pen == alphaPen))
    {
      factor = float(invAlpha) / 256.0;
      alphaOut = invAlpha;
    }
    // alpha (the frame buffer's): 0.5 a polygon or sprite, 1.0 one over the text layer
    overText = overText > 0.5 ? 1.0 : 0.5;
  }
#ifdef SPRITE_LAYER
  spriteOut = uvec4(uint(rgb.r) << 16 | uint(rgb.g) << 8 | uint(rgb.b) | (overText > 0.75 ? 1u << 24 : 0u), fsData.w, uint(alphaOut), 1u);
#else
  fragColor = vec4(vec3(rgb) / 255.0, overText);
  blendFactor = vec4(factor);
  gl_FragDepth = float(fsData.w) / 16777216.0;
#endif
}
)glsl";

// Super 22: the sprite layer over the polygons where a sprite is nearer than
// the polygons' depth (CPolygons::Render's mix), blended as the polygons
static const char s_spriteMixFragmentShader[] = R"glsl(
#version 410 core

uniform usampler2D spriteLayer;           // as the polygon shader's spriteOut
uniform sampler2D  polyDepth;             // the polygons' depth / 2^24 (1.0: none)
uniform int        spriteClass;           // only the sprite pixels under (0) or over (1) the text layer; -1: all

layout(location = 0, index = 0) out vec4 fragColor;
layout(location = 0, index = 1) out vec4 blendFactor;

void main(void)
{
  ivec2 fp = ivec2(gl_FragCoord.xy);
  uvec4 s = texelFetch(spriteLayer, fp, 0);
  if (s.w == 0u || (spriteClass >= 0 && int((s.x >> 24) & 1u) != spriteClass) ||
      float(s.y) >= texelFetch(polyDepth, fp, 0).r * 16777216.0)
    discard;
  vec3 rgb = vec3(float((s.x >> 16) & 0xffu), float((s.x >> 8) & 0xffu), float(s.x & 0xffu)) / 255.0;
  fragColor = vec4(rgb, (s.x & (1u << 24)) != 0u ? 1.0 : 0.5);
  blendFactor = vec4(s.z == 0xffu ? 1.0 : float(s.z) / 256.0);
}
)glsl";

// The text layer and the mixer (namcos22_mix_text_layer) over the polygons
static const char s_mixFragmentShader[] = R"glsl(
#version 410 core

uniform sampler2D      polys;             // the polygons over the background (alpha: over the text layer)
uniform usampler2D     textPens;          // 640 x 480, 0xffff = transparent
uniform usamplerBuffer pens;              // 0x8000: 0xRRGGBB
uniform usamplerBuffer gamma;             // 0x300: red, green, blue
uniform vec4  viewport;                   // the 4:3 area: x, y, width, height (beyond it, wide screen: no text layer)
uniform vec2  polyOrigin;                 // where the polygons' frame buffer starts
uniform vec2  screenSize;                 // 640, 480
uniform int   shadowEnabled;
uniform ivec3 shadow[3];                  // pens FC-FE
uniform ivec3 fade;                       // 0x100 = 1.0

// Super 22 (namcos22s_mix_text_layer): 1, the text layer over what isn't over
// it, then gamma; 2, the background and the text layer under everything (into
// the polygons' frame buffer, before them)
uniform int   superPass;
uniform ivec3 bgColor;
uniform usamplerBuffer spot;              // 0x400: a text pen's spot pen
uniform int   spotEnabled, spotFactor, spotPalBase, textPalBase;
uniform int   spotLight;                  // CVideo::SpotLightFactor (-1: off): palette F is the polygons' light
uniform int   textAlphaFactor, alphaCheck12, alphaCheck13, alphaMask;
uniform int   textInvFade;                // FF: no fade
uniform ivec3 textFadeColor;

out vec4 fragColor;

ivec3 Pen(int pen)
{
  uint c = texelFetch(pens, pen & 0x7fff).r;
  return ivec3(int(c >> 16) & 0xff, int(c >> 8) & 0xff, int(c) & 0xff);
}

ivec3 Blend(ivec3 a, ivec3 b, int factor)  // a * factor + b * (256 - factor)
{
  return (a * factor + b * (256 - factor)) >> 8;
}

// A text pixel over pix (over: the second pass, over the polygons and sprites)
void MixTextSuper(uint src, inout ivec3 pix, bool over)
{
  if (spotLight >= 0 && (src & 0xf0u) == 0xf0u)
    return;
  int pen;
  ivec3 rgb;
  if (spotEnabled != 0)
  {
    pen = int(texelFetch(spot, int(((src << 2) | uint(spotPalBase)) & 0x3ffu)).r & 0xffu);   // (the low byte is the pen)
    if (pen < 0x80)
      rgb = Pen(pen | textPalBase);
    else if (!over)
      return;
    else
      rgb = ivec3(0);
  }
  else
  {
    rgb = Pen(int(src));
    pen = int(src & 0xffu);
  }
  if (spotEnabled != 0 && pen >= 0x80)
  {
    // the spot's pen is a brightness factor on what's under it
    int factor = (spotFactor * (pen & 0x7f)) >> 7;
    rgb = clamp((pix * (256 - factor)) >> 8, 0, 255);
  }
  else
  {
    if (textInvFade != 0xff)
      rgb = Blend(rgb, textFadeColor, textInvFade);
    if (textAlphaFactor != 0 && ((pen & 0xf) == alphaMask || (pen >= alphaCheck12 && pen <= alphaCheck13)))
      rgb = Blend(rgb, pix, 0xff - textAlphaFactor);
  }
  pix = rgb;
}

void main(void)
{
  vec2 fp = floor(gl_FragCoord.xy - viewport.xy);
  vec2 native = (vec2(fp.x, viewport.w - 1.0 - fp.y) + 0.5) / viewport.zw * screenSize;
  uint pen = 0xffffu;
  if (native.x >= 0.0 && native.x < screenSize.x && native.y >= 0.0 && native.y < screenSize.y)
    pen = texelFetch(textPens, ivec2(native), 0).r;
  if (superPass == 2)
  {
    ivec3 under = bgColor;
    if (pen != 0xffffu)
      MixTextSuper(pen, under, false);
    fragColor = vec4(vec3(under) / 255.0, 0.0);
    return;
  }
  vec4 poly = texelFetch(polys, ivec2(gl_FragCoord.xy - polyOrigin), 0);
  ivec3 pix = ivec3(round(poly.rgb * 255.0));
  if (superPass == 1)
  {
    // (alpha: 0 nothing, 0.5 a polygon or sprite, 1.0 one over the text layer)
    if (pen != 0xffffu && poly.a > 0.25 && poly.a < 0.75)
      MixTextSuper(pen, pix, true);
  }
  else if (pen != 0xffffu && poly.a < 0.5)
  {
    int low = int(pen & 0xffu);
    if (shadowEnabled != 0 && low >= 0xfc && low <= 0xfe)
      pix = clamp((pix * shadow[low - 0xfc]) >> 8, 0, 255);
    else
    {
      uint c = texelFetch(pens, int(pen & 0x7fffu)).r;
      pix = ivec3(int(c >> 16) & 0xff, int(c >> 8) & 0xff, int(c) & 0xff);
    }
  }
  if (superPass == 0 && fade != ivec3(0x100))
  {
    // (blacks must be able to scale up to white)
    for (int i = 0; i < 3; i++)
      if (fade[i] > 0x100 && pix[i] == 0)
        pix[i] = 1;
    pix = clamp((pix * fade) >> 8, 0, 255);
  }
  vec3 c = vec3(texelFetch(gamma, pix.r).r, texelFetch(gamma, 0x100 + pix.g).r, texelFetch(gamma, 0x200 + pix.b).r);
  fragColor = vec4(c / 255.0, 1.0);
}
)glsl";


// Looks up a shader's uniforms, once: they're set each frame through its uniformLocMap
static void FindUniforms(GLSLShader &shader, std::initializer_list<const char *> names)
{
  for (const char *name : names)
    shader.GetUniformLocationMap(name);
}

static GLuint CreateIntegerTexture(GLint internalFormat, GLsizei width, GLsizei height, GLenum format, GLenum type)
{
  GLuint texture = 0;
  glGenTextures(1, &texture);
  glBindTexture(GL_TEXTURE_2D, texture);
  glTexImage2D(GL_TEXTURE_2D, 0, internalFormat, width, height, 0, format, type, nullptr);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
  glBindTexture(GL_TEXTURE_2D, 0);
  return texture;
}

// (its size is set with its data)
static GLuint CreateFloatTexture()
{
  GLuint texture = 0;
  glGenTextures(1, &texture);
  glBindTexture(GL_TEXTURE_2D, texture);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
  glBindTexture(GL_TEXTURE_2D, 0);
  return texture;
}

static void CreateBufferTexture(GLuint *buffer, GLuint *texture, GLenum format, size_t size)
{
  glGenBuffers(1, buffer);
  glBindBuffer(GL_TEXTURE_BUFFER, *buffer);
  glBufferData(GL_TEXTURE_BUFFER, size, nullptr, GL_DYNAMIC_DRAW);
  glGenTextures(1, texture);
  glBindTexture(GL_TEXTURE_BUFFER, *texture);
  glTexBuffer(GL_TEXTURE_BUFFER, format, *buffer);
  glBindBuffer(GL_TEXTURE_BUFFER, 0);
  glBindTexture(GL_TEXTURE_BUFFER, 0);
}

bool CNamcoSystem22Render::InitGPU()
{
  const std::string polyFragmentShader = std::string("#version 410 core\n") + s_polyFragmentShader;
  const std::string spriteFragmentShader = std::string("#version 410 core\n#define SPRITE_LAYER\n") + s_polyFragmentShader;
  if (!m_polyShader.LoadShaders(s_polyVertexShader, polyFragmentShader.c_str()) ||
      !m_spriteShader.LoadShaders(s_polyVertexShader, spriteFragmentShader.c_str()))
  {
    ErrorLog("Namco System 22 renderer: unable to compile the polygon shaders.");
    return false;
  }
  for (GLSLShader *shader : { &m_polyShader, &m_spriteShader })
  {
    FindUniforms(*shader,
    {
      "corners", "textile", "tilemap", "pens", "spriteTiles", "textPens", "screenSize", "xMap", "viewport", "invFade", "fadeColor",
      "polyFade", "alphaPen", "spotLight"
    });
    shader->EnableShader();
    glUniform1i(shader->uniformLocMap["corners"], UNIT_CORNERS);
    glUniform1i(shader->uniformLocMap["textile"], UNIT_TEXTILE);
    glUniform1i(shader->uniformLocMap["tilemap"], UNIT_TILEMAP);
    glUniform1i(shader->uniformLocMap["pens"], UNIT_PENS);
    glUniform1i(shader->uniformLocMap["spriteTiles"], UNIT_SPRITES);
    glUniform1i(shader->uniformLocMap["textPens"], UNIT_TEXT);
    shader->DisableShader();
  }

  if (!m_spriteMixShader.LoadShaders(s_imageVertexShader, s_spriteMixFragmentShader))
  {
    ErrorLog("Namco System 22 renderer: unable to compile the sprite mixer shaders.");
    return false;
  }
  FindUniforms(m_spriteMixShader, { "spriteLayer", "polyDepth", "spriteClass" });
  m_spriteMixShader.EnableShader();
  glUniform1i(m_spriteMixShader.uniformLocMap["spriteLayer"], UNIT_SPRITE_LAYER);
  glUniform1i(m_spriteMixShader.uniformLocMap["polyDepth"], UNIT_POLY_DEPTH);
  m_spriteMixShader.DisableShader();

  if (!m_mixShader.LoadShaders(s_imageVertexShader, s_mixFragmentShader))
  {
    ErrorLog("Namco System 22 renderer: unable to compile the mixer shaders.");
    return false;
  }
  FindUniforms(m_mixShader,
  {
    "polys", "textPens", "pens", "gamma", "spot", "viewport", "polyOrigin", "screenSize", "shadowEnabled", "shadow", "fade", "superPass",
    "bgColor", "spotEnabled", "spotFactor", "spotPalBase", "spotLight", "textPalBase", "textAlphaFactor", "alphaCheck12", "alphaCheck13",
    "alphaMask", "textInvFade", "textFadeColor"
  });
  m_mixShader.EnableShader();
  glUniform1i(m_mixShader.uniformLocMap["polys"], UNIT_POLYS);
  glUniform1i(m_mixShader.uniformLocMap["textPens"], UNIT_TEXT);
  glUniform1i(m_mixShader.uniformLocMap["pens"], UNIT_PENS);
  glUniform1i(m_mixShader.uniformLocMap["gamma"], UNIT_GAMMA);
  glUniform1i(m_mixShader.uniformLocMap["spot"], UNIT_SPOT);
  m_mixShader.DisableShader();

  // the vertices
  glGenVertexArrays(1, &m_polyVAO);
  glGenBuffers(1, &m_polyVBO);
  glBindVertexArray(m_polyVAO);
  glBindBuffer(GL_ARRAY_BUFFER, m_polyVBO);
  glEnableVertexAttribArray(0);
  glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, sizeof(GPUVertex), (const void *) offsetof(GPUVertex, x));
  glEnableVertexAttribArray(1);
  glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, sizeof(GPUVertex), (const void *) offsetof(GPUVertex, base));
  glEnableVertexAttribArray(2);
  glVertexAttribPointer(2, 4, GL_FLOAT, GL_FALSE, sizeof(GPUVertex), (const void *) offsetof(GPUVertex, clip));
  glEnableVertexAttribArray(3);
  glVertexAttribIPointer(3, 4, GL_UNSIGNED_INT, sizeof(GPUVertex), (const void *) offsetof(GPUVertex, data));
  glEnableVertexAttribArray(4);
  glVertexAttribIPointer(4, 2, GL_UNSIGNED_INT, sizeof(GPUVertex), (const void *) offsetof(GPUVertex, corners));
  glBindVertexArray(0);
  glBindBuffer(GL_ARRAY_BUFFER, 0);

  // the board's memory
  m_textile = CreateIntegerTexture(GL_R8UI, 4096, 4096, GL_RED_INTEGER, GL_UNSIGNED_BYTE);
  m_tilemap = CreateIntegerTexture(GL_R32UI, 1024, 1024, GL_RED_INTEGER, GL_UNSIGNED_INT);
  m_textPens = CreateIntegerTexture(GL_R16UI, NamcoSystem22::SCREEN_WIDTH, NamcoSystem22::SCREEN_HEIGHT, GL_RED_INTEGER, GL_UNSIGNED_SHORT);
  m_corners = CreateFloatTexture();
  CreateBufferTexture(&m_pensBuffer, &m_pens, GL_R32UI, 0x8000 * 4);
  CreateBufferTexture(&m_gammaBuffer, &m_gamma, GL_R8UI, 0x300);
  CreateBufferTexture(&m_spotBuffer, &m_spot, GL_R16UI, 0x400 * 2);
  // (the sprite tiles: made when a Super 22 frame first comes)

  // the polygons' frame buffer: the window's width (wide screen), the viewport's height
  glGenTextures(1, &m_polyColor);
  glBindTexture(GL_TEXTURE_2D, m_polyColor);
  glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, m_totalXPixels, m_yPixels, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
  glBindTexture(GL_TEXTURE_2D, 0);
  // (Super 22: with the polygons' depth for the sprite mix; the sprite layer
  // in a frame buffer of its own; and the sprite mix into the polygons' colour)
  glGenTextures(1, &m_polyDepth);
  glBindTexture(GL_TEXTURE_2D, m_polyDepth);
  glTexImage2D(GL_TEXTURE_2D, 0, GL_DEPTH_COMPONENT32F, m_totalXPixels, m_yPixels, 0, GL_DEPTH_COMPONENT, GL_FLOAT, nullptr);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_COMPARE_MODE, GL_NONE);
  glBindTexture(GL_TEXTURE_2D, 0);
  m_spriteLayer = CreateIntegerTexture(GL_RGBA32UI, GLsizei(m_totalXPixels), GLsizei(m_yPixels), GL_RGBA_INTEGER, GL_UNSIGNED_INT);
  bool complete = true;
  auto makeFBO = [&complete](GLuint *fbo, GLuint color, GLuint depth)
  {
    glGenFramebuffers(1, fbo);
    glBindFramebuffer(GL_FRAMEBUFFER, *fbo);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, color, 0);
    if (depth)
      glFramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_TEXTURE_2D, depth, 0);
    complete = complete && glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
  };
  makeFBO(&m_polyFBO, m_polyColor, m_polyDepth);
  makeFBO(&m_spriteFBO, m_spriteLayer, 0);
  makeFBO(&m_spriteMixFBO, m_polyColor, 0);
  glBindFramebuffer(GL_FRAMEBUFFER, 0);
  if (!complete)
  {
    ErrorLog("Namco System 22 renderer: unable to create its frame buffer.");
    return false;
  }
  return true;
}

// The mixer shader's settings (it's enabled); x, y: where the 4:3 area is in
// the frame buffer drawn; polyX, polyY: where the polygons' frame buffer starts
void CNamcoSystem22Render::SetMixUniforms(const GPUFrame &f, int superPass, float x, float y, float polyX, float polyY)
{
  GLSLShader &s = m_mixShader;
  auto rgb = [](uint32_t c, int out[3]) { out[0] = int(c >> 16 & 0xFF); out[1] = int(c >> 8 & 0xFF); out[2] = int(c & 0xFF); };
  int bg[3], textFade[3];
  rgb(f.bgColor, bg);
  rgb(f.fadeColor, textFade);
  glUniform4f(s.uniformLocMap["viewport"], x, y, float(m_xPixels), float(m_yPixels));
  glUniform2f(s.uniformLocMap["polyOrigin"], polyX, polyY);
  glUniform2f(s.uniformLocMap["screenSize"], float(NamcoSystem22::SCREEN_WIDTH), float(NamcoSystem22::SCREEN_HEIGHT));
  glUniform1i(s.uniformLocMap["shadowEnabled"], f.shadowEnabled ? 1 : 0);
  glUniform3iv(s.uniformLocMap["shadow"], 3, &f.shadow[0][0]);
  glUniform3iv(s.uniformLocMap["fade"], 1, f.fade);
  glUniform1i(s.uniformLocMap["superPass"], superPass);
  glUniform3iv(s.uniformLocMap["bgColor"], 1, bg);
  glUniform1i(s.uniformLocMap["spotEnabled"], f.spotEnabled ? 1 : 0);
  glUniform1i(s.uniformLocMap["spotFactor"], f.spotFactor);
  glUniform1i(s.uniformLocMap["spotPalBase"], f.spotPalBase);
  glUniform1i(s.uniformLocMap["spotLight"], f.super ? f.spotLight : -1);
  glUniform1i(s.uniformLocMap["textPalBase"], f.textPalBase);
  glUniform1i(s.uniformLocMap["textAlphaFactor"], f.textAlphaFactor);
  glUniform1i(s.uniformLocMap["alphaCheck12"], f.alphaCheck12);
  glUniform1i(s.uniformLocMap["alphaCheck13"], f.alphaCheck13);
  glUniform1i(s.uniformLocMap["alphaMask"], f.alphaMask);
  glUniform1i(s.uniformLocMap["textInvFade"], f.textInvFade);
  glUniform3iv(s.uniformLocMap["textFadeColor"], 1, textFade);
}

// The polygon (or sprite layer) shader's per frame uniforms (it's enabled)
void CNamcoSystem22Render::SetPolyUniforms(GLSLShader &shader, const GPUFrame &f)
{
  // (the 4:3 area is at m_xOffset - m_wideX in our frame buffers, m_wideW wide: 1, 0 without wide screen)
  const float x43 = float(int(m_xOffset) - m_wideX);
  glUniform2f(shader.uniformLocMap["screenSize"], float(NamcoSystem22::SCREEN_WIDTH), float(NamcoSystem22::SCREEN_HEIGHT));
  glUniform2f(shader.uniformLocMap["xMap"], float(m_xPixels) / float(m_wideW), (2.0f * x43 + float(m_xPixels)) / float(m_wideW) - 1.0f);
  glUniform4f(shader.uniformLocMap["viewport"], x43, 0.0f, float(m_xPixels), float(m_yPixels));
  if (f.super)
  {
    glUniform1i(shader.uniformLocMap["invFade"], f.invFade);
    glUniform3i(shader.uniformLocMap["fadeColor"], int(f.fadeColor >> 16 & 0xFF), int(f.fadeColor >> 8 & 0xFF), int(f.fadeColor & 0xFF));
    glUniform3i(shader.uniformLocMap["polyFade"], int(f.polyFade >> 16 & 0xFF), int(f.polyFade >> 8 & 0xFF), int(f.polyFade & 0xFF));
    glUniform1i(shader.uniformLocMap["alphaPen"], f.alphaPen);
  }
  glUniform1i(shader.uniformLocMap["spotLight"], f.super ? f.spotLight : -1);
}

void CNamcoSystem22Render::DrawGPUFrame(const GPUFrame &f)
{
  // the ROMs (once), the pens, gamma and the text layer (each frame)
  glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
  glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
  if (f.textile && f.textile != m_textileSource)
  {
    glBindTexture(GL_TEXTURE_2D, m_textile);
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 4096, 4096, GL_RED_INTEGER, GL_UNSIGNED_BYTE, f.textile);
    m_textileSource = f.textile;
  }
  if (f.tilemap && f.tilemap != m_tilemapSource)
  {
    glBindTexture(GL_TEXTURE_2D, m_tilemap);
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 1024, 1024, GL_RED_INTEGER, GL_UNSIGNED_INT, f.tilemap);
    m_tilemapSource = f.tilemap;
  }
  if (f.textPens.size() >= size_t(NamcoSystem22::SCREEN_WIDTH) * NamcoSystem22::SCREEN_HEIGHT)
  {
    glBindTexture(GL_TEXTURE_2D, m_textPens);
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, NamcoSystem22::SCREEN_WIDTH, NamcoSystem22::SCREEN_HEIGHT, GL_RED_INTEGER, GL_UNSIGNED_SHORT, f.textPens.data());
  }
  glBindTexture(GL_TEXTURE_2D, 0);
  glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
  if (f.pens)
  {
    glBindBuffer(GL_TEXTURE_BUFFER, m_pensBuffer);
    glBufferSubData(GL_TEXTURE_BUFFER, 0, 0x8000 * 4, f.pens);
  }
  if (f.gammaPROMs)
  {
    glBindBuffer(GL_TEXTURE_BUFFER, m_gammaBuffer);
    glBufferSubData(GL_TEXTURE_BUFFER, 0, 0x300, f.gammaPROMs);
  }
  if (f.super && f.spotRAM)
  {
    glBindBuffer(GL_TEXTURE_BUFFER, m_spotBuffer);
    glBufferSubData(GL_TEXTURE_BUFFER, 0, 0x400 * 2, f.spotRAM);
  }
  glBindBuffer(GL_TEXTURE_BUFFER, 0);
  if (f.super && f.spriteROM && f.spriteROM != m_spriteSource)
  {
    if (!m_spriteTiles)
      m_spriteTiles = CreateIntegerTexture(GL_R8UI, 4096, 4096, GL_RED_INTEGER, GL_UNSIGNED_BYTE);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glBindTexture(GL_TEXTURE_2D, m_spriteTiles);
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 4096, 4096, GL_RED_INTEGER, GL_UNSIGNED_BYTE, f.spriteROM);
    glBindTexture(GL_TEXTURE_2D, 0);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
    m_spriteSource = f.spriteROM;
  }

  glActiveTexture(GL_TEXTURE0 + UNIT_TEXTILE);
  glBindTexture(GL_TEXTURE_2D, m_textile);
  glActiveTexture(GL_TEXTURE0 + UNIT_TILEMAP);
  glBindTexture(GL_TEXTURE_2D, m_tilemap);
  glActiveTexture(GL_TEXTURE0 + UNIT_PENS);
  glBindTexture(GL_TEXTURE_BUFFER, m_pens);
  glActiveTexture(GL_TEXTURE0 + UNIT_GAMMA);
  glBindTexture(GL_TEXTURE_BUFFER, m_gamma);
  glActiveTexture(GL_TEXTURE0 + UNIT_TEXT);
  glBindTexture(GL_TEXTURE_2D, m_textPens);
  glActiveTexture(GL_TEXTURE0 + UNIT_SPRITES);
  glBindTexture(GL_TEXTURE_2D, m_spriteTiles);
  glActiveTexture(GL_TEXTURE0 + UNIT_SPOT);
  glBindTexture(GL_TEXTURE_BUFFER, m_spot);

  // 1. the background (Super 22: and the text layer under everything) and
  // the polygons, in our frame buffer
  GLint target = 0;
  glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &target);
  glBindFramebuffer(GL_FRAMEBUFFER, m_polyFBO);
  glViewport(0, 0, m_wideW, m_yPixels);
  if (f.super)
  {
    glDepthMask(GL_TRUE);   // (off from DrawFrame; glClear obeys it)
    glClearDepth(1.0);
    glClear(GL_DEPTH_BUFFER_BIT);
    m_mixShader.EnableShader();
    SetMixUniforms(f, 2, float(int(m_xOffset) - m_wideX), 0.0f, 0.0f, 0.0f);
    glBindVertexArray(m_imageVAO);
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    glBindVertexArray(0);
    m_mixShader.DisableShader();
  }
  else
  {
    glClearColor(float((f.bgColor >> 16) & 0xFF) / 255.0f, float((f.bgColor >> 8) & 0xFF) / 255.0f, float(f.bgColor & 0xFF) / 255.0f, 0.0f);
    glClear(GL_COLOR_BUFFER_BIT);
  }
  const size_t spriteStart = std::min(f.spriteStart, f.vertices.size());
  const size_t overTextStart = std::min(f.overTextStart, spriteStart);
  if (!f.vertices.empty())
  {
    glBindVertexArray(m_polyVAO);
    glBindBuffer(GL_ARRAY_BUFFER, m_polyVBO);
    glBufferData(GL_ARRAY_BUFFER, f.vertices.size() * sizeof(GPUVertex), f.vertices.data(), GL_STREAM_DRAW);

    // the corners, in whole rows
    const size_t rowSize = 1024 * 4;
    const size_t rows = (f.corners.size() + rowSize - 1) / rowSize;
    m_cornerRows.assign(f.corners.begin(), f.corners.end());
    m_cornerRows.resize(rows * rowSize);
    glActiveTexture(GL_TEXTURE0 + UNIT_CORNERS);
    glBindTexture(GL_TEXTURE_2D, m_corners);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA32F, 1024, GLsizei(rows), 0, GL_RGBA, GL_FLOAT, m_cornerRows.data());
  }
  const bool sprites = f.super && spriteStart < f.vertices.size();
  if (sprites)
  {
    // Super 22's sprites: their layer (each pixel the last drawn)
    glBindFramebuffer(GL_FRAMEBUFFER, m_spriteFBO);
    const GLuint none[4] = { 0, 0, 0, 0 };
    glClearBufferuiv(GL_COLOR, 0, none);
    m_spriteShader.EnableShader();
    SetPolyUniforms(m_spriteShader, f);
    glDrawArrays(GL_TRIANGLES, GLint(spriteStart), GLsizei(f.vertices.size() - spriteStart));
    m_spriteShader.DisableShader();
  }
  auto drawPolygons = [&](size_t first, size_t end)
  {
    glBindFramebuffer(GL_FRAMEBUFFER, m_polyFBO);
    if (first >= end)
      return;
    m_polyShader.EnableShader();
    SetPolyUniforms(m_polyShader, f);
    if (f.super)
    {
      // alpha: the colour weighed by the second output; the frame buffer's
      // alpha replaced. The depth: the last polygon drawn's
      glEnable(GL_BLEND);
      glBlendEquation(GL_FUNC_ADD);
      glBlendFuncSeparate(GL_SRC1_ALPHA, GL_ONE_MINUS_SRC1_ALPHA, GL_ONE, GL_ZERO);
      glEnable(GL_DEPTH_TEST);
      glDepthFunc(GL_ALWAYS);
      glDepthMask(GL_TRUE);
    }
    glDrawArrays(GL_TRIANGLES, GLint(first), GLsizei(end - first));
    glDisable(GL_BLEND);
    glDisable(GL_DEPTH_TEST);
    m_polyShader.DisableShader();
  };
  // the sprite layer's pixels (of one priority class, or all: -1) mixed into
  // the polygons' colour where nearer than the polygons
  auto mixSprites = [&](int spriteClass)
  {
    glBindFramebuffer(GL_FRAMEBUFFER, m_spriteMixFBO);
    glActiveTexture(GL_TEXTURE0 + UNIT_SPRITE_LAYER);
    glBindTexture(GL_TEXTURE_2D, m_spriteLayer);
    glActiveTexture(GL_TEXTURE0 + UNIT_POLY_DEPTH);
    glBindTexture(GL_TEXTURE_2D, m_polyDepth);
    glEnable(GL_BLEND);
    glBlendEquation(GL_FUNC_ADD);
    glBlendFuncSeparate(GL_SRC1_ALPHA, GL_ONE_MINUS_SRC1_ALPHA, GL_ONE, GL_ZERO);
    m_spriteMixShader.EnableShader();
    glUniform1i(m_spriteMixShader.uniformLocMap["spriteClass"], spriteClass);
    glBindVertexArray(m_imageVAO);
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    glBindVertexArray(m_polyVAO);
    m_spriteMixShader.DisableShader();
    glDisable(GL_BLEND);
  };
  if (f.priorityClasses)
  {
    // Super 22: the polygons and sprites under the text layer, by depth; then
    // the ones over it, by depth among themselves, over all of those (a
    // translucent polygon over it blends with a sprite under it)
    drawPolygons(0, overTextStart);
    if (sprites)
      mixSprites(0);
    glBindFramebuffer(GL_FRAMEBUFFER, m_polyFBO);
    glDepthMask(GL_TRUE);
    glClearDepth(1.0);
    glClear(GL_DEPTH_BUFFER_BIT);
    drawPolygons(overTextStart, spriteStart);
    if (sprites)
      mixSprites(1);
  }
  else
  {
    drawPolygons(0, spriteStart);
    if (sprites)
      mixSprites(-1);
  }
  glBindVertexArray(0);
  glBindBuffer(GL_ARRAY_BUFFER, 0);

  // 2. the text layer and the mixer, into the target
  glBindFramebuffer(GL_FRAMEBUFFER, GLuint(target));
  glViewport(m_wideX, m_yOffset, m_wideW, m_yPixels);
  glActiveTexture(GL_TEXTURE0 + UNIT_POLYS);
  glBindTexture(GL_TEXTURE_2D, m_polyColor);
  m_mixShader.EnableShader();
  SetMixUniforms(f, f.super ? 1 : 0, float(m_xOffset), float(m_yOffset), float(m_wideX), float(m_yOffset));
  glBindVertexArray(m_imageVAO);
  glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
  glBindVertexArray(0);
  m_mixShader.DisableShader();

  for (int unit = UNIT_TEXTILE; unit <= UNIT_CORNERS; unit++)
  {
    glActiveTexture(GL_TEXTURE0 + unit);
    glBindTexture(GL_TEXTURE_2D, 0);
    glBindTexture(GL_TEXTURE_BUFFER, 0);
  }
  glActiveTexture(GL_TEXTURE0);
}

void CNamcoSystem22Render::DrawSoftwareImage(const VideoFrame &frame)
{
  const unsigned w = NamcoSystem22::SCREEN_WIDTH, h = NamcoSystem22::SCREEN_HEIGHT;
  if (frame.softwareImage.size() < size_t(w) * h)
    return;
  glViewport(m_xOffset, m_yOffset, m_xPixels, m_yPixels);
  glActiveTexture(GL_TEXTURE0);
  glBindTexture(GL_TEXTURE_2D, m_softwareTexture);
  glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
  glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, w, h, GL_BGRA, GL_UNSIGNED_INT_8_8_8_8_REV, frame.softwareImage.data());
  m_imageShader.EnableShader();
  glUniform1i(m_imageShader.uniformLocMap["tex"], 0);
  glBindVertexArray(m_imageVAO);
  glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
  glBindVertexArray(0);
  m_imageShader.DisableShader();
  glBindTexture(GL_TEXTURE_2D, 0);
}

void CNamcoSystem22Render::DrawFrame(const VideoFrame &frame)
{
  if (!m_ready)
    return;

  if (m_aaTarget)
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
  const bool wide = m_wideScreen && frame.valid && frame.gpu && m_gpuReady;
  m_wideX = wide ? 0 : int(m_xOffset);
  m_wideW = wide ? int(m_totalXPixels) : int(m_xPixels);

  if (frame.valid)
  {
    if (frame.gpu && m_gpuReady)
      DrawGPUFrame(*frame.gpu);
    else
      DrawSoftwareImage(frame);
  }

  if (!m_dumpFile.empty())
  {
    // the viewable area (with wide screen, the whole width)
    const unsigned dumpX = unsigned(m_wideX), dumpW = unsigned(m_wideW);
    std::shared_ptr<uint8_t> pixels(new uint8_t[size_t(dumpW) * m_yPixels * 4], std::default_delete<uint8_t[]>());
    glReadPixels(dumpX, m_yOffset, dumpW, m_yPixels, GL_RGBA, GL_UNSIGNED_BYTE, pixels.get());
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

Result CNamcoSystem22Render::Init(unsigned xOffset, unsigned yOffset, unsigned xRes, unsigned yRes, unsigned totalXRes, unsigned totalYRes, unsigned aaTarget, UpscaleMode upscaleMode)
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
    ErrorLog("Namco System 22 renderer: unable to compile the image shaders.");
    return Result::FAIL;
  }
  FindUniforms(m_imageShader, { "tex" });
  glGenTextures(1, &m_softwareTexture);
  glBindTexture(GL_TEXTURE_2D, m_softwareTexture);
  glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, NamcoSystem22::SCREEN_WIDTH, NamcoSystem22::SCREEN_HEIGHT, 0, GL_BGRA, GL_UNSIGNED_INT_8_8_8_8_REV, nullptr);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
  glBindTexture(GL_TEXTURE_2D, 0);

  m_gpuReady = InitGPU();   // (if not, the software renderer still works)
  m_ready = true;
  return Result::OKAY;
}

CNamcoSystem22Render::~CNamcoSystem22Render()
{
  GLuint textures[] = { m_softwareTexture, m_polyColor, m_polyDepth, m_spriteLayer, m_corners, m_textile, m_tilemap, m_pens, m_gamma, m_textPens, m_spriteTiles, m_spot };
  for (GLuint t : textures)
    if (t)
      glDeleteTextures(1, &t);
  GLuint buffers[] = { m_polyVBO, m_pensBuffer, m_gammaBuffer, m_spotBuffer };
  for (GLuint b : buffers)
    if (b)
      glDeleteBuffers(1, &b);
  GLuint fbos[] = { m_polyFBO, m_spriteFBO, m_spriteMixFBO };
  for (GLuint fbo : fbos)
    if (fbo)
      glDeleteFramebuffers(1, &fbo);
  if (m_polyVAO)
    glDeleteVertexArrays(1, &m_polyVAO);
  if (m_imageVAO)
    glDeleteVertexArrays(1, &m_imageVAO);
}
