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
 * System32Render.cpp
 *
 * See System32Render.h. The frame is drawn in two steps: the sprite engine's
 * commands into its frame buffers (SpriteCommands()), then the mixer over the
 * viewable area (DrawGPUFrame()).
 */

#include "System32Render.h"
#include "OSD/Logger.h"
#include "Util/BMPFile.h"
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <memory>
#include <string>

// A quad covering the viewport, without attributes
static const char s_imageVertexShader[] = R"glsl(
#version 410 core

uniform int flipY;   // the picture upside down (Holosseum); set only for the final passes

out vec2 fsTexCoord;

void main(void)
{
  const vec2 corners[4] = vec2[](vec2(-1.0, -1.0), vec2(1.0, -1.0), vec2(-1.0, 1.0), vec2(1.0, 1.0));
  vec2 p = corners[gl_VertexID % 4];
  gl_Position = vec4(p.x, flipY != 0 ? -p.y : p.y, 0.0, 1.0);
  fsTexCoord = vec2(p.x * 0.5 + 0.5, 0.5 - p.y * 0.5);  // row 0 of the image is the top
}
)glsl";

// System32SoftwareRender: the image, unfiltered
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

// System 32: the mixer (CSystem32Video::MixLine) for each output pixel. The
// tilemap layers come in colour (5 bits << 3, alpha 0 where transparent, the
// transparent pixels given a neighbour's colour), the sprite frame buffer as
// raw pixels; the layer order for each sprite group, the blending and the
// shadows as the hardware's mixer. The tilemap layers are upscaled with the
// 2D layer filter (UpscaleMode; nearest is sharp, mode 4 here); a layer is
// there where its alpha is >= 0.5. Mode 0 (SUPERMODEL_SYSTEM32_EXACT): the
// hardware's integer arithmetic exactly (the CPU mixer's output); filtered,
// the same in fractions of the 5 bit levels.
// Preceded by "#version" and "#define UPSCALEMODE n".
static const char s_mixFragmentShader[] = R"glsl(

