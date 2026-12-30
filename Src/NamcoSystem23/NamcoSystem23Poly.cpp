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
 * NamcoSystem23Poly.cpp
 *
 * Namco System 23's 3D. See NamcoSystem23Poly.h. The functions follow MAME's of
 * the same purpose (c435_*, render_*, namcos23_renderer::*).
 *
 * Based on original work by R. Belmont, Ryan Holtz, Phil Stroffolino and
 * Olivier Galibert in MAME. Portions Copyright (c) R. Belmont, Ryan Holtz,
 * Phil Stroffolino and Olivier Galibert, used under the BSD 3-Clause License:
 * see Docs/README.txt.
 *
 * The C435 takes commands of 16-bit words. The first word gives the kind and
 * the length: 0.x matrix and vector operations, 4.x settings (4.f: a "state"
 * entry: an immediate polygon, the interrupt, the viewport, the clip planes),
 * 8 render a model, c flush. Models (in the point ROM) and immediate polygons
 * are transformed, lit, clipped at the near plane and projected; then all
 * polygons of the frame are sorted far to near by a 24-bit key (3 bits of
 * absolute priority over 21 of depth) and drawn.
 */

#include "NamcoSystem23Poly.h"
#include "BlockFile.h"
#include "OSD/Logger.h"
#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstring>
#include <cstdio>
#include <cstdlib>
#include <utility>

namespace
{
  inline int32_t S24(uint32_t v) { return (v & 0x800000) ? int32_t(v | 0xFF000000) : int32_t(v & 0xFFFFFF); }
  inline int32_t S10(uint32_t v) { return (v & 0x200) ? int32_t(v | 0xFFFFFC00) : int32_t(v & 0x3FF); }

  void Transpose(int16_t *m1)
  {
    int16_t m2[9];
    memcpy(m2, m1, sizeof(m2));
    m1[0] = m2[0]; m1[1] = m2[3]; m1[2] = m2[6];
    m1[3] = m2[1]; m1[4] = m2[4]; m1[5] = m2[7];
    m1[6] = m2[2]; m1[7] = m2[5]; m1[8] = m2[8];
  }

  // float to integer the way x86 truncates, for out of range values as well
  inline uint32_t ToU32(float f)
  {
    if (!(f > -2147483648.0f && f < 2147483648.0f))
      return 0x80000000u;
    return uint32_t(int32_t(f));
  }
}

void CNamcoSystem23Poly::Init(INamcoSystem23PolyHost *host, const uint32_t *pointROM, size_t pointWords, const uint8_t *texROM, size_t texSize,
                         const uint8_t *tilemapL, size_t tilemapLSize, const uint8_t *tilemapH, size_t tilemapHSize,
                         const uint16_t *c412SRAM, const uint16_t *c404)
{
  m_host = host;
  m_pointROM = pointROM;
  m_pointWords = pointWords;
  m_texROM = texROM;
  m_texSize = texSize;
  m_c412SRAM = c412SRAM;
  m_c404 = c404;

  // MAME's namcos23_renderer constructor: each tile's address and attributes
  m_tileIdMask = uint32_t((tilemapLSize / 2 - 1) & ~size_t(0xFF));
  const uint32_t tileMask = uint32_t(texSize / 256 - 1);
  m_tileDecoded.assign(size_t(m_tileIdMask | 0xFF) + 1, 0);
  m_tileAttr.assign(size_t(m_tileIdMask | 0xFF) + 1, 0);
  for (uint32_t id = 0; id <= m_tileIdMask; id++)
  {
    uint8_t attr = (size_t(id >> 1) < tilemapHSize) ? tilemapH[id >> 1] : 0;
    attr = (id & 1) ? (attr & 15) : (attr >> 4);
    const uint32_t l = uint32_t(tilemapL[2 * id] | (tilemapL[2 * id + 1] << 8));
    m_tileDecoded[id] = ((l | ((attr & 1u) << 16)) & tileMask) << 8;
    m_tileAttr[id] = attr >> 1;
  }
  m_gpuTilemap.resize(m_tileDecoded.size());
  for (size_t id = 0; id < m_tileDecoded.size(); id++)
    m_gpuTilemap[id] = m_tileDecoded[id] | (uint32_t(m_tileAttr[id] & 7) << 29);

  m_entries.resize(MAX_ENTRIES);
  m_shown.resize(MAX_ENTRIES);
  m_polys.resize(MAX_POLYS);
  m_order.resize(MAX_POLYS);
}

void CNamcoSystem23Poly::Reset()
{
  m_framesToClear = 2;
  m_bufferPos = 0;
  std::fill(m_spriteData.begin(), m_spriteData.end(), uint16_t(0));
  m_spriteMode = false;
  m_spriteTarget = 0;
  memset(m_matrices, 0, sizeof(m_matrices));
  memset(m_vectors, 0, sizeof(m_vectors));
  memset(m_lightVector, 0, sizeof(m_lightVector));

  m_absolutePriority = 0;
  m_tx = 0;
  m_ty = 0;
  m_scaleX = 0x4000;
  m_scaleY = 0;
  m_scaleZ = 0;
  m_scaleMode = 0;
  m_modelBlendFactor = 0;
  m_palette = 0;
  m_lightPower = 0;
  m_lightAmbient = 0;

  m_vpOffsetX = 0;
  m_vpOffsetY = 0;
  m_vpLayer = 0;
  m_vpFlipX = false;
  m_vpFlipY = false;
  m_vpHalfDepth = false;
  m_depthOffset = 0;
  memset(m_clipData, 0, sizeof(m_clipData));
  m_clipDataLine = 0;
  m_window = ClipWindow();
  m_directBufPos = 0;
  m_directBufOpen = m_directBufNonEmpty = false;
  m_entryCount = 0;
  m_shownCount = 0;
  m_polyCount = 0;
}


/******************************************************************************
 C435
******************************************************************************/

float CNamcoSystem23Poly::F24ToF32(uint32_t v)
{
  // 8 bits of exponent, a 16-bit signed mantissa: m * 2^(e - 46)
  if (!(v & 0xFFFF))
    return 0;
  uint32_t r = (v & 0x8000) ? 0x80000000u : 0;
  uint16_t m = uint16_t(r ? -int32_t(v) : int32_t(v));
  uint8_t e = uint8_t((v >> 16) + 0x60);
  while (!(m & 0x8000))
  {
    m = uint16_t(m << 1);
    e--;
  }
  r |= (uint32_t(e) << 23) | (uint32_t(m & 0x7FFF) << 8);
  float f;
  memcpy(&f, &r, sizeof(f));
  return f;
}

int16_t *CNamcoSystem23Poly::GetMatrix(uint16_t id)
{
  if (id >= 0x100)
  {
    memset(m_spm, 0, sizeof(m_spm));
    return m_spm;
  }
  return m_matrices[id];
}

int32_t *CNamcoSystem23Poly::GetVector(uint16_t id)
{
  if (id == 0x8000)
    return m_lightVector;
  if (id >= 0x100)
  {
    memset(m_spv, 0, sizeof(m_spv));
    return m_spv;
  }
  return m_vectors[id];
}

int CNamcoSystem23Poly::StateEntrySize(uint16_t type)
{
  switch (type & 0xFF)
  {
  case 0x00: return 43;
  case 0x01: return 1;
  case 0x02: return 53;
  case 0x09: return 19;
  case 0x0A: return 47;
  case 0x42: return 41;
  case 0x46: return 13;
  case 0xC0: return 33;
  case 0xC2: return 1;   // 500 GP sends 00C2 23C0 before its clip data
  case 0xC6: return 13;
  case 0xC8: return 17;
  default: return -1;
  }
}

void CNamcoSystem23Poly::PIOWrite(uint16_t data)
{
  if (m_spriteMode)
  {
    // two words of no use, then the place in the list (twice), then its data
    const int pos = m_bufferPos++;
    if (pos == 2 || pos == 3)
      m_spriteTarget = data;
    else if (pos >= 4)
      m_spriteData[uint16_t(m_spriteTarget + pos - 4)] = data;
    return;
  }

  m_buffer[m_bufferPos++ & 0xFF] = data;
  const uint16_t h = m_buffer[0];
  const int psize = ((h & 0x4000) == 0x4000) ? (h & 0xFF) : (h & 0xF);
  if (m_bufferPos < psize + 1)
    return;

  switch (h & 0xC000)
  {
  case 0x0000:
    switch (h & 0xF0)
    {
    case 0x00: MatrixMatrixMul(); break;
    case 0x10: MatrixVectorMul(); break;
    case 0x20: MatrixMatrixImmedMul(); break;
    case 0x30: MatrixVectorImmedMul(); break;
    case 0x40: MatrixSet(); break;
    case 0x50: VectorSet(); break;
    default: break;
    }
    break;
  case 0x4000:
    switch (h & 0x3F00)
    {
    case 0x0100: m_absolutePriority = m_buffer[1]; break;
    case 0x0200: m_tx = m_buffer[1]; break;
    case 0x0300: m_ty = m_buffer[1]; break;
    case 0x0400: m_scaleX = int16_t(m_buffer[1]); break;
    case 0x0500:   // the use is up to the model command: its bit 7 scales, its bit 8 blends
      m_scaleY = int16_t(m_buffer[1]);
      m_modelBlendFactor = m_buffer[1];
      break;
    case 0x0600: m_palette = m_buffer[1]; break;
    case 0x0700: m_lightPower = m_buffer[1]; break;
    case 0x0800: m_lightAmbient = m_buffer[1]; break;
    case 0x0900: m_scaleZ = int16_t(m_buffer[1]); break;
    case 0x0A00: m_scaleMode = m_buffer[1]; break;
    case 0x0F00: StateSet(); break;
    default: break;
    }
    break;
  case 0x8000:
    RenderCommand();
    break;
  default:   // c: flush (the C451's interrupt, MAME's c435_flush)
    if ((h & 0xF) == 0)
      m_host->FlushIRQ((h >> 13) & 1);
    break;
  }
  m_bufferPos = 0;
}

void CNamcoSystem23Poly::MatrixMatrixMul()   // 0.0
{
  if ((m_buffer[0] & 0xF) != 4)
    return;
  const bool transpose = (m_buffer[0] >> 10) & 1, identity = (m_buffer[0] >> 8) & 1;
  int16_t *t = GetMatrix(m_buffer[1]);
  int16_t m1[9], m2[9];
  memcpy(m2, GetMatrix(m_buffer[2]), sizeof(m2));
  if (transpose)
    Transpose(m2);
  if (identity)
  {
    memset(m1, 0, sizeof(m1));
    m1[0] = m1[4] = m1[8] = 0x4000;
  }
  else
    memcpy(m1, GetMatrix(m_buffer[4]), sizeof(m1));
  t[0] = int16_t((m1[0] * m2[0] + m1[1] * m2[1] + m1[2] * m2[2]) >> 14);
  t[1] = int16_t((m1[0] * m2[3] + m1[1] * m2[4] + m1[2] * m2[5]) >> 14);
  t[2] = int16_t((m1[0] * m2[6] + m1[1] * m2[7] + m1[2] * m2[8]) >> 14);
  t[3] = int16_t((m1[3] * m2[0] + m1[4] * m2[1] + m1[5] * m2[2]) >> 14);
  t[4] = int16_t((m1[3] * m2[3] + m1[4] * m2[4] + m1[5] * m2[5]) >> 14);
  t[5] = int16_t((m1[3] * m2[6] + m1[4] * m2[7] + m1[5] * m2[8]) >> 14);
  t[6] = int16_t((m1[6] * m2[0] + m1[7] * m2[1] + m1[8] * m2[2]) >> 14);
  t[7] = int16_t((m1[6] * m2[3] + m1[7] * m2[4] + m1[8] * m2[5]) >> 14);
  t[8] = int16_t((m1[6] * m2[6] + m1[7] * m2[7] + m1[8] * m2[8]) >> 14);
}

static void MulVector(int32_t *t, const int16_t *m, const int32_t *v, const int32_t *vt, bool subtract)
{
  int32_t r[3];
  for (int i = 0; i < 3; i++)
    r[i] = int32_t((m[3 * i] * int64_t(v[0]) + m[3 * i + 1] * int64_t(v[1]) + m[3 * i + 2] * int64_t(v[2])) >> 14);
  for (int i = 0; i < 3; i++)
    t[i] = vt ? (subtract ? r[i] - vt[i] : r[i] + vt[i]) : r[i];
}

