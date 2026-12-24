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
 * NamcoS23Poly.cpp
 *
 * Namco System 23's 3D. See NamcoS23Poly.h. The functions follow MAME's of
 * the same purpose (c435_*, render_*, namcos23_renderer::*).
 *
 * The C435 takes commands of 16-bit words. The first word gives the kind and
 * the length: 0.x matrix and vector operations, 4.x settings (4.f: a "state"
 * entry: an immediate polygon, the interrupt, the viewport, the clip planes),
 * 8 render a model, c flush. Models (in the point ROM) and immediate polygons
 * are transformed, lit, clipped at the near plane and projected; then all
 * polygons of the frame are sorted far to near by a 24-bit key (3 bits of
 * absolute priority over 21 of depth) and drawn.
 */

#include "NamcoS23Poly.h"
#include "BlockFile.h"
#include "OSD/Logger.h"
#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstring>
#include <cstdio>
#include <cstdlib>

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

void CNamcoS23Poly::Init(INamcoS23PolyHost *host, const uint32_t *pointROM, size_t pointWords, const uint8_t *texROM, size_t texSize,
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
  m_entryDepthOffset.resize(MAX_ENTRIES);
  m_shownDepthOffset.resize(MAX_ENTRIES);
  m_entryWindow.resize(MAX_ENTRIES);
  m_shownWindow.resize(MAX_ENTRIES);
  m_polys.resize(MAX_POLYS);
  m_order.resize(MAX_POLYS);
}

void CNamcoS23Poly::Reset()
{
  m_bufferPos = 0;
  memset(m_matrices, 0, sizeof(m_matrices));
  memset(m_vectors, 0, sizeof(m_vectors));
  memset(m_lightVector, 0, sizeof(m_lightVector));
  m_scaling = 0x4000;
  m_tx = m_ty = m_absolutePriority = m_modelBlendFactor = m_lightPower = m_lightAmbient = 0;
  m_vpSizeX = 320; m_vpSizeY = 240; m_vpOffsetX = m_vpOffsetY = 0;
  m_vpLayer = 0;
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

float CNamcoS23Poly::F24ToF32(uint32_t v)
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

int16_t *CNamcoS23Poly::GetMatrix(uint16_t id)
{
  if (id >= 0x100)
  {
    memset(m_spm, 0, sizeof(m_spm));
    return m_spm;
  }
  return m_matrices[id];
}

int32_t *CNamcoS23Poly::GetVector(uint16_t id)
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

int CNamcoS23Poly::StateEntrySize(uint16_t type)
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

void CNamcoS23Poly::PIOWrite(uint16_t data)
{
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
    case 0x0400: if ((h & 0xFF) == 1) m_scaling = m_buffer[1]; break;
    case 0x0500: m_modelBlendFactor = m_buffer[1]; break;
    case 0x0700: m_lightPower = m_buffer[1]; break;
    case 0x0800: m_lightAmbient = m_buffer[1]; break;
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

void CNamcoS23Poly::MatrixMatrixMul()   // 0.0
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

void CNamcoS23Poly::MatrixVectorMul()   // 0.1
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

void CNamcoS23Poly::MatrixMatrixImmedMul()   // 0.2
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

void CNamcoS23Poly::MatrixVectorImmedMul()   // 0.3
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

void CNamcoS23Poly::MatrixSet()   // 0.4
{
  if ((m_buffer[0] & 0xF) != 10)
    return;
  int16_t *t = GetMatrix(m_buffer[1]);
  for (int i = 0; i < 9; i++)
    t[i] = int16_t(m_buffer[i + 2]);
}

void CNamcoS23Poly::VectorSet()   // 0.5
{
  if ((m_buffer[0] & 0xF) != 7)
    return;
  int32_t *t = GetVector(m_buffer[1]);
  for (int i = 0; i < 3; i++)
    t[i] = S24((uint32_t(m_buffer[2 * i + 2]) << 16) | m_buffer[2 * i + 3]);
}

CNamcoS23Poly::RenderEntry *CNamcoS23Poly::NewEntry(int type)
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
  re->screenFadeR = uint8_t(m_c404[0x16]);
  re->screenFadeG = uint8_t(m_c404[0x17]);
  re->screenFadeB = uint8_t(m_c404[0x18]);
  re->screenFadeFactor = uint8_t(m_c404[0x19]);
  re->fadeFlags = uint8_t(m_c404[0x1A]);
  re->absolutePriority = m_absolutePriority;
  re->lightPower = m_lightPower;
  re->lightAmbient = m_lightAmbient;
  re->vpSizeX = m_vpSizeX;
  re->vpSizeY = m_vpSizeY;
  re->vpOffsetX = m_vpOffsetX;
  re->vpOffsetY = m_vpOffsetY;
  re->layer = m_vpLayer;
  m_entryDepthOffset[m_entryCount] = m_depthOffset;
  m_entryWindow[m_entryCount] = m_window;
  re->vpFov = m_clipData[23];
  return re;
}

void CNamcoS23Poly::SetClipDataLine(const uint16_t *param)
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
void CNamcoS23Poly::SetClipWindow()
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

void CNamcoS23Poly::StateSet(uint16_t type, const uint16_t *param)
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
    // Word 3's low bits: the layer of what follows, drawn over the higher
    // layers whatever the depths. Panic Park's attract puts the 3D lettering
    // ("THE 2 PLAYER GAME IS FULL OF LAUGHS") in layer 0 and the world and
    // the runners in 7: on the board the letters pass in front of them. TC2
    // has only 0x0020. MAME reads only the offsets here.
    m_vpLayer = uint8_t(param[3] & 7);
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

void CNamcoS23Poly::StateSet()   // 4.f
{
  if ((m_buffer[0] & 0xFF) == 0)
    return;
  const int size = StateEntrySize(m_buffer[1]);
  if (size != (m_buffer[0] & 0xFF) - 1 && m_buffer[0] != 0x4F38)
    return;
  StateSet(m_buffer[1], m_buffer + 2);
}

void CNamcoS23Poly::StatePIOWrite(uint16_t data)
{
  m_buffer[m_bufferPos++ & 0xFF] = data;
  const int psize = StateEntrySize(m_buffer[0]);
  if (m_bufferPos < psize + 1)
    return;
  StateSet(m_buffer[0], m_buffer + 1);
  m_bufferPos = 0;
}

void CNamcoS23Poly::RenderCommand()   // 8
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
  const bool scroll = (m_buffer[0] >> 9) & 1;
  // Bit 13 is kept but does nothing. MAME takes it for a horizontal mirror
  // (x negated after the transform), but the one place seen to set it, Panic
  // Park's game-select roulette, comes out wrong that way: the tiles' text
  // reads backwards, and the tiles jump to the other side of the screen when
  // the bit goes off as they fly away. The game sends the tiles with the
  // matrix diag(1, 1, -1), which turns each flat tile round without changing
  // how it looks. It isn't a back-face switch either: the tiles have culling
  // on and face the eye. Time Crisis II's, 500 GP's and Crisis Zone's
  // attracts never set it.
  re->bit13 = (m_buffer[0] >> 13) & 1;
  re->model.model = m_buffer[1];
  re->model.model2 = (size == 4) ? m_buffer[2] : 0;
  // The scale is signed, 0x4000 for 1. Downhill Bikers shrinks each speck of
  // the dust behind the wheels through 0 to 0xE9D8 and 0xFB0F, -0.35 and
  // -0.07: tiny specks (mirrored) on a real board, and 3.65 and 3.92 times
  // as big, the size of the bike, if the value is taken as unsigned
  re->model.scaling = ((m_buffer[0] >> 7) & 1) ? float(int16_t(m_scaling) / 16384.0) : 1.0f;
  re->model.transpose = (m_buffer[0] >> 6) & 1;
  re->modelBlendFactor = m_modelBlendFactor;
  re->scroll = scroll;
  re->tx = scroll ? m_tx : 0;
  re->ty = scroll ? m_ty : 0;
  memcpy(re->model.lightVector, m_lightVector, sizeof(m_lightVector));
  memcpy(re->model.m, GetMatrix(m_buffer[(size - 1) & 0xFF]), sizeof(re->model.m));
  memcpy(re->model.v, GetVector(m_buffer[size & 0xFF]), sizeof(re->model.v));
  m_entryCount++;
}

