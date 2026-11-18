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
 * Model1Render.cpp
 *
 * The frame is drawn in the order of MAME's screen_update_model1():
 *
 *  1. The tilemap layers below the 3D (opaque, includes the backdrop pen).
 *  2. The 3D quads of the below-HUD pass, batch by batch, each batch clipped
 *     to its viewport with the scissor rectangle.
 *  3. The HUD tilemap layers (alpha blended: alpha is 0 where they're empty).
 *  4. The 3D quads of the above-HUD pass. The hardware lets them show only
 *     through dark HUD pixels; MAME snapshots the image, draws the pass and
 *     puts back the snapshot's bright pixels (any channel above 8). The same
 *     is done here with a copy of the frame buffer.
 *
 * Quads are flat colored, so splitting them into two triangles changes
 * nothing. Moire quads (the hardware's translucency) draw every other pixel
 * of the native 496x384 grid, so the checkerboard looks the same at any
 * resolution. Wireframe quads are drawn as lines one native pixel wide.
 *
 * The Model 2 fragment shader is based on original work by R. Belmont, Olivier
 * Galibert, ElSemi, Angelo Salese and Matthew Daniels in MAME (model2rd.ipp),
 * and its log2 table on original work by Aaron Giles in MAME
 * (voodoo_render.cpp). Portions Copyright (c) R. Belmont, Olivier Galibert,
 * ElSemi, Angelo Salese, Matthew Daniels and Aaron Giles, used under the BSD
 * 3-Clause License: see Docs/README.txt.
 */

#include "Model1Render.h"
#include "OSD/Logger.h"
#include "Util/BMPFile.h"
#include <algorithm>
#include <cmath>
#include <memory>
#include <cstddef>
#include <string>

using Model1::SCREEN_WIDTH;
using Model1::SCREEN_HEIGHT;

static const char s_quadVertexShader[] = R"glsl(
#version 410 core

layout(location = 0) in vec2  inPos;      // native screen coordinates (y down)
layout(location = 1) in vec4  inColor;
layout(location = 2) in float inMoire;

uniform vec2 screenSize;                  // 496, 384
uniform vec2 xMap;                        // native x to clip space x: scale, offset (wide screen: the whole width)

out vec4 fsColor;
flat out float fsMoire;

void main(void)
{
  gl_Position = vec4(inPos.x * xMap.x + xMap.y, 1.0 - inPos.y / screenSize.y * 2.0, 0.0, 1.0);
  fsColor = inColor;
  fsMoire = inMoire;
}
)glsl";

static const char s_quadFragmentShader[] = R"glsl(
#version 410 core

uniform vec2 screenSize;                  // 496, 384
uniform vec4 viewport;                    // x, y, width, height of the viewable area in the frame buffer

uniform int transparency;                 // moire: 0 = output pixel checkerboard, 1 = native grid checkerboard, 2 = blended,
                                          // 3 = blended in linear light (DrawRuns())

in vec4 fsColor;
flat in float fsMoire;

out vec4 fragColor;

vec3 SrgbToLinear(vec3 c)
{
  return mix(c / 12.92, pow((c + 0.055) / 1.055, vec3(2.4)), step(0.04045, c));
}

void main(void)
{
  if (fsMoire > 0.5)
  {
    if (transparency >= 2)
    {
      fragColor = vec4(transparency == 3 ? SrgbToLinear(fsColor.rgb) : fsColor.rgb, 0.5);
      return;
    }
    // checkerboard: MAME draws pixels where (x ^ y) & 1 == 0, y down. On the
    // output's pixels from the viewable area's top left (at 496x384 the native
    // grid), or on the native pixel grid (scaled with the resolution)
    ivec2 p = transparency == 1 ? ivec2(floor((gl_FragCoord.xy - viewport.xy) * screenSize / viewport.zw))
                                : ivec2(floor(gl_FragCoord.xy - viewport.xy));
    int x = p.x;
    int y = (transparency == 1 ? int(screenSize.y) : int(viewport.w)) - 1 - p.y;
    if (((x ^ y) & 1) != 0)
      discard;
  }
  fragColor = vec4(fsColor.rgb, 1.0);
}
)glsl";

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

// Preceded by "#version" and "#define UPSCALEMODE n" (UpscaleMode: 0 nearest,
// 1 biquintic, 2 bilinear, 3 bicubic). The tilemap layers are scaled with the
// same filters as the Model 3 2D layers (Shaders2D.h).
static const char s_imageFragmentShader[] = R"glsl(
uniform sampler2D tex;
uniform sampler2D snapshot;               // copy of the frame buffer (mode 2)
uniform int mode;                         // 0 = opaque, 1 = alpha blended, 2 = bright snapshot pixels only, 3 = opaque, unfiltered

in vec2 fsTexCoord;

out vec4 fragColor;

#if (UPSCALEMODE == 1)
// smoothstep instead of linear, remapping to a bilinear lookup
vec4 biquintic(sampler2D sampler, vec2 uv)
{
  vec2 ts = vec2(textureSize(sampler,0));
  uv = uv*ts + 0.5;

  vec2 i = floor(uv);
  vec2 f = uv - i;
  f = f*f*f*(f*(f*6.0-15.0)+10.0) - 0.5;

  uv = (i + f)/ts;
  return texture(sampler, uv);
}
#endif

#if (UPSCALEMODE == 3)
// 4x4 bicubic filter using 4 bilinear texture lookups
vec4 cubic(float v) {
  vec4 n = vec4(1.0, 2.0, 3.0, 4.0) - v;
  vec4 s = n * n * n;
  float x = s.x;
  float y = s.y - 4.0 * s.x;
  float z = s.z - 4.0 * s.y + 6.0 * s.x;
  float w = 6.0 - x - y - z;
  return vec4(x, y, z, w) * (1.0 / 6.0);
}
vec4 bicubic(sampler2D sampler, vec2 uv) {
  vec2 invTexSize = 1.0 / vec2(textureSize(sampler,0));
  uv = uv * vec2(textureSize(sampler,0)) - 0.5;
  vec2 uvi = floor(uv);
  vec2 fxy = uv-uvi;
  vec4 xcubic = cubic(fxy.x);
  vec4 ycubic = cubic(fxy.y);
  vec4 c = uvi.xxyy + vec2(-0.5, 1.5).xyxy;
  vec4 s = vec4(xcubic.xz + xcubic.yw, ycubic.xz + ycubic.yw);
  vec4 offset = c + vec4(xcubic.yw, ycubic.yw) / s;
  offset *= invTexSize.xxyy;
  vec4 sample0 = texture(sampler, offset.xz);
  vec4 sample1 = texture(sampler, offset.yz);
  vec4 sample2 = texture(sampler, offset.xw);
  vec4 sample3 = texture(sampler, offset.yw);
  float sx = s.x / (s.x + s.y);
  float sy = s.z / (s.z + s.w);
  return mix(mix(sample3, sample2, sx), mix(sample1, sample0, sx), sy);
}
#endif

vec4 Sample(vec2 uv)
{
#if (UPSCALEMODE == 3)
  return bicubic(tex, uv);
#elif (UPSCALEMODE == 1)
  return vec4(biquintic(tex, uv).rgb, texture(tex, uv).a);
#else
  return texture(tex, uv);
#endif
}

void main(void)
{
  if (mode == 2)
  {
    vec4 c = texelFetch(snapshot, ivec2(gl_FragCoord.xy), 0);
    if (all(lessThanEqual(c.rgb, vec3(8.5 / 255.0))))
      discard;
    fragColor = vec4(c.rgb, 1.0);
    return;
  }
  if (mode == 3)
  {
    fragColor = vec4(texture(tex, fsTexCoord).rgb, 1.0);
    return;
  }
  vec4 c = Sample(fsTexCoord);
  if (mode == 1)
  {
    // As the Model 3 layers: blended by alpha, which the filters smooth at the edges
    if (c.a <= 0.0)
      discard;
    fragColor = c;
  }
  else
    fragColor = vec4(c.rgb, 1.0);
}
)glsl";



/******************************************************************************
 Model 2 3D pass
******************************************************************************/

/*
 * MAME's Model 2 rasterizer (model2rd.ipp) as a fragment shader: the same
 * integer texel addressing, mipmap selection, bilinear filtering,
 * microtextures, translucency, luma lookup and colour tables, per pixel of the
 * output. Pixel tests (viewport, checkerboard) are on the native 496x384 grid.
 * The polygons come back to front (see Model2::CVideo::BuildGPU()).
 */

// System 32: the mixer (CSystem32Video::MixLine) for each output pixel. The
// tilemap layers come in colour (5 bits << 3, alpha 0 where transparent, the
// transparent pixels given a neighbour's colour), the sprite frame buffer as
// raw pixels; the layer order for each sprite group, the blending and the
// shadows as the hardware's mixer. The tilemap layers are upscaled with the
// 2D layer filter (UpscaleMode); a layer is there where its alpha is >= 0.5.
// Nearest: the hardware's integer arithmetic exactly (the CPU mixer's
// output); filtered, the same in fractions of the 5 bit levels.
// Preceded by "#version" and "#define UPSCALEMODE n".
static const char s_s32FragmentShader[] = R"glsl(

uniform sampler2DArray layers;            // TEXT, NBG0-3, BITMAP, BACKGROUND (slice 6)
uniform usampler2D     sprTaps;           // sprite frame buffer: the four raw source pixels around each output pixel
uniform sampler2D      sprWeights;        // ...and the bilinear weights between them
uniform vec2  sprScale;                   // its pixels per native pixel
uniform usamplerBuffer palette;           // 0x4000 x 16 bit
uniform vec2  nativeSize;                 // width, 224
uniform ivec4 order[128];                 // [group * 8 + i]: slice (7 = sprites), palette base, mixshift | coloroffs << 4 | sprblendmask << 8, blendmask
uniform ivec2 sprPal[16];                 // per sprite group: palette base, mixshift
uniform ivec4 sprParams;                  // group shift, group mask, shadow mask, pixel mask
uniform int   sprShadow;
uniform ivec2 sprFlip;
uniform ivec3 rgbOffs[3];
uniform int   blendFactor;

in vec2 fsTexCoord;
out vec4 fragColor;

const int SPRITES = 7;
const int BACKGROUND = 6;

ivec2 p;
int sprpix;                               // the sprite pixel (priority group, shadow bits)
vec3 sprRGB;                              // and its colour

vec3 Palette(int index)
{
  int c = int(texelFetch(palette, index & 0x3fff).r);
  return vec3(c & 0x1f, (c >> 5) & 0x1f, (c >> 10) & 0x1f);
}

#if (UPSCALEMODE == 1)
// smoothstep instead of linear, remapping to a bilinear lookup
vec4 SampleLayer(int slice)
{
  vec2 ts = vec2(textureSize(layers, 0).xy);
  vec2 uv = fsTexCoord * ts + 0.5;
  vec2 i = floor(uv);
  vec2 f = uv - i;
  f = f * f * f * (f * (f * 6.0 - 15.0) + 10.0) - 0.5;
  return texture(layers, vec3((i + f) / ts, float(slice)));
}
#elif (UPSCALEMODE == 3)
// 4x4 bicubic filter using 4 bilinear lookups
vec4 Cubic(float v)
{
  vec4 n = vec4(1.0, 2.0, 3.0, 4.0) - v;
  vec4 s = n * n * n;
  float x = s.x;
  float y = s.y - 4.0 * s.x;
  float z = s.z - 4.0 * s.y + 6.0 * s.x;
  float w = 6.0 - x - y - z;
  return vec4(x, y, z, w) * (1.0 / 6.0);
}
vec4 SampleLayer(int slice)
{
  vec2 ts = vec2(textureSize(layers, 0).xy);
  vec2 inv = 1.0 / ts;
  vec2 uv = fsTexCoord * ts - 0.5;
  vec2 uvi = floor(uv);
  vec2 fxy = uv - uvi;
  vec4 xc = Cubic(fxy.x), yc = Cubic(fxy.y);
  vec4 c = uvi.xxyy + vec2(-0.5, 1.5).xyxy;
  vec4 s = vec4(xc.xz + xc.yw, yc.xz + yc.yw);
  vec4 o = (c + vec4(xc.yw, yc.yw) / s) * inv.xxyy;
  vec4 s0 = texture(layers, vec3(o.xz, float(slice)));
  vec4 s1 = texture(layers, vec3(o.yz, float(slice)));
  vec4 s2 = texture(layers, vec3(o.xw, float(slice)));
  vec4 s3 = texture(layers, vec3(o.yw, float(slice)));
  float sx = s.x / (s.x + s.y);
  float sy = s.z / (s.z + s.w);
  return mix(mix(s3, s2, sx), mix(s1, s0, sx), sy);
}
#elif (UPSCALEMODE == 2)
vec4 SampleLayer(int slice)
{
  return texture(layers, vec3(fsTexCoord, float(slice)));
}
#else
vec4 SampleLayer(int slice)
{
  return texelFetch(layers, ivec3(p, slice), 0);
}
#endif