void CNamcoSystem23Poly::MatrixVectorMul()   // 0.1
{
  if ((m_buffer[0] & 0xF) != 4)
    return;
  int32_t *t = GetVector(m_buffer[1]);
  int16_t m[9];
  int32_t v[3], vt[3];
  memcpy(m, GetMatrix(m_buffer[2]), sizeof(m));
  memcpy(v, GetVector(m_buffer[4]), sizeof(v));
  if ((m_buffer[0] >> 10) & 1)
    Transpose(m);
  const bool hasT = m_buffer[3] != 0xFFFF;
  if (hasT)
    memcpy(vt, GetVector(m_buffer[3]), sizeof(vt));
  MulVector(t, m, v, hasT ? vt : nullptr, (m_buffer[0] >> 12) & 1);
}

void CNamcoSystem23Poly::MatrixMatrixImmedMul()   // 0.2
{
  if ((m_buffer[0] & 0xF) != 12)
    return;
  const bool transpose = (m_buffer[0] >> 10) & 1, identity = (m_buffer[0] >> 8) & 1;
  int16_t *t = GetMatrix(m_buffer[1]);
  int16_t m1[9], m2[9];
  for (int i = 0; i < 9; i++)
    m1[i] = int16_t(m_buffer[4 + i]);
  if (identity)
  {
    memset(m2, 0, sizeof(m2));
    m2[0] = m2[4] = m2[8] = 0x4000;
  }
  else
    memcpy(m2, GetMatrix(m_buffer[2]), sizeof(m2));
  if (transpose)
    Transpose(m2);
  // The immediate matrix acts on the model first, then matrix m2: t = m2 *
  // m1 transposed, the same row-by-row product as command 0.0. Gunmen Wars,
  // the only game seen to send this command, builds its shadows with it:
  // matrix 2 (the camera) times (1 0 0 / -1.5 0 0 / 0 0 1), which flattens
  // the robot onto the floor (y = 0) and slants it along the light. Taken as
  // m1 * m2 (MAME's order), the flatten happens in view space instead, onto
  // the plane y = -1.5x, and each shadow becomes a few streaks. The game also
  // chains its camera's roll, pitch and yaw this way: in m1 * m2 order the
  // attract's cameras come out rolled, where the board's horizons are level.
  for (int r = 0; r < 3; r++)
    for (int c = 0; c < 3; c++)
      t[3 * r + c] = int16_t((m2[3 * r] * m1[3 * c] + m2[3 * r + 1] * m1[3 * c + 1] + m2[3 * r + 2] * m1[3 * c + 2]) >> 14);
}

void CNamcoSystem23Poly::MatrixVectorImmedMul()   // 0.3
{
  if ((m_buffer[0] & 0xF) != 9)
    return;
  int32_t *t = GetVector(m_buffer[1]);
  int16_t m[9];
  int32_t v[3], vt[3];
  memcpy(m, GetMatrix(m_buffer[2]), sizeof(m));
  for (int i = 0; i < 3; i++)
    v[i] = int32_t((uint32_t(m_buffer[4 + 2 * i]) << 16) | m_buffer[5 + 2 * i]);
  if ((m_buffer[0] >> 10) & 1)
    Transpose(m);
  const bool hasT = m_buffer[3] != 0xFFFF;
  if (hasT)
    memcpy(vt, GetVector(m_buffer[3]), sizeof(vt));
  MulVector(t, m, v, hasT ? vt : nullptr, (m_buffer[0] >> 12) & 1);
}

void CNamcoSystem23Poly::MatrixSet()   // 0.4
{
  if ((m_buffer[0] & 0xF) != 10)
    return;
  int16_t *t = GetMatrix(m_buffer[1]);
  for (int i = 0; i < 9; i++)
    t[i] = int16_t(m_buffer[i + 2]);
}

void CNamcoSystem23Poly::VectorSet()   // 0.5
{
  if ((m_buffer[0] & 0xF) != 7)
    return;
  int32_t *t = GetVector(m_buffer[1]);
  for (int i = 0; i < 3; i++)
    t[i] = S24((uint32_t(m_buffer[2 * i + 2]) << 16) | m_buffer[2 * i + 3]);
}

CNamcoSystem23Poly::RenderEntry *CNamcoSystem23Poly::NewEntry(int type)
{
  if (m_entryCount >= MAX_ENTRIES)
    return nullptr;
  RenderEntry *re = &m_entries[m_entryCount];
  *re = RenderEntry();
  re->type = type;
  re->polyFadeR = uint8_t(m_c404[0x00]);
  re->polyFadeG = uint8_t(m_c404[0x01]);
  re->polyFadeB = uint8_t(m_c404[0x02]);
  re->polyAlphaColor = uint8_t(m_c404[0x0F]);
  re->polyAlphaPen = uint8_t(m_c404[0x10]);
  re->polyAlpha = uint8_t(m_c404[0x11]);
  re->absolutePriority = m_absolutePriority;
  re->lightPower = m_lightPower;
  re->lightAmbient = m_lightAmbient;
  re->vpOffsetX = m_vpOffsetX;
  re->vpOffsetY = m_vpOffsetY;
  re->layer = m_vpLayer;
  re->flipX = m_vpFlipX;
  re->flipY = m_vpFlipY;
  re->halfDepth = m_vpHalfDepth;
  re->depthOffset = m_depthOffset;
  re->window = m_window;
  re->vpFov = m_clipData[23];
  return re;
}

void CNamcoSystem23Poly::SetClipDataLine(const uint16_t *param)
{
  for (int i = 0; i < 8; i++)
    m_clipData[m_clipDataLine * 8 + i] = F24ToF32((uint32_t(param[2 * i + 1]) << 16) | param[2 * i + 2]);
  m_clipDataLine = (m_clipDataLine + 1) % 3;
  if (m_clipDataLine == 0)
    SetClipWindow();
}

// The clip window from the three lines of clip data: planes (a, b, c, d) in
// the view's space (x right, y up, z ahead), right, left, top, bottom and
// near, then the focal length f (word 23). A point is in where
// a x + b y + c z + d <= 0. The side planes pass through the eye (d is 0 in
// all the games send), so each is a line on the screen: a sx + b sy + c f <= 0
// from the projection centre. They needn't be normalized, upright or level:
// Time Crisis II sends (1, 0, -0.577), the screen's edges, but Panic Park's
// RULE panel clips to the panel's trapezoid, (208, -41, -146.6) and so on
// (taking the c term alone, as MAME does, gave a window 44629 high, which
// wrapped and emptied it), and when the panel turns to the next page the
// window turns with it, (106, 258, -94.8) and so on. Between scenes Panic
// Park sends a window with nothing in it, (0, -45, 0), (0, 478, 0)..., and
// nothing is drawn in it.
void CNamcoSystem23Poly::SetClipWindow()
{
  const float f = m_clipData[23];
  for (int k = 0; k < 4; k++)
  {
    if (m_clipData[4 * k + 3] != 0.f && !m_warnedPlaneDistance)
    {
      // (a plane off the eye isn't a line on the screen; no game sends one)
      DebugLog("Namco System 23: a clip plane off the eye (%g); taken as through it.\n", m_clipData[4 * k + 3]);
      m_warnedPlaneDistance = true;
    }
    m_window.line[k][0] = m_clipData[4 * k];
    m_window.line[k][1] = m_clipData[4 * k + 1];
    m_window.line[k][2] = m_clipData[4 * k + 2] * f;
  }
}

void CNamcoSystem23Poly::StateSet(uint16_t type, const uint16_t *param)
{
  auto u32At = [param](int i) { return (uint32_t(param[i]) << 16) | param[i + 1]; };
  // A 0x38-word packet is an immediate polygon whatever its type's bit 0 (a
  // flag; Panic Park sets it on the last polygon of its bursts, the 11th
  // point of the "A FUN 1 PLAYER GAME" star's centre). MAME takes it for
  // the interrupt (0001), so that polygon goes missing there.
  if (type == 0x0001 && m_buffer[0] == 0x4F38)
    type = 0x0000;
  switch (type)
  {
  case 0x0000:
  case 0x0002:
  case 0x000A:
  {
    RenderEntry *re = NewEntry(IMMEDIATE);
    if (!re)
      return;
    auto &im = re->immediate;
    im.type = param[0];
    im.h = u32At(1);
    im.pal = u32At(3);
    int at;
    int nInt;     // shades given
    if (type == 0x0002)
    {
      im.zbias = 0;
      at = 5;
      nInt = 4;
    }
    else
    {
      im.zbias = u32At(5);
      at = 7;
      nInt = (type == 0x000A) ? 0 : (m_buffer[0] == 0x4F38 ? 4 : 3);
    }
    for (int i = 0; i < nInt; i++, at += 2)
      im.i[i] = u32At(at);
    const int nUV = (type == 0x0000 && m_buffer[0] != 0x4F38) ? 3 : 4;
    for (int i = 0; i < nUV; i++, at += 4)
    {
      im.u[i] = u32At(at);
      im.v[i] = u32At(at + 2);
    }
    for (int i = 0; i < nUV; i++, at += 6)
    {
      im.x[i] = u32At(at);
      im.y[i] = u32At(at + 2);
      im.z[i] = u32At(at + 4);
    }
    m_entryCount++;
    break;
  }
  case 0x0001:    // the interrupt
    m_host->C435IRQ(param[0] & 1);
    break;
  case 0x0046:    // viewport data
  {
    const uint32_t raw = (uint32_t(param[7]) << 16) | param[8];
    const uint16_t ox = uint16_t(raw & 0xFFF), oy = uint16_t((raw >> 12) & 0xFFF);
    m_vpOffsetX = int16_t(int16_t(ox << 4) >> 4);
    m_vpOffsetY = int16_t(-(int16_t(oy << 4) >> 4));
    // Word 3's low bits: the layer of what follows, added to its priority
    // (see PlaceKey). Panic Park's attract puts the 3D lettering
    // ("THE 2 PLAYER GAME IS FULL OF LAUGHS") in layer 0 and the world and
    // the runners in 7: on the board the letters pass in front of them. TC2
    // has only 0x0020. MAME reads only the offsets here.
    m_vpLayer = uint8_t(param[3] & 7);

    // Words 4 and 5: how what follows is mirrored and sorted. What the games
    // send:
    //   most                1010 0008
    //   Race On!            1010 0008, 0048
    //     (its mirror)      1010 000C, 004C
    //   Panic Park          0000 0018
    //   Rapid River         1010 0058
    // System 22's slave DSP sends the same packet, and its program shows some
    // of what the bits of word 5 are:
    // - Bit 2: mirrored left to right, as in Race On!'s rear-view mirror.
    // - Bit 3: clear for upside down. (The DSP has a table for the two: 18 for
    //   neither, 1C, 10, and 14 for both.)
    // - Bit 4: always set on System 22, and by Rapid River and Panic Park.
    // - Bit 6: only Air Combat 22 sets it there, by bit 4 of its priority word.
    // With both bits 4 and 6, as in Rapid River and Air Combat 22, a board sorts
    // by half the depth, and by the plain average for the middle (see SortDepth).
    // One of them alone doesn't halve it: bit 6 in Race On!, bit 4 in the other
    // System 22 games. That it takes both is from what the games send, and not
    // tested on the chip. Word 4 is two bytes that a game can set, 10 and 10
    // otherwise (20 and 20 in the older System 22 games); not known what for.
    m_vpFlipX = (param[5] & 0x04) != 0;
    m_vpFlipY = (param[5] & 0x08) == 0;
    m_vpHalfDepth = (param[5] & 0x50) == 0x50;
    break;
  }
  case 0x00C8:
    SetClipDataLine(param);
    break;
  case 0x0009:
  {
    // Words 15-16: a depth offset, 18 bits signed, added to the sort keys of
    // all that follows. Panic Park's title draws the island picture with 0,
    // then sends -23000 before the logo, which is further away than the
    // picture: on the board the logo is in front. Elsewhere it sends -800 to
    // +64000; TC2 sends only 0. The other words (six 32-bit 1s, then 0, and
    // 0x1FFFFF last) have never changed. MAME ignores this packet.
    const uint32_t raw = u32At(15) & 0x3FFFF;
    m_depthOffset = (raw & 0x20000) ? int32_t(raw | 0xFFFC0000) : int32_t(raw);
    break;
  }
  default:
    break;
  }
}

void CNamcoSystem23Poly::StateSet()   // 4.f
{
  if ((m_buffer[0] & 0xFF) == 0)
    return;
  const int size = StateEntrySize(m_buffer[1]);
  if (size != (m_buffer[0] & 0xFF) - 1 && m_buffer[0] != 0x4F38)
    return;
  StateSet(m_buffer[1], m_buffer + 2);
}