void CNamcoS23Poly::AddDirect(bool viewportDefaults)
{
  (void) viewportDefaults;
  RenderEntry *re = NewEntry(DIRECT);
  if (!re)
    return;
  re->vpSizeX = 320;
  re->vpSizeY = 240;
  re->vpOffsetX = 0;
  re->vpOffsetY = 0;
  re->vpFov = 320.f;
  m_entryWindow[m_entryCount] = ClipWindow();
  memcpy(re->direct, m_directBuf, sizeof(m_directBuf));
  m_entryCount++;
}

void CNamcoS23Poly::DirectBufStart(uint16_t data)
{
  m_directBufOpen = data != 0;
  m_directBufPos = 0;
}

void CNamcoS23Poly::DirectBufWrite(uint16_t data)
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

void CNamcoS23Poly::CtlDirectPolyWrite(uint16_t data)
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

void CNamcoS23Poly::ApplyTransform(int32_t xi, int32_t yi, int32_t zi, const RenderEntry &re, float &x, float &y, float &z) const
{
  int16_t m[9];
  memcpy(m, re.model.m, sizeof(m));
  if (re.model.transpose)
    Transpose(m);
  x = (float((m[0] * int64_t(xi) + m[1] * int64_t(yi) + m[2] * int64_t(zi)) >> 14) * re.model.scaling + float(re.model.v[0])) / 16384.f;
  y = (float((m[3] * int64_t(xi) + m[4] * int64_t(yi) + m[5] * int64_t(zi)) >> 14) * re.model.scaling + float(re.model.v[1])) / 16384.f;
  z = (float((m[6] * int64_t(xi) + m[7] * int64_t(yi) + m[8] * int64_t(zi)) >> 14) * re.model.scaling + float(re.model.v[2])) / 16384.f;
}

void CNamcoS23Poly::ApplyMatRot(int32_t xi, int32_t yi, int32_t zi, const RenderEntry &re, float &x, float &y, float &z)
{
  const int16_t *m = re.model.m;
  x = float(m[0] * xi + m[1] * yi + m[2] * zi) / 4194304.f;
  y = float(m[3] * xi + m[4] * yi + m[5] * zi) / 4194304.f;
  z = float(m[6] * xi + m[7] * yi + m[8] * zi) / 4194304.f;
}

// On the screen, from the projection centre (the screen's, moved by the
// viewport's offset)
void CNamcoS23Poly::Project(Vertex &v, const RenderEntry &re)
{
  v.x = float(320 + re.vpOffsetX) + re.vpFov * v.x;
  v.y = float(240 - re.vpOffsetY) - re.vpFov * v.y;
  v.p[0] = 1.0f / v.p[0];
}