// The topmost non-transparent pixel from entry 'from' down: its entry, and its colour
int FindPixel(int group, int from, out vec3 rgb, inout int shadow)
{
  for (int i = from; i < 8; i++)
  {
    ivec4 e = order[group * 8 + i];
    int mixshift = e.z & 3;
    if (e.x != SPRITES)
    {
      vec4 c = SampleLayer(e.x);
      if (c.a >= 0.5 || e.x == BACKGROUND)
      {
#if (UPSCALEMODE == 0)
        rgb = vec3(ivec3(round(c.rgb * 255.0)) >> 3);
#else
        rgb = c.rgb * (255.0 / 8.0);
#endif
        return i;
      }
    }
    else
    {
      int pix = sprpix;
      shadow = ~pix & sprParams.z;
      if ((pix & 0x7fff) != 0x7fff)
      {
        pix &= sprParams.w;
        if ((pix & 0x7ffe) != sprShadow)
        {
          rgb = sprRGB;
          return i;
        }
        shadow = 1;
      }
    }
  }
  rgb = vec3(0.0);
  return 7;
}

// A sprite pixel's colour through its group's palette base, alpha 0 where it
// has none (transparent, or a shadow)
vec4 SpriteColour(int v)
{
  int pix = v & sprParams.w;
  if ((v & 0x7fff) == 0x7fff || (pix & 0x7ffe) == sprShadow)
    return vec4(0.0);
  ivec2 pal = sprPal[(v >> sprParams.x) & sprParams.y];
  return vec4(Palette(pal.x + ((pix >> pal.y) & 0xfff0) + (pix & 0x0f)), 1.0);
}

// The sprite layer: the four source pixels (all the same, weights 0, unless
// filtered) blended as the Model 3 bilinear filter does with alpha tested
// textures, transparent pixels taking their neighbours' colour. There if the
// blended alpha is >= 0.5, as the pixel that weighs most of those with a
// colour; otherwise the one that weighs most of those without.
void SpritePixel()
{
  vec2 n = fsTexCoord * nativeSize;
  vec2 sn = vec2(sprFlip.x != 0 ? nativeSize.x - n.x : n.x, sprFlip.y != 0 ? 224.0 - n.y : n.y);
  ivec2 tp = clamp(ivec2(floor(sn * sprScale)), ivec2(0), textureSize(sprTaps, 0) - 1);
  uvec4 t = texelFetch(sprTaps, tp, 0);
  vec2 f = texelFetch(sprWeights, tp, 0).rg;

  vec4 p0q0 = SpriteColour(int(t.x));
  vec4 p1q0 = SpriteColour(int(t.y));
  vec4 p0q1 = SpriteColour(int(t.z));
  vec4 p1q1 = SpriteColour(int(t.w));
  float w[4] = float[](( 1.0 - f.x) * (1.0 - f.y), f.x * (1.0 - f.y), (1.0 - f.x) * f.y, f.x * f.y);
  float a[4] = float[](p0q0.a, p1q0.a, p0q1.a, p1q1.a);

  // as texBiLinear() (R3DShaderCommon.h)
  if(p0q0.a > p1q0.a)		{ p1q0.rgb = p0q0.rgb; }
  if(p0q0.a > p0q1.a)		{ p0q1.rgb = p0q0.rgb; }

  if(p1q0.a > p0q0.a)		{ p0q0.rgb = p1q0.rgb; }
  if(p1q0.a > p1q1.a)		{ p1q1.rgb = p1q0.rgb; }

  if(p0q1.a > p0q0.a)		{ p0q0.rgb = p0q1.rgb; }
  if(p0q1.a > p1q1.a)		{ p1q1.rgb = p0q1.rgb; }

  if(p1q1.a > p0q1.a)		{ p0q1.rgb = p1q1.rgb; }
  if(p1q1.a > p1q0.a)		{ p1q0.rgb = p1q1.rgb; }

  vec4 pInterp_q0 = mix( p0q0, p1q0, f.x );
  vec4 pInterp_q1 = mix( p0q1, p1q1, f.x );
  vec4 c = mix( pInterp_q0, pInterp_q1, f.y );

  bool there = c.a >= 0.5;
  int best = -1;
  for (int i = 0; i < 4; i++)
    if ((a[i] > 0.5) == there && (best < 0 || w[i] > w[best]))
      best = i;
  sprpix = int(t[best]);
  sprRGB = c.rgb;
}

void main(void)
{
  p = clamp(ivec2(floor(fsTexCoord * nativeSize)), ivec2(0), ivec2(nativeSize) - 1);
  SpritePixel();
  int group = (sprpix >> sprParams.x) & sprParams.y;

  int shadow = 0;
  vec3 rgb;
  int first = FindPixel(group, 0, rgb, shadow);
  ivec4 fe = order[group * 8 + first];
  rgb += vec3(rgbOffs[(fe.z >> 4) & 3]);

  // blending with the next layer down
  if (fe.w != 0)
  {
    vec3 rgb2;
    int second = FindPixel(group, first + 1, rgb2, shadow);
    ivec4 se = order[group * 8 + second];
    int laynum = se.x == SPRITES ? 6 : (se.x == BACKGROUND ? 7 : se.x);   // the hardware's layer numbers
    int sprblendmask = (fe.z >> 8) & 0xffff;
    if (((fe.w >> laynum) & 1) != 0 && (se.x != SPRITES || ((sprblendmask >> group) & 1) != 0))
    {
      rgb2 += vec3(rgbOffs[(se.z >> 4) & 3]);
      rgb = (rgb * float(7 - blendFactor) + rgb2 * float(blendFactor + 1)) / 8.0;
#if (UPSCALEMODE == 0)
      rgb = floor(rgb);
#endif
    }
  }

  if (shadow != 0)
  {
    rgb *= 0.5;
#if (UPSCALEMODE == 0)
    rgb = floor(rgb);
#endif
  }
  rgb = clamp(rgb, vec3(0.0), vec3(31.0));
  fragColor = vec4(rgb * 8.0 / 255.0, 1.0);
}
)glsl";

// System 32 sprites (CSystem32Video::DrawOneSprite), one instance per sprite
// record, drawn in the list's order into the sprite frame buffer at the
// output resolution. The quad is the sprite on screen within the inclusive
// clip; the fragment shader maps the pixel back to the sprite's source pixels
// as the hardware's zoom does (unfiltered: exactly, for each native pixel).
// Records (8 x ivec4, see System32GPUFrame):
//  0  left, top, width, height on screen
//  1  flags (1 flip X, 2 flip Y, 4 8 bpp, 8 from sprite RAM, 16 indirect, 32 shadow), transparent value, X zoom, Y zoom (16.16)
//  2  source width (words), height (rows), address, ROM bank
//  3  inclusive clip left, right, top, bottom
//  4  exclusive clip left, right, top, bottom
//  5  colour, indirect transparency mask, row end table offset (-1: none), sprite RAM snapshot base
//  6, 7  the indirect palette (16 x 16 bit)
static const char s_s32SpriteVertexShader[] = R"glsl(
#version 410 core

uniform isamplerBuffer records;
uniform int  base;
uniform vec2 extent;                      // the target's size in native pixels

flat out int rec;

void main(void)
{
  rec = (base + gl_InstanceID) * 8;
  ivec4 r0 = texelFetch(records, rec);
  ivec4 ci = texelFetch(records, rec + 3);
  vec2 lo = vec2(max(r0.x, ci.x), max(r0.y, ci.z));
  vec2 hi = max(vec2(min(r0.x + r0.z, ci.y + 1), min(r0.y + r0.w, ci.w + 1)), lo);
  vec2 corner = vec2(gl_VertexID & 1, gl_VertexID >> 1);
  gl_Position = vec4(mix(lo, hi, corner) / extent * 2.0 - 1.0, 0.0, 1.0);   // native row 0 is the target's row 0
}
)glsl";

static const char s_s32SpriteFragmentShader[] = R"glsl(
#version 410 core

uniform isamplerBuffer records;
uniform usamplerBuffer rom;               // sprite ROM, 32-bit words
uniform usamplerBuffer ram;               // sprite RAM snapshots, 32-bit words
uniform usamplerBuffer rowEnds;
uniform int  romWords;
uniform vec2 scale;                       // target pixels per native pixel
uniform bool filtering;

flat in int rec;

layout(location = 0) out uvec4 outTaps;
layout(location = 1) out vec2  outWeights;

ivec4 R0, R1, R2, R5, R6, R7;

// i * zoom >> 16 without overflowing
int Zoom(int i, int zoom)
{
  return i * (zoom >> 16) + ((i * (zoom & 0xffff)) >> 16);
}

uint Word(int row, int w)
{
  int index = R2.z + row * R2.x + w;
  if ((R1.x & 8) != 0)
    return texelFetch(ram, R5.w + (index & 0x7fff)).r;
  index = (R2.w << 20) | (index & 0xfffff);
  return index < romWords ? texelFetch(rom, index).r : 0u;
}

int Indirect(int i)
{
  ivec4 t = i < 8 ? R6 : R7;
  int v = t[(i & 7) >> 1];
  return ((i & 1) != 0) ? ((v >> 16) & 0xffff) : (v & 0xffff);
}

// The value the hardware draws for a source pixel, or -1 where nothing is
int Pixel(int s, int row)
{
  int flags = R1.x;
  bool bpp8 = (flags & 4) != 0;
  int ppw = bpp8 ? 4 : 8, bits = bpp8 ? 8 : 4, mask = bpp8 ? 0xff : 0x0f;
  if (s < 0 || row < 0 || s >= ppw * R2.x || row >= R2.y)
    return -1;
  int w = s / ppw, p = s - w * ppw;
  if (R5.z >= 0 && w > int(texelFetch(rowEnds, R5.z + row).r))
    return -1;   // after the end code
  int pix = int((Word(row, w) >> uint(32 - bits * (p + 1))) & uint(mask));
  int trans = (p == 0 || p == ppw - 1) ? R1.y : 0;   // the first and last pixel of a word may be the end value
  if (pix == trans)
    return -1;
  if ((flags & 16) == 0)
    return pix == 0 ? -1 : (R5.x | pix);
  int ind = bpp8 ? (Indirect(pix >> 4) | (pix & 0x0f)) : Indirect(pix);
  return (ind & R5.y) == R5.y ? -1 : ind;
}

void main(void)
{
  R0 = texelFetch(records, rec);
  R1 = texelFetch(records, rec + 1);
  R2 = texelFetch(records, rec + 2);
  R5 = texelFetch(records, rec + 5);
  R6 = texelFetch(records, rec + 6);
  R7 = texelFetch(records, rec + 7);

  vec2 n = gl_FragCoord.xy / scale;       // native pixels
  ivec2 np = ivec2(floor(n));
  ivec4 co = texelFetch(records, rec + 4);
  if (np.x >= co.x && np.x <= co.y && np.y >= co.z && np.y <= co.w)
    discard;

  // the distance into the sprite on screen, in the drawing direction
  float ix = (R1.x & 1) != 0 ? float(R0.x + R0.z) - n.x : n.x - float(R0.x);
  float iy = (R1.x & 2) != 0 ? float(R0.y + R0.w) - n.y : n.y - float(R0.y);

  int v[4];
  vec2 f = vec2(0.0);
  if (!filtering)
  {
    int pix = Pixel(Zoom(int(floor(ix)), R1.z), Zoom(int(floor(iy)), R1.w));
    if (pix < 0)
      discard;
    v = int[](pix, pix, pix, pix);
  }
  else
  {
    vec2 u = vec2(ix * float(R1.z), iy * float(R1.w)) / 65536.0 - 0.5;
    ivec2 i0 = ivec2(floor(u));
    f = u - vec2(i0);
    v = int[](Pixel(i0.x, i0.y), Pixel(i0.x + 1, i0.y), Pixel(i0.x, i0.y + 1), Pixel(i0.x + 1, i0.y + 1));
    float a = mix(mix(v[0] >= 0 ? 1.0 : 0.0, v[1] >= 0 ? 1.0 : 0.0, f.x), mix(v[2] >= 0 ? 1.0 : 0.0, v[3] >= 0 ? 1.0 : 0.0, f.x), f.y);
    if (a < 0.5)
      discard;
  }

  // shadow sprites clear bit 15 of what is there (drawn with a logical AND)
  bool shadow = (R1.x & 32) != 0;
  uvec4 taps;
  for (int i = 0; i < 4; i++)
    taps[i] = v[i] < 0 ? 0xffffu : (shadow ? 0x7fffu : uint(v[i]));
  outTaps = taps;
  outWeights = shadow ? vec2(1.0) : f;
}
)glsl";

// The engine's frame buffer (416 x 224, R16UI) into a sprite target, unfiltered
static const char s_s32CopyFragmentShader[] = R"glsl(
#version 410 core

uniform usampler2D src;
uniform vec2 scale;

layout(location = 0) out uvec4 outTaps;
layout(location = 1) out vec2  outWeights;

void main(void)
{
  ivec2 p = clamp(ivec2(floor(gl_FragCoord.xy / scale)), ivec2(0), textureSize(src, 0) - 1);
  outTaps = uvec4(texelFetch(src, p, 0).r);
  outWeights = vec2(0.0);
}
)glsl";

static const char s_m2VertexShader[] = R"glsl(
#version 410 core

layout(location = 0) in vec3  inPos;      // homogeneous native screen coordinates (y down), w = z
layout(location = 1) in vec2  inUV;       // texture coordinates
layout(location = 2) in vec4  inClip;     // viewport x1, y1, x2, y2 (native, inclusive)
layout(location = 3) in uvec3 inData;     // texture header 0|1, 2|3, luma|lod

uniform vec2 screenSize;                  // 496, 384
uniform vec2 xMap;                        // native x to clip space x: scale, offset (wide screen: the whole width)
const float nearW = 1.0 / 16384.0;        // the near plane (the board's w is >= 0.5 or so)