void CNamcoSystem23Poly::StatePIOWrite(uint16_t data)
{
  m_buffer[m_bufferPos++ & 0xFF] = data;
  const int psize = StateEntrySize(m_buffer[0]);
  if (m_bufferPos < psize + 1)
    return;
  StateSet(m_buffer[0], m_buffer + 1);
  m_bufferPos = 0;
}

void CNamcoSystem23Poly::RenderCommand()   // 8
{
  const int size = m_buffer[0] & 0xF;
  if (m_buffer[1] == 0)
  {
    m_host->C435IRQ(true);
    return;
  }
  RenderEntry *re = NewEntry(MODEL);
  if (!re)
    return;
  const bool scroll = (m_buffer[0] >> 9) & 1;   // bit 9: tx and ty are added to u and v
  // Bit 13 is kept but does nothing. MAME takes it for a horizontal mirror
  // (x negated after the transform), but that is the viewport's (see StateSet),
  // and Panic Park's game-select roulette comes out wrong that way: the tiles' text
  // reads backwards, and the tiles jump to the other side of the screen when
  // the bit goes off as they fly away. The game sends the tiles with the
  // matrix diag(1, 1, -1), which turns each flat tile round without changing
  // how it looks. It isn't a back-face switch either: the tiles have culling
  // on and face the eye. Race On! sets it for the course in its rear-view
  // mirror but not for the cars, which on a board aren't inside out. Time Crisis
  // II's, 500 GP's and Crisis Zone's attracts never set it.
  re->bit13 = (m_buffer[0] >> 13) & 1;
  re->model.model = m_buffer[1];
  re->model.model2 = (size == 4) ? m_buffer[2] : 0;
  // The scale is signed, 0x4000 for 1. With bit 8 the model is a blend of two,
  // and commands 4.4 and 4.5 are how much of each (they add up to 1), so it isn't
  // scaled, even with bit 7. Downhill Bikers sets both for the dust behind the
  // wheels, with weights like -0.53 and 1.53. Scaled by the first, as in MAME,
  // the specks are hard to see; on a real board they are big and bright.
  //
  // One scale for the whole model (command 4.4), or one for each of its own
  // axes: x (4.4), y (4.5, otherwise the blend factor) and z (4.9). Crisis
  // Zone's program has a routine that takes a single scale, and writes it to all
  // three. Another draws a character's shadow, flat models along z, a disc and a
  // long part for each leg: it sends the width, 1 and the width for the disc,
  // and the width, 1 and the length on the ground for the long part. With the
  // width for all three, the legs reach well past the feet. It is also the only
  // game to send command 4.A (8000, each frame); the others send 4.4 alone, with
  // anything left in the other two. So bit 15 of 4.A is taken for the switch:
  // that's from what the games send, and not tested on the chip. MAME takes 4.4
  // for all three, and ignores 4.9 and 4.A.
  auto setScale = [re](int16_t x, int16_t y, int16_t z)
  {
    re->model.scale[0] = x;
    re->model.scale[1] = y;
    re->model.scale[2] = z;
  };
  const bool blended = (m_buffer[0] >> 8) & 1;
  const bool scaled = ((m_buffer[0] >> 7) & 1) && !blended;
  if (!scaled)
    setScale(0x4000, 0x4000, 0x4000);
  else if (m_scaleMode & 0x8000)
    setScale(m_scaleX, m_scaleY, m_scaleZ);
  else
    setScale(m_scaleX, m_scaleX, m_scaleX);

  re->model.transpose = (m_buffer[0] >> 6) & 1;
  re->modelBlendFactor = m_modelBlendFactor;
  // The model drawn other than its data says (MAME ignores both, and 4.6):
  // - Bit 11: all in the palette set by command 4.6. Race On! paints its cars
  //   this way, each of the five models in its driver's colours; its player's
  //   is red with flames on a real board.
  // - Bit 10: all in one texel, the one at (tx, ty) of the first sheet. Downhill
  //   Bikers sets both for its ranking's names: the letters' own u and v trace
  //   them over a square of noise. With tx 2 to 6 by the row, ty 1544 (a ramp,
  //   pen 0x80 + u) and palette 0, whose pens 0x82 to 0x86 the game cycles
  //   through green, yellow and red, a board draws each row in one colour.
  re->oneTexel = (m_buffer[0] >> 10) & 1;
  re->ownPalette = !((m_buffer[0] >> 11) & 1);
  re->palette = uint8_t(m_palette & 0x7F);
  re->tx = (scroll || re->oneTexel) ? m_tx : 0;
  re->ty = (scroll || re->oneTexel) ? m_ty : 0;
  memcpy(re->model.lightVector, m_lightVector, sizeof(m_lightVector));
  memcpy(re->model.m, GetMatrix(m_buffer[(size - 1) & 0xFF]), sizeof(re->model.m));
  memcpy(re->model.v, GetVector(m_buffer[size & 0xFF]), sizeof(re->model.v));
  m_entryCount++;
}

void CNamcoSystem23Poly::AddDirect(bool viewportDefaults)
{
  (void) viewportDefaults;
  RenderEntry *re = NewEntry(DIRECT);
  if (!re)
    return;
  re->vpOffsetX = 0;
  re->vpOffsetY = 0;
  re->vpFov = 320.f;
  re->window = ClipWindow();
  memcpy(re->direct, m_directBuf, sizeof(m_directBuf));
  m_entryCount++;
}

void CNamcoSystem23Poly::DirectBufStart(uint16_t data)
{
  m_directBufOpen = data != 0;
  m_directBufPos = 0;
}

void CNamcoSystem23Poly::DirectBufWrite(uint16_t data)
{
  if (!m_directBufOpen)
    return;
  if (m_directBufPos == 0)
  {
    m_directBufPos++;
    return;
  }
  m_directBuf[(m_directBufPos - 1) % 28] = data;
  m_directBufPos++;
  m_directBufNonEmpty = true;
  if (m_directBufPos >= 29)
  {
    AddDirect(true);
    m_directBufNonEmpty = false;
    m_directBufPos = 0;
  }
}

void CNamcoSystem23Poly::CtlDirectPolyWrite(uint16_t data)
{
  m_directBuf[m_directBufPos++ % 28] = data;
  if (data)
    m_directBufNonEmpty = true;
  if (m_directBufPos >= 28)
  {
    if (m_directBufNonEmpty && !(m_directBuf[0] & 0x8000))
      AddDirect(false);
    m_directBufNonEmpty = false;
    m_directBufPos = 0;
  }
}


/******************************************************************************
 Polygons
******************************************************************************/

void CNamcoSystem23Poly::ApplyTransform(int32_t xi, int32_t yi, int32_t zi, const RenderEntry &re, float &x, float &y, float &z) const
{
  int16_t m[9];
  memcpy(m, re.model.m, sizeof(m));
  if (re.model.transpose)
    Transpose(m);

  // The scales are along the model's own axes, so before the matrix
  const int64_t sx = int64_t(xi) * re.model.scale[0];
  const int64_t sy = int64_t(yi) * re.model.scale[1];
  const int64_t sz = int64_t(zi) * re.model.scale[2];

  // 14 fractional bits from the scale, 14 from the matrix
  x = (float((m[0] * sx + m[1] * sy + m[2] * sz) >> 28) + float(re.model.v[0])) / 16384.f;
  y = (float((m[3] * sx + m[4] * sy + m[5] * sz) >> 28) + float(re.model.v[1])) / 16384.f;
  z = (float((m[6] * sx + m[7] * sy + m[8] * sz) >> 28) + float(re.model.v[2])) / 16384.f;
}

void CNamcoSystem23Poly::ApplyMatRot(int32_t xi, int32_t yi, int32_t zi, const RenderEntry &re, float &x, float &y, float &z)
{
  const int16_t *m = re.model.m;
  x = float(m[0] * xi + m[1] * yi + m[2] * zi) / 4194304.f;
  y = float(m[3] * xi + m[4] * yi + m[5] * zi) / 4194304.f;
  z = float(m[6] * xi + m[7] * yi + m[8] * zi) / 4194304.f;
}

// On the screen, from the projection centre (the screen's, moved by the
// viewport's offset)
void CNamcoSystem23Poly::Project(Vertex &v, const RenderEntry &re)
{
  v.x = float(320 + re.vpOffsetX) + re.vpFov * v.x;
  v.y = float(240 - re.vpOffsetY) - re.vpFov * v.y;
  v.p[0] = 1.0f / v.p[0];
}

// Clips a convex polygon in view space, corner by corner against one plane at a
// time (Sutherland-Hodgman): the near plane, which keeps the corners off the
// eye, then the clip window's four. Returns the number of corners left, 0 if
// there's nothing.
//
// The window's edges are lines on the screen, a sx + b sy + c <= 0, with
// sx = fov x / z and sy = fov y / z. Times z, each is a plane through the eye,
// a fov x + b fov y + c z <= 0, so there's no divide, and the texture
// coordinates and shade are linear along the edges.
int CNamcoSystem23Poly::Clip(int n, const Vertex *in, Vertex *out, const ClipWindow &w, float fov)
{
  constexpr float kNearZ = 0.0001f;
  float plane[5][4] = { { 0, 0, -1, kNearZ } };   // a x + b y + c z + d <= 0
  for (int i = 0; i < 4; i++)
  {
    plane[i + 1][0] = w.line[i][0] * fov;
    plane[i + 1][1] = w.line[i][1] * fov;
    plane[i + 1][2] = w.line[i][2];
    plane[i + 1][3] = 0;
  }

  Vertex buf[2][MAX_CORNERS];
  std::copy(in, in + n, buf[0]);
  int cur = 0;
  for (const float *k : plane)
  {
    const Vertex *from = buf[cur];
    Vertex *to = buf[cur ^ 1];
    auto dist = [k](const Vertex &v) { return k[0] * v.x + k[1] * v.y + k[2] * v.p[0] + k[3]; };
    int count = 0;
    for (int i = 0; i < n && count < MAX_CORNERS - 1; i++)
    {
      const Vertex &v1 = from[i], &v2 = from[(i + 1) % n];
      const float d1 = dist(v1), d2 = dist(v2);
      if (d1 <= 0.f)
        to[count++] = v1;
      if ((d1 <= 0.f) != (d2 <= 0.f))
      {
        const float t = d1 / (d1 - d2);
        Vertex &o = to[count++];
        o.x = v1.x + t * (v2.x - v1.x);
        o.y = v1.y + t * (v2.y - v1.y);
        for (int m = 0; m < 4; m++)
          o.p[m] = v1.p[m] + t * (v2.p[m] - v1.p[m]);
      }
    }
    n = count;
    cur ^= 1;
    if (n < 3)
      return 0;
  }
  std::copy(buf[cur], buf[cur] + n, out);
  return n;
}

// The clip window with wide screen: a side that reaches the edge of the screen
// goes on past it
CNamcoSystem23Poly::ClipWindow CNamcoSystem23Poly::WideWindow(const ClipWindow &w, int vpOffsetX) const
{
  ClipWindow wide = w;
  for (auto &line : wide.line)
  {
    const float a = line[0], x = (a != 0) ? 320 + vpOffsetX - line[2] / a : 0.f;   // where it crosses the screen
    if (line[1] == 0 && ((a > 0 && x > WIDTH - 0.5f) || (a < 0 && x < 0.5f)))
      line[2] -= std::fabs(a) * m_wideExtension;
  }
  return wide;
}

void CNamcoSystem23Poly::FillCommon(RenderData &rd, const RenderEntry &re)
{
  // poly fade (0xFF is neutral)
  rd.polyFade = re.polyFadeR != 0xFF || re.polyFadeG != 0xFF || re.polyFadeB != 0xFF;
  rd.polyR = re.polyFadeR;
  rd.polyG = re.polyFadeG;
  rd.polyB = re.polyFadeB;
  rd.alpha = 0xFF - re.polyAlpha;
  rd.alphaInv = 0x100 - rd.alpha;
  rd.alphaPen = re.polyAlphaPen;
}

/******************************************************************************
 Sorting

 The polygons are drawn back to front, with no depth buffer: each gets a sort
 key, the depth (0 to 0x1FFFFF, larger is further) in the low 21 bits and a
 priority (larger is further back) above them.

 A polygon's depth word (MAME's "polyshift") changes its key. With bit 21
 set, bits 0-20 are the depth itself. Otherwise bits 0-17 are a signed bias
 added to the depth, and bits 18-20 are added to the priority.
******************************************************************************/