uniform sampler2DArray layers;            // TEXT, NBG0-3, BITMAP, BACKGROUND (slice 6), pen flags (slice 7, read unfiltered)
uniform usampler2D     sprTaps;           // sprite frame buffer: the four raw source pixels around each output pixel
uniform sampler2D      sprWeights;        // ...and the bilinear weights between them
uniform vec2  sprScale;                   // its pixels per native pixel
uniform usamplerBuffer palette;           // 0x4000 x 16 bit
uniform vec2  nativeSize;                 // width, 224
uniform ivec4 order[128];                 // [group * 8 + i]: slice (7 = sprites), palette base, mixshift | coloroffs << 4 | sprblendmask << 8 | sprabove << 24, blendmask | penpri << 8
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
const int PENFLAGS = 7;                   // the slice of the layers' pen 8-F flags (bit n of red: slice n)
int sprpix;                               // the sprite pixel (priority group, shadow bits; bit 16: it blends with a layer under it)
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
#elif (UPSCALEMODE == 4)
// sharp: each source pixel solid, blended only over about one output pixel
// where two meet
vec2 sharpPPX;                            // output pixels per source pixel (set in main)
vec4 SampleLayer(int slice)
{
  vec2 ts = vec2(textureSize(layers, 0).xy);
  vec2 uv = fsTexCoord * ts - 0.5;
  vec2 i = floor(uv);
  vec2 f = clamp((uv - i - 0.5) * sharpPPX + 0.5, 0.0, 1.0);
  return texture(layers, vec3((i + f + 0.5) / ts, float(slice)));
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
#if (UPSCALEMODE == 4)
  sharpPPX = max(1.0 / max(fwidth(fsTexCoord * vec2(textureSize(layers, 0).xy)), vec2(1e-6)), vec2(1.0));
#endif
  p = clamp(ivec2(floor(fsTexCoord * nativeSize)), ivec2(0), ivec2(nativeSize) - 1);
  SpritePixel();
  int group = (sprpix >> sprParams.x) & sprParams.y;

  int shadow = 0;
  vec3 rgb;
  int first = FindPixel(group, 0, rgb, shadow);
  ivec4 fe = order[group * 8 + first];

  // pen priority (CSystem32Video::MixLine): a layer's pens 8-F beat the
  // sprites of its priority, the layers it applies to marked (bit 8 of .w)
  if (fe.x == SPRITES)
  {
    vec3 lrgb;
    int lshadow = shadow;
    int l = FindPixel(group, first + 1, lrgb, lshadow);
    ivec4 le = order[group * 8 + l];
    if ((le.w & 0x100) != 0 && le.x != SPRITES && le.x != BACKGROUND &&
        ((int(round(texelFetch(layers, ivec3(p, PENFLAGS), 0).r * 255.0)) >> le.x) & 1) != 0)
    {
      first = l;
      fe = le;
      rgb = lrgb;
    }
  }
  rgb += vec3(rgbOffs[(fe.z >> 4) & 3]);

  // blending with the next layer down
  if ((fe.w & 0xff) != 0)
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
  else if (fe.x == SPRITES)
  {
    // a sprite above a layer that blends with sprites of its priority (CSystem32Video::MixLine)
    vec3 rgb2;
    int second = FindPixel(group, first + 1, rgb2, shadow);
    ivec4 se = order[group * 8 + second];
    if ((sprpix & 0x10000) != 0 && se.x != SPRITES && se.x != BACKGROUND && (se.z >> 24) != 0 &&
        ((se.z >> (8 + (fe.z >> 24))) & 1) != 0)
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
// Records (10 x ivec4, see GPUFrame):
//  0  left, top, width, height on screen
//  1  flags (1 flip X, 2 flip Y, 4 8 bpp, 8 from sprite RAM, 16 indirect, 32 shadow), transparent value, X zoom, Y zoom (16.16)
//  2  source width (words), height (rows), address, ROM bank
//  3  inclusive clip left, right, top, bottom
//  4  exclusive clip left, right, top, bottom
//  5  colour (bit 16: palette bit 15 clear, SpriteAbove), indirect transparency mask, row end table offset (-1: none), sprite RAM snapshot base
//  6, 7  the indirect palette (16 x 16 bit)
//  8, 9  the sprites it joins edge to edge (record numbers, -1: none), filtered across
static const char s_spriteVertexShader[] = R"glsl(
#version 410 core

uniform isamplerBuffer records;
uniform int  base;
uniform vec2 extent;                      // the target's size in native pixels

flat out int rec;

void main(void)
{
  rec = (base + gl_InstanceID) * 10;
  ivec4 r0 = texelFetch(records, rec);
  ivec4 ci = texelFetch(records, rec + 3);
  vec2 lo = vec2(max(r0.x, ci.x), max(r0.y, ci.z));
  vec2 hi = max(vec2(min(r0.x + r0.z, ci.y + 1), min(r0.y + r0.w, ci.w + 1)), lo);
  vec2 corner = vec2(gl_VertexID & 1, gl_VertexID >> 1);
  gl_Position = vec4(mix(lo, hi, corner) / extent * 2.0 - 1.0, 0.0, 1.0);   // native row 0 is the target's row 0
}
)glsl";

static const char s_spriteFragmentShader[] = R"glsl(
#version 410 core

uniform isamplerBuffer records;
uniform usamplerBuffer rom;               // sprite ROM, 32-bit words
uniform usamplerBuffer ram;               // sprite RAM snapshots, 32-bit words
uniform usamplerBuffer rowEnds;
uniform int  romWords;
uniform vec2 scale;                       // target pixels per native pixel
uniform bool filtering;
uniform bool sharp;                       // the filter's weights sharpened (see the mixer's mode 4)

flat in int rec;

layout(location = 0) out uvec4 outTaps;
layout(location = 1) out vec2  outWeights;

struct Rec { ivec4 r0, r1, r2, r5, r6, r7; };

Rec Load(int at)
{
  Rec r;
  r.r0 = texelFetch(records, at);
  r.r1 = texelFetch(records, at + 1);
  r.r2 = texelFetch(records, at + 2);
  r.r5 = texelFetch(records, at + 5);
  r.r6 = texelFetch(records, at + 6);
  r.r7 = texelFetch(records, at + 7);
  return r;
}

// i * zoom >> 16 without overflowing
int Zoom(int i, int zoom)
{
  return i * (zoom >> 16) + ((i * (zoom & 0xffff)) >> 16);
}

uint Word(Rec R, int row, int w)
{
  int index = R.r2.z + row * R.r2.x + w;
  if ((R.r1.x & 8) != 0)
    return texelFetch(ram, R.r5.w + (index & 0x7fff)).r;
  index = (R.r2.w << 20) | (index & 0xfffff);
  return index < romWords ? texelFetch(rom, index).r : 0u;
}

int Indirect(Rec R, int i)
{
  ivec4 t = i < 8 ? R.r6 : R.r7;
  int v = t[(i & 7) >> 1];
  return ((i & 1) != 0) ? ((v >> 16) & 0xffff) : (v & 0xffff);
}

// The value the hardware draws for a source pixel, or -1 where nothing is
int Pixel(Rec R, int s, int row)
{
  int flags = R.r1.x;
  bool bpp8 = (flags & 4) != 0;
  int ppw = bpp8 ? 4 : 8, bits = bpp8 ? 8 : 4, mask = bpp8 ? 0xff : 0x0f;
  if (s < 0 || row < 0 || s >= ppw * R.r2.x || row >= R.r2.y)
    return -1;
  int w = s / ppw, p = s - w * ppw;
  if (R.r5.z >= 0 && w > int(texelFetch(rowEnds, R.r5.z + row).r))
    return -1;   // after the end code
  int pix = int((Word(R, row, w) >> uint(32 - bits * (p + 1))) & uint(mask));
  int trans = (p == 0 || p == ppw - 1) ? R.r1.y : 0;   // the first and last pixel of a word may be the end value
  if (pix == trans)
    return -1;
  if ((flags & 16) == 0)
    return pix == 0 ? -1 : (R.r5.x | pix);
  int ind = bpp8 ? (Indirect(R, pix >> 4) | (pix & 0x0f)) : Indirect(R, pix);
  return (ind & R.r5.y) == R.r5.y ? -1 : (ind | (R.r5.x & 0x10000));
}

// A filter tap at source pixel a. Past the sprite's edge: the pixel of a
// sprite it joins edge to edge (LinkSprites) at that place on screen, so that
// the pieces of a big character filter as one; or, with none, the sprite's own
// edge pixel (the tap clamped: past its edge would count as transparent and,
// with the alpha test at 0.5, put the edge exactly where the quad's is anyway;
// but a pixel centre on the edge would then come out at 0.5 (either way), and
// two sprites side by side could leave a column that neither draws)
int Tap(Rec R, ivec2 a, ivec2 lim)
{
  if (any(lessThan(a, ivec2(0))) || any(greaterThan(a, lim)))
  {
    // the tap's centre on screen (native pixels)
    vec2 d = (vec2(a) + 0.5) * 65536.0 / vec2(R.r1.zw);
    vec2 p = vec2((R.r1.x & 1) != 0 ? float(R.r0.x + R.r0.z) - d.x : float(R.r0.x) + d.x,
                  (R.r1.x & 2) != 0 ? float(R.r0.y + R.r0.w) - d.y : float(R.r0.y) + d.y);
    for (int k = 0; k < 8; k++)
    {
      int n = texelFetch(records, rec + 8 + (k >> 2))[k & 3];
      if (n < 0)
        break;
      Rec N = Load(n * 10);
      float ix = (N.r1.x & 1) != 0 ? float(N.r0.x + N.r0.z) - p.x : p.x - float(N.r0.x);
      float iy = (N.r1.x & 2) != 0 ? float(N.r0.y + N.r0.w) - p.y : p.y - float(N.r0.y);
      if (ix >= 0.0 && iy >= 0.0 && ix < float(N.r0.z) && iy < float(N.r0.w))
        return Pixel(N, int(floor(ix * float(N.r1.z) / 65536.0)), int(floor(iy * float(N.r1.w) / 65536.0)));
    }
  }
  ivec2 c = clamp(a, ivec2(0), lim);
  return Pixel(R, c.x, c.y);
}

void main(void)
{
  Rec R = Load(rec);
  ivec4 R0 = R.r0, R1 = R.r1;

  vec2 n = gl_FragCoord.xy / scale;       // native pixels
  ivec2 np = ivec2(floor(n));
  ivec4 co = texelFetch(records, rec + 4);
  if (np.x >= co.x && np.x <= co.y && np.y >= co.z && np.y <= co.w)
    discard;

  // the distance into the sprite on screen, in the drawing direction. The
  // rasterizer has put this pixel inside the quad; kept inside the sprite, as
  // a pixel centre on its edge (an edge at a pixel centre: 160 x 1013 / 320)
  // can come out a hair outside, and two sprites side by side then leave a
  // column of pixels that neither draws
  float ix = (R1.x & 1) != 0 ? float(R0.x + R0.z) - n.x : n.x - float(R0.x);
  float iy = (R1.x & 2) != 0 ? float(R0.y + R0.w) - n.y : n.y - float(R0.y);
  ix = clamp(ix, 0.0, float(R0.z) - 0.001);
  iy = clamp(iy, 0.0, float(R0.w) - 0.001);

  int v[4];
  vec2 f = vec2(0.0);
  if (!filtering)
  {
    int pix = Pixel(R, Zoom(int(floor(ix)), R1.z), Zoom(int(floor(iy)), R1.w));
    if (pix < 0)
      discard;
    v = int[](pix, pix, pix, pix);
  }
  else
  {
    vec2 u = vec2(ix * float(R1.z), iy * float(R1.w)) / 65536.0 - 0.5;
    ivec2 i0 = ivec2(floor(u));
    f = u - vec2(i0);
    if (sharp)
      f = clamp((f - 0.5) * max(scale * 65536.0 / vec2(R1.zw), vec2(1.0)) + 0.5, 0.0, 1.0);
    ivec2 lim = ivec2(((R1.x & 4) != 0 ? 4 : 8) * R.r2.x - 1, R.r2.y - 1);
    v = int[](Tap(R, i0, lim), Tap(R, i0 + ivec2(1, 0), lim), Tap(R, i0 + ivec2(0, 1), lim), Tap(R, i0 + ivec2(1, 1), lim));
    float a = mix(mix(v[0] >= 0 ? 1.0 : 0.0, v[1] >= 0 ? 1.0 : 0.0, f.x), mix(v[2] >= 0 ? 1.0 : 0.0, v[3] >= 0 ? 1.0 : 0.0, f.x), f.y);
    if (a < 0.5)
      discard;
  }

  // shadow sprites clear bit 15 of what is there (drawn with a logical AND),
  // and leave the rest, bit 16 (the sprite blends with a layer under it) too
  bool shadow = (R1.x & 32) != 0;
  uvec4 taps;
  for (int i = 0; i < 4; i++)
    taps[i] = shadow ? (v[i] < 0 ? 0xffffffffu : 0xffff7fffu) : (v[i] < 0 ? 0xffffu : uint(v[i]));
  outTaps = taps;
  outWeights = shadow ? vec2(1.0) : f;
}
)glsl";