out vec2       fsUV;                      // perspective correct
flat out vec4  fsClip;
flat out uvec3 fsData;

void main(void)
{
  // z = w - 2 near: the clipping in z keeps w >= near (in front of the eye;
  // a plane at w = 0 would put the clipped vertices at infinity)
  gl_Position = vec4(inPos.x * xMap.x + xMap.y * inPos.z, inPos.z - inPos.y / (screenSize.y * 0.5), inPos.z - 2.0 * nearW, inPos.z);
  fsUV = inUV;
  fsClip = inClip;
  fsData = inData;
}
)glsl";

static const char s_m2FragmentShader[] = R"glsl(
#version 410 core

uniform vec2 screenSize;                  // 496, 384
uniform vec4 viewport;                    // x, y, width, height of the viewable area in the frame buffer
uniform int  transparency;                // checkerboard: 0 = output pixels, 1 = native grid, 2 = blended,
                                          // 3 = blended in linear light (DrawRuns())
uniform usampler2D     texRAM0;           // texture RAM 0: 2x2 texel blocks, a mip level per hardware level
uniform usampler2D     texRAM1;           // texture RAM 1
uniform usamplerBuffer lumaRAM;           // 8-bit
uniform usamplerBuffer colorXlat;         // 16-bit
uniform usamplerBuffer palRAM;            // 16-bit
uniform usamplerBuffer gammaTable;        // 8-bit

in vec2       fsUV;
flat in vec4  fsClip;
flat in uvec3 fsData;
vec3 fsP;                                 // 1/z, u/z, v/z

out vec4 fragColor;

// voodoo_render.cpp's fast_log2 (as MAME's rasterizer). The table is a
// uniform (s_m2Log2Table, set after linking): a constant array indexed per
// pixel is copied to scratch memory by some drivers (AMD's), a uniform array
// is read from the constant buffer
uniform uint log2Table[128];

int fastLog2(float value)
{
  if (value < 0.0)
    return 0;
  uint ival = floatBitsToUint(value) >> 16;
  int e = int(ival >> 7) - 127;
  return e * 256 + int(log2Table[ival & 127u]);
}

uint LERP(uint x, uint y, uint a)
{
  return (x + (((y - x) * a) >> 8)) & 0x00ff00ffu;
}

// (a branch, not ?:, so that only one of the fetches is made)
uint sheetBlock(uint sheet, ivec2 p, int level)
{
  if (sheet == 0u)
    return texelFetch(texRAM0, p, level).r;
  return texelFetch(texRAM1, p, level).r;
}

// A texel of mip level 'level' (0 for microtextures) at x, y of the texture
// at baseX, baseY (the level's position in the logical 2048x1024 sheet)
uint getTexel(uint baseX, uint baseY, int x, int y, uint sheet, int level)
{
  int x2 = int(baseX) + x;
  int y2 = int(baseY) + y;
  uint texel = 0u;
  // the level's image: the bottom right (2048 >> level) x (1024 >> level)
  int lx = 2048 - (2048 >> level);
  int ly = 1024 - (1024 >> level);
  if (level <= 9 && x2 >= lx && x2 < 2048 && y2 >= ly && y2 < 1024)
    texel = sheetBlock(sheet, ivec2((x2 - lx) >> 1, (y2 - ly) >> 1), level);
  else
  {
    // past the sheet's edges: the RAM address as MAME (the sheet is stored
    // folded, 1024x2048) in level 0 (the first half of the RAM, as uploaded)
    if (x2 >= 1024)
    {
      x2 -= 1024;
      y2 ^= 1024;
    }
    int offset = (y2 / 2) * 512 + (x2 / 2);
    if (offset >= 0 && offset < 512 * 1024)
    {
      int bx = offset & 511, by = offset >> 9;
      texel = sheetBlock(sheet, by < 512 ? ivec2(bx, by) : ivec2(bx + 512, by - 512), 0);
    }
  }
  if ((y & 1) == 0)
    texel >>= 8;
  if ((x & 1) == 0)
    texel >>= 4;
  return texel & 0x0fu;
}

// fetch_bilinear_texel
uint fetchTexel(bool translucent, uint th0, uint th2, int miplevel, int u, int v)
{
  uint mirrX = (th0 >> 8) & 1u;
  uint mirrY = (th0 >> 9) & 1u;
  uint wrapX = (th0 >> 6) & 1u & ~mirrX;
  uint wrapY = (th0 >> 7) & 1u & ~mirrY;
  uint texSwap = (th2 >> 12) & 1u;        // texsheet[0] is texture RAM 1 if set
  uint texW, texH, texX, texY, sheet;

  if (miplevel == -1)
  {
    // microtexture
    uint minlod = (th0 >> 10) & 3u;
    texW = 128u;
    texH = 128u;
    texX = ((th2 >> 13) & 1u) * 128u;
    texY = ((th2 >> 14) & 3u) * 128u;
    sheet = texSwap ^ 1u;
    u <<= (1 << minlod);
    v <<= (1 << minlod);
  }
  else
  {
    texW = (32u << (th0 & 7u)) >> uint(miplevel);
    texH = (32u << ((th0 >> 3) & 7u)) >> uint(miplevel);
    texX = ((32u * (th2 & 0x3fu) - 2048u) >> uint(miplevel)) & 2047u;
    texY = ((32u * ((th2 >> 6) & 0x1fu) - 1024u) >> uint(miplevel)) & 1023u;
    sheet = texSwap ^ uint(miplevel & 1);
    u >>= miplevel;
    v >>= miplevel;
  }

  if (mirrX != 0u && (uint(u) & (texW << 8)) != 0u)
    u = ~u;
  if (mirrY != 0u && (uint(v) & (texH << 8)) != 0u)
    v = ~v;

  // subtract 1/2 texel
  u -= 0x80;
  v -= 0x80;

  uint ufrac = uint(u) & 0xffu;
  uint vfrac = uint(v) & 0xffu;

  uint u0 = uint(u >> 8) & (texW - 1u);
  uint u1 = (u0 + 1u) & (texW - 1u);
  uint v0 = uint(v >> 8) & (texH - 1u);
  uint v1 = (v0 + 1u) & (texH - 1u);

  // clamp the texture coordinates if smooth wrapping is not enabled
  if (wrapX == 0u && u1 == 0u)
  {
    if (ufrac >= 0x80u) { u0 = u1; u1++; ufrac = 0u; }
    else                { u1 = u0; u0--; ufrac = 0x100u; }
  }
  if (wrapY == 0u && v1 == 0u)
  {
    if (vfrac >= 0x80u) { v0 = 0u; v1++; vfrac = 0u; }
    else                { v1 = v0; v0--; vfrac = 0x100u; }
  }

  uint tex00 = getTexel(texX, texY, int(u0), int(v0), sheet, max(miplevel, 0)) << 4;
  uint tex01 = getTexel(texX, texY, int(u1), int(v0), sheet, max(miplevel, 0)) << 4;
  uint tex10 = getTexel(texX, texY, int(u0), int(v1), sheet, max(miplevel, 0)) << 4;
  uint tex11 = getTexel(texX, texY, int(u1), int(v1), sheet, max(miplevel, 0)) << 4;

  if (translucent)
  {
    // pack the alpha components into the upper 16 bits
    if (tex00 != 0xf0u) tex00 |= 0x00800000u;
    if (tex01 != 0xf0u) tex01 |= 0x00800000u;
    if (tex10 != 0xf0u) tex10 |= 0x00800000u;
    if (tex11 != 0xf0u) tex11 |= 0x00800000u;

    // if a texel is transparent, it takes the luma value of the neighboring texel
    if (tex00 == 0x000000f0u) tex00 = tex01 & 0xffu;
    if (tex01 == 0x000000f0u) tex01 = tex00 & 0xffu;
    if (tex10 == 0x000000f0u) tex10 = tex11 & 0xffu;
    if (tex11 == 0x000000f0u) tex11 = tex10 & 0xffu;
  }

  uint tex0x = LERP(tex00, tex01, ufrac);
  uint tex1x = LERP(tex10, tex11, ufrac);

  if (translucent)
  {
    if (tex0x == 0x000000f0u) tex0x = tex1x & 0xffu;
    if (tex1x == 0x000000f0u) tex1x = tex0x & 0xffu;
  }

  return LERP(tex0x, tex1x, vfrac);
}

uint xlat(uint i)   { return texelFetch(colorXlat, int(i)).r & 0xffu; }
uint gammaOf(uint i) { return texelFetch(gammaTable, int(i)).r; }

float outAlpha = 1.0;                     // 0.5: a checkerboard polygon, blended

vec3 SrgbToLinear(vec3 c)
{
  return mix(c / 12.92, pow((c + 0.055) / 1.055, vec3(2.4)), step(0.04045, c));
}

vec4 shade(uint color, uint luma)
{
  // 6 bits of luma and 5 bits per colour component index the colour tables
  uint r = gammaOf(xlat(0x0000u + (((color >>  0) & 0x1fu) << 8) + luma));
  uint g = gammaOf(xlat(0x2000u + (((color >>  5) & 0x1fu) << 8) + luma));
  uint b = gammaOf(xlat(0x4000u + (((color >> 10) & 0x1fu) << 8) + luma));
  vec3 c = vec3(float(r), float(g), float(b)) / 255.0;
  if (outAlpha < 1.0 && transparency == 3)   // linear, for the sRGB blend (DrawRuns())
    c = SrgbToLinear(c);
  return vec4(c, outAlpha);
}

void main(void)
{
  fsP = vec3(gl_FragCoord.w, fsUV * gl_FragCoord.w);   // gl_FragCoord.w = 1/w = 1/z
  ivec2 p = ivec2(floor((gl_FragCoord.xy - viewport.xy) * screenSize / viewport.zw));
  int x = p.x;
  int y = int(screenSize.y) - 1 - p.y;
  if (float(x) < fsClip.x || float(x) > fsClip.z || float(y) < fsClip.y || float(y) > fsClip.w)
    discard;

  uint th0 = fsData.x & 0xffffu;
  uint th1 = fsData.x >> 16;
  uint th2 = fsData.y & 0xffffu;
  uint th3 = fsData.y >> 16;
  uint lumaValue = fsData.z & 0xffu;
  int  texlod = int(fsData.z) >> 16;
  uint renderer = (th0 >> 13) & 3u;       // bit 1 = textured, bit 0 = translucent
  bool translucent = (renderer & 1u) != 0u;

  // checkerboard (the hardware's translucency): every other pixel of the
  // output is skipped (counted from the viewable area's top left: at 496x384
  // the native grid), or of the native grid; or the polygon is blended 50%
  if (((th0 >> 15) & 1u) != 0u)
  {
    if (transparency >= 2)
      outAlpha = 0.5;
    else
    {
      int cx = x, cy = y;
      if (transparency == 0)
      {
        cx = int(floor(gl_FragCoord.x - viewport.x));
        cy = int(viewport.w) - 1 - int(floor(gl_FragCoord.y - viewport.y));
      }
      if (((cx ^ cy) & 1) == 0)
        discard;
    }
  }

  uint colorbase = (th3 >> 6) & 0x3ffu;
  if ((renderer & 2u) == 0u)
  {
    // flat: translucent draws nothing
    if (translucent)
      discard;
    uint color = texelFetch(palRAM, int(colorbase + 0x1000u)).r & 0xffffu;
    fragColor = shade(color, lumaValue >> 2);
    return;
  }

  uint lumabase = (th1 & 0xffu) << 7;
  uint texW = 32u << (th0 & 7u), texH = 32u << ((th0 >> 3) & 7u);
  int maxLevel = findMSB(min(texW, texH)) - 1;   // down to 2x2
  bool utex = ((th0 >> 12) & 1u) != 0u;
  int utexminlod = int((th0 >> 10) & 3u);

  float z = 1.0 / fsP.x;
  int mml = -texlod + fastLog2(z);
  int level = clamp(mml >> 7, 0, maxLevel);
  int u = int(fsP.y * z * 256.0);
  int v = int(fsP.z * z * 256.0);

  // The second level (or the microtexture) is only read when it is blended
  // in: LERP(t, x, 0) = t
  uint t = fetchTexel(translucent, th0, th2, level, u, v);
  if (mml > 0 && level < maxLevel)
  {
    uint w = uint((mml & 127) << 1);
    if (w != 0u)
      t = LERP(t, fetchTexel(translucent, th0, th2, level + 1, u, v), w);
  }
  else if (utex && mml < 0)
  {
    uint w = uint(min(-mml >> utexminlod, 127));
    if (w != 0u)
      t = LERP(t, fetchTexel(translucent, th0, th2, -1, u, v), w);
  }

  if (translucent)
  {
    // if alpha is less than 50%, discard
    if (t < 0x00400000u)
      discard;
    t &= 0xffu;
  }

  uint luma = (texelFetch(lumaRAM, int(lumabase + (t >> 1))).r * lumaValue / 256u) & 0xffu;
  luma = min(luma, 0x3fu);
  uint color = texelFetch(palRAM, int(colorbase + 0x1000u)).r & 0x7fffu;
  fragColor = shade(color, luma);
}
)glsl";