namespace
{
  constexpr int kDepthBits = 21;
  constexpr int kMaxDepth = (1 << kDepthBits) - 1;
  constexpr float kDepthScale = 16384.f;   // view-space z to depth units

  bool HasAbsoluteDepth(uint32_t depthWord)
  {
    return (depthWord >> 21) & 1;
  }

  // An 18-bit signed bias. MAME takes the sign from bit 16: Panic Park's
  // Space Panic gives a shuttle's engine 0x112F6, which then pulls it in front
  // of everything, over the disc that covers it on the board. With bit 17 it
  // is +70390, just behind the shuttle's body.
  int DepthBias(uint32_t depthWord)
  {
    const int bias = int(depthWord & 0x3FFFF);
    return (bias & 0x20000) ? bias - 0x40000 : bias;
  }

  int PriorityRaise(uint32_t depthWord)
  {
    return int((depthWord >> 18) & 7);
  }

  // The key from a depth, the polygon's depth word and
  // the depth offset in force (state entry 0009). Model and direct polygons
  // keep the depth to 0..0x1FFFFF after the bias; immediate polygons don't.
  int SortKey(int depth, uint32_t depthWord, int32_t depthOffset, bool clampDepth)
  {
    depth = std::min(depth, kMaxDepth);
    int priority = 0;
    if (HasAbsoluteDepth(depthWord))
      depth = int(depthWord & kMaxDepth);
    else
    {
      depth += depthOffset;
      depth += DepthBias(depthWord);
      priority += PriorityRaise(depthWord);
    }
    if (clampDepth)
      depth = std::clamp(depth, 0, kMaxDepth);
    return depth + (priority << kDepthBits);   // (an immediate polygon's depth can be below 0)
  }
}

// The depth that a model or immediate polygon sorts by. Bits 8-9 of its header
// choose the nearest corner (0), the farthest (0x100) or the middle (0x200). pv:
// the corners in view space, clipped to the window.
//
// MAME takes the corners before the window cuts them, and the plain average of
// the two for the middle. Board footage agrees with the window in every mode:
// - Nearest: in Crisis Zone's attract a grey door slab, mostly off the right
//   of the screen, goes behind the doorway for 82 frames, and 83 here. By its
//   nearest corner, off the screen, it never would. A girder in Time Crisis
//   II's attract, partly off the left, goes behind the rocket's rim.
// - Middle: Time Crisis II (a 1080p capture, the attract and Area 1) shows 126
//   places where this is right and MAME's midpoint wrong and none the other
//   way (within the 3D's 2-3 frames of lag behind the 2D); Crisis Zone 278 to
//   23; 500 GP's pit wall goes behind the rider in the pits. Without the
//   window, a long scenery quad of Time Crisis II's mostly off the left of the
//   screen comes in front of the soldier it is behind; with the plain
//   average, long polygons go behind what is in front of them.
//
// The viewport can ask for half the depth, with the plain average for the middle
// (the biases and the keys that a game makes itself aren't halved, so it counts
// between polygons with different biases). Only Rapid River does, and Air Combat
// 22 on System 22. Rapid River's water tiles are 5176 long and have a bias of
// 2500, and the quay beside them 1200: with the depth halved the 1300 between
// them is just over a quarter of a tile, which is what keeps the water behind
// all of the quay.
// Checked with board footage: the raft and the quay, as the camera flies in
// before the start, and the spray's sprites, which hide as much of the raft and
// the paddlers.
float CNamcoSystem23Poly::SortDepth(const Vertex *pv, int n, uint32_t header, const RenderEntry &re)
{
  const float scale = re.halfDepth ? 0.5f : 1.f;
  float nearZ = FLT_MAX;
  float farZ = 0.f;
  for (int i = 0; i < n; i++)
  {
    nearZ = std::min(nearZ, pv[i].p[0] * kDepthScale);
    farZ = std::max(farZ, pv[i].p[0] * kDepthScale);
  }

  switch (header & 0x300)
  {
  case 0x000: return nearZ * scale;
  case 0x100: return farZ * scale;
  default:
    if (re.halfDepth)
      return (nearZ + farZ) / 2.f * scale;

    // The middle depth as the screen sees it. On the screen 1/z, not z, changes
    // evenly across a polygon (the far part is squeezed into fewer pixels), so
    // this is the depth whose 1/z is halfway between 1/nearZ and 1/farZ:
    // 1/mid = (1/near + 1/far) / 2, which gives mid = 2 near far / (near + far).
    // A road polygon from 100 to 1000 sorts at about 182, not 550.
    return 2.f * nearZ * farZ / (nearZ + farZ) * scale;
  }
}

/*
 * A polygon's place in the drawing order, 24 bits as on System 22: its layer (the
 * viewport's) and its depth word's raise added together in the top 3, which
 * wrap, over 21 of depth. The highest are drawn first. A direct polygon's two
 * words are its whole key. Seen on boards, by the top 3 bits:
 * - Race On!'s photo demo: a backdrop (0 + 7), then the figures (2 + 4) and the
 *   titles (4 + 1) in front of it.
 * - Downhill Bikers' controls pages: the race video (0 + 2 and 3) in front of the
 *   frame's pieces (4), and those in front of the handlebar (4 + 1), which shows
 *   only through the hole in them.
 * - Panic Park's lettering (0) passes in front of its runners (7).
 * - 500 GP's bars (7 + 1 = 0) are in front of the scene (7 + 4 = 3).
 * - Final Furlong 2's riders and the tiles behind them (7 + 4 = 3) have the
 *   panels (3) between them, by their depths.
 * - The parts of the island in Final Furlong's opening (7 + 7, 6 and 4) are each
 *   nearer than the sea (7).
 *
 * The priority that command 4.1 sets isn't in it: every game sends 6 once, and
 * never changes it. MAME adds it, and lets the sum go past 7.
 */
int CNamcoSystem23Poly::PlaceKey(int layer, int key)
{
  return (key + (layer << kDepthBits)) & 0xFFFFFF;
}

// Clips a model's or immediate polygon's n corners (in view space), takes the
// sort depth of what's left and projects it into p. False if nothing is.
// The farthest corner's depth, in the same units as SortDepth()
float CNamcoSystem23Poly::FarthestDepth(const Vertex *pv, int n)
{
  float farZ = 0.f;
  for (int i = 0; i < n; i++)
    farZ = std::max(farZ, pv[i].p[0] * kDepthScale);

  return farZ;
}

/*
 * The fog. The C412's PCZ RAM holds two tables of 256 distances (13 bits, in
 * rising order), one in use at a time. A polygon's fog is how many of them are
 * nearer than it is, so a table can shape it freely: Crisis Zone's values are
 * -255 ln(1 - fog), exponential fog. 0x1FFF is as far as a polygon can be, and
 * so is never nearer: Time Crisis II, which has no fog, fills its table with it,
 * and in Gunmen Wars it keeps the farthest buildings to a tint.
 *
 * The distance is the depth's top 13 bits of 21, as on System 22. Checked with
 * board footage: Panic Park's rocket tunnel pales just before it meets the sky
 * (half the distance shows no fog, and double pales half the tunnel).
 *
 * One value for the whole polygon, from its farthest corner. This is System
 * 22's way, and a direct polygon has just the one distance in its data; the
 * footage is too soft to show the steps between polygons.
 *
 * The colour is the C404's registers 5 to 7. It goes on after the poly fade:
 * Angler King tints its polygons A0A0FF under water, and what is all fog still
 * matches the background.
 */
void CNamcoSystem23Poly::SetFog(const uint16_t *distances)
{
  m_fogOn[0] = distances != nullptr;
  if (!distances)
    return;

  int nearer = 0;
  for (int distance = 0; distance < 0x2000; distance++)
  {
    while (nearer < 0xFF && (distances[nearer] & 0x1FFF) < distance)
      nearer++;
    m_fogTable[0][distance] = uint8_t(nearer);
  }
}

/*
 * System 22.5's fog is Super System 22's (see CPolygons::RecalcCZ in
 * NamcoSystem22Poly.cpp). The registers:
 *   0-3  added to the fog of each table (signed)
 *   4    four bits for each table: write protect, count down, on
 *   5    the table the CPU reads
 *   6    the table of each polygon type, two bits each
 *
 * A direct polygon's type is in its data. No bits of a model's have been seen to
 * choose one, so models are all type 0 here; Final Furlong, the one game,
 * loads the same table for every type.
 *
 * Checked with board footage of Final Furlong's opening, whose sea is tiles in a
 * row away from the camera: the haze steps from tile to tile, flat within each,
 * at the same places as here and full from the same tile on.
 */
void CNamcoSystem23Poly::SetFogBanks(const uint16_t banks[4][0x100], const uint16_t registers[8])
{
  for (int type = 0; type < 4; type++)
  {
    const int bank = (registers[6] >> (type * 2)) & 3;
    const int control = (registers[4] >> (bank * 4)) & 0xF;
    m_fogOn[type] = (control & 4) != 0;
    if (!m_fogOn[type])
      continue;

    // The fog from one distance in the table up to the next
    const int reverse = (control & 2) ? 0xFF : 0;
    const int added = (registers[bank] & 0x8000) ? int(registers[bank] & 0xFF) - 0x100 : int(registers[bank] & 0xFF);
    uint8_t *table = m_fogTable[type];
    int next = 0;
    int last = reverse ^ 0xFF;
    for (int i = 0; i < 0x100; i++)
    {
      const int fog = i ^ reverse;
      const int end = std::min<int>(banks[bank][fog], 0x2000);
      if (next < end)
        last = fog;
      for (; next < end; next++)
        table[next] = uint8_t(std::clamp(fog + added, 0, 0xFF));
    }
    for (; next < 0x2000; next++)
      table[next] = uint8_t(std::clamp(last + added, 0, 0xFF));
  }
}

bool CNamcoSystem23Poly::ClipAndProject(Poly &p, int n, const Vertex *pv, uint32_t header, const RenderEntry &re, int &depth)
{
  p.vertexCount = Clip(n, pv, p.pv, re.window, re.vpFov);
  float z = p.vertexCount ? SortDepth(p.pv, p.vertexCount, header, re) : -1.f;
  float farZ = FarthestDepth(p.pv, p.vertexCount);
  if (m_gpu && m_wideExtension > 0)
  {
    // the picture goes on past the window; the sort goes by the board's, unless
    // the polygon is all outside it
    p.vertexCount = Clip(n, pv, p.pv, WideWindow(re.window, re.vpOffsetX), re.vpFov);
    if (z < 0.f && p.vertexCount)
    {
      z = SortDepth(p.pv, p.vertexCount, header, re);
      farZ = FarthestDepth(p.pv, p.vertexCount);
    }
  }
  if (p.vertexCount == 0)
    return false;
  depth = int(std::min(z, float(kMaxDepth)) + 0.5f);
  if (re.halfDepth)
    farZ /= 2.f;   // the fog's depth too, as Air Combat 22's (NamcoSystem22Poly.cpp); no game here shows it
  p.rd.fog = Fog(0, int(std::min(farZ, float(kMaxDepth))) >> 8);

  // (texture coordinates and shade are interpolated from the polygon's own first
  // corner, not one the clipping makes)
  p.rd.intensityBase = pv[0].p[3];
  p.rd.uBase = pv[0].p[1];
  p.rd.vBase = pv[0].p[2];
  for (int i = 0; i < p.vertexCount; i++)
  {
    Vertex &v = p.pv[i];
    v.x /= v.p[0];
    v.y /= v.p[0];

    // Mirrored after the culling, so the side that is drawn doesn't change
    if (re.flipX)
      v.x = -v.x;
    if (re.flipY)
      v.y = -v.y;

    Project(v, re);
    v.p[1] = (v.p[1] - p.rd.uBase) * v.p[0];
    v.p[2] = (v.p[2] - p.rd.vBase) * v.p[0];
    v.p[3] = (v.p[3] - p.rd.intensityBase) * v.p[0];
  }
  return true;
}