// MAME's poly_manager::zclip_if_less: keeps the part with p[0] >= minZ
int CNamcoS23Poly::ZClip(int n, const Vertex *in, Vertex *out, float minZ)
{
  int count = 0;
  for (int i = 0; i < n; i++)
  {
    const Vertex &v1 = in[i == 0 ? n - 1 : i - 1];
    const Vertex &v2 = in[i];
    if ((v1.p[0] < minZ) != (v2.p[0] < minZ) && count < 15)
    {
      const float f = (minZ - v1.p[0]) / (v2.p[0] - v1.p[0]);
      Vertex &o = out[count++];
      o.x = v1.x + f * (v2.x - v1.x);
      o.y = v1.y + f * (v2.y - v1.y);
      for (int k = 0; k < 4; k++)
        o.p[k] = v1.p[k] + f * (v2.p[k] - v1.p[k]);
    }
    if (v2.p[0] >= minZ && count < 15)
      out[count++] = v2;
  }
  return count;
}

void CNamcoS23Poly::FillCommon(RenderData &rd, const RenderEntry &re)
{
  rd.window = m_curWindow;
  rd.vpOffsetX = re.vpOffsetX;
  rd.vpOffsetY = re.vpOffsetY;
  rd.fadeFactor = 0xFF;
  rd.fadeFactorInv = 1;
  rd.fadeR = rd.fadeG = rd.fadeB = 0;
  if (re.fadeFlags & 1)   // global fade
  {
    rd.fadeFactor = 0xFF - re.screenFadeFactor;
    rd.fadeFactorInv = 0x100 - rd.fadeFactor;
    rd.fadeR = re.screenFadeR;
    rd.fadeG = re.screenFadeG;
    rd.fadeB = re.screenFadeB;
  }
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

  int Priority(int key)
  {
    return key >> kDepthBits;
  }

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

  struct Point3
  {
    float x, y, z;
  };

  // The part of a convex polygon where a x + b y + c z <= 0. Returns the
  // number of corners written to out (at most maxOut + 1).
  int ClipToPlane(const Point3 *in, int n, Point3 *out, int maxOut, float a, float b, float c)
  {
    int m = 0;
    for (int i = 0; i < n && m < maxOut; i++)
    {
      const Point3 &from = in[i];
      const Point3 &to = in[(i + 1) % n];
      const float dFrom = a * from.x + b * from.y + c * from.z;
      const float dTo = a * to.x + b * to.y + c * to.z;
      const bool fromInside = dFrom <= 0.f;
      if (fromInside)
        out[m++] = from;
      if (fromInside != (dTo <= 0.f))
      {
        // the edge crosses the plane
        const float t = dFrom / (dFrom - dTo);
        out[m].x = from.x + t * (to.x - from.x);
        out[m].y = from.y + t * (to.y - from.y);
        out[m].z = from.z + t * (to.z - from.z);
        m++;
      }
    }
    return m;
  }

  // The depth a model polygon sorts by, chosen by bits 8-9 of its header:
  // its nearest point, its farthest, or between them (windowDepth, from
  // SortDepth, when there is one).
  int ModelDepth(float nearZ, float farZ, uint32_t header, float windowDepth)
  {
    switch (header & 0x300)
    {
    case 0x000:
      return int(nearZ + 0.5f);
    case 0x100:
      return int(farZ + 0.5f);
    default:
      if (windowDepth >= 0.f)
        return int(std::min(windowDepth, float(kMaxDepth)) + 0.5f);
      return int(0.5f * (nearZ + farZ) + 0.5f);
    }
  }

  // The key from a depth, the polygon's depth word, its entry's priority and
  // the depth offset in force (state entry 0009). Model and direct polygons
  // keep the depth to 0..0x1FFFFF after the bias; immediate polygons don't.
  int SortKey(int depth, uint32_t depthWord, uint16_t entryPriority, int32_t depthOffset, bool clampDepth)
  {
    depth = std::min(depth, kMaxDepth);
    int priority = entryPriority & 7;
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
    return depth | (priority << kDepthBits);
  }
}

// The depth that a polygon of sort mode 0x200 sorts by: the midpoint, in 1/z,
// of the nearest and farthest points of the part of it inside the clip
// window. That is 2 n f / (n + f) in view space; 1/z is what's linear on the
// screen, so this is the midpoint after projection. pv: the corners after the
// near-plane clip, before projection. -1 if none of it is inside.
//
// The window's edges are lines on the screen, a sx + b sy + c <= 0, with
// sx = fov x / z and sy = fov y / z. Times z, each is a plane through the eye,
// a fov x + b fov y + c z <= 0, so the polygon is clipped in view space, with
// no divide.
//
// Board footage agrees, where MAME's midpoint of the corners' z doesn't:
// Time Crisis II (a 1080p capture, the attract and Area 1) shows 126 places
// where this is right and the midpoint wrong and none the other way (within
// the 3D's 2-3 frames of lag behind the 2D); Crisis Zone 278 to 23; 500 GP's
// pit wall goes behind the rider in the pits; Panic Park is unchanged. Without
// the window, a long scenery quad of Time Crisis II's mostly off the left of
// the screen comes in front of the soldier it is behind; with the plain
// midpoint, long polygons go behind what is in front of them.
float CNamcoS23Poly::SortDepth(const Vertex *pv, int n, const ClipWindow &w, float fov)
{
  Point3 buf[2][32];
  n = std::min(n, 16);
  for (int i = 0; i < n; i++)
    buf[0][i] = { pv[i].x, pv[i].y, pv[i].p[0] };

  int cur = 0;
  for (int edge = 0; edge < 4 && n >= 3; edge++)
  {
    const float a = w.line[edge][0] * fov, b = w.line[edge][1] * fov, c = w.line[edge][2];
    n = ClipToPlane(buf[cur], n, buf[cur ^ 1], 30, a, b, c);
    cur ^= 1;
  }
  if (n < 3)
    return -1.f;

  float nearZ = FLT_MAX, farZ = 0.f;
  for (int i = 0; i < n; i++)
  {
    nearZ = std::min(nearZ, buf[cur][i].z * kDepthScale);
    farZ = std::max(farZ, buf[cur][i].z * kDepthScale);
  }
  // The middle depth as the screen sees it. On the screen 1/z, not z, changes
  // evenly across a polygon (the far part is squeezed into fewer pixels), so
  // this is the depth whose 1/z is halfway between 1/nearZ and 1/farZ:
  // 1/mid = (1/near + 1/far) / 2, which gives mid = 2 near far / (near + far).
  // A road polygon from 100 to 1000 sorts at about 182, not 550.
  return 2.f * nearZ * farZ / (nearZ + farZ);
}