/*
 * Quads: the Model 3 renderer's 4 point interpolation (New3D's
 * R3DShaderQuads.h). The geometry shader takes a quad (GL_LINES_ADJACENCY)
 * and emits it as a strip of 2 triangles, with what the fragment shader needs
 * to weigh the 4 corners at each pixel (generalized barycentric coordinates
 * for quads, with 1/w as R3DShaderQuads.h, so corners behind the eye work);
 * 1/z, u/z and v/z are interpolated with them instead of across each
 * triangle, so the 2 triangles of a quad that isn't flat in texture space
 * don't bend along the diagonal. The quads come whole (BuildGPU() doesn't
 * clip them), so this holds at the screen edges too. The weights are computed
 * in native pixels: they are not unchanged by a stretch in one direction. A
 * triangle (vertex 3 = vertex 2) and pixels on the edges use the triangle
 * interpolation, which is the same there.
 */

static const char s_m2QuadVertexShader[] = R"glsl(
#version 410 core

layout(location = 0) in vec3  inPos;      // homogeneous native screen coordinates (y down), w = z
layout(location = 1) in vec2  inUV;       // texture coordinates
layout(location = 2) in vec4  inClip;     // viewport x1, y1, x2, y2 (native, inclusive)
layout(location = 3) in uvec3 inData;     // texture header 0|1, 2|3, luma|lod

uniform vec2 screenSize;                  // 496, 384
uniform vec2 xMap;                        // native x to clip space x, as the triangles'
const float nearW = 1.0 / 16384.0;        // the near plane, as the triangles'

out VS_OUT
{
  vec2       uv;
  vec4       clip;
  flat uvec3 data;
} vs_out;

void main(void)
{
  gl_Position = vec4(inPos.x * xMap.x + xMap.y * inPos.z, inPos.z - inPos.y / (screenSize.y * 0.5), inPos.z - 2.0 * nearW, inPos.z);
  vs_out.uv = inUV;
  vs_out.clip = inClip;
  vs_out.data = inData;
}
)glsl";

static const char s_m2QuadGeometryShader[] = R"glsl(
#version 410 core

layout(lines_adjacency) in;
layout(triangle_strip, max_vertices = 4) out;

uniform vec2 screenSize;                  // 496, 384
uniform vec2 xMap;                        // native x to clip space x (the vertex shader's)

in VS_OUT
{
  vec2       uv;
  vec4       clip;
  flat uvec3 data;
} gs_in[4];

out GS_OUT
{
  flat vec2          corner[4];   // the corners (native pixels from the centre, y up)
  flat vec4          cornerCross; // cross(corner[i], corner[i + 1])
  flat vec3          P[4];        // the corners' 1/w, u/w, v/w
  vec4               bary;        // w = 1: a triangle
  vec2               triUV;       // interpolated across the emitted triangle (triangles, edges)
  flat vec4          clip;
  flat uvec3         data;
} gs_out;

// a*b - c*d, computed in a stable fashion (Kahan)
float DifferenceOfProducts(float a, float b, float c, float d)
{
  precise float cd = c * d;
  precise float err = fma(-c, d, cd);
  precise float dop = fma(a, b, -cd);
  return dop + err;
}

void main(void)
{
  // clip space x, y in native pixels from the screen's centre (the weights
  // change with a stretch in one direction): x back through xMap
  vec2 scale = screenSize * 0.5;
  vec4 h[4];
  for (int i = 0; i < 4; i++)
  {
    vec4 c = gl_in[i].gl_Position;
    h[i] = vec4((c.x - xMap.y * c.w) / xMap.x - scale.x * c.w, c.y * scale.y, c.zw);
    float oneOverW = 1.0 / h[i].w;
    gs_out.P[i] = vec3(oneOverW, gs_in[i].uv * oneOverW);
  }
  gs_out.clip = gs_in[0].clip;
  gs_out.data = gs_in[0].data;

  if (gl_in[3].gl_Position == gl_in[2].gl_Position)
  {
    // a triangle
    for (int i = 0; i < 3; i++)
    {
      for (int j = 0; j < 4; j++)
        gs_out.corner[j] = vec2(0.0);
      gs_out.cornerCross = vec4(0.0);
      gs_out.bary = vec4(i == 0, i == 1, i == 2, 1.0);
      gs_out.triUV = gs_in[i].uv;
      gl_Position = gl_in[i].gl_Position;
      EmitVertex();
    }
    return;
  }

  vec2 v[4];
  for (int i = 0; i < 4; i++)
    v[i] = h[i].xy / h[i].w;

  // the cross products of all the corners, divided by w afterwards (precision)
  precise float cross[16];
  for (int i = 0; i < 4; i++)
  {
    cross[i * 4 + i] = 0.0;
    for (int j = i + 1; j < 4; j++)
      cross[i * 4 + j] = DifferenceOfProducts(h[i].x, h[j].y, h[j].x, h[i].y) / (h[i].w * h[j].w);
  }
  for (int i = 1; i < 4; i++)
    for (int j = 0; j < i; j++)
      cross[i * 4 + j] = -cross[j * 4 + i];

  // the quad 0-1-2-3 as the strip 1, 0, 2, 3
  const int reorder[4] = int[4](1, 0, 2, 3);
  const vec3 baryOf[4] = vec3[4](vec3(1.0, 0.0, 0.0), vec3(0.0, 1.0, 0.0), vec3(0.0, 0.0, 1.0), vec3(0.0, -1.0, 0.0));
  for (int i = 0; i < 4; i++)
  {
    int ii = reorder[i];
    for (int j = 0; j < 4; j++)
    {
      gs_out.corner[j] = v[j];
      gs_out.cornerCross[j] = cross[j * 4 + (j + 1) % 4];
    }
    gs_out.bary = vec4(baryOf[ii], 0.0);
    gs_out.triUV = gs_in[ii].uv;
    gl_Position = gl_in[ii].gl_Position;
    EmitVertex();
  }
}
)glsl";

// The fragment shader's inputs for quads, in place of the triangles' (see
// QuadFragmentShader())
static const char s_m2QuadFragmentInputs[] = R"glsl(
in GS_OUT
{
  flat vec2          corner[4];
  flat vec4          cornerCross;
  flat vec3          P[4];
  vec4               bary;
  vec2               triUV;
  flat vec4          clip;
  flat uvec3         data;
} fs_in;

#define fsClip fs_in.clip
#define fsData fs_in.data
vec3 fsP;

// 1/z, u/z, v/z: the 4 corners weighed (R3DShaderQuads.h's QuadraticInterpolation)
vec3 QuadP()
{
  const float hpFMin = 0.00006103515625;    // half precision FLT_MIN
  if (fs_in.bary.w > 0.5 || fs_in.bary.x <= hpFMin || fs_in.bary.z <= hpFMin)
    return vec3(gl_FragCoord.w, fs_in.triUV * gl_FragCoord.w);   // a triangle, or the edge: linear there

  // The corners relative to the pixel, and the areas of the triangles they
  // make with it, from the flat corners and the pixel's position: not
  // interpolated (noperspective values across triangles clipped at the near
  // plane come out wrong on some GPUs). area[i] = cross(v[i], v[i + 1]).
  vec2 pixel = (gl_FragCoord.xy - viewport.xy) / viewport.zw * screenSize - screenSize * 0.5;
  vec2 v[4];
  for (int i = 0; i < 4; i++)
    v[i] = fs_in.corner[i] - pixel;
  float area[4];
  for (int i = 0; i < 4; i++)
  {
    vec2 edge = fs_in.corner[i] - fs_in.corner[(i + 1) % 4];
    area[i] = fs_in.cornerCross[i] + (pixel.x * edge.y - pixel.y * edge.x);
  }

  float u[4];
  for (int i = 0; i < 4; i++)
    u[i] = length(v[i]) * sign(fs_in.P[i].x);   // behind the eye (w < 0)?

  // precise each, not the array: a precise array made this shader about ten
  // times slower per pixel on NVIDIA
  float t[4];
  for (int i = 0; i < 4; i++)
  {
    int iNext = (i + 1) % 4;
    precise float ti = area[i] == 0.0 ? 0.0 : fma(u[i], u[iNext], -dot(v[i], v[iNext])) / area[i];
    t[i] = ti;
  }

  // weights neither all positive nor all negative: outside the quad
  int signCount = 0;
  for (int i = 0; i < 4; i++)
  {
    int iPrev = (i + 3) % 4;
    u[i] = (t[iPrev] + t[i]) / u[i];
    signCount += (t[iPrev] < -t[i]) ? -1 : 1;
  }
  if (signCount == 0)
    discard;

  vec3 p = vec3(0.0);
  float sum = 0.0;
  for (int i = 0; i < 4; i++)
  {
    p = fma(fs_in.P[i], vec3(u[i]), p);
    sum += u[i];
  }
  return p / sum;
}
)glsl";

// The fragment shader's log2Table (voodoo_render.cpp's fast_log2 table)
static const GLuint s_m2Log2Table[128] =
{
    0,   2,   5,   8,  11,  14,  16,  19,  22,  25,  27,  30,  33,  35,  38,  40,
   43,  46,  48,  51,  53,  56,  58,  61,  63,  65,  68,  70,  73,  75,  77,  80,
   82,  84,  87,  89,  91,  93,  96,  98, 100, 102, 104, 106, 109, 111, 113, 115,
  117, 119, 121, 123, 125, 127, 129, 132, 134, 136, 138, 140, 141, 143, 145, 147,
  149, 151, 153, 155, 157, 159, 161, 162, 164, 166, 168, 170, 172, 173, 175, 177,
  179, 181, 182, 184, 186, 188, 189, 191, 193, 194, 196, 198, 200, 201, 203, 205,
  206, 208, 209, 211, 213, 214, 216, 218, 219, 221, 222, 224, 225, 227, 229, 230,
  232, 233, 235, 236, 238, 239, 241, 242, 244, 245, 247, 248, 250, 251, 253, 254
};

// The triangles' fragment shader with the quad inputs: fsP from QuadP()
static std::string QuadFragmentShader()
{
  std::string s = s_m2FragmentShader;
  const std::string inputs = "in vec2       fsUV;\nflat in vec4  fsClip;\nflat in uvec3 fsData;\nvec3 fsP;                                 // 1/z, u/z, v/z\n";
  const std::string body = "void main(void)\n{\n  fsP = vec3(gl_FragCoord.w, fsUV * gl_FragCoord.w);   // gl_FragCoord.w = 1/w = 1/z\n";
  size_t i = s.find(inputs);
  size_t j = s.find(body);
  if (i == std::string::npos || j == std::string::npos)
    return std::string();
  s.replace(j, body.size(), "void main(void)\n{\n  fsP = QuadP();\n");
  s.replace(i, inputs.size(), s_m2QuadFragmentInputs);
  return s;
}

static GLuint CompileShader(GLenum type, const char *source)
{
  GLuint shader = glCreateShader(type);
  glShaderSource(shader, 1, &source, nullptr);
  glCompileShader(shader);
  GLint ok = GL_FALSE;
  glGetShaderiv(shader, GL_COMPILE_STATUS, &ok);
  if (!ok)
  {
    char log[4096] = { 0 };
    glGetShaderInfoLog(shader, sizeof(log), nullptr, log);
    ErrorLog("Model 2 quad shader: %s", log);
  }
  return shader;
}

// A program of vertex, geometry and fragment shaders (0 if it doesn't build)
static GLuint BuildQuadProgram()
{
  std::string fragment = QuadFragmentShader();
  if (fragment.empty())
    return 0;
  GLuint vs = CompileShader(GL_VERTEX_SHADER, s_m2QuadVertexShader);
  GLuint gs = CompileShader(GL_GEOMETRY_SHADER, s_m2QuadGeometryShader);
  GLuint fs = CompileShader(GL_FRAGMENT_SHADER, fragment.c_str());
  GLuint program = glCreateProgram();
  glAttachShader(program, vs);
  glAttachShader(program, gs);
  glAttachShader(program, fs);
  glLinkProgram(program);
  glDeleteShader(vs);
  glDeleteShader(gs);
  glDeleteShader(fs);
  GLint ok = GL_FALSE;
  glGetProgramiv(program, GL_LINK_STATUS, &ok);
  if (!ok)
  {
    char log[4096] = { 0 };
    glGetProgramInfoLog(program, sizeof(log), nullptr, log);
    ErrorLog("Model 2 quad shaders: %s", log);
    glDeleteProgram(program);
    return 0;
  }
  return program;
}