void CNamcoSystem23Poly::RenderModel(const RenderEntry &re)
{
  const bool blend = re.model.model2 != 0;
  if (re.model.model >= m_pointWords || re.model.model2 >= m_pointWords)
    return;
  const uint32_t adr = m_pointROM[re.model.model], adr2 = m_pointROM[re.model.model2];
  if (adr >= m_pointWords || adr2 >= m_pointWords)
    return;
  const uint32_t *data = &m_pointROM[adr], *data2 = &m_pointROM[adr2];
  uint32_t offs = 0;
  const float factorB = re.modelBlendFactor / 16384.f, factorA = 1.f - factorB;

  while ((adr + offs) < m_pointWords && (adr2 + offs) < m_pointWords && m_polyCount < MAX_POLYS)
  {
    Vertex pv[16];
    const uint32_t type = data[offs++];
    const uint32_t h = data[offs++];
    const uint32_t cmode = (type & 0x70000000) >> 28;
    const uint32_t tbase = (((type & 0x0F000000) >> 24) << 12) | (((type >> 31) & 1) << 16);
    const uint8_t color = re.ownPalette ? uint8_t((h >> 24) & 0x7F) : re.palette;
    const int lmode = (type >> 19) & 3;
    const int ne = (type >> 8) & 15;
    const bool stencil = (h >> 11) & 1;
    uint32_t polyshift = 0;
    if (type & 0x00001000)
      polyshift = data[offs++];
    uint32_t light = 0, extptr = 0;
    if (lmode == 3)
    {
      extptr = offs;
      offs += uint32_t(ne);
    }
    else
      light = data[offs++];
    if (adr + offs + 3 * uint32_t(ne) > m_pointWords)
      return;

    for (int i = 0; i < ne && i < 15; i++)
    {
      const uint32_t v1 = data[offs], v2 = data[offs + 1], v3 = data[offs + 2];
      float x, y, z;
      ApplyTransform(S24(v1), S24(v2), S24(v3), re, x, y, z);
      if (blend)
      {
        float x2, y2, z2;
        ApplyTransform(S24(data2[offs]), S24(data2[offs + 1]), S24(data2[offs + 2]), re, x2, y2, z2);
        x = x * factorA + x2 * factorB;
        y = y * factorA + y2 * factorB;
        z = z * factorA + z2 * factorB;
      }
      offs += 3;
      pv[i].x = x;
      pv[i].y = y;
      pv[i].p[0] = z;
      // Texel corners, not centres (MAME adds 0.5 when there's no stencil):
      // Time Crisis II's logo puts the tail of its last S on the corner
      // between a white texel row and a pink one, and a real board draws it
      // white
      pv[i].p[1] = re.oneTexel ? float(re.tx) : float(((v1 >> 20) & 0xF00) | ((v2 >> 24) & 0xFF)) + re.tx;
      pv[i].p[2] = re.oneTexel ? float(re.ty) : float(((v1 >> 16) & 0xF00) | ((v3 >> 24) & 0xFF)) + re.ty;
      pv[i].p[3] = 64;
      static const uint8_t kLightShift[4] = { 24, 16, 8, 0 };
      switch (lmode)
      {
      case 0:
      case 1:
        pv[i].p[3] = float((light >> kLightShift[i & 3]) & 0xFF);
        break;
      case 2:
        pv[i].p[3] = 64.f;
        break;
      default:
      {
        const uint32_t norm = data[extptr];
        int32_t nx = S10((norm >> 20) & 0x3FF), ny = S10((norm >> 10) & 0x3FF), nz = S10(norm & 0x3FF);
        if (blend)
        {
          const uint32_t norm2 = data2[extptr];
          nx = int32_t(nx * factorA + S10((norm2 >> 20) & 0x3FF) * factorB);
          ny = int32_t(ny * factorA + S10((norm2 >> 10) & 0x3FF) * factorB);
          nz = int32_t(nz * factorA + S10(norm2 & 0x3FF) * factorB);
        }
        extptr++;
        float nrx, nry, nrz;
        ApplyMatRot(nx, ny, nz, re, nrx, nry, nrz);
        float len = std::sqrt(nrx * nrx + nry * nry + nrz * nrz);
        if (len != 0.f) { nrx /= len; nry /= len; nrz /= len; }
        float cx, cy, cz;
        ApplyMatRot(re.model.lightVector[0], re.model.lightVector[1], re.model.lightVector[2], re, cx, cy, cz);
        len = std::sqrt(cx * cx + cy * cy + cz * cz);
        if (len != 0.f) { cx /= len; cy /= len; cz /= len; }
        float lsi = nrx * cx + nry * cy + nrz * cz;
        if (lsi < 0)
          lsi = 0;
        pv[i].p[3] = std::clamp(float(re.lightAmbient) + float(re.lightPower) * lsi, 0.f, 255.f);
        break;
      }
      }
    }

    if (ne < 3)
    {
      if (type & 0x00010000) break;
      continue;
    }
    // Back face culling (MAME's): a quad is culled when both of its halves,
    // corners 0-1-2 and 2-3-0, face away; a triangle when it does. (MAME
    // tests corner 3 of a triangle too, which it doesn't have: what was left
    // there could keep a triangle facing away. Time Crisis II's starfield dome
    // in the "64 satellites" scene has a cap of four triangles facing away from
    // the camera; with that, they were drawn, a grey slab at the bottom left,
    // where the board shows only stars.)
    if ((h >> 5) & 1)
    {
      const float z0 = pv[0].p[0], z1 = pv[1].p[0], z2 = pv[2].p[0];
      const float c1 = (pv[2].x * (z0 * pv[1].y - pv[0].y * z1)) + (pv[2].y * (pv[0].x * z1 - z0 * pv[1].x)) + (z2 * (pv[0].y * pv[1].x - pv[0].x * pv[1].y));
      float c2 = c1;
      if (ne >= 4)
      {
        const float z3 = pv[3].p[0];
        c2 = (pv[0].x * (z2 * pv[3].y - pv[2].y * z3)) + (pv[0].y * (pv[2].x * z3 - z2 * pv[3].x)) + (z0 * (pv[2].y * pv[3].x - pv[2].x * pv[3].y));
      }
      if (c1 >= 0.f && c2 >= 0.f)
      {
        if (type & 0x00010000) break;
        continue;
      }
    }
    Poly &p = m_polys[m_polyCount];
    int depth;
    if (ClipAndProject(p, ne, pv, h, re, depth))
    {
      p.zkey = PlaceKey(re.layer, SortKey(depth, polyshift, re.depthOffset, true));
      p.index = m_polyCount;
      FillCommon(p.rd, re);
      p.rd.stencil = stencil;
      p.rd.palBase = uint32_t(color) << 8;
      p.rd.shade = true;
      p.rd.tbase = re.oneTexel ? 0 : int(tbase);
      p.rd.cmode = uint8_t(cmode);
      p.rd.alphaEnabled = ((color & 0x7F) != re.polyAlphaColor) || ((type >> 21) & 1);
      p.rd.blend = (h >> 10) & 1;
      // Bit 31, the top bit of the palette byte, keeps the polygon out of
      // the C404's poly fade. Time Crisis II tints its Wild Dog scene
      // lavender; a real board leaves the caption, the muzzle flash and the
      // light beam (all with the bit) white and grey, and tints the rest
      // It keeps it out of the fog too (Angler King's title, all in fog)
      if (h & 0x80000000)
      {
        p.rd.polyFade = false;
        p.rd.fog = 0;
      }
      m_polyCount++;
    }
    if (type & 0x00010000)
      break;
  }
}

void CNamcoSystem23Poly::RenderImmediate(const RenderEntry &re)
{
  if (m_polyCount >= MAX_POLYS)
    return;
  Vertex pv[16];
  const uint32_t type = re.immediate.type, h = re.immediate.h, polyshift = re.immediate.zbias;
  const int ne = std::min<int>((type >> 8) & 0xF, 4);
  for (int i = 0; i < ne; i++)
  {
    pv[i].x = S24(re.immediate.x[i]) / 16384.f;
    pv[i].y = S24(re.immediate.y[i]) / 16384.f;
    pv[i].p[0] = S24(re.immediate.z[i]) / 16384.f;
    pv[i].p[1] = float(int32_t(re.immediate.u[i]));
    pv[i].p[2] = float(int32_t(re.immediate.v[i]));
    pv[i].p[3] = float(int32_t(re.immediate.i[i]));
  }
  Poly &p = m_polys[m_polyCount];
  // The corners come in view space, where a model's are after its matrix; from
  // here on the two are the same, the sort mode in the header included
  int depth;
  if (!ClipAndProject(p, ne, pv, h, re, depth))
    return;
  p.zkey = PlaceKey(re.layer, SortKey(depth, polyshift, re.depthOffset, false));
  p.index = m_polyCount;
  FillCommon(p.rd, re);
  p.rd.stencil = (h >> 11) & 1;
  p.rd.palBase = re.immediate.pal & 0x7F00;
  if (re.immediate.pal & 0x8000)   // no fog, as a model's bit 31
    p.rd.fog = 0;
  p.rd.shade = true;
  p.rd.tbase = 0;
  p.rd.cmode = 0;
  p.rd.alphaEnabled = ((re.immediate.pal >> 8) & 0x7F) != re.polyAlphaColor;
  p.rd.blend = (h >> 10) & 1;
  m_polyCount++;
}

void CNamcoSystem23Poly::RenderDirect(const RenderEntry &re)
{
  const uint16_t *d = re.direct;
  if (m_polyCount >= MAX_POLYS)
    return;
  Poly &p = m_polys[m_polyCount];
  p.vertexCount = 4;
  p.rd.intensityBase = float(d[8] >> 8);
  p.rd.uBase = p.rd.vBase = 0.f;
  for (int j = 0; j < 4; j++)
  {
    const uint16_t *src = &d[4 + j * 6];
    const int mantissa = src[5];
    int exponent = src[4] & 0x3F;
    Vertex &v = p.pv[j];
    if (mantissa)
    {
      v.p[0] = float(mantissa);
      while (exponent < 0x2E)
      {
        v.p[0] /= 2.0f;
        exponent++;
      }
    }
    else
      v.p[0] = 1.f;
    v.p[1] = float((src[0] >> 4) + 0.5) * v.p[0];
    v.p[2] = float((src[1] >> 4) + 0.5) * v.p[0];
    v.p[3] = (float(src[4] >> 8) - p.rd.intensityBase) * v.p[0];
    v.x = float(int16_t(src[2]) + 320);
    v.y = float(int16_t(src[3]) + 240);
  }
  // Its distance for the fog is in word 3 (bits 2-14), unless bit 15 of the
  // palette's word is set. Angler King draws a dummy square in the middle of
  // the screen at the farthest distance, so all in fog: the background's colour
  const int fogType = m_spriteROM ? (d[3] & 3) : 0;   // (System 22.5)
  p.rd.fog = (d[2] & 0x8000) ? uint8_t(0) : Fog(fogType, (d[3] >> 2) & 0x1FFF);
  // The two words are the whole key (see PlaceKey). MAME takes them for a bias on
  // a depth of 0, and masks off bits 9-11 of word 1, the top 3 of the key
  p.zkey = int(uint32_t(d[1] & 0xFFF) << 12 | (d[0] & 0xFFF));
  p.index = m_polyCount;
  FillCommon(p.rd, re);
  p.rd.stencil = false;
  p.rd.palBase = d[2] & 0x7F00;
  p.rd.shade = true;
  p.rd.tbase = ((d[2] & 0x000F) << 12) | (((d[2] >> 7) & 1) << 16);
  p.rd.cmode = uint8_t((d[2] & 0x0070) >> 4);
  p.rd.alphaEnabled = ((d[2] >> 8) & 0x7F) != re.polyAlphaColor;
  p.rd.blend = false;
  m_polyCount++;
}


/******************************************************************************
 Drawing
******************************************************************************/

bool CNamcoSystem23Poly::StencilLookup(uint32_t x, uint32_t y) const
{
  const uint32_t bit = (x & 15) ^ 15;
  const uint32_t offs = ((y << 6) | (x >> 4)) & 0x1FFFF;
  return !((m_c412SRAM[offs] >> bit) & 1);
}

// Colour mode 1 puts a polygon over the text layer, as on Super System 22, but
// not a half blended one: where it's the one seen, the text layer isn't. Its
// place among the polygons is the same as ever. Seen on boards:
// - Motocross Go! plays its attract's video on the text layer, and cuts letters
//   out of a black sheet of these polygons in front of it.
// - Downhill Bikers' marker for the section of the course is over the bar.
// - 500 GP's ranking has the picture of the course over its panel; the fences by
//   the road, half blended in the same mode, are under the text.
// Angler King's fishing rod is one, and stays in the hand that holds it. MAME has
// the rule (without the half blend), but doesn't use it.
bool CNamcoSystem23Poly::OverText(const RenderData &rd)
{
  return (rd.cmode & 7) == 1 && !rd.blend;
}