void CNamcoS23Poly::RenderModel(const RenderEntry &re)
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
    const uint8_t color = uint8_t((h >> 24) & 0x7F);
    const int lmode = (type >> 19) & 3;
    const int ne = (type >> 8) & 15;
    const bool stencil = (h >> 11) & 1;
    // With the scroll on and bit 6 clear, the polygon has one colour: the
    // texel at (tx, ty) of the first sheet, through the first palette bank,
    // whatever its u, v, sheet and palette say. Downhill Bikers draws its
    // ranking names this way: strokes whose u and v trace the letters over a
    // square of noise on sheet 1, palette 0x1C (left from the power-on test),
    // with tx 2 to 6 by the row and ty 1544. Sheet 0's row 1544 is a ramp,
    // pen 0x80 + u, and the game cycles pens 0x82 to 0x86 of bank 0 through
    // green, yellow and red while the table is up, so a board draws each row
    // in one colour. Its controls pages light a button with pen 0x80 (tx 0),
    // which the game blinks green. Bit 6 is clear on many polygons with no
    // scroll in 500 GP and Crisis Zone, and they are textured as usual.
    const bool oneTexel = re.scroll && !(type & 0x40);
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
      pv[i].p[1] = oneTexel ? float(re.tx) : float(((v1 >> 20) & 0xF00) | ((v2 >> 24) & 0xFF)) + re.tx;
      pv[i].p[2] = oneTexel ? float(re.ty) : float(((v1 >> 16) & 0xF00) | ((v3 >> 24) & 0xFF)) + re.ty;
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
    p.vertexCount = ZClip(ne, pv, p.pv, 0.0001f);
    if (p.vertexCount >= 3)
    {
      const float windowDepth = ((h & 0x300) >= 0x200) ? SortDepth(p.pv, p.vertexCount, m_curWindow, re.vpFov) : -1.f;
      float minz = FLT_MAX, maxz = -FLT_MAX;
      p.rd.intensityBase = p.pv[0].p[3];
      p.rd.uBase = p.pv[0].p[1];
      p.rd.vBase = p.pv[0].p[2];
      for (int i = 0; i < p.vertexCount; i++)
      {
        float z = (p.pv[i].p[0] != 0) ? p.pv[i].p[0] : 1.f;
        p.pv[i].x /= z;
        p.pv[i].y /= z;
        z *= 16384.f;
        maxz = std::max(maxz, z);
        minz = std::min(minz, z);
        Project(p.pv[i], re);
        const float w = p.pv[i].p[0];
        p.pv[i].p[1] = (p.pv[i].p[1] - p.rd.uBase) * w;
        p.pv[i].p[2] = (p.pv[i].p[2] - p.rd.vBase) * w;
        p.pv[i].p[3] = (p.pv[i].p[3] - p.rd.intensityBase) * w;
      }
      if (maxz < 0)
      {
        if (type & 0x00010000) break;
        continue;
      }
      p.zkey = SortKey(ModelDepth(minz, maxz, h, windowDepth), polyshift, re.absolutePriority, m_curDepthOffset, true);
      p.layer = re.layer;
      p.index = m_polyCount;
      FillCommon(p.rd, re);
      p.rd.stencil = stencil;
      p.rd.palBase = oneTexel ? 0 : uint32_t(color) << 8;
      p.rd.shade = true;
      p.rd.tbase = oneTexel ? 0 : int(tbase);
      p.rd.cmode = uint8_t(cmode);
      p.rd.alphaEnabled = ((color & 0x7F) != re.polyAlphaColor) || ((type >> 21) & 1);
      p.rd.blend = (h >> 10) & 1;
      // Bit 31, the top bit of the palette byte, keeps the polygon out of
      // the C404's poly fade. Time Crisis II tints its Wild Dog scene
      // lavender; a real board leaves the caption, the muzzle flash and the
      // light beam (all with the bit) white and grey, and tints the rest
      if (h & 0x80000000)
        p.rd.polyFade = false;
      m_polyCount++;
    }
    if (type & 0x00010000)
      break;
  }
}

void CNamcoS23Poly::RenderImmediate(const RenderEntry &re)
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
  p.vertexCount = ZClip(ne, pv, p.pv, 0.0001f);
  if (p.vertexCount < 3)
    return;
  float minz = FLT_MAX, maxz = -FLT_MAX;
  p.rd.intensityBase = p.pv[0].p[3];
  p.rd.uBase = p.pv[0].p[1];
  p.rd.vBase = p.pv[0].p[2];
  for (int i = 0; i < p.vertexCount; i++)
  {
    float z = (p.pv[i].p[0] != 0) ? p.pv[i].p[0] : 1.f;
    p.pv[i].x /= z;
    p.pv[i].y /= z;
    z *= 16384.f;
    maxz = std::max(maxz, z);
    minz = std::min(minz, z);
    Project(p.pv[i], re);
    const float w = p.pv[i].p[0];
    p.pv[i].p[1] = (p.pv[i].p[1] - p.rd.uBase) * w;
    p.pv[i].p[2] = (p.pv[i].p[2] - p.rd.vBase) * w;
    p.pv[i].p[3] = (p.pv[i].p[3] - p.rd.intensityBase) * w;
  }
  p.zkey = SortKey(int(0.5f * (minz + maxz) + 0.5f), polyshift, re.absolutePriority, m_curDepthOffset, false);
  p.layer = re.layer;
  p.index = m_polyCount;
  FillCommon(p.rd, re);
  p.rd.stencil = (h >> 11) & 1;
  p.rd.palBase = re.immediate.pal & 0x7F00;
  p.rd.shade = true;
  p.rd.tbase = 0;
  p.rd.cmode = 0;
  p.rd.alphaEnabled = ((re.immediate.pal >> 8) & 0x7F) != re.polyAlphaColor;
  p.rd.blend = (h >> 10) & 1;
  m_polyCount++;
}