bool CModel1Render::InitSystem32()
{
  const std::string fragment = std::string("#version 410 core\n#define UPSCALEMODE ") + std::to_string((int) m_upscaleMode) + "\n" + s_s32FragmentShader;
  if (!m_s32Shader.LoadShaders(s_imageVertexShader, fragment.c_str()))
  {
    ErrorLog("Model 1/2 renderer: unable to compile the System 32 shaders.");
    return false;
  }
  m_s32Shader.EnableShader();
  glUniform1i(m_s32Shader.GetUniformLocation("layers"), S32_UNIT_LAYERS);
  glUniform1i(m_s32Shader.GetUniformLocation("sprTaps"), S32_UNIT_TAPS);
  glUniform1i(m_s32Shader.GetUniformLocation("sprWeights"), S32_UNIT_WEIGHTS);
  glUniform1i(m_s32Shader.GetUniformLocation("palette"), S32_UNIT_PALETTE);
  m_s32Shader.DisableShader();

  if (!m_s32SpriteShader.LoadShaders(s_s32SpriteVertexShader, s_s32SpriteFragmentShader) ||
      !m_s32CopyShader.LoadShaders(s_imageVertexShader, s_s32CopyFragmentShader))
  {
    ErrorLog("Model 1/2 renderer: unable to compile the System 32 sprite shaders.");
    return false;
  }
  m_s32SpriteShader.EnableShader();
  glUniform1i(m_s32SpriteShader.GetUniformLocation("records"), S32_UNIT_RECORDS);
  glUniform1i(m_s32SpriteShader.GetUniformLocation("rom"), S32_UNIT_ROM);
  glUniform1i(m_s32SpriteShader.GetUniformLocation("ram"), S32_UNIT_RAM);
  glUniform1i(m_s32SpriteShader.GetUniformLocation("rowEnds"), S32_UNIT_ROWENDS);
  m_s32SpriteShader.DisableShader();
  m_s32CopyShader.EnableShader();
  glUniform1i(m_s32CopyShader.GetUniformLocation("src"), S32_UNIT_SPRITES);
  m_s32CopyShader.DisableShader();

  static const GLenum formats[S32_NUM_BUFFERS] = { GL_RGBA32I, GL_R32UI, GL_R32UI, GL_R16UI };
  glGenBuffers(S32_NUM_BUFFERS, m_s32Buffers);
  glGenTextures(S32_NUM_BUFFERS, m_s32BufferTex);
  for (int i = 0; i < S32_NUM_BUFFERS; i++)
  {
    glBindBuffer(GL_TEXTURE_BUFFER, m_s32Buffers[i]);
    glBufferData(GL_TEXTURE_BUFFER, 16, nullptr, GL_DYNAMIC_DRAW);
    glBindTexture(GL_TEXTURE_BUFFER, m_s32BufferTex[i]);
    glTexBuffer(GL_TEXTURE_BUFFER, formats[i], m_s32Buffers[i]);
  }
  glBindBuffer(GL_TEXTURE_BUFFER, 0);
  glBindTexture(GL_TEXTURE_BUFFER, 0);

  const GLint filter = m_upscaleMode == UpscaleMode::Nearest ? GL_NEAREST : GL_LINEAR;
  glGenTextures(1, &m_s32Layers);
  glBindTexture(GL_TEXTURE_2D_ARRAY, m_s32Layers);
  glTexImage3D(GL_TEXTURE_2D_ARRAY, 0, GL_RGBA8, 320, 224, System32GPUFrame::NUM_LAYERS, 0, GL_BGRA, GL_UNSIGNED_INT_8_8_8_8_REV, nullptr);
  m_s32LayersWidth = 320;
  glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MIN_FILTER, filter);
  glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MAG_FILTER, filter);
  glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
  glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
  glBindTexture(GL_TEXTURE_2D_ARRAY, 0);

  glGenTextures(1, &m_s32Sprites);
  glBindTexture(GL_TEXTURE_2D, m_s32Sprites);
  glTexImage2D(GL_TEXTURE_2D, 0, GL_R16UI, 416, 224, 0, GL_RED_INTEGER, GL_UNSIGNED_SHORT, nullptr);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
  glBindTexture(GL_TEXTURE_2D, 0);

  glGenBuffers(1, &m_s32PaletteBuffer);
  glBindBuffer(GL_TEXTURE_BUFFER, m_s32PaletteBuffer);
  glBufferData(GL_TEXTURE_BUFFER, 0x4000 * 2, nullptr, GL_DYNAMIC_DRAW);
  glGenTextures(1, &m_s32Palette);
  glBindTexture(GL_TEXTURE_BUFFER, m_s32Palette);
  glTexBuffer(GL_TEXTURE_BUFFER, GL_R16UI, m_s32PaletteBuffer);
  glBindBuffer(GL_TEXTURE_BUFFER, 0);
  glBindTexture(GL_TEXTURE_BUFFER, 0);
  m_s32Ready = true;
  return true;
}

// The sprite frame buffers for this frame width at the output's scale: 416
// native pixels wide (the engine draws up to 416 wide), the output's height
void CModel1Render::S32SpriteTargets(int width)
{
  const float sx = float(m_xPixels) / float(width), sy = float(m_yPixels) / 224.0f;
  const int w = int(std::ceil(416.0f * sx)), h = int(m_yPixels);
  if (w == m_s32SprW && h == m_s32SprH && width == m_s32SprWidth)
    return;
  m_s32SprW = w;
  m_s32SprH = h;
  m_s32SprWidth = width;
  m_s32SprScale[0] = sx;
  m_s32SprScale[1] = sy;
  m_s32SprValid = false;   // drawn again from the engine's buffers

  for (int i = 0; i < 2; i++)
  {
    if (!m_s32SprFBO[i])
    {
      glGenFramebuffers(1, &m_s32SprFBO[i]);
      glGenTextures(1, &m_s32SprTaps[i]);
      glGenTextures(1, &m_s32SprWeights[i]);
    }
    glBindTexture(GL_TEXTURE_2D, m_s32SprTaps[i]);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA16UI, w, h, 0, GL_RGBA_INTEGER, GL_UNSIGNED_SHORT, nullptr);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glBindTexture(GL_TEXTURE_2D, m_s32SprWeights[i]);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RG16, w, h, 0, GL_RG, GL_UNSIGNED_SHORT, nullptr);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glBindFramebuffer(GL_FRAMEBUFFER, m_s32SprFBO[i]);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, m_s32SprTaps[i], 0);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT1, GL_TEXTURE_2D, m_s32SprWeights[i], 0);
    static const GLenum drawBuffers[2] = { GL_COLOR_ATTACHMENT0, GL_COLOR_ATTACHMENT1 };
    glDrawBuffers(2, drawBuffers);
    if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE)
      ErrorLog("Model 1/2 renderer: unable to create the System 32 sprite frame buffers.");
  }
  glBindTexture(GL_TEXTURE_2D, 0);
}

// The sprite engine's commands since the last frame, or, when the targets are
// new or the emulation asks (reset, state loaded) or frames were missed, its
// frame buffers as they are now
void CModel1Render::S32SpriteCommands(const System32GPUFrame &f)
{
  const bool resync = !m_s32SprValid || f.spriteResync || f.serial != m_s32Serial + 1;
  if (!resync && f.serial == m_s32Serial)
    return;   // the same frame again (paused)
  m_s32Serial = f.serial;

  glViewport(0, 0, m_s32SprW, m_s32SprH);
  glDisable(GL_BLEND);
  glDisable(GL_SCISSOR_TEST);
  glBindVertexArray(m_imageVAO);

  if (resync)
  {
    m_s32CopyShader.EnableShader();
    glUniform2f(m_s32CopyShader.GetUniformLocation("scale"), m_s32SprScale[0], m_s32SprScale[1]);
    glActiveTexture(GL_TEXTURE0 + S32_UNIT_SPRITES);
    glBindTexture(GL_TEXTURE_2D, m_s32Sprites);
    glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 2);
    for (int i = 0; i < 2; i++)
    {
      if (f.spriteBuffers[i].size() < size_t(416) * 224)
        continue;
      glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 416, 224, GL_RED_INTEGER, GL_UNSIGNED_SHORT, f.spriteBuffers[i].data());
      glBindFramebuffer(GL_FRAMEBUFFER, m_s32SprFBO[i]);
      glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    }
    glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
    m_s32CopyShader.DisableShader();
    m_s32SprFront = f.spriteFront;
    m_s32SprValid = true;
  }
  else
  {
    // the sprite ROM, once
    if (f.spriteROM != m_s32ROMSource)
    {
      m_s32ROMSource = f.spriteROM;
      m_s32ROMWords = int(f.spriteROMSize / 4);
      std::vector<uint32_t> words(std::max(m_s32ROMWords, 1), 0);
      for (int i = 0; i < m_s32ROMWords; i++)
      {
        const uint8_t *p = &f.spriteROM[size_t(i) * 4];
        words[i] = (uint32_t(p[0]) << 24) | (uint32_t(p[1]) << 16) | (uint32_t(p[2]) << 8) | p[3];
      }
      GLint maxTexels = 0;
      glGetIntegerv(GL_MAX_TEXTURE_BUFFER_SIZE, &maxTexels);
      if (maxTexels < m_s32ROMWords)
        ErrorLog("Model 1/2 renderer: the System 32 sprite ROM (%d words) is larger than a buffer texture can be (%d).", m_s32ROMWords, maxTexels);
      glBindBuffer(GL_TEXTURE_BUFFER, m_s32Buffers[S32_ROM]);
      glBufferData(GL_TEXTURE_BUFFER, words.size() * 4, words.data(), GL_STATIC_DRAW);
    }
    // this frame's records, end code tables and sprite RAM snapshots
    auto upload = [&](int i, const void *data, size_t bytes)
    {
      if (!bytes)
        return;
      glBindBuffer(GL_TEXTURE_BUFFER, m_s32Buffers[i]);
      glBufferData(GL_TEXTURE_BUFFER, bytes, data, GL_STREAM_DRAW);
    };
    upload(S32_RECORDS, f.spriteRecords.data(), f.spriteRecords.size() * sizeof(int32_t));
    upload(S32_RAM, f.spriteRAMWords.data(), f.spriteRAMWords.size() * sizeof(uint32_t));
    upload(S32_ROWENDS, f.spriteRowEnds.data(), f.spriteRowEnds.size() * sizeof(uint16_t));
    glBindBuffer(GL_TEXTURE_BUFFER, 0);
    for (int i = 0; i < S32_NUM_BUFFERS; i++)
    {
      glActiveTexture(GL_TEXTURE0 + S32_UNIT_RECORDS + i);
      glBindTexture(GL_TEXTURE_BUFFER, m_s32BufferTex[i]);
    }

    const bool filtering = f.spriteFilter && (m_s32SprScale[0] > 1.0f || m_s32SprScale[1] > 1.0f);
    m_s32SpriteShader.EnableShader();
    glUniform2f(m_s32SpriteShader.GetUniformLocation("scale"), m_s32SprScale[0], m_s32SprScale[1]);
    glUniform2f(m_s32SpriteShader.GetUniformLocation("extent"), float(m_s32SprW) / m_s32SprScale[0], float(m_s32SprH) / m_s32SprScale[1]);
    glUniform1i(m_s32SpriteShader.GetUniformLocation("romWords"), m_s32ROMWords);
    glUniform1i(m_s32SpriteShader.GetUniformLocation("filtering"), filtering ? 1 : 0);
    const GLint baseLoc = m_s32SpriteShader.GetUniformLocation("base");
    for (const auto &op : f.spriteOps)
    {
      switch (op.type)
      {
      case System32GPUFrame::SpriteOp::ERASE:
      {
        static const GLuint erase[4] = { 0xFFFF, 0xFFFF, 0xFFFF, 0xFFFF };
        static const GLfloat zero[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
        glBindFramebuffer(GL_FRAMEBUFFER, m_s32SprFBO[m_s32SprFront]);
        glClearBufferuiv(GL_COLOR, 0, erase);
        glClearBufferfv(GL_COLOR, 1, zero);
        break;
      }
      case System32GPUFrame::SpriteOp::SWAP:
        m_s32SprFront ^= 1;
        break;
      case System32GPUFrame::SpriteOp::DRAW:
        glBindFramebuffer(GL_FRAMEBUFFER, m_s32SprFBO[m_s32SprFront ^ 1]);
        // in runs of normal and shadow sprites (the shadows are a logical AND)
        for (int i = op.first; i < op.first + op.count; )
        {
          const bool shadow = (f.spriteRecords[size_t(i) * System32GPUFrame::SPRITE_RECORD_INTS + 4] & 32) != 0;
          int end = i + 1;
          while (end < op.first + op.count && ((f.spriteRecords[size_t(end) * System32GPUFrame::SPRITE_RECORD_INTS + 4] & 32) != 0) == shadow)
            end++;
          if (shadow)
          {
            glEnable(GL_COLOR_LOGIC_OP);
            glLogicOp(GL_AND);
          }
          glUniform1i(baseLoc, i);
          glDrawArraysInstanced(GL_TRIANGLE_STRIP, 0, 4, end - i);
          glDisable(GL_COLOR_LOGIC_OP);
          i = end;
        }
        break;
      }
    }
    m_s32SpriteShader.DisableShader();
    if (m_s32SprFront != f.spriteFront)   // (shouldn't be)
      m_s32SprValid = false;
  }
  glBindVertexArray(0);
  glActiveTexture(GL_TEXTURE0);
}