// The engine's frame buffer (416 x 224, R32UI: the pixels and the blend flags) into a sprite target, unfiltered
static const char s_copyFragmentShader[] = R"glsl(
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

/******************************************************************************
 GPU drawing
******************************************************************************/

bool CSystem32Render::InitGPU()
{
  // UpscaleMode nearest is sharp (mixer mode 4), unless SUPERMODEL_SYSTEM32_EXACT
  // (testing): the hardware's picture exactly
  const char *exact = getenv("SUPERMODEL_SYSTEM32_EXACT");
  m_sharp = m_upscaleMode == UpscaleMode::Nearest && !(exact && exact[0] == '1');
  const int mixMode = m_sharp ? 4 : (int) m_upscaleMode;
  const std::string fragment = std::string("#version 410 core\n#define UPSCALEMODE ") + std::to_string(mixMode) + "\n" + s_mixFragmentShader;
  if (!m_mixShader.LoadShaders(s_imageVertexShader, fragment.c_str()))
  {
    ErrorLog("System 32 renderer: unable to compile the System 32 shaders.");
    return false;
  }
  m_mixShader.EnableShader();
  glUniform1i(m_mixShader.GetUniformLocation("layers"), UNIT_LAYERS);
  glUniform1i(m_mixShader.GetUniformLocation("sprTaps"), UNIT_TAPS);
  glUniform1i(m_mixShader.GetUniformLocation("sprWeights"), UNIT_WEIGHTS);
  glUniform1i(m_mixShader.GetUniformLocation("palette"), UNIT_PALETTE);
  m_mixShader.DisableShader();

  if (!m_spriteShader.LoadShaders(s_spriteVertexShader, s_spriteFragmentShader) ||
      !m_copyShader.LoadShaders(s_imageVertexShader, s_copyFragmentShader))
  {
    ErrorLog("System 32 renderer: unable to compile the System 32 sprite shaders.");
    return false;
  }
  m_spriteShader.EnableShader();
  glUniform1i(m_spriteShader.GetUniformLocation("records"), UNIT_RECORDS);
  glUniform1i(m_spriteShader.GetUniformLocation("rom"), UNIT_ROM);
  glUniform1i(m_spriteShader.GetUniformLocation("ram"), UNIT_RAM);
  glUniform1i(m_spriteShader.GetUniformLocation("rowEnds"), UNIT_ROWENDS);
  m_spriteShader.DisableShader();
  m_copyShader.EnableShader();
  glUniform1i(m_copyShader.GetUniformLocation("src"), UNIT_SPRITES);
  m_copyShader.DisableShader();

  static const GLenum formats[NUM_BUFFERS] = { GL_RGBA32I, GL_R32UI, GL_R32UI, GL_R16UI };
  glGenBuffers(NUM_BUFFERS, m_buffers);
  glGenTextures(NUM_BUFFERS, m_bufferTex);
  for (int i = 0; i < NUM_BUFFERS; i++)
  {
    glBindBuffer(GL_TEXTURE_BUFFER, m_buffers[i]);
    glBufferData(GL_TEXTURE_BUFFER, 16, nullptr, GL_DYNAMIC_DRAW);
    glBindTexture(GL_TEXTURE_BUFFER, m_bufferTex[i]);
    glTexBuffer(GL_TEXTURE_BUFFER, formats[i], m_buffers[i]);
  }
  glBindBuffer(GL_TEXTURE_BUFFER, 0);
  glBindTexture(GL_TEXTURE_BUFFER, 0);

  const GLint filter = m_upscaleMode == UpscaleMode::Nearest && !m_sharp ? GL_NEAREST : GL_LINEAR;
  glGenTextures(1, &m_layers);
  glBindTexture(GL_TEXTURE_2D_ARRAY, m_layers);
  glTexImage3D(GL_TEXTURE_2D_ARRAY, 0, GL_RGBA8, 320, 224, GPUFrame::NUM_SLICES, 0, GL_BGRA, GL_UNSIGNED_INT_8_8_8_8_REV, nullptr);
  m_layersWidth = 320;
  glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MIN_FILTER, filter);
  glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MAG_FILTER, filter);
  glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
  glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
  glBindTexture(GL_TEXTURE_2D_ARRAY, 0);

  glGenTextures(1, &m_sprites);
  glBindTexture(GL_TEXTURE_2D, m_sprites);
  glTexImage2D(GL_TEXTURE_2D, 0, GL_R32UI, 416, 224, 0, GL_RED_INTEGER, GL_UNSIGNED_INT, nullptr);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
  glBindTexture(GL_TEXTURE_2D, 0);

  glGenBuffers(1, &m_paletteBuffer);
  glBindBuffer(GL_TEXTURE_BUFFER, m_paletteBuffer);
  glBufferData(GL_TEXTURE_BUFFER, 0x4000 * 2, nullptr, GL_DYNAMIC_DRAW);
  glGenTextures(1, &m_palette);
  glBindTexture(GL_TEXTURE_BUFFER, m_palette);
  glTexBuffer(GL_TEXTURE_BUFFER, GL_R16UI, m_paletteBuffer);
  glBindBuffer(GL_TEXTURE_BUFFER, 0);
  glBindTexture(GL_TEXTURE_BUFFER, 0);
  m_ready = true;
  return true;
}