// MAME's render_scanline. x0..x1 and y are on the screen.
void CNamcoSystem23Poly::DrawSpan(const Poly &p, int y, int x0, int x1, const double *pStart, const double *dpdx)
{
  const RenderData &rd = p.rd;
  if (y < 0 || y >= HEIGHT)
    return;
  FramePixel *dest = &m_frames[m_frame][size_t(y) * WIDTH];

  uint32_t palBase = rd.palBase;
  uint32_t penMask = 0xFF;
  int penShift = 0;
  if (rd.cmode & 4)
  {
    palBase += 0xEC + ((rd.cmode & 8) << 1);
    penMask = 0x03;
    penShift = 2 * (~rd.cmode & 3);
  }
  else if (rd.cmode & 2)
  {
    palBase += 0xE0 + ((rd.cmode & 8) << 1);
    penMask = 0x0F;
    penShift = 4 * (~rd.cmode & 1);
  }
  const uint32_t *pens = m_pens + palBase;
  const bool polyAlpha = rd.alpha != 0xFF;
  const int32_t unfogged = rd.fog ? 0xFF - rd.fog : 0x100;
  const int32_t fog = rd.fog ? 0xFF * (rd.fog + 1) : 0;

  for (int x = x0; x < x1; x++)
  {
    // Each pixel from the span's start, in double. The texture coordinates
    // are interpolated as offsets from the first vertex's, so one that is
    // the same at every vertex comes out exact, as on the hardware: Time
    // Crisis II's muzzle flashes take the one texel at (0xCB3, 480), with an
    // orange row above it, and 480 mustn't become 479.99997
    const double i = double(x - x0);
    const double z = pStart[0] + dpdx[0] * i;
    const double ooz = 1.0 / z;
    uint32_t tx = ToU32(float(rd.uBase + (pStart[1] + dpdx[1] * i) * ooz));
    uint32_t ty = ToU32(float(rd.vBase + (pStart[2] + dpdx[2] * i) * ooz));
    const double in = pStart[3] + dpdx[3] * i;
    const int vx = x;
    if (vx < 0 || vx >= WIDTH)
      continue;
    if (rd.stencil && StencilLookup(tx, ty))
      continue;
    ty += uint32_t(rd.tbase);
    const uint8_t pen = TexturePen(tx, ty);
    const uint32_t rgb = pens[(pen >> penShift) & penMask];
    int32_t r = (rgb >> 16) & 0xFF, g = (rgb >> 8) & 0xFF, b = rgb & 0xFF;

    if (rd.shade)
    {
      // six fractional bits: 0x40 is unity
      const int32_t shade = std::clamp<int32_t>(int32_t(rd.intensityBase + in * ooz), 0, 255);
      r = std::min((r * shade) >> 6, 255);
      g = std::min((g * shade) >> 6, 255);
      b = std::min((b * shade) >> 6, 255);
    }
    if (rd.polyFade)
    {
      r = (r * rd.polyR) >> 8;
      g = (g * rd.polyG) >> 8;
      b = (b * rd.polyB) >> 8;
    }
    r *= unfogged;
    g *= unfogged;
    b *= unfogged;
    int32_t f = fog;
    const bool alphaHere = polyAlpha && (rd.alphaEnabled || pen == rd.alphaPen);
    if (alphaHere)
    {
      const FramePixel &d = dest[vx];
      r = ((r * rd.alpha) + (d.r * rd.alphaInv)) >> 8;
      g = ((g * rd.alpha) + (d.g * rd.alphaInv)) >> 8;
      b = ((b * rd.alpha) + (d.b * rd.alphaInv)) >> 8;
      f = ((f * rd.alpha) + (d.fog * rd.alphaInv)) >> 8;
    }
    else if (rd.blend && ((vx ^ y) & 1) != 0)
    {
      // The half blend is a checkerboard: the polygon covers every other
      // pixel and leaves the rest. Overlapping pieces cover the same pixels,
      // so 500 GP's bike shadows (a dozen pieces) stay one shade; blending
      // them darkened every overlap. Seen on the board.
      continue;
    }
    FramePixel &pixel = dest[vx];
    pixel.r = uint16_t(r);
    pixel.g = uint16_t(g);
    pixel.b = uint16_t(b);
    pixel.fog = uint16_t(f);
    pixel.overText = OverText(rd);
    if (m_spriteROM)
      m_polyAtPixel[size_t(y) * WIDTH + vx] = m_drawing;
  }
}

// Draws the polygon a scan line at a time: on each line, the values where it
// crosses the polygon's left and right edges (linear along each edge), then
// linear across the span between them. The board does this: split into
// triangles instead (as MAME does), a quad that isn't flat in its texture
// coordinates or shade bends where they meet. In Crisis Zone's attract that
// folds the ramp beside the hotel's steps and slants the record shop's shelves;
// in Time Crisis II it puts a hard diagonal band across Christy's sleeve. None
// of these are on the board.
void CNamcoSystem23Poly::DrawPolygon(const Poly &p)
{
  const int n = p.vertexCount;
  double top = p.pv[0].y, bottom = p.pv[0].y;
  for (int i = 1; i < n; i++)
  {
    top = std::min(top, double(p.pv[i].y));
    bottom = std::max(bottom, double(p.pv[i].y));
  }
  const int yStart = int(std::ceil(std::max(top - 0.5, 0.0)));
  const int yEnd = int(std::ceil(std::min(bottom - 0.5, double(HEIGHT))));
  for (int y = yStart; y < yEnd; y++)
  {
    const double yc = y + 0.5;
    double x[2] = { 1e30, -1e30 };   // left, right
    double v[2][4] = {};
    for (int i = 0; i < n; i++)
    {
      const Vertex &a = p.pv[i], &b = p.pv[(i + 1) % n];
      if ((a.y <= yc) == (b.y <= yc))
        continue;
      const double t = (yc - a.y) / (double(b.y) - a.y);
      const double xc = a.x + t * (double(b.x) - a.x);
      for (int side = 0; side < 2; side++)
        if (side ? xc > x[1] : xc < x[0])
        {
          x[side] = xc;
          for (int k = 0; k < 4; k++)
            v[side][k] = a.p[k] + t * (double(b.p[k]) - a.p[k]);
        }
    }
    if (!(x[1] > x[0]))
      continue;
    const int x0 = int(std::ceil(std::max(x[0] - 0.5, 0.0))), x1 = int(std::ceil(std::min(x[1] - 0.5, double(WIDTH))));
    if (x0 >= x1)
      continue;
    double dpdx[4], start[4];
    for (int k = 0; k < 4; k++)
    {
      dpdx[k] = (v[1][k] - v[0][k]) / (x[1] - x[0]);
      start[k] = v[0][k] + dpdx[k] * (x0 + 0.5 - x[0]);
    }
    DrawSpan(p, y, x0, x1, start, dpdx);
  }
}

// The polygon for the GPU: its corners, and the triangles that cover it. data:
//   [0] palette base (bits 0-14), cmode (16-18), tbase >> 12 (20-24), stencil
//       (25), poly fade (26), alpha enabled (27), blend (28), not convex (29)
//   [1] poly fade red, green, blue (0-23), alpha pen (24-31)
//   [2] fog (0-7)
//   [3] alpha (0-7: FF = none)
void CNamcoSystem23Poly::EmitGPU(const Poly &p)
{
  const RenderData &rd = p.rd;
  NamcoSystem23GPUVertex g;
  g.base[0] = rd.uBase;
  g.base[1] = rd.vBase;
  g.base[2] = rd.intensityBase;
  // the screen, and with wide screen the rest of the output window
  g.clip[0] = -float(m_wideExtension);
  g.clip[1] = 0.0f;
  g.clip[2] = float(WIDTH + m_wideExtension);
  g.clip[3] = float(HEIGHT);
  g.data[0] = (rd.palBase & 0x7FFF) | (uint32_t(rd.cmode & 7) << 16) | ((uint32_t(rd.tbase) >> 12) << 20)
            | (rd.stencil ? (1u << 25) : 0) | (rd.polyFade ? (1u << 26) : 0) | (rd.alphaEnabled ? (1u << 27) : 0) | (rd.blend ? (1u << 28) : 0);
  g.data[1] = uint32_t(rd.polyR & 0xFF) | (uint32_t(rd.polyG & 0xFF) << 8) | (uint32_t(rd.polyB & 0xFF) << 16) | (uint32_t(rd.alphaPen) << 24);
  g.data[2] = uint32_t(rd.fog);
  g.data[3] = uint32_t(rd.alpha & 0xFF);
  const int n = p.vertexCount;
  g.corners[0] = uint32_t(m_gpu->corners.size() / 8);
  g.corners[1] = uint32_t(n);
  bool left = false, right = false;   // the ways it turns, corner to corner
  float x0 = p.pv[0].x, x1 = x0, y0 = p.pv[0].y, y1 = y0;
  for (int i = 0; i < n; i++)
  {
    const Vertex &a = p.pv[i], &b = p.pv[(i + 1) % n], &c = p.pv[(i + 2) % n];
    m_gpu->corners.insert(m_gpu->corners.end(), { a.x, a.y, 0.f, 0.f, a.p[0], a.p[1], a.p[2], a.p[3] });
    const double turn = (double(b.x) - a.x) * (double(c.y) - b.y) - (double(b.y) - a.y) * (double(c.x) - b.x);
    left |= turn < 0;
    right |= turn > 0;
    x0 = std::min(x0, a.x);
    x1 = std::max(x1, a.x);
    y0 = std::min(y0, a.y);
    y1 = std::max(y1, a.y);
  }
  auto put = [&](float x, float y)
  {
    g.x = x;
    g.y = y;
    m_gpu->vertices.push_back(g);
  };
  if (left && right)
  {
    // Not convex on the screen (a quad bent in space): the rectangle around
    // it, and the shader leaves out what's beyond the spans
    g.data[0] |= 1u << 29;
    put(x0, y0); put(x1, y0); put(x1, y1);
    put(x0, y0); put(x1, y1); put(x0, y1);
    return;
  }
  for (int i = 1; i + 1 < n; i++)
  {
    put(p.pv[0].x, p.pv[0].y);
    put(p.pv[i].x, p.pv[i].y);
    put(p.pv[i + 1].x, p.pv[i + 1].y);
  }
}

// Far to near by their keys; in the order made when equal
bool CNamcoSystem23Poly::DrawnBefore(const Poly &l, const Poly &r)
{
  if (l.zkey != r.zkey)
    return l.zkey > r.zkey;
  return l.index < r.index;
}

/******************************************************************************
 The frame buffers

 There are two, one shown while the other is drawn, and they aren't cleared: each
 viewport clears its own window, to the background's colour, and the rest keeps
 what it had two frames before. Downhill Bikers' attract is made of that: its
 screen in four plays a video in one quarter at a time, with the last picture of
 the others still there, and its new scenes slide in, or open from the middle,
 over the old one. The game draws the last picture of a scene twice, so that both
 buffers have it. A frame with only a viewport, and nothing in it, is cleared as
 well: Race On! and Rapid River have screens of just text or direct polygons, which
 have no viewport of their own.

 The C404 mixes in the fog's colour and the fade as the picture is shown, over
 all of it. Seen on a board: the quarters that stand still change their fog with
 the game's next scene. So a pixel has its colour and how much fog is over it.
******************************************************************************/

// The parts of the screen that the list shown clears
void CNamcoSystem23Poly::FindCleared()
{
  auto same = [](const Area &a, const Area &b)
  {
    return a.offsetX == b.offsetX && a.offsetY == b.offsetY && a.flipX == b.flipX && a.flipY == b.flipY
        && std::equal(&a.window.line[0][0], &a.window.line[0][0] + 12, &b.window.line[0][0]);
  };
  auto add = [&](const Area &area)
  {
    for (const Area &a : m_cleared)
      if (same(a, area))
        return;
    m_cleared.push_back(area);
  };

  m_cleared.clear();
  for (int i = 0; i < m_shownCount; i++)
  {
    const RenderEntry &re = m_shown[i];
    if (re.type == DIRECT)
      continue;
    Area area;
    area.window = re.window;
    area.offsetX = re.vpOffsetX;
    area.offsetY = re.vpOffsetY;
    area.flipX = re.flipX;
    area.flipY = re.flipY;
    add(area);
  }
  add(m_shownArea);
}