void CModel1Render::DrawSystem32(const System32GPUFrame &f)
{
  if (!m_s32Ready)
    return;

  // the sprites, in their own frame buffers (whether or not the display is on)
  GLint drawFBO = 0, viewport[4];
  glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &drawFBO);
  glGetIntegerv(GL_VIEWPORT, viewport);
  S32SpriteTargets(f.width);
  S32SpriteCommands(f);
  glBindFramebuffer(GL_FRAMEBUFFER, drawFBO);
  glViewport(viewport[0], viewport[1], viewport[2], viewport[3]);

  if (!f.displayEnable || !f.palette || f.layers.size() < size_t(System32GPUFrame::NUM_LAYERS) * f.width * 224)
    return;

  glActiveTexture(GL_TEXTURE0 + S32_UNIT_LAYERS);
  glBindTexture(GL_TEXTURE_2D_ARRAY, m_s32Layers);
  if (f.width != m_s32LayersWidth)   // the texture is the frame's size, so the filters clamp at its edges
  {
    glTexImage3D(GL_TEXTURE_2D_ARRAY, 0, GL_RGBA8, f.width, 224, System32GPUFrame::NUM_LAYERS, 0, GL_BGRA, GL_UNSIGNED_INT_8_8_8_8_REV, nullptr);
    m_s32LayersWidth = f.width;
  }
  glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
  glTexSubImage3D(GL_TEXTURE_2D_ARRAY, 0, 0, 0, 0, f.width, 224, System32GPUFrame::NUM_LAYERS, GL_BGRA, GL_UNSIGNED_INT_8_8_8_8_REV, f.layers.data());
  glActiveTexture(GL_TEXTURE0 + S32_UNIT_TAPS);
  glBindTexture(GL_TEXTURE_2D, m_s32SprTaps[m_s32SprFront]);
  glActiveTexture(GL_TEXTURE0 + S32_UNIT_WEIGHTS);
  glBindTexture(GL_TEXTURE_2D, m_s32SprWeights[m_s32SprFront]);
  glBindBuffer(GL_TEXTURE_BUFFER, m_s32PaletteBuffer);
  glBufferSubData(GL_TEXTURE_BUFFER, 0, 0x4000 * 2, f.palette);
  glBindBuffer(GL_TEXTURE_BUFFER, 0);
  glActiveTexture(GL_TEXTURE0 + S32_UNIT_PALETTE);
  glBindTexture(GL_TEXTURE_BUFFER, m_s32Palette);
  glActiveTexture(GL_TEXTURE0);

  m_s32Shader.EnableShader();
  glUniform2f(m_s32Shader.GetUniformLocation("nativeSize"), float(f.width), 224.0f);
  glUniform4iv(m_s32Shader.GetUniformLocation("order"), 16 * 8, &f.order[0][0]);
  GLint sprPal[16][2] = {};
  for (int group = 0; group < 16; group++)
    for (int i = 0; i < 8; i++)
      if (f.order[group * 8 + i][0] == System32GPUFrame::SPRITES)
      {
        sprPal[group][0] = f.order[group * 8 + i][1];
        sprPal[group][1] = f.order[group * 8 + i][2] & 3;
        break;
      }
  glUniform2iv(m_s32Shader.GetUniformLocation("sprPal"), 16, &sprPal[0][0]);
  glUniform2f(m_s32Shader.GetUniformLocation("sprScale"), m_s32SprScale[0], m_s32SprScale[1]);
  glUniform4i(m_s32Shader.GetUniformLocation("sprParams"), f.groupShift, f.groupMask, f.shadowMask, f.pixMask);
  glUniform1i(m_s32Shader.GetUniformLocation("sprShadow"), f.shadow);
  glUniform2i(m_s32Shader.GetUniformLocation("sprFlip"), f.spriteFlipX ? 1 : 0, f.spriteFlipY ? 1 : 0);
  glUniform3iv(m_s32Shader.GetUniformLocation("rgbOffs"), 3, &f.rgbOffs[0][0]);
  glUniform1i(m_s32Shader.GetUniformLocation("blendFactor"), f.blendFactor);
  glBindVertexArray(m_imageVAO);
  glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
  glBindVertexArray(0);
  m_s32Shader.DisableShader();
}

bool CModel1Render::InitModel2()
{
  if (!m_m2Shader.LoadShaders(s_m2VertexShader, s_m2FragmentShader))
  {
    ErrorLog("Model 1/2 renderer: unable to compile the Model 2 shaders.");
    return false;
  }
  m_m2ScreenSizeLoc = m_m2Shader.GetUniformLocation("screenSize");
  m_m2ViewportLoc = m_m2Shader.GetUniformLocation("viewport");
  m_m2XMapLoc = m_m2Shader.GetUniformLocation("xMap");
  m_m2TransparencyLoc = m_m2Shader.GetUniformLocation("transparency");

  glGenVertexArrays(1, &m_m2VAO);
  glGenBuffers(1, &m_m2VBO);
  glBindVertexArray(m_m2VAO);
  glBindBuffer(GL_ARRAY_BUFFER, m_m2VBO);
  typedef Model2::GPUVertex V;
  glEnableVertexAttribArray(0);
  glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, sizeof(V), (const void *) offsetof(V, x));
  glEnableVertexAttribArray(1);
  glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, sizeof(V), (const void *) offsetof(V, u));
  glEnableVertexAttribArray(2);
  glVertexAttribPointer(2, 4, GL_FLOAT, GL_FALSE, sizeof(V), (const void *) offsetof(V, clip));
  glEnableVertexAttribArray(3);
  glVertexAttribIPointer(3, 3, GL_UNSIGNED_INT, sizeof(V), (const void *) offsetof(V, header01));
  glBindVertexArray(0);
  glBindBuffer(GL_ARRAY_BUFFER, 0);

  // Texture RAM 0/1: 2D textures of 2x2 texel blocks (16 bits each), the
  // logical 2048x1024 sheet as 1024x512 blocks, with mip levels 1-9 (see
  // UploadModel2Sheet())
  glGenBuffers(M2_NUM_BUFFERS, m_m2Buffers);
  glGenTextures(M2_NUM_BUFFERS, m_m2Textures);
  for (int i = M2_TEXRAM0; i <= M2_TEXRAM1; i++)
  {
    glBindTexture(GL_TEXTURE_2D, m_m2Textures[i]);
    for (int level = 0; level <= M2_SHEET_LEVELS; level++)
      glTexImage2D(GL_TEXTURE_2D, level, GL_R16UI, 1024 >> level, std::max(1, 512 >> level), 0, GL_RED_INTEGER, GL_UNSIGNED_SHORT, nullptr);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_BASE_LEVEL, 0);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, M2_SHEET_LEVELS);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST_MIPMAP_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
  }
  glBindTexture(GL_TEXTURE_2D, 0);
  m_m2SheetValid[0] = false;
  m_m2SheetValid[1] = false;

  // The rest: buffer textures, sized for the board's memory
  static const GLenum formats[M2_NUM_BUFFERS] = { GL_R32UI, GL_R32UI, GL_R8UI, GL_R16UI, GL_R16UI, GL_R8UI };
  static const size_t sizes[M2_NUM_BUFFERS] = { 0x80000 * 4, 0x80000 * 4, 0x8000, 0x6000 * 2, 0x2000 * 2, 256 };
  for (int i = M2_LUMA; i < M2_NUM_BUFFERS; i++)
  {
    glBindBuffer(GL_TEXTURE_BUFFER, m_m2Buffers[i]);
    glBufferData(GL_TEXTURE_BUFFER, sizes[i], nullptr, GL_DYNAMIC_DRAW);
    glBindTexture(GL_TEXTURE_BUFFER, m_m2Textures[i]);
    glTexBuffer(GL_TEXTURE_BUFFER, formats[i], m_m2Buffers[i]);
  }
  glBindBuffer(GL_TEXTURE_BUFFER, 0);
  glBindTexture(GL_TEXTURE_BUFFER, 0);

  m_m2Shader.EnableShader();
  static const char *names[M2_NUM_BUFFERS] = { "texRAM0", "texRAM1", "lumaRAM", "colorXlat", "palRAM", "gammaTable" };
  for (int i = 0; i < M2_NUM_BUFFERS; i++)
    glUniform1i(m_m2Shader.GetUniformLocation(names[i]), 2 + i);   // units 0 and 1 are the image shader's
  glUniform1uiv(m_m2Shader.GetUniformLocation("log2Table"), 128, s_m2Log2Table);
  m_m2Shader.DisableShader();

  // Quads (if they don't build, the triangles are drawn instead)
  m_m2QuadProgram = BuildQuadProgram();
  if (m_m2QuadProgram)
  {
    glUseProgram(m_m2QuadProgram);
    for (int i = 0; i < M2_NUM_BUFFERS; i++)
      glUniform1i(glGetUniformLocation(m_m2QuadProgram, names[i]), 2 + i);
    glUniform1uiv(glGetUniformLocation(m_m2QuadProgram, "log2Table"), 128, s_m2Log2Table);
    m_m2QuadScreenSizeLoc = glGetUniformLocation(m_m2QuadProgram, "screenSize");
    m_m2QuadViewportLoc = glGetUniformLocation(m_m2QuadProgram, "viewport");
    m_m2QuadXMapLoc = glGetUniformLocation(m_m2QuadProgram, "xMap");
    m_m2QuadTransparencyLoc = glGetUniformLocation(m_m2QuadProgram, "transparency");
    glUseProgram(0);
  }
  else
    ErrorLog("Model 1/2 renderer: unable to build the Model 2 quad shaders; drawing triangles.");
  m_m2Ready = true;
  return true;
}

// Texture RAM (0x80000 words; the rasterizer reads the first half): 16-bit
// words of 2x2 texel blocks, 512 words a row, the logical 2048x1024 sheet
// folded to 1024x2048 (its right half below the left). Mip level n (n >= 1)
// is always the bottom right (2048 >> n) x (1024 >> n) of the logical sheet
// (fetch_bilinear_texel's texture x, y for the level), so each is uploaded as
// that GL mip level, as the Model 3 renderer's mipmaps (a fetch stays within
// one level's image instead of reading the levels from the one sheet).
void CModel1Render::UploadModel2Sheet(GLuint texture, const uint32_t *ram)
{
  const uint16_t *ram16 = reinterpret_cast<const uint16_t *>(ram);
  glBindTexture(GL_TEXTURE_2D, texture);
  glPixelStorei(GL_UNPACK_ALIGNMENT, 2);
  glPixelStorei(GL_UNPACK_ROW_LENGTH, 512);
  // level 0: the left half is block rows 0-511, the right half rows 512-1023
  glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 512, 512, GL_RED_INTEGER, GL_UNSIGNED_SHORT, ram16);
  glTexSubImage2D(GL_TEXTURE_2D, 0, 512, 0, 512, 512, GL_RED_INTEGER, GL_UNSIGNED_SHORT, ram16 + 512 * 512);
  // level n: in the right half, its bottom right
  for (int level = 1; level <= M2_SHEET_LEVELS; level++)
  {
    int w = 1024 >> level, h = std::max(1, 512 >> level);
    glTexSubImage2D(GL_TEXTURE_2D, level, 0, 0, w, h, GL_RED_INTEGER, GL_UNSIGNED_SHORT, ram16 + (1024 - h) * 512 + (512 - w));
  }
  glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
  glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
}

void CModel1Render::DrawModel2(const std::vector<Model2::GPUVertex> &vertices, const Model2::CVideo::Memory &memory, bool quads)
{
  if (!m_m2Ready || vertices.empty())
    return;

  // The board's memory as it is now. Texture RAM (2 MB a sheet with its mip
  // levels) only when the board wrote to it since the last upload: most
  // frames don't, and the integer-format uploads are slow on some drivers
  // (AMD's). The board sets textureDirty[i] when it writes sheet i, and we
  // clear it once it's uploaded.
  const uint32_t *sheets[2] = { memory.textureRAM0, memory.textureRAM1 };
  for (int i = 0; i < 2; i++)
  {
    bool dirty = !memory.textureDirty || memory.textureDirty[i];
    if (dirty || !m_m2SheetValid[i] || sheets[i] != m_m2SheetRAM[i])
    {
      UploadModel2Sheet(m_m2Textures[M2_TEXRAM0 + i], sheets[i]);
      m_m2SheetValid[i] = true;
      m_m2SheetRAM[i] = sheets[i];
      if (memory.textureDirty)
        memory.textureDirty[i] = false;
    }
  }
  for (int i = M2_TEXRAM0; i <= M2_TEXRAM1; i++)
  {
    glActiveTexture(GL_TEXTURE2 + i);
    glBindTexture(GL_TEXTURE_2D, m_m2Textures[i]);
  }
  const void *data[M2_NUM_BUFFERS] = { nullptr, nullptr, memory.lumaRAM, memory.colorXlat, memory.paletteRAM, memory.gamma };
  static const size_t sizes[M2_NUM_BUFFERS] = { 0, 0, 0x8000, 0x6000 * 2, 0x2000 * 2, 256 };
  for (int i = M2_LUMA; i < M2_NUM_BUFFERS; i++)
  {
    glBindBuffer(GL_TEXTURE_BUFFER, m_m2Buffers[i]);
    glBufferSubData(GL_TEXTURE_BUFFER, 0, sizes[i], data[i]);
    glActiveTexture(GL_TEXTURE2 + i);
    glBindTexture(GL_TEXTURE_BUFFER, m_m2Textures[i]);
  }
  glBindBuffer(GL_TEXTURE_BUFFER, 0);
  glActiveTexture(GL_TEXTURE0);

  glBindVertexArray(m_m2VAO);
  glBindBuffer(GL_ARRAY_BUFFER, m_m2VBO);
  glBufferData(GL_ARRAY_BUFFER, vertices.size() * sizeof(Model2::GPUVertex), vertices.data(), GL_STREAM_DRAW);
  BeginTransparency();
  // Runs of opaque and translucent (checkerboard) primitives with the stencil,
  // else one run
  m_runs.clear();
  const size_t primSize = quads ? 4 : 3;
  for (size_t i = 0; i + primSize <= vertices.size(); i += primSize)
  {
    const bool translucent = m_blendStencil && ((vertices[i].header01 >> 15) & 1);
    if (!m_runs.empty() && m_runs.back().translucent == translucent)
      m_runs.back().count += (GLsizei) primSize;
    else
      m_runs.push_back({ (GLint) i, (GLsizei) primSize, translucent });
  }
  if (quads && m_m2QuadProgram)
  {
    glUseProgram(m_m2QuadProgram);
    glUniform2f(m_m2QuadScreenSizeLoc, float(SCREEN_WIDTH), float(SCREEN_HEIGHT));
    glUniform4f(m_m2QuadViewportLoc, float(m_xOffset), float(m_yOffset), float(m_xPixels), float(m_yPixels));
    glUniform2f(m_m2QuadXMapLoc, m_xMap[0], m_xMap[1]);
    glUniform1i(m_m2QuadTransparencyLoc, m_blendStencil ? 3 : int(m_transparency));   // 3: blend in linear light (DrawRuns())
    DrawRuns(GL_LINES_ADJACENCY, m_runs, 0, m_runs.size());
    glUseProgram(0);
  }
  else if (!quads)  // (quads without the program: nothing, they aren't triangles)
  {
    m_m2Shader.EnableShader();
    glUniform2f(m_m2ScreenSizeLoc, float(SCREEN_WIDTH), float(SCREEN_HEIGHT));
    glUniform4f(m_m2ViewportLoc, float(m_xOffset), float(m_yOffset), float(m_xPixels), float(m_yPixels));
    glUniform2f(m_m2XMapLoc, m_xMap[0], m_xMap[1]);
    glUniform1i(m_m2TransparencyLoc, m_blendStencil ? 3 : int(m_transparency));   // 3: blend in linear light (DrawRuns())
    DrawRuns(GL_TRIANGLES, m_runs, 0, m_runs.size());
    m_m2Shader.DisableShader();
  }
  glDisable(GL_BLEND);
  glDisable(GL_STENCIL_TEST);
  glBindVertexArray(0);
  glBindBuffer(GL_ARRAY_BUFFER, 0);
}