// A screen's sprite frame buffers for this frame width at its viewport's
// scale: 416 native pixels wide (the engine draws up to 416 wide), the
// viewport's height
void CSystem32Render::SpriteTargets(SpriteState &s, int width, int viewW, int viewH)
{
  const float sx = float(viewW) / float(width), sy = float(viewH) / 224.0f;
  const int w = int(std::ceil(416.0f * sx)), h = viewH;
  if (w == s.w && h == s.h && width == s.width)
    return;
  s.w = w;
  s.h = h;
  s.width = width;
  s.scale[0] = sx;
  s.scale[1] = sy;
  s.valid = false;   // drawn again from the engine's buffers

  for (int i = 0; i < 2; i++)
  {
    if (!s.fbo[i])
    {
      glGenFramebuffers(1, &s.fbo[i]);
      glGenTextures(1, &s.taps[i]);
      glGenTextures(1, &s.weights[i]);
    }
    glBindTexture(GL_TEXTURE_2D, s.taps[i]);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA32UI, w, h, 0, GL_RGBA_INTEGER, GL_UNSIGNED_INT, nullptr);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glBindTexture(GL_TEXTURE_2D, s.weights[i]);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RG16, w, h, 0, GL_RG, GL_UNSIGNED_SHORT, nullptr);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glBindFramebuffer(GL_FRAMEBUFFER, s.fbo[i]);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, s.taps[i], 0);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT1, GL_TEXTURE_2D, s.weights[i], 0);
    static const GLenum drawBuffers[2] = { GL_COLOR_ATTACHMENT0, GL_COLOR_ATTACHMENT1 };
    glDrawBuffers(2, drawBuffers);
    if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE)
      ErrorLog("System 32 renderer: unable to create the System 32 sprite frame buffers.");
  }
  glBindTexture(GL_TEXTURE_2D, 0);
}