void CNamcoS23Poly::RenderDirect(const RenderEntry &re)
{
  const uint16_t *d = re.direct;
  const uint32_t polyshift = (uint32_t(d[1] & 0x1FF) << 12) | (d[0] & 0xFFF);
  static const int kIndices[2][3] = { { 0, 1, 2 }, { 0, 2, 3 } };
  for (int t = 0; t < 2 && m_polyCount < MAX_POLYS; t++)
  {
    Poly &p = m_polys[m_polyCount];
    p.vertexCount = 3;
    p.rd.intensityBase = float(d[8 + kIndices[t][0] * 6] >> 8);
    p.rd.uBase = p.rd.vBase = 0.f;
    for (int j = 0; j < 3; j++)
    {
      const uint16_t *src = &d[4 + kIndices[t][j] * 6];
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
    // Depth 0 and no depth offset, as in MAME; only the depth word moves them
    p.zkey = SortKey(0, polyshift, re.absolutePriority, 0, true);
    // Bits 9-11 of word 1, above the depth word's: the polygon's own layer,
    // not the viewport's. Downhill Bikers' controls pages draw the backdrop
    // with 0x0FFF (layer 7, behind all), the cream frame around the panels
    // with 0x0800 (layer 4, over the handlebar models in layer 4 and under
    // the banner and the race video in layer 0), and the race's progress bar
    // with 0x0801 while layer 4 is set. MAME masks them off, and the frame
    // pieces covered the banner and the video.
    p.layer = uint8_t((d[1] >> 9) & 7);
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
}


/******************************************************************************
 Drawing
******************************************************************************/

bool CNamcoS23Poly::StencilLookup(uint32_t x, uint32_t y) const
{
  const uint32_t bit = (x & 15) ^ 15;
  const uint32_t offs = ((y << 6) | (x >> 4)) & 0x1FFFF;
  return !((m_c412SRAM[offs] >> bit) & 1);
}

// MAME's render_scanline. x0..x1 and y are on the screen.
void CNamcoS23Poly::DrawSpan(const Poly &p, int y, int x0, int x1, const double *pStart, const double *dpdx)
{
  const RenderData &rd = p.rd;
  if (y < 0 || y >= HEIGHT)
    return;
  uint32_t *dest = m_image + size_t(y) * WIDTH;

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
  const bool colorFade = rd.fadeFactor != 0xFF;
  const bool polyAlpha = rd.alpha != 0xFF;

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
    // texture_lookup
    const uint32_t tileId = ((tx >> 4) & 0xFF) | ((ty << 4) & m_tileIdMask);
    const uint32_t tile = m_tileDecoded[tileId];
    const uint8_t attr = m_tileAttr[tileId];
    if (attr & 1) ty = ~ty;
    if (attr & 2) tx = ~tx;
    if (attr & 4) std::swap(tx, ty);
    const uint32_t texAddr = tile | ((ty << 4) & 0xF0) | (tx & 0x0F);
    const uint8_t pen = texAddr < m_texSize ? m_texROM[texAddr] : 0xFF;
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
    if (colorFade)
    {
      r = ((r * rd.fadeFactor) + (rd.fadeR * rd.fadeFactorInv)) >> 8;
      g = ((g * rd.fadeFactor) + (rd.fadeG * rd.fadeFactorInv)) >> 8;
      b = ((b * rd.fadeFactor) + (rd.fadeB * rd.fadeFactorInv)) >> 8;
    }
    const bool alphaHere = polyAlpha && (rd.alphaEnabled || pen == rd.alphaPen);
    if (alphaHere)
    {
      const uint32_t d = dest[vx];
      const int32_t dr = (d >> 16) & 0xFF, dg = (d >> 8) & 0xFF, db = d & 0xFF;
      r = ((r * rd.alpha) + (dr * rd.alphaInv)) >> 8;
      g = ((g * rd.alpha) + (dg * rd.alphaInv)) >> 8;
      b = ((b * rd.alpha) + (db * rd.alphaInv)) >> 8;
    }
    else if (rd.blend && ((vx ^ y) & 1) != 0)
    {
      // The half blend is a checkerboard: the polygon covers every other
      // pixel and leaves the rest. Overlapping pieces cover the same pixels,
      // so 500 GP's bike shadows (a dozen pieces) stay one shade; blending
      // them darkened every overlap. Seen on the board.
      continue;
    }
    dest[vx] = uint32_t((r << 16) | (g << 8) | b);
  }
}

// A triangle with its 4 parameters linear in screen space, sampled at pixel
// centres; the scissor is the screen. The
// setup is in double: the vertices are inside the clip window by now, but
// a sliver's gradients still need the precision.
void CNamcoS23Poly::DrawTriangle(const Poly &p, const Vertex &a, const Vertex &b, const Vertex &c)
{
  const double area = (double(b.x) - a.x) * (double(c.y) - a.y) - (double(c.x) - a.x) * (double(b.y) - a.y);
  if (!(std::fabs(area) > 1e-9))
    return;
  double dpdx[4], dpdy[4];
  for (int k = 0; k < 4; k++)
  {
    const double db = double(b.p[k]) - a.p[k], dc = double(c.p[k]) - a.p[k];
    dpdx[k] = (db * (double(c.y) - a.y) - dc * (double(b.y) - a.y)) / area;
    dpdy[k] = (dc * (double(b.x) - a.x) - db * (double(c.x) - a.x)) / area;
  }
  const Vertex *v[3] = { &a, &b, &c };
  std::sort(v, v + 3, [](const Vertex *l, const Vertex *r) { return l->y < r->y; });
  const int yStart = std::max(0, int(std::ceil(v[0]->y - 0.5f)));
  const int yEnd = std::min(HEIGHT, int(std::ceil(v[2]->y - 0.5f)));
  for (int y = yStart; y < yEnd; y++)
  {
    const double yc = y + 0.5;
    // the long edge, and the short one this line crosses
    const double tl = (yc - v[0]->y) / (double(v[2]->y) - v[0]->y);
    const double xl = v[0]->x + tl * (double(v[2]->x) - v[0]->x);
    double xs;
    if (yc < v[1]->y)
      xs = v[0]->x + (yc - v[0]->y) / (double(v[1]->y) - v[0]->y) * (double(v[1]->x) - v[0]->x);
    else
      xs = v[1]->x + (yc - v[1]->y) / (double(v[2]->y) - v[1]->y) * (double(v[2]->x) - v[1]->x);
    const double x0 = std::min(xl, xs), x1 = std::max(xl, xs);
    int ix0 = int(std::ceil(x0 - 0.5)), ix1 = int(std::ceil(x1 - 0.5));
    ix0 = std::max(ix0, 0);
    ix1 = std::min(ix1, WIDTH);
    if (ix0 >= ix1)
      continue;
    double pStart[4];
    for (int k = 0; k < 4; k++)
      pStart[k] = a.p[k] + dpdx[k] * (ix0 + 0.5 - a.x) + dpdy[k] * (yc - a.y);
    DrawSpan(p, y, ix0, ix1, pStart, dpdx);
  }
}

// Clips the polygon to a rectangle a little larger than the screen, in screen
// space, where all four parameters are linear, and to the clip window's
// four lines; then draws it as a fan. A
// polygon cut by the near plane can have vertices 10^8 pixels away, which
// single precision gradients from those vertices can't take.
void CNamcoS23Poly::DrawPoly(const Poly &p)
{
  // the edges: in where a x + b y + c >= 0, on the screen (with wide
  // screen, the screen reaches further left and right)
  const double wide = m_gpu ? double(m_wideExtension) : 0.0;
  double edge[8][3] = { { 1, 0, 2.0 + wide }, { -1, 0, WIDTH + 2.0 + wide }, { 0, 1, 2.0 }, { 0, -1, HEIGHT + 2.0 } };
  int edges = 4;
  const ClipWindow &w = p.rd.window;
  const double cx = 320 + p.rd.vpOffsetX, cy = 240 - p.rd.vpOffsetY;
  for (int i = 0; i < 4; i++)
  {
    // a sx + b sy + c <= 0, with sx = x - cx and sy = cy - y
    const double a = w.line[i][0], b = w.line[i][1], c = w.line[i][2];
    // an upright or level line past the screen's last pixel centres cuts
    // nothing on it: it's left to the edges above, so that with wide screen
    // the picture goes on past it (Time Crisis II's are at 319.994)
    if (b == 0 && a != 0 && ((a > 0 && cx - c / a > WIDTH - 0.5) || (a < 0 && cx - c / a < 0.5)))
      continue;
    if (a == 0 && b != 0 && ((b < 0 && cy + c / b > HEIGHT - 0.5) || (b > 0 && cy + c / b < 0.5)))
      continue;
    edge[edges][0] = -a;
    edge[edges][1] = b;
    edge[edges][2] = a * cx - b * cy - c;
    edges++;
  }
  Vertex buf[2][32];
  int n = std::min(p.vertexCount, 16);
  std::copy(p.pv, p.pv + n, buf[0]);
  int cur = 0;
  for (int e = 0; e < edges && n >= 3; e++)
  {
    const Vertex *in = buf[cur];
    Vertex *out = buf[cur ^ 1];
    int m = 0;
    const double ea = edge[e][0], eb = edge[e][1], ec = edge[e][2];
    auto dist = [ea, eb, ec](const Vertex &v) -> double
    {
      return ea * v.x + eb * v.y + ec;
    };
    for (int i = 0; i < n && m < 30; i++)
    {
      const Vertex &a = in[i], &b = in[(i + 1) % n];
      const double da = dist(a), db = dist(b);
      if (da >= 0)
        out[m++] = a;
      if ((da >= 0) != (db >= 0))
      {
        const double t = da / (da - db);
        Vertex &v = out[m++];
        v.x = float(a.x + t * (double(b.x) - a.x));
        v.y = float(a.y + t * (double(b.y) - a.y));
        for (int k = 0; k < 4; k++)
          v.p[k] = float(a.p[k] + t * (double(b.p[k]) - a.p[k]));
      }
    }
    n = m;
    cur ^= 1;
  }
  if (m_gpu)
  {
    EmitGPU(p, buf[cur], n);
    return;
  }
  for (int i = 1; i + 1 < n; i++)
    DrawTriangle(p, buf[cur][0], buf[cur][i], buf[cur][i + 1]);
}

// The polygon (clipped, n corners) as a fan of triangles for the GPU. data:
//   [0] palette base (bits 0-14), cmode (16-18), tbase >> 12 (20-24), stencil
//       (25), poly fade (26), alpha enabled (27), blend (28)
//   [1] poly fade red, green, blue (0-23), alpha pen (24-31)
//   [2] fade factor (0-7: FF = none), fade red, green, blue (8-31)
//   [3] alpha (0-7: FF = none)
void CNamcoS23Poly::EmitGPU(const Poly &p, const Vertex *v, int n)
{
  const RenderData &rd = p.rd;
  NamcoS23GPUVertex g;
  g.base[0] = rd.uBase;
  g.base[1] = rd.vBase;
  g.base[2] = rd.intensityBase;
  // (the polygon is clipped to the window already: just the screen, and
  // with wide screen the rest of the window)
  g.clip[0] = -float(m_wideExtension);
  g.clip[1] = 0.0f;
  g.clip[2] = float(WIDTH + m_wideExtension);
  g.clip[3] = float(HEIGHT);
  g.data[0] = (rd.palBase & 0x7FFF) | (uint32_t(rd.cmode & 7) << 16) | ((uint32_t(rd.tbase) >> 12) << 20)
            | (rd.stencil ? (1u << 25) : 0) | (rd.polyFade ? (1u << 26) : 0) | (rd.alphaEnabled ? (1u << 27) : 0) | (rd.blend ? (1u << 28) : 0);
  g.data[1] = uint32_t(rd.polyR & 0xFF) | (uint32_t(rd.polyG & 0xFF) << 8) | (uint32_t(rd.polyB & 0xFF) << 16) | (uint32_t(rd.alphaPen) << 24);
  g.data[2] = uint32_t(rd.fadeFactor & 0xFF) | (uint32_t(rd.fadeR & 0xFF) << 8) | (uint32_t(rd.fadeG & 0xFF) << 16) | (uint32_t(rd.fadeB & 0xFF) << 24);
  g.data[3] = uint32_t(rd.alpha & 0xFF);
  auto put = [&](const Vertex &c)
  {
    g.x = c.x;
    g.y = c.y;
    for (int k = 0; k < 4; k++)
      g.p[k] = c.p[k];
    m_gpu->push_back(g);
  };
  for (int i = 1; i + 1 < n; i++)
  {
    put(v[0]);
    put(v[i]);
    put(v[i + 1]);
  }
}

void CNamcoS23Poly::Render(uint32_t *image, const uint32_t *pens, std::vector<NamcoS23GPUVertex> *gpu)
{
  m_image = image;
  m_pens = pens;
  m_gpu = gpu;
  if (gpu)
    gpu->clear();
  const bool polys = (m_c404[0x1F] & 1) != 0;   // the C404's layer flags: 3D on
  m_polyCount = 0;
  if (polys)
  {
    for (int i = 0; i < m_shownCount; i++)
    {
      const RenderEntry &re = m_shown[i];
      m_curDepthOffset = m_shownDepthOffset[i];
      m_curWindow = m_shownWindow[i];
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
  // By the layer (the back layer first), then the priority in the key's top
  // bits, then far to near; in the order made when equal. Downhill Bikers'
  // controls pages need the layer first: the race video (priority 8 and 9,
  // layer 0) goes in front of the frame pieces (priority 6, layer 4), and
  // the frame in front of the handlebar (priority 7, layer 4), which shows
  // only through the hole in it, as on the board. Panic Park's lettering
  // (layer 0) passes in front of its runners (layer 7).
  std::sort(m_order.begin(), m_order.begin() + m_polyCount, [](const Poly *l, const Poly *r)
  {
    if (l->layer != r->layer)
      return l->layer > r->layer;
    if (Priority(l->zkey) != Priority(r->zkey))
      return Priority(l->zkey) > Priority(r->zkey);
    if (l->zkey != r->zkey)
      return l->zkey > r->zkey;
    return l->index < r->index;
  });
  for (int i = 0; i < m_polyCount; i++)
    DrawPoly(*m_order[i]);
  m_polyCount = 0;
  m_gpu = nullptr;
  // The renderer draws into a back buffer while the list comes in, and the
  // buffers swap at vblank: a list built during one frame shows in the next
  // (MAME's two render lists do the same).
  std::swap(m_shown, m_entries);
  std::swap(m_shownDepthOffset, m_entryDepthOffset);
  std::swap(m_shownWindow, m_entryWindow);
  m_shownCount = m_entryCount;
  m_entryCount = 0;
}


/******************************************************************************
 Save states
******************************************************************************/

void CNamcoS23Poly::SaveState(CBlockFile *file)
{
  file->NewBlock("Namco System 23 C435", __FILE__);
  file->Write(m_buffer, sizeof(m_buffer));
  file->Write(&m_bufferPos, sizeof(m_bufferPos));
  file->Write(m_matrices, sizeof(m_matrices));
  file->Write(m_vectors, sizeof(m_vectors));
  file->Write(m_lightVector, sizeof(m_lightVector));
  file->Write(&m_scaling, sizeof(m_scaling));
  file->Write(&m_tx, sizeof(m_tx));
  file->Write(&m_ty, sizeof(m_ty));
  file->Write(&m_absolutePriority, sizeof(m_absolutePriority));
  file->Write(&m_modelBlendFactor, sizeof(m_modelBlendFactor));
  file->Write(&m_lightPower, sizeof(m_lightPower));
  file->Write(&m_lightAmbient, sizeof(m_lightAmbient));
  file->Write(&m_vpSizeX, sizeof(m_vpSizeX));
  file->Write(&m_vpSizeY, sizeof(m_vpSizeY));
  file->Write(&m_vpOffsetX, sizeof(m_vpOffsetX));
  file->Write(&m_vpOffsetY, sizeof(m_vpOffsetY));
  file->Write(m_clipData, sizeof(m_clipData));
  file->Write(&m_clipDataLine, sizeof(m_clipDataLine));
  file->Write(m_directBuf, sizeof(m_directBuf));
  file->Write(&m_directBufPos, sizeof(m_directBufPos));
  file->Write(&m_directBufOpen, sizeof(m_directBufOpen));
  file->Write(&m_directBufNonEmpty, sizeof(m_directBufNonEmpty));
  file->Write(&m_entryCount, sizeof(m_entryCount));
  if (m_entryCount)
    file->Write(m_entries.data(), uint32_t(sizeof(RenderEntry) * size_t(m_entryCount)));
  file->Write(&m_shownCount, sizeof(m_shownCount));
  if (m_shownCount)
    file->Write(m_shown.data(), uint32_t(sizeof(RenderEntry) * size_t(m_shownCount)));

  // Kept out of RenderEntry so that older save states still load
  file->NewBlock("Namco System 23 C435 depth offsets", __FILE__);
  file->Write(&m_depthOffset, sizeof(m_depthOffset));
  if (m_entryCount)
    file->Write(m_entryDepthOffset.data(), uint32_t(sizeof(int32_t) * size_t(m_entryCount)));
  if (m_shownCount)
    file->Write(m_shownDepthOffset.data(), uint32_t(sizeof(int32_t) * size_t(m_shownCount)));

  file->NewBlock("Namco System 23 C435 clip windows", __FILE__);
  file->Write(&m_window, sizeof(m_window));
  if (m_entryCount)
    file->Write(m_entryWindow.data(), uint32_t(sizeof(ClipWindow) * size_t(m_entryCount)));
  if (m_shownCount)
    file->Write(m_shownWindow.data(), uint32_t(sizeof(ClipWindow) * size_t(m_shownCount)));
}

void CNamcoS23Poly::LoadState(CBlockFile *file)
{
  if (file->FindBlock("Namco System 23 C435") != Result::OKAY)
    return;
  file->Read(m_buffer, sizeof(m_buffer));
  file->Read(&m_bufferPos, sizeof(m_bufferPos));
  file->Read(m_matrices, sizeof(m_matrices));
  file->Read(m_vectors, sizeof(m_vectors));
  file->Read(m_lightVector, sizeof(m_lightVector));
  file->Read(&m_scaling, sizeof(m_scaling));
  file->Read(&m_tx, sizeof(m_tx));
  file->Read(&m_ty, sizeof(m_ty));
  file->Read(&m_absolutePriority, sizeof(m_absolutePriority));
  file->Read(&m_modelBlendFactor, sizeof(m_modelBlendFactor));
  file->Read(&m_lightPower, sizeof(m_lightPower));
  file->Read(&m_lightAmbient, sizeof(m_lightAmbient));
  file->Read(&m_vpSizeX, sizeof(m_vpSizeX));
  file->Read(&m_vpSizeY, sizeof(m_vpSizeY));
  file->Read(&m_vpOffsetX, sizeof(m_vpOffsetX));
  file->Read(&m_vpOffsetY, sizeof(m_vpOffsetY));
  file->Read(m_clipData, sizeof(m_clipData));
  file->Read(&m_clipDataLine, sizeof(m_clipDataLine));
  file->Read(m_directBuf, sizeof(m_directBuf));
  file->Read(&m_directBufPos, sizeof(m_directBufPos));
  file->Read(&m_directBufOpen, sizeof(m_directBufOpen));
  file->Read(&m_directBufNonEmpty, sizeof(m_directBufNonEmpty));
  file->Read(&m_entryCount, sizeof(m_entryCount));
  m_entryCount = std::clamp(m_entryCount, 0, int(MAX_ENTRIES));
  if (m_entryCount)
    file->Read(m_entries.data(), uint32_t(sizeof(RenderEntry) * size_t(m_entryCount)));
  file->Read(&m_shownCount, sizeof(m_shownCount));
  m_shownCount = std::clamp(m_shownCount, 0, int(MAX_ENTRIES));
  if (m_shownCount)
    file->Read(m_shown.data(), uint32_t(sizeof(RenderEntry) * size_t(m_shownCount)));

  // (a state from before the clip windows: the rectangles the entries had)
  auto rect = [](int16_t sizeX, int16_t sizeY)
  {
    ClipWindow w;
    w.line[0][2] = w.line[1][2] = -float(sizeX);
    w.line[2][2] = w.line[3][2] = -float(sizeY);
    return w;
  };
  for (int i = 0; i < m_entryCount; i++)
    m_entryWindow[i] = rect(m_entries[i].vpSizeX, m_entries[i].vpSizeY);
  for (int i = 0; i < m_shownCount; i++)
    m_shownWindow[i] = rect(m_shown[i].vpSizeX, m_shown[i].vpSizeY);
  m_window = rect(m_vpSizeX, m_vpSizeY);
  if (file->FindBlock("Namco System 23 C435 clip windows") == Result::OKAY)
  {
    file->Read(&m_window, sizeof(m_window));
    if (m_entryCount)
      file->Read(m_entryWindow.data(), uint32_t(sizeof(ClipWindow) * size_t(m_entryCount)));
    if (m_shownCount)
      file->Read(m_shownWindow.data(), uint32_t(sizeof(ClipWindow) * size_t(m_shownCount)));
  }

  std::fill(m_entryDepthOffset.begin(), m_entryDepthOffset.end(), 0);
  std::fill(m_shownDepthOffset.begin(), m_shownDepthOffset.end(), 0);
  m_depthOffset = 0;
  if (file->FindBlock("Namco System 23 C435 depth offsets") != Result::OKAY)
    return;
  file->Read(&m_depthOffset, sizeof(m_depthOffset));
  if (m_entryCount)
    file->Read(m_entryDepthOffset.data(), uint32_t(sizeof(int32_t) * size_t(m_entryCount)));
  if (m_shownCount)
    file->Read(m_shownDepthOffset.data(), uint32_t(sizeof(int32_t) * size_t(m_shownCount)));
}