// Transparency::Blend: the polygons are drawn back to front, the translucent
// ones (alpha 0.5) blended over what is behind them
void CModel1Render::BeginTransparency()
{
  if (m_transparency == Transparency::Blend)
  {
    glEnable(GL_BLEND);
    glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
  }
}

/******************************************************************************
 Drawing
******************************************************************************/

// Native rectangle (inclusive) to a scissor rectangle in the frame buffer
void CModel1Render::SetScissor(int x1, int y1, int x2, int y2)
{
  const double sx = double(m_xPixels) / SCREEN_WIDTH;
  const double sy = double(m_yPixels) / SCREEN_HEIGHT;
  int left   = int(std::lround(x1 * sx));
  int right  = int(std::lround((x2 + 1) * sx));
  int top    = int(std::lround(y1 * sy));
  int bottom = int(std::lround((y2 + 1) * sy));
  if (right < left)
    right = left;
  if (bottom < top)
    bottom = top;
  glScissor(m_xOffset + left, m_yOffset + (m_yPixels - bottom), right - left, bottom - top);
}

void CModel1Render::AddQuad(const Model1::ScreenQuad &q, float expand)
{
  // 0x00RRGGBB to bytes R, G, B, A
  const uint32_t c = q.color;
  const uint32_t rgba = ((c >> 16) & 0xFF) | (c & 0xFF00) | ((c & 0xFF) << 16) | 0xFF000000;
  const float moire = (q.color & Model1::MOIRE) ? 1.0f : 0.0f;

  if (q.line)
  {
    // A line one native pixel wide, centered on the pixel centers of its end points
    float ax = q.x[q.lineA] + 0.5f, ay = q.y[q.lineA] + 0.5f;
    float bx = q.x[q.lineB] + 0.5f, by = q.y[q.lineB] + 0.5f;
    float dx = bx - ax, dy = by - ay;
    float len = std::sqrt(dx * dx + dy * dy);
    if (!(len > 0.0f) || !std::isfinite(len))
      return;
    dx = dx / len * 0.5f;
    dy = dy / len * 0.5f;
    const Vertex v0 { ax - dx - dy, ay - dy + dx, rgba, moire };
    const Vertex v1 { ax - dx + dy, ay - dy - dx, rgba, moire };
    const Vertex v2 { bx + dx + dy, by + dy - dx, rgba, moire };
    const Vertex v3 { bx + dx - dy, by + dy + dx, rgba, moire };
    m_vertices.insert(m_vertices.end(), { v0, v1, v2, v0, v2, v3 });
    return;
  }

  // The corners, without repeats (a triangle is a quad with two equal corners)
  float px[4], py[4];
  int n = 0;
  for (int i = 0; i < 4; i++)
  {
    // Projections of degenerate points can be infinite or NaN; MAME's integer
    // conversion turns them into large values, which the clip rectangle removes
    if (!std::isfinite(q.x[i]) || !std::isfinite(q.y[i]))
      return;
    if (n && std::fabs(q.x[i] - px[n - 1]) < 1e-4f && std::fabs(q.y[i] - py[n - 1]) < 1e-4f)
      continue;
    px[n] = q.x[i];
    py[n] = q.y[i];
    n++;
  }
  if (n > 1 && std::fabs(px[n - 1] - px[0]) < 1e-4f && std::fabs(py[n - 1] - py[0]) < 1e-4f)
    n--;
  if (n < 3)
    return;

  // The hardware's rasterizer truncates the corners to whole pixels and fills
  // each span inclusively, so every polygon covers up to about one native
  // pixel more than its exact shape. The models rely on it: separate strips
  // that only nearly touch, and slivers thinner than a pixel. The exact shape
  // drawn at a high resolution shows cracks there, so each polygon is grown
  // outward by m_edgeExpand native pixels (mitred corners, limited at sharp
  // ones). Being in native pixels, it closes the same gaps at any resolution.
  float area = 0.0f;
  for (int i = 0; i < n; i++)
  {
    int j = (i + 1) % n;
    area += px[i] * py[j] - px[j] * py[i];
  }
  if (expand > 0.0f && std::fabs(area) > 1e-6f)
  {
    const float s = area > 0.0f ? 1.0f : -1.0f;  // outward normal of edge (dx, dy) is s * (dy, -dx)
    float nx[4], ny[4];
    for (int i = 0; i < n; i++)
    {
      int j = (i + 1) % n;
      float dx = px[j] - px[i], dy = py[j] - py[i];
      float len = std::sqrt(dx * dx + dy * dy);
      nx[i] = len > 0.0f ? s * dy / len : 0.0f;
      ny[i] = len > 0.0f ? -s * dx / len : 0.0f;
    }
    // Each corner moves along its bisector, as far as a miter would but at
    // most 1.5x the expansion: sharp corners (thin slivers such as eyebrow
    // strokes) would otherwise grow long spikes
    const float maxLength = 1.5f * expand;
    float ox[4], oy[4];
    for (int i = 0; i < n; i++)
    {
      int prev = (i + n - 1) % n;
      float d = std::max(1.0f + nx[prev] * nx[i] + ny[prev] * ny[i], 1e-3f);
      float mx = expand * (nx[prev] + nx[i]) / d;
      float my = expand * (ny[prev] + ny[i]) / d;
      float len = std::sqrt(mx * mx + my * my);
      if (len > maxLength)
      {
        mx *= maxLength / len;
        my *= maxLength / len;
      }
      ox[i] = px[i] + mx;
      oy[i] = py[i] + my;
    }
    for (int i = 0; i < n; i++)
    {
      px[i] = ox[i];
      py[i] = oy[i];
    }
  }

  Vertex v[4];
  for (int i = 0; i < n; i++)
    v[i] = Vertex { px[i], py[i], rgba, moire };
  m_vertices.insert(m_vertices.end(), { v[0], v[1], v[2] });
  if (n == 4)
    m_vertices.insert(m_vertices.end(), { v[0], v[2], v[3] });
}

void CModel1Render::DrawBatches(const Model1::Frame &frame, const std::vector<Model1::Batch> &batches)
{
  if (batches.empty())
    return;

  // All the vertices in one buffer, then one draw per batch (its scissor
  // rectangle). Primitives are drawn in submission order.
  //
  // With crack filling, each batch is drawn twice: first every quad grown by
  // m_edgeExpand native pixels (covering like the hardware's rasterizer, so
  // the cracks between strips of a model are filled), then every quad again
  // with its exact shape. Where a quad really covers a pixel, the exact pass
  // gives it its exact shape (small details such as eyes and eyebrows stay
  // clean); the grown quads only show where nothing covers the pixel.
  m_vertices.clear();
  m_runs.clear();
  const bool blend = m_transparency == Transparency::Blend;
  std::vector<std::pair<size_t, size_t>> batchRuns;   // each batch's runs (Blend: opaque, translucent)
  batchRuns.reserve(batches.size());
  size_t batchFirstRun = 0;
  auto add = [&](const Model1::ScreenQuad &q, float expand)
  {
    const GLint first = (GLint) m_vertices.size();
    AddQuad(q, expand);
    const GLsizei count = (GLsizei) (m_vertices.size() - first);
    const bool translucent = m_blendStencil && (q.color & Model1::MOIRE);
    if (!count)
      return;
    if (m_runs.size() > batchFirstRun && m_runs.back().translucent == translucent)
      m_runs.back().count += count;
    else
      m_runs.push_back({ first, count, translucent });
  };
  for (const Model1::Batch &b : batches)
  {
    batchFirstRun = m_runs.size();
    if (m_crackFill)
    {
      // (blended moire quads only exact: drawn twice they'd be blended twice)
      for (uint32_t i = 0; i < b.count; i++)
        if (!frame.quads[b.first + i].line && !(blend && (frame.quads[b.first + i].color & Model1::MOIRE)))
          add(frame.quads[b.first + i], m_edgeExpand);
      for (uint32_t i = 0; i < b.count; i++)
        add(frame.quads[b.first + i], 0.0f);
    }
    else
    {
      for (uint32_t i = 0; i < b.count; i++)
        add(frame.quads[b.first + i], m_edgeExpand);
    }
    batchRuns.emplace_back(batchFirstRun, m_runs.size());
  }
  if (m_vertices.empty())
    return;

  glBindVertexArray(m_vao);
  glBindBuffer(GL_ARRAY_BUFFER, m_vbo);
  glBufferData(GL_ARRAY_BUFFER, m_vertices.size() * sizeof(Vertex), m_vertices.data(), GL_STREAM_DRAW);

  m_quadShader.EnableShader();
  glUniform2f(m_quadScreenSizeLoc, float(SCREEN_WIDTH), float(SCREEN_HEIGHT));
  glUniform4f(m_quadViewportLoc, float(m_xOffset), float(m_yOffset), float(m_xPixels), float(m_yPixels));
  glUniform2f(m_quadXMapLoc, m_xMap[0], m_xMap[1]);
  glUniform1i(m_quadTransparencyLoc, m_blendStencil ? 3 : int(m_transparency));   // 3: blend in linear light (DrawRuns())
  BeginTransparency();

  glEnable(GL_SCISSOR_TEST);
  for (size_t i = 0; i < batches.size(); i++)
  {
    if (batchRuns[i].first == batchRuns[i].second)
      continue;
    const Model1::Batch &b = batches[i];
    SetScissor(b.x1, b.y1, b.x2, b.y2);
    DrawRuns(GL_TRIANGLES, m_runs, batchRuns[i].first, batchRuns[i].second);
  }

  m_quadShader.DisableShader();
  glDisable(GL_BLEND);
  glDisable(GL_STENCIL_TEST);
  glBindVertexArray(0);
}

// The runs [begin, end): with the stencil (Transparency::Blend), an opaque
// run clears the stencil where it draws, a translucent one only draws where
// it is clear and sets it. Translucent runs blend in linear light, as the
// checkerboard's pixels mix on a CRT: with GL_FRAMEBUFFER_SRGB the sRGB frame
// buffer decodes, blends and re-encodes (the shaders output linear colours: transparency 3)
void CModel1Render::DrawRuns(GLenum mode, const std::vector<Run> &runs, size_t begin, size_t end)
{
  if (m_blendStencil)
  {
    glEnable(GL_STENCIL_TEST);
    glStencilMask(0xff);
  }
  for (size_t i = begin; i < end; i++)
  {
    if (m_blendStencil)
    {
      if (runs[i].translucent)
      {
        glStencilFunc(GL_EQUAL, 0, 0xff);
        glStencilOp(GL_KEEP, GL_KEEP, GL_INCR);
        glEnable(GL_FRAMEBUFFER_SRGB);
      }
      else
      {
        glStencilFunc(GL_ALWAYS, 0, 0xff);
        glStencilOp(GL_KEEP, GL_KEEP, GL_REPLACE);
        glDisable(GL_FRAMEBUFFER_SRGB);
      }
    }
    glDrawArrays(mode, runs[i].first, runs[i].count);
  }
  if (m_blendStencil)
    glDisable(GL_FRAMEBUFFER_SRGB);
}

// The frame buffer's format depends on the mode (CreateFrameTarget()), which is set after Init()
void CModel1Render::SetTransparency(Transparency mode)
{
  const bool recreate = m_frameFBO && (mode == Transparency::Blend) != (m_transparency == Transparency::Blend);
  m_transparency = mode;
  if (recreate)
    CreateFrameTarget();
}