// The corners of an area on the screen (x, y); returns how many
int CNamcoSystem23Poly::AreaCorners(const Area &area, Vertex *out) const
{
  const int extension = m_gpu ? m_wideExtension : 0;
  const float left = float(-extension);
  const float right = float(WIDTH + extension);
  const float corners[4][2] = { { left, 0.f }, { right, 0.f }, { right, float(HEIGHT) }, { left, float(HEIGHT) } };
  const float centreX = float(320 + area.offsetX);
  const float centreY = float(240 - area.offsetY);
  const float signX = area.flipX ? -1.f : 1.f;
  const float signY = area.flipY ? 1.f : -1.f;

  // the whole screen, one away from the eye, clipped to the window
  Vertex screen[4] = {};
  for (int i = 0; i < 4; i++)
  {
    screen[i].x = (corners[i][0] - centreX) * signX;
    screen[i].y = (corners[i][1] - centreY) * signY;
    screen[i].p[0] = 1.f;
  }
  const ClipWindow window = extension ? WideWindow(area.window, area.offsetX) : area.window;
  const int n = Clip(4, screen, out, window, 1.f);
  for (int i = 0; i < n; i++)
  {
    out[i].x = centreX + out[i].x * signX;
    out[i].y = centreY + out[i].y * signY;
  }
  return n;
}

// Clears what this frame clears, or has the GPU do it
void CNamcoSystem23Poly::ClearFrame()
{
  const bool all = m_framesToClear > 0 || !(m_c404[0x1F] & 1);
  m_framesToClear = std::max(m_framesToClear - 1, 0);
  if (m_gpu)
    m_gpu->clearAll = all;

  FramePixel background;
  background.r = uint16_t((m_c404[0x08] & 0xFF) << 8);
  background.g = uint16_t((m_c404[0x09] & 0xFF) << 8);
  background.b = uint16_t((m_c404[0x0A] & 0xFF) << 8);
  if (!m_gpu)
  {
    m_frame ^= 1;
    m_frames[m_frame].resize(size_t(WIDTH) * HEIGHT);
  }
  if (all)
  {
    if (!m_gpu)
      std::fill(m_frames[m_frame].begin(), m_frames[m_frame].end(), background);
    return;
  }

  FindCleared();
  for (const Area &area : m_cleared)
  {
    Vertex corners[MAX_CORNERS];
    const int n = AreaCorners(area, corners);
    if (m_gpu)
    {
      for (int i = 1; i + 1 < n; i++)
        for (int corner : { 0, i, i + 1 })
          m_gpu->clears.insert(m_gpu->clears.end(), { corners[corner].x, corners[corner].y });
      continue;
    }
    for (int y = 0; y < HEIGHT; y++)
    {
      const float yc = float(y) + 0.5f;
      float left = float(WIDTH);
      float right = 0.f;
      for (int i = 0; i < n; i++)
      {
        const Vertex &a = corners[i];
        const Vertex &b = corners[(i + 1) % n];
        if ((a.y <= yc) == (b.y <= yc))
          continue;
        const float x = a.x + (yc - a.y) / (b.y - a.y) * (b.x - a.x);
        left = std::min(left, x);
        right = std::max(right, x);
      }
      const int x0 = std::clamp(int(std::ceil(left - 0.5f)), 0, WIDTH);
      const int x1 = std::clamp(int(std::ceil(right - 0.5f)), 0, WIDTH);
      if (x0 < x1)
      {
        const auto row = m_frames[m_frame].begin() + y * WIDTH;
        std::fill(row + x0, row + x1, background);
      }
    }
  }
}

// (the software renderer) the frame buffer as the C404 shows it, with the fog's
// colour and the fade
void CNamcoSystem23Poly::ShowFrame(uint32_t *image)
{
  const int32_t fogR = m_c404[0x05] & 0xFF;
  const int32_t fogG = m_c404[0x06] & 0xFF;
  const int32_t fogB = m_c404[0x07] & 0xFF;
  const int32_t fadeR = m_c404[0x16] & 0xFF;
  const int32_t fadeG = m_c404[0x17] & 0xFF;
  const int32_t fadeB = m_c404[0x18] & 0xFF;
  const int32_t left = FadeFactor();
  auto show = [left](int32_t color, int32_t fogColor, int32_t fog, int32_t fade)
  {
    color = (color * 0xFF + fogColor * fog) / 0xFF00;
    if (left != 0xFF)
      color = (color * left + fade * (0x100 - left)) >> 8;
    return uint32_t(color);
  };

  const std::vector<FramePixel> &frame = m_frames[m_frame];
  for (size_t i = 0; i < frame.size(); i++)
  {
    const FramePixel &p = frame[i];
    const uint32_t r = show(p.r, fogR, p.fog, fadeR);
    const uint32_t g = show(p.g, fogG, p.fog, fadeG);
    const uint32_t b = show(p.b, fogB, p.fog, fadeB);
    image[i] = (r << 16) | (g << 8) | b;
    m_overText[i] = p.overText ? 1 : 0;
  }
}

void CNamcoSystem23Poly::Render(uint32_t *image, const uint32_t *pens, NamcoSystem23GPUList *gpu)
{
  m_pens = pens;
  m_gpu = gpu;
  if (gpu)
  {
    gpu->vertices.clear();
    gpu->runs.clear();
    gpu->corners.clear();
    gpu->sprites.clear();
    gpu->clears.clear();
    gpu->bgColor = uint32_t(((m_c404[0x08] & 0xFF) << 16) | ((m_c404[0x09] & 0xFF) << 8) | (m_c404[0x0A] & 0xFF));
    gpu->fadeFactor = FadeFactor();
    gpu->fadeColor = uint32_t(((m_c404[0x16] & 0xFF) << 16) | ((m_c404[0x17] & 0xFF) << 8) | (m_c404[0x18] & 0xFF));
    gpu->fogColor = uint32_t(((m_c404[0x05] & 0xFF) << 16) | ((m_c404[0x06] & 0xFF) << 8) | (m_c404[0x07] & 0xFF));
  }
  ClearFrame();
  const bool polys = (m_c404[0x1F] & 1) != 0;   // the C404's layer flags: 3D on
  m_polyCount = 0;
  if (polys)
  {
    for (int i = 0; i < m_shownCount; i++)
    {
      const RenderEntry &re = m_shown[i];
      switch (re.type)
      {
      case MODEL: RenderModel(re); break;
      case IMMEDIATE: RenderImmediate(re); break;
      default: RenderDirect(re); break;
      }
    }
  }
  for (int i = 0; i < m_polyCount; i++)
    m_order[i] = &m_polys[i];
  std::sort(m_order.begin(), m_order.begin() + m_polyCount, [](const Poly *l, const Poly *r) { return DrawnBefore(*l, *r); });

  if (m_spriteROM)
  {
    ReadSprites();
    if (!m_gpu)
      std::fill(m_polyAtPixel.begin(), m_polyAtPixel.end(), 0);
  }

  m_drawing = 0;
  for (int i = 0; i < m_polyCount; i++)
  {
    m_drawing++;
    const Poly &p = *m_order[i];
    if (m_gpu)
    {
      EmitGPU(p);
      const bool overText = OverText(p.rd);
      if (m_gpu->runs.empty() || m_gpu->runs.back().overText != overText)
        m_gpu->runs.push_back({ 0, overText });
      m_gpu->runs.back().end = m_gpu->vertices.size();
    }
    else
      DrawPolygon(p);
  }
  if (!m_gpu)
  {
    m_overText.resize(size_t(WIDTH) * HEIGHT);
    ShowFrame(image);
  }

  if (m_spriteROM)
  {
    if (m_gpu)
    {
      for (const Sprite &s : m_sprites)
        EmitGPUSprite(s);
    }
    else
    {
      DrawSpriteLayer();
      MixSprites(image, false);
    }
  }
  m_polyCount = 0;
  m_gpu = nullptr;
  // The renderer draws into a back buffer while the list comes in, and the
  // buffers swap at vblank: a list built during one frame shows in the next
  // (MAME's two render lists do the same).
  std::swap(m_shown, m_entries);
  m_shownCount = m_entryCount;
  m_entryCount = 0;
  m_shownArea.window = m_window;
  m_shownArea.offsetX = m_vpOffsetX;
  m_shownArea.offsetY = m_vpOffsetY;
  m_shownArea.flipX = m_vpFlipX;
  m_shownArea.flipY = m_vpFlipY;
}


/******************************************************************************
 System 22.5's sprites

 They are Super System 22's, with each word of the list 32 bits apart instead
 of 16 (so SpriteWord(n) here is that system's word n). See AddSprites() and
 DrawSprite() in NamcoSystem22Poly.cpp, whose notes on the board apply here:
 the sprites make a layer of their own, the first in the list on top, and then
 the mixer takes the nearer of the layer and the polygons at each pixel.

   0      bit 0: sprites off; bit 2 clear: the y positions are in pairs of lines
   1, 2   the first and the last sprite
   3, 5   the x offset, in two parts; 6: the y offset
   100-   eight clip windows: x1, x2, y1, y2
   400-   the link table
   2000-  the sprites, eight words each:
          0, 1  x, y;  2, 3  a tile's width and height
          4  bits 0-7: FF or its place in the link table; 8-10: the clip window
          5  rows (0-2), flip y (3), columns (4-6), flip x (7), y and x from
             the bottom (8) and the right (9)
          6  tile;  7  bits 8-15: how clear it is

 And in the C404, four words each: 0, 1  the depth, as a polygon's sort key;
 2  palette (bits 0-6), no fog (7);  3  fog (0-7; FE: over the text layer),
 fade (15).

 With one palette (the C404's alpha colour) only the last pens let the
 picture through, from the C404's alpha pen up. Final Furlong sets it to FB, and
 fills its see-through map card with pen FD and its speech bubble with FC. MAME
 takes the one pen only, and the card is solid white; board footage shows the
 course through it.
******************************************************************************/

void CNamcoSystem23Poly::InitSprites(const uint8_t *rom, size_t romSize, const uint16_t *attributes)
{
  m_spriteROM = rom;
  m_spriteTiles = romSize / (32 * 32);
  m_spriteAttr = attributes;
  m_spriteData.assign(0x10000, 0);
  m_spriteLayer.resize(size_t(WIDTH) * HEIGHT);
  m_polyAtPixel.resize(size_t(WIDTH) * HEIGHT);
}

void CNamcoSystem23Poly::SetSpriteMode(bool on)
{
  m_spriteMode = on;
  m_bufferPos = 0;
}