// The sprite engine's commands since the last frame, or, when the targets are
// new or the emulation asks (reset, state loaded) or frames were missed, its
// frame buffers as they are now
void CSystem32Render::SpriteCommands(SpriteState &s, const GPUFrame &f)
{
  const bool resync = !s.valid || f.spriteResync || f.serial != s.serial + 1;
  if (!resync && f.serial == s.serial)
    return;   // the same frame again (paused)
  s.serial = f.serial;

  glViewport(0, 0, s.w, s.h);
  glDisable(GL_BLEND);
  glDisable(GL_SCISSOR_TEST);
  glBindVertexArray(m_imageVAO);

  if (resync)
  {
    m_copyShader.EnableShader();
    glUniform2f(m_copyShader.GetUniformLocation("scale"), s.scale[0], s.scale[1]);
    glActiveTexture(GL_TEXTURE0 + UNIT_SPRITES);
    glBindTexture(GL_TEXTURE_2D, m_sprites);
    glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
    std::vector<uint32_t> pixels(size_t(416) * 224);
    for (int i = 0; i < 2; i++)
    {
      if (f.spriteBuffers[i].size() < pixels.size())
        continue;
      // the pixels, with the blend flags in bit 16 (as the sprite shader draws them)
      const bool blend = f.spriteBlend[i].size() >= pixels.size();
      for (size_t k = 0; k < pixels.size(); k++)
        pixels[k] = f.spriteBuffers[i][k] | ((blend && f.spriteBlend[i][k]) ? 0x10000u : 0u);
      glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 416, 224, GL_RED_INTEGER, GL_UNSIGNED_INT, pixels.data());
      glBindFramebuffer(GL_FRAMEBUFFER, s.fbo[i]);
      glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    }
    m_copyShader.DisableShader();
    s.front = f.spriteFront;
    s.valid = true;
  }
  else
  {
    // the sprite ROM, once
    if (f.spriteROM != m_romSource)
    {
      m_romSource = f.spriteROM;
      m_romWords = int(f.spriteROMSize / 4);
      std::vector<uint32_t> words(std::max(m_romWords, 1), 0);
      for (int i = 0; i < m_romWords; i++)
      {
        const uint8_t *p = &f.spriteROM[size_t(i) * 4];
        words[i] = (uint32_t(p[0]) << 24) | (uint32_t(p[1]) << 16) | (uint32_t(p[2]) << 8) | p[3];
      }
      GLint maxTexels = 0;
      glGetIntegerv(GL_MAX_TEXTURE_BUFFER_SIZE, &maxTexels);
      if (maxTexels < m_romWords)
        ErrorLog("System 32 renderer: the System 32 sprite ROM (%d words) is larger than a buffer texture can be (%d).", m_romWords, maxTexels);
      glBindBuffer(GL_TEXTURE_BUFFER, m_buffers[BUF_ROM]);
      glBufferData(GL_TEXTURE_BUFFER, words.size() * 4, words.data(), GL_STATIC_DRAW);
    }
    // this frame's records, end code tables and sprite RAM snapshots
    auto upload = [&](int i, const void *data, size_t bytes)
    {
      if (!bytes)
        return;
      glBindBuffer(GL_TEXTURE_BUFFER, m_buffers[i]);
      glBufferData(GL_TEXTURE_BUFFER, bytes, data, GL_STREAM_DRAW);
    };
    upload(BUF_RECORDS, f.spriteRecords.data(), f.spriteRecords.size() * sizeof(int32_t));
    upload(BUF_RAM, f.spriteRAMWords.data(), f.spriteRAMWords.size() * sizeof(uint32_t));
    upload(BUF_ROWENDS, f.spriteRowEnds.data(), f.spriteRowEnds.size() * sizeof(uint16_t));
    glBindBuffer(GL_TEXTURE_BUFFER, 0);
    for (int i = 0; i < NUM_BUFFERS; i++)
    {
      glActiveTexture(GL_TEXTURE0 + UNIT_RECORDS + i);
      glBindTexture(GL_TEXTURE_BUFFER, m_bufferTex[i]);
    }

    // filtered when upscaled (sharp with UpscaleMode nearest), unless exact (as the tilemap layers)
    const bool filtering = (m_upscaleMode != UpscaleMode::Nearest || m_sharp) && (s.scale[0] > 1.0f || s.scale[1] > 1.0f);
    m_spriteShader.EnableShader();
    glUniform2f(m_spriteShader.GetUniformLocation("scale"), s.scale[0], s.scale[1]);
    glUniform2f(m_spriteShader.GetUniformLocation("extent"), float(s.w) / s.scale[0], float(s.h) / s.scale[1]);
    glUniform1i(m_spriteShader.GetUniformLocation("romWords"), m_romWords);
    glUniform1i(m_spriteShader.GetUniformLocation("filtering"), filtering ? 1 : 0);
    glUniform1i(m_spriteShader.GetUniformLocation("sharp"), m_sharp ? 1 : 0);
    const GLint baseLoc = m_spriteShader.GetUniformLocation("base");
    for (const auto &op : f.spriteOps)
    {
      switch (op.type)
      {
      case GPUFrame::SpriteOp::ERASE:
      {
        static const GLuint erase[4] = { 0xFFFF, 0xFFFF, 0xFFFF, 0xFFFF };
        static const GLfloat zero[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
        glBindFramebuffer(GL_FRAMEBUFFER, s.fbo[s.front]);
        glClearBufferuiv(GL_COLOR, 0, erase);
        glClearBufferfv(GL_COLOR, 1, zero);
        break;
      }
      case GPUFrame::SpriteOp::SWAP:
        s.front ^= 1;
        break;
      case GPUFrame::SpriteOp::DRAW:
        glBindFramebuffer(GL_FRAMEBUFFER, s.fbo[s.front ^ 1]);
        // in runs of normal and shadow sprites (the shadows are a logical AND)
        for (int i = op.first; i < op.first + op.count; )
        {
          const bool shadow = (f.spriteRecords[size_t(i) * GPUFrame::SPRITE_RECORD_INTS + 4] & 32) != 0;
          int end = i + 1;
          while (end < op.first + op.count && ((f.spriteRecords[size_t(end) * GPUFrame::SPRITE_RECORD_INTS + 4] & 32) != 0) == shadow)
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
    m_spriteShader.DisableShader();
    if (s.front != f.spriteFront)   // (shouldn't be)
      s.valid = false;
  }
  glBindVertexArray(0);
  glActiveTexture(GL_TEXTURE0);
}

// A screen, into the current viewport
void CSystem32Render::DrawGPUFrame(const GPUFrame &f, SpriteState &s, bool flipY)
{
  if (!m_ready)
    return;

  // the sprites, in their own frame buffers (whether or not the display is on)
  GLint drawFBO = 0, viewport[4];
  glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &drawFBO);
  glGetIntegerv(GL_VIEWPORT, viewport);
  SpriteTargets(s, f.width, viewport[2], viewport[3]);
  SpriteCommands(s, f);
  glBindFramebuffer(GL_FRAMEBUFFER, drawFBO);
  glViewport(viewport[0], viewport[1], viewport[2], viewport[3]);

  if (!f.displayEnable || !f.palette || f.layers.size() < size_t(GPUFrame::NUM_SLICES) * f.width * 224)
    return;

  glActiveTexture(GL_TEXTURE0 + UNIT_LAYERS);
  glBindTexture(GL_TEXTURE_2D_ARRAY, m_layers);
  if (f.width != m_layersWidth)   // the texture is the frame's size, so the filters clamp at its edges
  {
    glTexImage3D(GL_TEXTURE_2D_ARRAY, 0, GL_RGBA8, f.width, 224, GPUFrame::NUM_SLICES, 0, GL_BGRA, GL_UNSIGNED_INT_8_8_8_8_REV, nullptr);
    m_layersWidth = f.width;
  }
  glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
  glTexSubImage3D(GL_TEXTURE_2D_ARRAY, 0, 0, 0, 0, f.width, 224, GPUFrame::NUM_SLICES, GL_BGRA, GL_UNSIGNED_INT_8_8_8_8_REV, f.layers.data());
  glActiveTexture(GL_TEXTURE0 + UNIT_TAPS);
  glBindTexture(GL_TEXTURE_2D, s.taps[s.front]);
  glActiveTexture(GL_TEXTURE0 + UNIT_WEIGHTS);
  glBindTexture(GL_TEXTURE_2D, s.weights[s.front]);
  glBindBuffer(GL_TEXTURE_BUFFER, m_paletteBuffer);
  glBufferSubData(GL_TEXTURE_BUFFER, 0, 0x4000 * 2, f.palette);
  glBindBuffer(GL_TEXTURE_BUFFER, 0);
  glActiveTexture(GL_TEXTURE0 + UNIT_PALETTE);
  glBindTexture(GL_TEXTURE_BUFFER, m_palette);
  glActiveTexture(GL_TEXTURE0);

  m_mixShader.EnableShader();
  glUniform2f(m_mixShader.GetUniformLocation("nativeSize"), float(f.width), 224.0f);
  glUniform4iv(m_mixShader.GetUniformLocation("order"), 16 * 8, &f.order[0][0]);
  GLint sprPal[16][2] = {};
  for (int group = 0; group < 16; group++)
    for (int i = 0; i < 8; i++)
      if (f.order[group * 8 + i][0] == GPUFrame::SPRITES)
      {
        sprPal[group][0] = f.order[group * 8 + i][1];
        sprPal[group][1] = f.order[group * 8 + i][2] & 3;
        break;
      }
  glUniform2iv(m_mixShader.GetUniformLocation("sprPal"), 16, &sprPal[0][0]);
  glUniform2f(m_mixShader.GetUniformLocation("sprScale"), s.scale[0], s.scale[1]);
  glUniform4i(m_mixShader.GetUniformLocation("sprParams"), f.groupShift, f.groupMask, f.shadowMask, f.pixMask);
  glUniform1i(m_mixShader.GetUniformLocation("sprShadow"), f.shadow);
  glUniform2i(m_mixShader.GetUniformLocation("sprFlip"), f.spriteFlipX ? 1 : 0, f.spriteFlipY ? 1 : 0);
  glUniform3iv(m_mixShader.GetUniformLocation("rgbOffs"), 3, &f.rgbOffs[0][0]);
  glUniform1i(m_mixShader.GetUniformLocation("blendFactor"), f.blendFactor);
  glUniform1i(m_mixShader.GetUniformLocation("flipY"), flipY ? 1 : 0);
  glBindVertexArray(m_imageVAO);
  glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
  glBindVertexArray(0);
  m_mixShader.DisableShader();
}

void CSystem32Render::DrawSoftwareImage(const VideoFrame &frame)
{
  const unsigned w = frame.softwareWidth, h = frame.softwareHeight;
  if (frame.softwareImage.size() < size_t(w) * h)
    return;
  glActiveTexture(GL_TEXTURE0);
  glBindTexture(GL_TEXTURE_2D, m_softwareTexture);
  if (w != m_softwareWidth || h != m_softwareHeight)   // (320 or 416 wide)
  {
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, w, h, 0, GL_BGRA, GL_UNSIGNED_INT_8_8_8_8_REV, nullptr);
    m_softwareWidth = w;
    m_softwareHeight = h;
  }
  glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
  glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, w, h, GL_BGRA, GL_UNSIGNED_INT_8_8_8_8_REV, frame.softwareImage.data());

  m_imageShader.EnableShader();
  glUniform1i(m_imageShader.GetUniformLocation("tex"), 0);
  glUniform1i(m_imageShader.GetUniformLocation("flipY"), frame.flipY ? 1 : 0);
  glBindVertexArray(m_imageVAO);
  glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
  glBindVertexArray(0);
  m_imageShader.DisableShader();
  glBindTexture(GL_TEXTURE_2D, 0);
}