// Our frame buffer (see DrawFrame()), the size of the target
void CModel1Render::CreateFrameTarget()
{
  DestroyFrameTarget();
  glGenFramebuffers(1, &m_frameFBO);
  glGenTextures(1, &m_frameColor);
  glGenRenderbuffers(1, &m_frameDepthStencil);
  glBindTexture(GL_TEXTURE_2D, m_frameColor);
  // sRGB only for Transparency::Blend (DrawRuns()). With GL_FRAMEBUFFER_SRGB
  // disabled its values are copied and blitted unchanged, but some older drivers
  // decode sRGB in blits regardless, so the other modes keep GL_RGBA8
  const GLint format = m_transparency == Transparency::Blend ? GL_SRGB8_ALPHA8 : GL_RGBA8;
  glTexImage2D(GL_TEXTURE_2D, 0, format, m_totalXPixels, m_totalYPixels, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
  glBindTexture(GL_TEXTURE_2D, 0);
  glBindRenderbuffer(GL_RENDERBUFFER, m_frameDepthStencil);
  glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH24_STENCIL8, m_totalXPixels, m_totalYPixels);
  glBindRenderbuffer(GL_RENDERBUFFER, 0);
  glBindFramebuffer(GL_FRAMEBUFFER, m_frameFBO);
  glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, m_frameColor, 0);
  glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT, GL_RENDERBUFFER, m_frameDepthStencil);
  const bool complete = glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
  glBindFramebuffer(GL_FRAMEBUFFER, 0);
  if (!complete)
  {
    ErrorLog("Model 1/2 renderer: unable to create its frame buffer; drawing to the window (Transparency=2: overlapping translucent polygons are darker).");
    DestroyFrameTarget();
  }
}

void CModel1Render::DestroyFrameTarget()
{
  if (m_frameFBO)
    glDeleteFramebuffers(1, &m_frameFBO);
  if (m_frameColor)
    glDeleteTextures(1, &m_frameColor);
  if (m_frameDepthStencil)
    glDeleteRenderbuffers(1, &m_frameDepthStencil);
  m_frameFBO = m_frameColor = m_frameDepthStencil = 0;
}

void CModel1Render::DrawImage(GLuint texture, const uint32_t *pixels, int mode, unsigned width, unsigned height)
{
  glActiveTexture(GL_TEXTURE0);
  glBindTexture(GL_TEXTURE_2D, texture);
  if (pixels)
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, width, height, GL_BGRA, GL_UNSIGNED_INT_8_8_8_8_REV, pixels);
  glActiveTexture(GL_TEXTURE1);
  glBindTexture(GL_TEXTURE_2D, m_snapshotTexture);
  glActiveTexture(GL_TEXTURE0);

  m_imageShader.EnableShader();
  glUniform1i(m_imageTexLoc, 0);
  glUniform1i(m_imageSnapshotLoc, 1);
  glUniform1i(m_imageModeLoc, mode);
  if (mode == 1)
  {
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
  }
  glBindVertexArray(m_imageVAO);
  glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
  glBindVertexArray(0);
  glDisable(GL_BLEND);
  m_imageShader.DisableShader();
}

void CModel1Render::SnapshotFrameBuffer()
{
  glActiveTexture(GL_TEXTURE1);
  glBindTexture(GL_TEXTURE_2D, m_snapshotTexture);
  glCopyTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 0, 0, m_totalXPixels, m_totalYPixels);
  glActiveTexture(GL_TEXTURE0);
}

void CModel1Render::DrawFrame(const VideoFrame &frame)
{
  if (!m_ready)
    return;

  // Drawn in our frame buffer (with a stencil buffer) and copied to the
  // target at the end; in the target if there is none
  m_blendStencil = m_transparency == Transparency::Blend && m_frameFBO != 0;
  if (m_frameFBO)
    glBindFramebuffer(GL_FRAMEBUFFER, m_frameFBO);
  else if (m_aaTarget)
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
  glStencilMask(0xff);
  glClearStencil(0);
  glClear(GL_COLOR_BUFFER_BIT | (m_frameFBO ? GL_STENCIL_BUFFER_BIT : 0));

  // The 4:3 area, and with wide screen the whole width: the 3D is drawn over
  // it (xMap maps native x there; the fragment shaders' native pixels still
  // come from the 4:3 area, beyond it x < 0 or > 495). The tilemap layers stay
  // 4:3, except the bottom one with WideBackground, stretched.
  const bool wide = m_wideScreen && !frame.software;
  const int wideX = wide ? 0 : int(m_xOffset);
  const int wideW = wide ? int(m_totalXPixels) : int(m_xPixels);
  m_xMap[0] = 2.0f * float(m_xPixels) / (float(SCREEN_WIDTH) * float(wideW));
  m_xMap[1] = 2.0f * float(int(m_xOffset) - wideX) / float(wideW) - 1.0f;
  auto viewport43 = [&]() { glViewport(m_xOffset, m_yOffset, m_xPixels, m_yPixels); };
  auto viewportWide = [&]() { glViewport(wideX, m_yOffset, wideW, m_yPixels); };

  if (frame.valid)
  {
    if (frame.system32)
    {
      viewport43();
      DrawSystem32(*frame.system32);
    }
    else if (frame.software)
    {
      viewport43();
      // (an image of another size, e.g. System 32's 320x224 or 416x224: the texture is made that size)
      const unsigned w = frame.softwareWidth ? frame.softwareWidth : SCREEN_WIDTH;
      const unsigned h = frame.softwareHeight ? frame.softwareHeight : SCREEN_HEIGHT;
      if (w != m_softwareWidth || h != m_softwareHeight)
      {
        glBindTexture(GL_TEXTURE_2D, m_softwareTexture);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, w, h, 0, GL_BGRA, GL_UNSIGNED_INT_8_8_8_8_REV, nullptr);
        glBindTexture(GL_TEXTURE_2D, 0);
        m_softwareWidth = w;
        m_softwareHeight = h;
      }
      if (frame.softwareImage.size() >= size_t(w) * h)
        DrawImage(m_softwareTexture, frame.softwareImage.data(), 3, w, h);
    }
    else
    {
      if (wide && m_wideBackground)
        viewportWide();
      else
        viewport43();
      DrawImage(m_backTexture, frame.back.data(), 0);
      viewportWide();
      if (frame.model2 && frame.model2Memory)
        DrawModel2(*frame.model2, *frame.model2Memory, frame.model2Quads);
      DrawBatches(frame.geometry, frame.geometry.below);
      glDisable(GL_SCISSOR_TEST);
      viewport43();
      DrawImage(m_hudTexture, frame.hud.data(), 1);
      if (!frame.geometry.above.empty())
      {
        SnapshotFrameBuffer();
        viewportWide();
        DrawBatches(frame.geometry, frame.geometry.above);
        glDisable(GL_SCISSOR_TEST);
        viewport43();
        DrawImage(m_hudTexture, nullptr, 2);
      }
    }
  }

  if (m_frameFBO)
  {
    glDisable(GL_SCISSOR_TEST);
    glBindFramebuffer(GL_READ_FRAMEBUFFER, m_frameFBO);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, m_aaTarget);
    glBlitFramebuffer(0, 0, m_totalXPixels, m_totalYPixels, 0, 0, m_totalXPixels, m_totalYPixels, GL_COLOR_BUFFER_BIT, GL_NEAREST);
    glBindFramebuffer(GL_FRAMEBUFFER, m_aaTarget);
  }

  if (!m_dumpFile.empty())
  {
    // the viewable area (with wide screen, the whole width)
    const unsigned dumpX = wide ? 0 : m_xOffset, dumpW = wide ? m_totalXPixels : m_xPixels;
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

void CModel1Render::BeginFrame(void)
{
}

void CModel1Render::PreRenderFrame(void)
{
}

void CModel1Render::RenderFrameBottom(void)
{
}

void CModel1Render::RenderFrameTop(void)
{
}

void CModel1Render::EndFrame(void)
{
}


/******************************************************************************
 Configuration and Initialization
******************************************************************************/

static GLuint CreateTexture(GLsizei width, GLsizei height, GLint filter)
{
  GLuint texture = 0;
  glGenTextures(1, &texture);
  glBindTexture(GL_TEXTURE_2D, texture);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, filter);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, filter);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
  glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, width, height, 0, GL_BGRA, GL_UNSIGNED_INT_8_8_8_8_REV, nullptr);
  glBindTexture(GL_TEXTURE_2D, 0);
  return texture;
}

Result CModel1Render::Init(unsigned xOffset, unsigned yOffset, unsigned xRes, unsigned yRes, unsigned totalXRes, unsigned totalYRes, unsigned aaTarget, UpscaleMode upscaleMode)
{
  m_xPixels = xRes;
  m_yPixels = yRes;
  m_xOffset = xOffset;
  m_yOffset = yOffset;
  m_totalXPixels = totalXRes;
  m_totalYPixels = totalYRes;
  m_aaTarget = aaTarget;
  CreateFrameTarget();

  // Tilemap layer scaling as CRender2D: nearest at the native resolution
  m_upscaleMode = (m_xPixels == SCREEN_WIDTH && m_yPixels == SCREEN_HEIGHT) ? UpscaleMode::Nearest : upscaleMode;
  const std::string imageShader = std::string("#version 410 core\n#define UPSCALEMODE ") + std::to_string((int) m_upscaleMode) + "\n" + s_imageFragmentShader;

  if (!m_quadShader.LoadShaders(s_quadVertexShader, s_quadFragmentShader) ||
      !m_imageShader.LoadShaders(s_imageVertexShader, imageShader.c_str()))
  {
    ErrorLog("Model 1 renderer: unable to compile shaders.");
    return Result::FAIL;
  }
  m_quadScreenSizeLoc = m_quadShader.GetUniformLocation("screenSize");
  m_quadViewportLoc = m_quadShader.GetUniformLocation("viewport");
  m_quadXMapLoc = m_quadShader.GetUniformLocation("xMap");
  m_quadTransparencyLoc = m_quadShader.GetUniformLocation("transparency");
  m_imageModeLoc = m_imageShader.GetUniformLocation("mode");
  m_imageTexLoc = m_imageShader.GetUniformLocation("tex");
  m_imageSnapshotLoc = m_imageShader.GetUniformLocation("snapshot");

  glGenVertexArrays(1, &m_vao);
  glGenBuffers(1, &m_vbo);
  glBindVertexArray(m_vao);
  glBindBuffer(GL_ARRAY_BUFFER, m_vbo);
  glEnableVertexAttribArray(0);
  glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, sizeof(Vertex), (const void *) offsetof(Vertex, x));
  glEnableVertexAttribArray(1);
  glVertexAttribPointer(1, 4, GL_UNSIGNED_BYTE, GL_TRUE, sizeof(Vertex), (const void *) offsetof(Vertex, color));
  glEnableVertexAttribArray(2);
  glVertexAttribPointer(2, 1, GL_FLOAT, GL_FALSE, sizeof(Vertex), (const void *) offsetof(Vertex, moire));
  glBindVertexArray(0);
  glBindBuffer(GL_ARRAY_BUFFER, 0);

  glGenVertexArrays(1, &m_imageVAO);

  const GLint filter = m_upscaleMode == UpscaleMode::Nearest ? GL_NEAREST : GL_LINEAR;
  m_backTexture = CreateTexture(SCREEN_WIDTH, SCREEN_HEIGHT, filter);
  m_hudTexture = CreateTexture(SCREEN_WIDTH, SCREEN_HEIGHT, filter);
  m_softwareTexture = CreateTexture(SCREEN_WIDTH, SCREEN_HEIGHT, GL_NEAREST);
  m_softwareWidth = SCREEN_WIDTH;
  m_softwareHeight = SCREEN_HEIGHT;
  m_snapshotTexture = CreateTexture(totalXRes, totalYRes, GL_NEAREST);

  InitModel2();   // without it, Model 2 has no 3D (unless its software renderer is used)
  InitSystem32();

  m_ready = true;
  return Result::OKAY;
}

CModel1Render::~CModel1Render()
{
  GLuint s32Textures[] = { m_s32Layers, m_s32Sprites, m_s32Palette };
  for (GLuint t : s32Textures)
    if (t)
      glDeleteTextures(1, &t);
  if (m_s32PaletteBuffer)
    glDeleteBuffers(1, &m_s32PaletteBuffer);
  for (int i = 0; i < 2; i++)
  {
    if (m_s32SprFBO[i])
      glDeleteFramebuffers(1, &m_s32SprFBO[i]);
    GLuint t[2] = { m_s32SprTaps[i], m_s32SprWeights[i] };
    for (GLuint x : t)
      if (x)
        glDeleteTextures(1, &x);
  }
  for (int i = 0; i < S32_NUM_BUFFERS; i++)
  {
    if (m_s32BufferTex[i])
      glDeleteTextures(1, &m_s32BufferTex[i]);
    if (m_s32Buffers[i])
      glDeleteBuffers(1, &m_s32Buffers[i]);
  }
  if (m_vbo)
    glDeleteBuffers(1, &m_vbo);
  if (m_vao)
    glDeleteVertexArrays(1, &m_vao);
  if (m_imageVAO)
    glDeleteVertexArrays(1, &m_imageVAO);
  GLuint textures[] = { m_backTexture, m_hudTexture, m_softwareTexture, m_snapshotTexture };
  for (GLuint t : textures)
    if (t)
      glDeleteTextures(1, &t);
  if (m_m2VBO)
    glDeleteBuffers(1, &m_m2VBO);
  if (m_m2VAO)
    glDeleteVertexArrays(1, &m_m2VAO);
  if (m_m2Buffers[0])
    glDeleteBuffers(M2_NUM_BUFFERS, m_m2Buffers);
    if (m_m2QuadProgram)
      glDeleteProgram(m_m2QuadProgram);
  if (m_m2Textures[0])
    glDeleteTextures(M2_NUM_BUFFERS, m_m2Textures);
  DestroyFrameTarget();
}