void CNamcoSystem23Poly::ReadSprites()
{
  m_sprites.clear();
  const bool on = (m_c404[0x1F] & 2) != 0 && !(SpriteWord(0) & 1);
  const bool linePairs = !(SpriteWord(0) & 4);
  const int offsetX = int16_t(SpriteWord(3) + SpriteWord(5) + 0x50);
  const int offsetY = int16_t(SpriteWord(6) + (linePairs ? 0x15 : 0x2A));
  const int first = SpriteWord(1);
  const int last = SpriteWord(2);
  if (!on || last >= MAX_SPRITES)
    return;

  const int fadeFactor = m_c404[0x19] & 0xFF;
  for (int i = first; i <= last; i++)
  {
    uint16_t w[8];
    for (int k = 0; k < 8; k++)
      w[k] = SpriteWord(0x2000 + unsigned(i) * 8 + unsigned(k));
    const uint16_t *attr = &m_spriteAttr[i * 4];

    // A position is 11 bits and a size 8. Rapid River leaves whatever was in
    // memory in the bits above them, and in the ones above the other fields. MAME
    // reads all 16: the title's picture, that a real machine shows every time,
    // is off the screen after the first, and a sprite can cover all of it
    constexpr int kPositionMask = 0x7FF;
    constexpr int kSizeMask = 0xFF;

    Sprite s;
    s.x = (w[0] & kPositionMask) - offsetX;
    s.y = (w[1] & kPositionMask) - offsetY;
    s.sizeX = w[2] & kSizeMask;
    s.sizeY = w[3] & kSizeMask;
    s.link = w[4] & 0xFF;
    s.rows = (w[5] & 7) ? (w[5] & 7) : 8;
    s.cols = ((w[5] >> 4) & 7) ? ((w[5] >> 4) & 7) : 8;
    s.flipY = (w[5] >> 3) & 1;
    s.flipX = (w[5] >> 7) & 1;
    s.tile = w[6];
    s.alpha = uint8_t(0xFF - (w[7] >> 8));
    s.palBase = uint32_t(attr[2] & 0x7F) << 8;
    s.alphaEnabled = (attr[2] & 0x7F) != (m_c404[0x0F] & 0xFF);
    s.fog = (attr[2] & 0x80) ? uint8_t(0) : uint8_t(attr[3]);
    s.overText = (attr[3] & 0xFF) == 0xFE;
    s.fade = ((m_c404[0x1A] & 2) || (attr[3] & 0x8000)) && fadeFactor;

    if (w[5] & 0x200)
      s.x -= s.sizeX * s.cols - 1;
    if (w[5] & 0x100)
      s.y -= s.sizeY * s.rows - 1;
    if (s.flipY)
    {
      s.y += s.sizeY * s.rows - 1;
      s.sizeY = -s.sizeY;
    }
    if (s.flipX)
    {
      s.x += s.sizeX * s.cols - 1;
      s.sizeX = -s.sizeX;
    }

    const unsigned window = 0x100 + ((w[4] >> 8) & 7) * 4;
    s.clip[0] = int16_t(SpriteWord(window)) - offsetX;
    s.clip[1] = int16_t(SpriteWord(window + 2)) - offsetY;
    s.clip[2] = int16_t(SpriteWord(window + 1)) - offsetX + 1;
    s.clip[3] = int16_t(SpriteWord(window + 3)) - offsetY + 1;
    if (linePairs)
    {
      s.y *= 2;
      s.sizeY *= 2;
      s.clip[1] *= 2;
      s.clip[3] *= 2;
    }
    s.clip[0] = std::max(s.clip[0], 0);
    s.clip[1] = std::max(s.clip[1], 0);
    s.clip[2] = std::min(s.clip[2], int(WIDTH));
    s.clip[3] = std::min(s.clip[3], int(HEIGHT));
    s.width = s.sizeX;
    s.height = s.sizeY;
    if (!s.width || !s.height || s.clip[0] >= s.clip[2] || s.clip[1] >= s.clip[3])
      continue;

    // the polygons behind it come first in the drawing order
    Poly place;
    place.zkey = int(uint32_t(attr[0] & 0xFF) << 16 | attr[1]);
    place.index = -1;
    const auto end = m_order.begin() + m_polyCount;
    s.polysBehind = int(std::partition_point(m_order.begin(), end, [&](const Poly *p) { return DrawnBefore(*p, place); }) - m_order.begin());
    m_sprites.push_back(s);
  }
}

// The nth tile of a sprite, left to right then down
int CNamcoSystem23Poly::SpriteTile(const Sprite &s, int n) const
{
  const int tile = s.tile + (s.link == 0xFF ? n : SpriteWord(0x400 + unsigned(s.link) * 4 + unsigned(n)));
  return int(size_t(tile) % m_spriteTiles);
}

void CNamcoSystem23Poly::DrawSpriteLayer()
{
  std::fill(m_spriteLayer.begin(), m_spriteLayer.end(), SpritePixel());
  for (const Sprite &s : m_sprites)
    DrawSprite(s);
}

void CNamcoSystem23Poly::DrawSprite(const Sprite &s)
{
  auto blend = [](uint32_t from, uint32_t to, int amount)   // amount: how much of from, 0-0xFF
  {
    uint32_t rgb = 0;
    for (int shift = 0; shift < 24; shift += 8)
      rgb |= uint32_t((int((from >> shift) & 0xFF) * amount + int((to >> shift) & 0xFF) * (0x100 - amount)) >> 8) << shift;
    return rgb;
  };
  const uint32_t fogColor = uint32_t(((m_c404[0x05] & 0xFF) << 16) | ((m_c404[0x06] & 0xFF) << 8) | (m_c404[0x07] & 0xFF));
  const uint32_t fadeColor = uint32_t(((m_c404[0x16] & 0xFF) << 16) | ((m_c404[0x17] & 0xFF) << 8) | (m_c404[0x18] & 0xFF));
  const int fadeFactor = m_c404[0x19] & 0xFF;
  const uint8_t alphaPen = uint8_t(m_c404[0x10]);

  for (int n = 0; n < s.rows * s.cols; n++)
  {
    const uint8_t *tile = m_spriteROM + size_t(SpriteTile(s, n)) * 32 * 32;
    const int left = s.x + (n % s.cols) * s.sizeX;
    const int top = s.y + (n / s.cols) * s.sizeY;
    const int x1 = std::max(std::min(left, left + s.width), s.clip[0]);
    const int x2 = std::min(std::max(left, left + s.width), s.clip[2]);
    const int y1 = std::max(std::min(top, top + s.height), s.clip[1]);
    const int y2 = std::min(std::max(top, top + s.height), s.clip[3]);
    for (int y = y1; y < y2; y++)
    {
      const int v = std::clamp(int((y + 0.5) - top) * 32 / s.height, 0, 31);
      for (int x = x1; x < x2; x++)
      {
        SpritePixel &pixel = m_spriteLayer[size_t(y) * WIDTH + x];
        if (pixel.used)
          continue;
        const int u = std::clamp(int((x + 0.5) - left) * 32 / s.width, 0, 31);
        const uint8_t pen = tile[v * 32 + u];
        if (pen == 0xFF)
          continue;
        uint32_t rgb = m_pens[s.palBase | pen];
        if (s.fog)
          rgb = blend(rgb, fogColor, 0xFF - s.fog);
        if (s.fade)
          rgb = blend(rgb, fadeColor, 0xFF - fadeFactor);
        pixel.rgb = rgb;
        pixel.alpha = (s.alphaEnabled || pen >= alphaPen) ? s.alpha : uint8_t(0xFF);
        pixel.used = true;
        pixel.overText = s.overText;
        pixel.polysBehind = s.polysBehind;
      }
    }
  }
}

void CNamcoSystem23Poly::MixSprites(uint32_t *image, bool overText)
{
  for (size_t i = 0; i < m_spriteLayer.size(); i++)
  {
    const SpritePixel &pixel = m_spriteLayer[i];
    if (!pixel.used || pixel.overText != overText || m_polyAtPixel[i] > pixel.polysBehind)
      continue;
    uint32_t rgb = pixel.rgb;
    if (pixel.alpha != 0xFF)
    {
      const int amount = pixel.alpha;
      rgb = 0;
      for (int shift = 0; shift < 24; shift += 8)
        rgb |= uint32_t((int((pixel.rgb >> shift) & 0xFF) * amount + int((image[i] >> shift) & 0xFF) * (0x100 - amount)) >> 8) << shift;
    }
    image[i] = rgb;
    m_overText[i] = overText ? 1 : 0;
  }
}

void CNamcoSystem23Poly::DrawSpritesOverText(uint32_t *image)
{
  if (m_spriteROM)
    MixSprites(image, true);
}

// The sprite for the GPU: two triangles for each tile. data:
//   [0] palette base (bits 0-14), over the text layer (16), alpha for every
//       pen (17), flip x (18), flip y (19)
//   [1] tile
//   [2] fog (0-7), alpha (8-15: FF = none), alpha pen (16-23), fade factor
//       (24-31: FF = none)
//   [3] its place in the drawing order: the corners (in
//       NamcoSystem23GPUList::corners) of the polygons behind it
void CNamcoSystem23Poly::EmitGPUSprite(const Sprite &s)
{
  NamcoSystem23GPUSpriteVertex g;
  g.clip[0] = float(s.clip[0]);
  g.clip[1] = float(s.clip[1]);
  g.clip[2] = float(s.clip[2]);
  g.clip[3] = float(s.clip[3]);
  g.data[0] = s.palBase | (s.overText ? 1u << 16 : 0) | (s.alphaEnabled ? 1u << 17 : 0);
  g.data[2] = uint32_t(s.fog) | (uint32_t(s.alpha) << 8) | (uint32_t(m_c404[0x10] & 0xFF) << 16)
            | (uint32_t(s.fade ? 0xFF - (m_c404[0x19] & 0xFF) : 0xFF) << 24);
  g.data[3] = 0;
  for (int i = 0; i < s.polysBehind; i++)
    g.data[3] += uint32_t(m_order[i]->vertexCount);

  for (int n = 0; n < s.rows * s.cols; n++)
  {
    g.data[1] = uint32_t(SpriteTile(s, n));
    const float x = float(s.x + (n % s.cols) * s.sizeX);
    const float y = float(s.y + (n / s.cols) * s.sizeY);
    static const int corners[6][2] = { { 0, 0 }, { 1, 0 }, { 1, 1 }, { 0, 0 }, { 1, 1 }, { 0, 1 } };
    for (const auto &corner : corners)
    {
      g.x = x + float(corner[0] * s.width);
      g.y = y + float(corner[1] * s.height);
      g.u = float(corner[0] * 32);
      g.v = float(corner[1] * 32);
      m_gpu->sprites.push_back(g);
    }
  }
}


/******************************************************************************
 Save states
******************************************************************************/

void CNamcoSystem23Poly::SaveState(CBlockFile *file)
{
  file->NewBlock("Namco System 23 C435", __FILE__);
  file->Write(m_buffer);
  file->Write(m_bufferPos);
  file->Write(m_matrices);
  file->Write(m_vectors);
  file->Write(m_lightVector);
  file->Write(m_scaleX);
  file->Write(m_scaleY);
  file->Write(m_scaleZ);
  file->Write(m_scaleMode);
  file->Write(m_tx);
  file->Write(m_ty);
  file->Write(m_absolutePriority);
  file->Write(m_modelBlendFactor);
  file->Write(m_lightPower);
  file->Write(m_lightAmbient);
  file->Write(m_palette);
  file->Write(m_vpOffsetX);
  file->Write(m_vpOffsetY);
  file->Write(m_vpLayer);
  file->Write(m_vpFlipX);
  file->Write(m_vpFlipY);
  file->Write(m_vpHalfDepth);
  file->Write(m_depthOffset);
  file->Write(m_window);
  file->Write(m_clipData);
  file->Write(m_clipDataLine);
  file->Write(m_directBuf);
  file->Write(m_directBufPos);
  file->Write(m_directBufOpen);
  file->Write(m_directBufNonEmpty);
  file->Write(m_spriteMode);
  file->Write(m_spriteTarget);
  if (m_spriteROM)
    file->Write(m_spriteData.data(), uint32_t(m_spriteData.size() * 2));
  file->Write(m_entryCount);
  if (m_entryCount)
    file->Write(m_entries.data(), uint32_t(sizeof(RenderEntry) * size_t(m_entryCount)));
  file->Write(m_shownCount);
  if (m_shownCount)
    file->Write(m_shown.data(), uint32_t(sizeof(RenderEntry) * size_t(m_shownCount)));
}

void CNamcoSystem23Poly::LoadState(CBlockFile *file)
{
  if (file->FindBlock("Namco System 23 C435") != Result::OKAY)
    return;
  m_framesToClear = 2;   // (the frame buffers aren't in the state)
  file->Read(m_buffer);
  file->Read(m_bufferPos);
  file->Read(m_matrices);
  file->Read(m_vectors);
  file->Read(m_lightVector);
  file->Read(m_scaleX);
  file->Read(m_scaleY);
  file->Read(m_scaleZ);
  file->Read(m_scaleMode);
  file->Read(m_tx);
  file->Read(m_ty);
  file->Read(m_absolutePriority);
  file->Read(m_modelBlendFactor);
  file->Read(m_lightPower);
  file->Read(m_lightAmbient);
  file->Read(m_palette);
  file->Read(m_vpOffsetX);
  file->Read(m_vpOffsetY);
  file->Read(m_vpLayer);
  file->Read(m_vpFlipX);
  file->Read(m_vpFlipY);
  file->Read(m_vpHalfDepth);
  file->Read(m_depthOffset);
  file->Read(m_window);
  file->Read(m_clipData);
  file->Read(m_clipDataLine);
  file->Read(m_directBuf);
  file->Read(m_directBufPos);
  file->Read(m_directBufOpen);
  file->Read(m_directBufNonEmpty);
  file->Read(m_spriteMode);
  file->Read(m_spriteTarget);
  if (m_spriteROM)
    file->Read(m_spriteData.data(), uint32_t(m_spriteData.size() * 2));
  file->Read(m_entryCount);
  m_entryCount = std::clamp(m_entryCount, 0, int(MAX_ENTRIES));
  if (m_entryCount)
    file->Read(m_entries.data(), uint32_t(sizeof(RenderEntry) * size_t(m_entryCount)));
  file->Read(m_shownCount);
  m_shownCount = std::clamp(m_shownCount, 0, int(MAX_ENTRIES));
  if (m_shownCount)
    file->Read(m_shown.data(), uint32_t(sizeof(RenderEntry) * size_t(m_shownCount)));
}