void CSystem32Render::DrawFrame(const VideoFrame &frame)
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

  // the area drawn: the OSD's viewport (4:3, or the whole window when
  // stretched); the Multi 32's two screens side by side (8:3) as large as
  // the window allows, centred, or the whole window when stretched
  unsigned x = m_xOffset, y = m_yOffset, w = m_xPixels, h = m_yPixels;
  if (frame.screens == 2)
  {
    x = 0;
    y = 0;
    w = m_totalXPixels;
    h = m_totalYPixels;
    const bool stretched = m_xPixels == m_totalXPixels && m_yPixels == m_totalYPixels;
    if (!stretched)
    {
      if (uint64_t(w) * 3 > uint64_t(h) * 8)
        w = unsigned((uint64_t(h) * 8 + 1) / 3);
      else
        h = unsigned((uint64_t(w) * 3 + 4) / 8);
      x = (m_totalXPixels - w) / 2;
      y = (m_totalYPixels - h) / 2;
    }
  }

  if (frame.valid)
  {
    if (frame.screens == 2 && frame.gpu[0] && frame.gpu[1])
    {
      glViewport(x, y, w / 2, h);
      DrawGPUFrame(*frame.gpu[0], m_spr[0], frame.flipY);
      glViewport(x + w / 2, y, w - w / 2, h);
      DrawGPUFrame(*frame.gpu[1], m_spr[1], frame.flipY);
    }
    else
    {
      glViewport(x, y, w, h);
      if (frame.screens == 1 && frame.gpu[0])
        DrawGPUFrame(*frame.gpu[0], m_spr[0], frame.flipY);
      else
        DrawSoftwareImage(frame);
    }
  }

  if (!m_dumpFile.empty())
  {
    // the viewable area
    std::shared_ptr<uint8_t> pixels(new uint8_t[size_t(w) * h * 4], std::default_delete<uint8_t[]>());
    glReadPixels(x, y, w, h, GL_RGBA, GL_UNSIGNED_BYTE, pixels.get());
    Util::WriteSurfaceToBMP<Util::RGBA8>(m_dumpFile, pixels.get(), w, h, true);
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

void CSystem32Render::BeginFrame(void)
{
}

void CSystem32Render::PreRenderFrame(void)
{
}

void CSystem32Render::RenderFrameBottom(void)
{
}

void CSystem32Render::RenderFrameTop(void)
{
}

void CSystem32Render::EndFrame(void)
{
}


/******************************************************************************
 Configuration and Initialization
******************************************************************************/

Result CSystem32Render::Init(unsigned xOffset, unsigned yOffset, unsigned xRes, unsigned yRes, unsigned totalXRes, unsigned totalYRes, unsigned aaTarget, UpscaleMode upscaleMode)
{
  m_xPixels = xRes;
  m_yPixels = yRes;
  m_xOffset = xOffset;
  m_yOffset = yOffset;
  m_totalXPixels = totalXRes;
  m_totalYPixels = totalYRes;
  m_aaTarget = aaTarget;
  m_upscaleMode = upscaleMode;

  glGenVertexArrays(1, &m_imageVAO);

  if (!m_imageShader.LoadShaders(s_imageVertexShader, s_imageFragmentShader))
  {
    ErrorLog("System 32 renderer: unable to compile the image shaders.");
    return Result::FAIL;
  }
  glGenTextures(1, &m_softwareTexture);
  glBindTexture(GL_TEXTURE_2D, m_softwareTexture);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
  glBindTexture(GL_TEXTURE_2D, 0);

  if (!InitGPU())
    return Result::FAIL;
  m_ready = true;
  return Result::OKAY;
}

CSystem32Render::~CSystem32Render()
{
  GLuint textures[] = { m_layers, m_sprites, m_palette, m_softwareTexture };
  for (GLuint t : textures)
    if (t)
      glDeleteTextures(1, &t);
  if (m_paletteBuffer)
    glDeleteBuffers(1, &m_paletteBuffer);
  for (auto &s : m_spr)
    for (int i = 0; i < 2; i++)
    {
      if (s.fbo[i])
        glDeleteFramebuffers(1, &s.fbo[i]);
      GLuint t[2] = { s.taps[i], s.weights[i] };
      for (GLuint x : t)
        if (x)
          glDeleteTextures(1, &x);
    }
  for (int i = 0; i < NUM_BUFFERS; i++)
  {
    if (m_bufferTex[i])
      glDeleteTextures(1, &m_bufferTex[i]);
    if (m_buffers[i])
      glDeleteBuffers(1, &m_buffers[i]);
  }
  if (m_imageVAO)
    glDeleteVertexArrays(1, &m_imageVAO);
}
