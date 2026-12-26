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
 * NamcoSystem22Poly.cpp
 *
 * Namco System 22 polygons. See NamcoSystem22Poly.h.
 *
 * Based on original work by Phil Stroffolino, hap and R. Belmont in MAME.
 * Portions Copyright (c) Phil Stroffolino, hap, R. Belmont, used under the
 * BSD 3-Clause License: see Docs/README.txt.
 *
 * Ported to Supermodel from MAME (src/mame/namco/namcos22_v.cpp: the slave
 * DSP simulation and the System 22 renderer; src/devices/video/poly.h: the
 * polygon scan conversion, whose pixel coverage this follows).
 *
 * The slave DSP's real job (it gets the master's display list through a
 * FIFO, lights the polygons and sends them to the render device) isn't
 * emulated: as MAME, the display list the master leaves in polygon RAM is
 * parsed here at the start of vblank.
 */

#include "NamcoSystem22/NamcoSystem22Poly.h"
#include "NamcoSystem22/NamcoSystem22Video.h"
#include "OSD/Logger.h"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <utility>

namespace NamcoSystem22
{
  namespace
  {
    inline bool BIT(unsigned v, unsigned n) { return ((v >> n) & 1) != 0; }

    /*
     * Super 22's mixer compares a sprite's depth with the polygons' at each
     * pixel exactly: the 3 priority bits and the 21-bit depth, a tie going to
     * the polygon. The video test's PRIORITY screen shows it on PCB: direct
     * polygons and sprites whose depths differ by 1 still go in the right
     * order.
     */
    inline uint32_t MixerDepth(uint32_t depth) { return depth & 0xFFFFFF; }
    inline int32_t Signed12(int32_t v) { return int32_t(uint32_t(v) << 20) >> 20; }
    inline int32_t Signed18(int32_t v) { return int32_t(uint32_t(v) << 14) >> 14; }
    inline int32_t Signed24(int32_t v) { return int32_t(uint32_t(v) << 8) >> 8; }

    // DSP fixed point (1.15; the 16 low bits) and float (16-bit mantissa, 6-bit exponent)
    inline float DSPFixed(int32_t v) { return float(int16_t(v)) / float(0x7FFF); }
    float DSPFloat(uint32_t v)
    {
      float result = float(int16_t(v));
      int exponent = (v >> 16) & 0x3F;
      while (exponent < 0x2E)
      {
        result /= 2.0f;
        exponent++;
      }
      return result;
    }

    void Identity(float m[4][4])
    {
      for (int r = 0; r < 4; r++)
        for (int c = 0; c < 4; c++)
          m[r][c] = r == c ? 1.0f : 0.0f;
    }

    void Multiply(float a[4][4], float b[4][4])
    {
      float result[4][4];
      for (int r = 0; r < 4; r++)
        for (int c = 0; c < 4; c++)
        {
          float sum = 0.0f;
          for (int i = 0; i < 4; i++)
            sum += a[r][i] * b[i][c];
          result[r][c] = sum;
        }
      memcpy(a, result, sizeof(result));
    }

    void TransformPoint(float *vx, float *vy, float *vz, float m[4][4])
    {
      const float x = *vx, y = *vy, z = *vz;
      *vx = m[0][0] * x + m[1][0] * y + m[2][0] * z + m[3][0];
      *vy = m[0][1] * x + m[1][1] * y + m[2][1] * z + m[3][1];
      *vz = m[0][2] * x + m[1][2] * y + m[2][2] * z + m[3][2];
    }

    void TransformNormal(float *nx, float *ny, float *nz, float m[4][4])
    {
      const float x = *nx, y = *ny, z = *nz;
      *nx = m[0][0] * x + m[1][0] * y + m[2][0] * z;
      *ny = m[0][1] * x + m[1][1] * y + m[2][1] * z;
      *nz = m[0][2] * x + m[1][2] * y + m[2][2] * z;
    }

    // MAME's poly_manager rounding: the midpoint goes down
    inline int32_t RoundCoordinate(double value)
    {
      if (value >= double(INT32_MAX))
        return INT32_MAX;
      const double ipart = std::floor(value);
      if (ipart < double(INT32_MIN))
        return INT32_MIN;
      return int32_t(ipart) + ((value - ipart) > 0.5 ? 1 : 0);
    }

    inline uint32_t Blend(uint32_t a, uint32_t b, int factor)   // a * factor + b * (256 - factor)
    {
      const int f2 = 256 - factor;
      const uint32_t r = ((a >> 16 & 0xFF) * factor + (b >> 16 & 0xFF) * f2) >> 8;
      const uint32_t g = ((a >> 8 & 0xFF) * factor + (b >> 8 & 0xFF) * f2) >> 8;
      const uint32_t bl = ((a & 0xFF) * factor + (b & 0xFF) * f2) >> 8;
      return r << 16 | g << 8 | bl;
    }

    inline uint32_t ScaleClamp(uint32_t c, int scale)
    {
      auto ch = [scale](int v) { return uint32_t(std::clamp((v * scale) >> 8, 0, 255)); };
      return ch(c >> 16 & 0xFF) << 16 | ch(c >> 8 & 0xFF) << 8 | ch(c & 0xFF);
    }

    inline uint32_t ScaleClampRGB(uint32_t c, uint32_t scale)   // per channel (c * s) >> 8, as rgbaint_t::scale_and_clamp
    {
      auto ch = [](uint32_t v, uint32_t f) { return std::min(uint32_t(255), (v * f) >> 8); };
      return ch(c >> 16 & 0xFF, scale >> 16 & 0xFF) << 16 | ch(c >> 8 & 0xFF, scale >> 8 & 0xFF) << 8 | ch(c & 0xFF, scale & 0xFF);
    }

    struct RVertex { double x, y; double p[4]; };   // p: 1/z, u/z, v/z, bri/z

    /*
     * The spans of a polygon, each pixel sampled at its centre: on each scan line,
     * the values where it crosses the left and right edges (linear along each
     * edge), then linear between them, as System 23 (see DrawPolygon in
     * NamcoSystem23Poly.cpp). A quad bent in space can cross itself on the screen;
     * it's filled from the leftmost edge to the rightmost.
     * span(y, startx, stopx, param, dpdx)
     */
    template <typename Span>
    void ScanConvert(const RVertex *v, int n, int clipLeft, int clipRight, int clipTop, int clipBottom, Span &&span)
    {
      double top = v[0].y;
      double bottom = v[0].y;
      for (int i = 1; i < n; i++)
      {
        top = std::min(top, v[i].y);
        bottom = std::max(bottom, v[i].y);
      }

      const int yStart = std::max(RoundCoordinate(top), clipTop);
      const int yEnd = std::min(RoundCoordinate(bottom), clipBottom + 1);
      for (int y = yStart; y < yEnd; y++)
      {
        const double centre = double(y) + 0.5;
        double left = 1e30;
        double right = -1e30;
        double leftParam[4] = {};
        double rightParam[4] = {};
        for (int i = 0; i < n; i++)
        {
          const RVertex &a = v[i];
          const RVertex &b = v[i == n - 1 ? 0 : i + 1];
          if ((a.y <= centre) == (b.y <= centre))
            continue;

          const double t = (centre - a.y) / (b.y - a.y);
          const double x = a.x + t * (b.x - a.x);
          if (x < left)
          {
            left = x;
            for (int p = 0; p < 4; p++)
              leftParam[p] = a.p[p] + t * (b.p[p] - a.p[p]);
          }
          if (x > right)
          {
            right = x;
            for (int p = 0; p < 4; p++)
              rightParam[p] = a.p[p] + t * (b.p[p] - a.p[p]);
          }
        }
        if (!(right > left))
          continue;

        const int startx = std::max(RoundCoordinate(left), clipLeft);
        const int stopx = std::min(RoundCoordinate(right), clipRight + 1);
        if (startx >= stopx)
          continue;

        double param[4];
        double dpdx[4];
        for (int p = 0; p < 4; p++)
        {
          dpdx[p] = (rightParam[p] - leftParam[p]) / (right - left);
          param[p] = leftParam[p] + (double(startx) + 0.5 - left) * dpdx[p];
        }
        span(y, startx, stopx, param, dpdx);
      }
    }
  }

  void CPolygons::Attach(const Memory &memory)
  {
    m_mem = memory;
    Identity(m_viewMatrix);

    // the texture tilemap and its attributes (MAME's init_tables)
    m_tilemap.resize(0x100000);
    m_tileAttr.resize(0x100000);
    for (size_t i = 0; i < 0x80000; i++)
    {
      const uint8_t packed = m_mem.textilemap[0x200000 + i];
      m_tileAttr[i * 2 + 0] = packed >> 4;
      m_tileAttr[i * 2 + 1] = packed & 0xF;
    }
    for (size_t i = 0; i < 0x100000; i++)
    {
      uint16_t tile = uint16_t(m_mem.textilemap[i * 2] | m_mem.textilemap[i * 2 + 1] << 8);
      if (m_mem.remapTiles && !BIT(m_tileAttr[i], 0))
        tile = (tile & 0x3FFF) | 0x8000;
      m_tilemap[i] = tile;
    }
    m_tileCombined.resize(0x100000);
    for (size_t i = 0; i < 0x100000; i++)
      m_tileCombined[i] = m_tilemap[i] | uint32_t(m_tileAttr[i]) << 16;

    // attribute, y, x to the pixel in the tile: bit 2 flips x, bit 1 flips y, bit 3 swaps them
    for (int attr = 0; attr < 16; attr++)
      for (int y = 0; y < 16; y++)
        for (int x = 0; x < 16; x++)
        {
          int ix = x, iy = y;
          if (BIT(attr, 2))
            ix = 15 - ix;
          if (BIT(attr, 1))
            iy = 15 - iy;
          if (BIT(attr, 3))
            std::swap(ix, iy);
          m_ayxToPixel[attr << 8 | y << 4 | x] = uint8_t(iy << 4 | ix);
        }
  }


  /****************************************************************************
   The master's direct quads (draw_direct_poly)
  ****************************************************************************/

  void CPolygons::AddDirect(const uint16_t *src)
  {
    // header: priority (lo, hi), PAL/CMODE/BN, ZC and table; then per vertex
    // u, v, sx, sy, BRI/z exponent, z mantissa
    if (m_mem.super && !BIT(m_mem.mixer[0x1F], 0))   // (Super 22: the polygons off)
      return;
    Quad q = {};
    q.sprite = -1;
    q.zsort = uint32_t(src[1] & 0xFFF) << 12 | (src[0] & 0xFFF);
    q.seq = m_seq++;
    if (m_mem.super)
    {
      q.cmode = (src[2] & 0x00F0) >> 4;
      q.textureBank = src[2] & 0x000F;
    }
    else
    {
      q.cmode = (src[0 + 4] & 0xF000) >> 12;
      q.textureBank = (src[1 + 4] & 0xF000) >> 12;
    }
    q.color = (src[2] & 0xFF00) >> 8;
    q.czValue = src[3] >> 2 & 0x1FFF;
    q.czType = src[3] & 3;
    q.czAdjust = 0;
    q.objectFlags = 0;
    src += 4;
    for (int i = 0; i < 4; i++)
    {
      Vertex p;
      if (m_mem.super)
      {
        p.u = src[0] >> 4;
        p.v = src[1] >> 4;
      }
      else
      {
        p.u = src[0] & 0x0FFF;
        p.v = src[1] & 0x0FFF;
      }
      const int mantissa = src[5];
      int exponent = src[4] & 0x3F;
      if (mantissa)
      {
        p.z = float(mantissa);
        while (exponent < 0x2E)
        {
          p.z /= 2.0f;
          exponent++;
        }
      }
      else
        p.z = float(0x10000);
      p.x = float(int16_t(src[2]));
      p.y = float(-int16_t(src[3]));
      p.bri = src[4] >> 8;
      if (i == 0)
      {
        q.base[0] = float(p.u) + 0.5f;
        q.base[1] = float(p.v) + 0.5f;
        q.base[2] = float(p.bri) + 0.5f;
      }

      // (on the screen already, and z is 1/z)
      const float ooz = p.z != 0.0f ? p.z : 1.0e-20f;
      ScreenCorner &corner = q.corner[i];
      corner.x = 320.0f + p.x;
      corner.y = 240.0f - p.y;
      corner.p[0] = ooz;
      corner.p[1] = (float(p.u) + 0.5f - q.base[0]) * ooz;
      corner.p[2] = (float(p.v) + 0.5f - q.base[1]) * ooz;
      corner.p[3] = (float(p.bri) + 0.5f - q.base[2]) * ooz;
      src += 6;
    }
    q.corners = 4;
    q.vx = 0;
    q.vy = 0;
    q.vu = -240;
    q.vd = -240;
    q.vl = -320;
    q.vr = -320;
    m_scene.push_back(q);
  }


  /****************************************************************************
   The slave DSP (simulate_slavedsp)
  ****************************************************************************/

  void CPolygons::ApplyReflection(float m[4][4]) const
  {
    if (!m_reflection)
      return;
    float r[4][4];
    Identity(r);
    if (BIT(unsigned(m_reflection), 4))
      r[0][0] = -1.0f;
    if (BIT(unsigned(m_reflection), 5))
      r[1][1] = -1.0f;
    Multiply(m, r);
  }

  void CPolygons::RegisterNormals(int addr, float m[4][4])
  {
    for (int i = 0; i < 4; i++)
    {
      float nx = DSPFixed(m_mem.pointRead(addr + i * 3 + 0));
      float ny = DSPFixed(m_mem.pointRead(addr + i * 3 + 1));
      float nz = DSPFixed(m_mem.pointRead(addr + i * 3 + 2));
      TransformNormal(&nx, &ny, &nz, m);
      float cx = m_cameraLX, cy = m_cameraLY, cz = m_cameraLZ;
      TransformNormal(&cx, &cy, &cz, m_viewMatrix);
      float dot = nx * cx + ny * cy + nz * cz;
      if (dot < 0.0f)
        dot = 0.0f;
      const uint8_t value = uint8_t(int(m_cameraAmbient + m_litSurfaceIntensity * dot));
      if (m_litSurfaceCount < sizeof(m_litSurfaceInfo))   // (MAME doesn't check)
        m_litSurfaceInfo[m_litSurfaceCount] = value;
      m_litSurfaceCount++;
    }
  }

  /*
   * Clips a quad (v: in view space) to the viewport's window, corner by corner
   * against one plane at a time, as System 23. The render chips sort by what's
   * left and draw it. Returns the number of corners, 0 if there's nothing.
   */
  int CPolygons::ClipToWindow(const Vertex (&v)[4], int wideExtension, ClippedCorner *out) const
  {
    // The window's distances from the point the viewport looks at. Its sides on
    // the screen's own edges can go further out, for wide screen
    double left = -m_cameraVL;
    double right = -m_cameraVR;
    if (320 + m_cameraVX + m_cameraVL <= 0)
      left += wideExtension;
    if (320 + m_cameraVX - m_cameraVR >= SCREEN_WIDTH)
      right += wideExtension;

    // The near plane, which only keeps the corners off the eye, and the window's
    // sides, planes through the eye: a x + b y + c z >= d
    const double zoom = m_cameraZoom;
    const double planes[5][4] =
    {
      { 0.0, 0.0, 1.0, 0.00001 },
      { zoom, 0.0, left, 0.0 },
      { -zoom, 0.0, right, 0.0 },
      { 0.0, -zoom, double(-m_cameraVU), 0.0 },
      { 0.0, zoom, double(-m_cameraVD), 0.0 }
    };

    ClippedCorner buffer[2][MAX_CORNERS + 1];
    int count = 4;
    for (int i = 0; i < 4; i++)
      buffer[0][i] = { v[i].x, v[i].y, v[i].z, double(v[i].u & 0xFFF) + 0.5, double(v[i].v & 0xFFF) + 0.5, double(v[i].bri) + 0.5 };

    int current = 0;
    for (const auto &plane : planes)
    {
      const ClippedCorner *from = buffer[current];
      ClippedCorner *to = buffer[current ^ 1];
      auto distance = [&plane](const ClippedCorner &c) { return plane[0] * c.x + plane[1] * c.y + plane[2] * c.z - plane[3]; };

      int kept = 0;
      for (int i = 0; i < count && kept < MAX_CORNERS; i++)
      {
        const ClippedCorner &a = from[i];
        const ClippedCorner &b = from[(i + 1) % count];
        const double da = distance(a);
        const double db = distance(b);

        if (da >= 0.0)
          to[kept++] = a;
        if ((da >= 0.0) != (db >= 0.0))
        {
          const double t = da / (da - db);
          to[kept++] =
          {
            a.x + t * (b.x - a.x),
            a.y + t * (b.y - a.y),
            a.z + t * (b.z - a.z),
            a.u + t * (b.u - a.u),
            a.v + t * (b.v - a.v),
            a.bri + t * (b.bri - a.bri)
          };
        }
      }

      count = std::min<int>(kept, MAX_CORNERS);
      current ^= 1;
      if (count < 3)
        return 0;
    }

    std::copy(buffer[current], buffer[current] + count, out);
    return count;
  }

  void CPolygons::BlitSingleQuad(uint32_t color, uint32_t addr, float m[4][4], int polyshift, int flags, int packetFormat)
  {
    // flags: bit 5 = backface culling, bits 8-9 = the representative z, bits 10-11 = the depth cueing table
    // color: bits 16-23 = flat shading, bit 15 = fog, bits 8-14 = palette
    Vertex v[4];
    for (int i = 0; i < 4; i++)
    {
      v[i].x = float(m_mem.pointRead(0x8 + i * 3 + addr));
      v[i].y = float(m_mem.pointRead(0x9 + i * 3 + addr));
      v[i].z = float(m_mem.pointRead(0xA + i * 3 + addr));
      TransformPoint(&v[i].x, &v[i].y, &v[i].z, m);
    }

    float zmax = 0.0f;
    for (int i = 0; i < 4; i++)
    {
      if (i == 0 || v[i].z > zmax) zmax = v[i].z;
    }
    if (zmax < 0.0f)   // (all behind the camera)
      return;

    // one-sided: backface culling
    if (BIT(unsigned(flags), 5))
    {
      const float c1 =
        (v[2].x * ((v[0].z * v[1].y) - (v[0].y * v[1].z))) +
        (v[2].y * ((v[0].x * v[1].z) - (v[0].z * v[1].x))) +
        (v[2].z * ((v[0].y * v[1].x) - (v[0].x * v[1].y)));
      const float c2 =
        (v[0].x * ((v[2].z * v[3].y) - (v[2].y * v[3].z))) +
        (v[0].y * ((v[2].x * v[3].z) - (v[2].z * v[3].x))) +
        (v[0].z * ((v[2].y * v[3].x) - (v[2].x * v[3].y)));
      if ((m_cullFlip && c1 <= 0.0f && c2 <= 0.0f) || (!m_cullFlip && c1 >= 0.0f && c2 >= 0.0f))
        return;
    }

    // the texture coordinates
    for (int i = 0; i < 4; i++)
    {
      v[i].u = m_mem.pointRead(0 + i * 2 + addr);
      v[i].v = m_mem.pointRead(1 + i * 2 + addr);
    }

    // brightness
    auto litInfo = [this](unsigned index) -> int { return index < sizeof(m_litSurfaceInfo) ? m_litSurfaceInfo[index] : 0; };
    if (m_litSurfaceCount > 0)
    {
      if (m_litSurfaceGouraud)
      {
        int index = int(m_litSurfaceTriangles ? (m_litSurfaceIndex >> 1) : m_litSurfaceIndex);
        const int normalIndex[4] = { 0, m_litSurfaceWidth, m_litSurfaceWidth + 1, 1 };
        index = index / (m_litSurfaceWidth - 1) + index;
        for (int i = 0; i < 4; i++)
          v[i].bri = litInfo(unsigned(index + normalIndex[i]));
        if (m_litSurfaceTriangles)
        {
          if (m_litSurfaceIndex & 1)
            v[0].bri = v[1].bri;
          else
            v[2].bri = v[3].bri;
        }
      }
      else
      {
        for (int i = 0; i < 4; i++)
          v[i].bri = litInfo(m_litSurfaceIndex);
      }
    }
    else if (packetFormat & 0x40)
    {
      for (int i = 0; i < 4; i++)
        v[i].bri = m_mem.pointRead(i + addr) >> 16 & 0xFF;
    }
    else
    {
      for (int i = 0; i < 4; i++)
        v[i].bri = color >> 16 & 0xFF;
    }

    /*
     * The depth to sort by, as on System 23 (see SortDepth in
     * NamcoSystem23Poly.cpp): the nearest or farthest of what is in the window, or
     * the middle as the screen sees it, whose 1/z is halfway between theirs.
     * MAME takes the corners before the window cuts them, and the plain average.
     *
     * Checked with captures from boards, by the pixels where the two differ. In
     * attract, frames that this fits better and worse: Time Crisis 329 and 8,
     * Ridge Racer 45 and 2, Ridge Racer 2 83 and 1, Rave Racer 72 and 5. Some of
     * what it puts right: the foot of Ridge Racer's orange booth, which sand
     * covered; the rock under Ridge Racer 2's bridge; Time Crisis's tower, whose
     * near corner hides a fireball. With the window but the average, the fireball
     * covers the corner. (The board's 3D is 3 frames behind its sprites, which
     * isn't emulated: another fireball there passes the corner that much later.)
     *
     * Bit 4 of the viewport's priority word halves the depth, but not the shifts
     * below, and makes the middle the plain average. The slave DSP passes it on to
     * the render chips as bit 6 of the viewport packet's word 5 (see StateSet in
     * NamcoSystem23Poly.cpp). Only Air Combat 22 sets it: in its attract, as the
     * plane takes off, the airfield's dark ground (middle 46285, shift 1000) lies
     * over the pale floor of the base (farthest 9008, shift 20000), as in the
     * footage on its laserdisc. With the whole depth the floor covers the ground.
     * The average is from Rapid River, on System 22.5; it looks the same here.
     */
    ClippedCorner visible[MAX_CORNERS];
    int corners = ClipToWindow(v, 0, visible);
    const bool inWindow = corners != 0;
    if (!inWindow && m_wideExtension > 0)
      corners = ClipToWindow(v, m_wideExtension, visible);   // only there with wide screen: it sorts by that
    if (corners == 0)
      return;

    float nearZ = float(visible[0].z);
    float farZ = nearZ;
    for (int i = 1; i < corners; i++)
    {
      nearZ = std::min(nearZ, float(visible[i].z));
      farZ = std::max(farZ, float(visible[i].z));
    }

    // wide screen draws more of it, but it sorts by the board's window
    if (inWindow && m_wideExtension > 0)
      corners = ClipToWindow(v, m_wideExtension, visible);

    const bool halfDepth = BIT(unsigned(m_absolutePriority), 4);
    float depth;
    switch (flags & 0x300)
    {
    case 0x000: depth = nearZ; break;
    case 0x100: depth = farZ; break;
    default:    depth = halfDepth ? (nearZ + farZ) / 2.0f : 2.0f * nearZ * farZ / (nearZ + farZ); break;
    }
    if (halfDepth)
      depth /= 2.0f;

    int zsort = int(std::min(depth, float(0x1FFFFF)) + 0.5f);
    int absolutePriority = m_absolutePriority & 7;

    // the shifts: bit 21 = a fixed z; else bits 18-20 add to the priority, 0-17 to z
    if (polyshift & 0x200000)
      zsort = polyshift & 0x1FFFFF;
    else
    {
      zsort += Signed18(polyshift);
      absolutePriority += (polyshift & 0x1C0000) >> 18;
    }
    if (m_objectShift & 0x200000)
      zsort = m_objectShift & 0x1FFFFF;
    else
    {
      zsort += Signed18(m_objectShift);
      absolutePriority += (m_objectShift & 0x1C0000) >> 18;
    }
    zsort = std::clamp(zsort, 0, 0x1FFFFF);
    absolutePriority &= 7;
    zsort |= absolutePriority << 21;

    // The fog's depth: the farthest corner, without the shifts. Halved too in
    // half depth mode, which lets a game draw twice as far as 21 bits of depth
    // reach: Air Combat 22's land goes out to 4.13 million, and its fog is full at
    // 1.31 million. (Worked out from that, not measured on a board. With the
    // whole depth two thirds of the view is solid fog, which the footage on the
    // game's laserdisc doesn't have.)
    if (halfDepth)
      zmax /= 2.0f;
    zmax = std::clamp(zmax, 0.0f, float(0x1FFFFF));
    const int czValue = int(zmax + 0.5f);

    Quad q = {};
    q.sprite = -1;
    q.zsort = uint32_t(zsort);
    q.seq = m_seq++;
    q.cmode = v[0].u >> 12 & 0xF;
    q.textureBank = v[0].v >> 12 & 0xF;
    q.color = color >> 8 & 0xFF;
    q.czValue = czValue >> 8;
    q.czType = flags >> 10 & 3;
    q.czAdjust = m_czAdjust;
    q.objectFlags = m_objectFlags;
    q.corners = corners;
    q.base[0] = float(v[0].u & 0xFFF) + 0.5f;
    q.base[1] = float(v[0].v & 0xFFF) + 0.5f;
    q.base[2] = float(v[0].bri) + 0.5f;
    for (int i = 0; i < corners; i++)
    {
      const ClippedCorner &from = visible[i];
      const double ooz = 1.0 / from.z;
      ScreenCorner &corner = q.corner[i];
      corner.x = float(320 + m_cameraVX + from.x * m_cameraZoom * ooz);
      corner.y = float(240 + m_cameraVY - from.y * m_cameraZoom * ooz);
      corner.p[0] = float(ooz);
      corner.p[1] = float((from.u - q.base[0]) * ooz);
      corner.p[2] = float((from.v - q.base[1]) * ooz);
      corner.p[3] = float((from.bri - q.base[2]) * ooz);
    }
    q.vx = m_cameraVX;
    q.vy = m_cameraVY;
    q.vu = m_cameraVU;
    q.vd = m_cameraVD;
    q.vl = m_cameraVL;
    q.vr = m_cameraVR;
    m_scene.push_back(q);
  }

  void CPolygons::BlitQuads(int addr, int len, float m[4][4])
  {
    const int finish = addr + len;
    while (addr < finish)
    {
      const int packetLength = m_mem.pointRead(addr++);
      const int packetFormat = m_mem.pointRead(addr + 0);
      switch (packetLength)
      {
      case 0x17:  // opcode, flags, color, the quad
        BlitSingleQuad(uint32_t(m_mem.pointRead(addr + 2)), addr + 3, m, 0, m_mem.pointRead(addr + 1), packetFormat);
        m_litSurfaceIndex++;
        break;
      case 0x18:  // opcode, flags, color, depth bias, the quad
        BlitSingleQuad(uint32_t(m_mem.pointRead(addr + 2)), addr + 4, m, m_mem.pointRead(addr + 3), m_mem.pointRead(addr + 1), packetFormat);
        m_litSurfaceIndex++;
        break;
      case 0x10:  // vertex lighting: mode and mesh width, normals, light intensity, 4 normals
        m_litSurfaceCount = 0;
        m_litSurfaceIndex = 0;
        m_litSurfaceGouraud = (m_mem.pointRead(addr + 1) & 3) > 0;
        m_litSurfaceWidth = ((m_mem.pointRead(addr + 1) >> 16) & 0xF) + 1;
        m_litSurfaceTriangles = ((m_mem.pointRead(addr + 1) >> 20) & 1) > 0;
        m_litSurfaceIntensity = ((m_mem.pointRead(addr + 3) & 0xFFFF) * m_cameraPower) >> 15;
        RegisterNormals(addr + 4, m);
        break;
      case 0x0D:  // more normals
        RegisterNormals(addr + 1, m);
        break;
      default:
        DebugLog("Namco System 22: unknown quad packet length %X at %06X (format %X)\n", packetLength, addr - 1, packetFormat);
        return;
      }
      addr += packetLength;
      if ((packetFormat & 0x800000) && addr != finish)
      {
        DebugLog("Namco System 22: quad packets end early at %06X\n", addr);
        return;
      }
    }
  }

  void CPolygons::BlitPolyObject(int code, float m[4][4])
  {
    int listAddr = m_mem.pointRead(uint32_t(code));
    m_litSurfaceCount = 0;
    m_litSurfaceIndex = 0;
    for (;;)
    {
      int objectAddr = m_mem.pointRead(uint32_t(listAddr++));
      if (objectAddr < 0)
      {
        if (objectAddr == -1)   // (FFFFFF: the end of the list)
          break;
        objectAddr &= 0x00FFFFFF;
      }
      const uint32_t chunkLength = uint32_t(m_mem.pointRead(uint32_t(objectAddr++)));
      if (chunkLength > 0x100)
      {
        DebugLog("Namco System 22: bad object chunk length %X at %06X\n", chunkLength, objectAddr - 1);
        break;
      }
      BlitQuads(objectAddr, int(chunkLength), m);
    }
    m_objectFlags &= ~2;   // (only for one object)
  }

  void CPolygons::HandleViewport(const int32_t *src)
  {
    m_cameraAmbient = src[0x1] >> 16 & 0xFFFF;
    m_cameraPower = src[0x1] & 0xFFFF;
    m_cameraLX = DSPFixed(src[0x2]);
    m_cameraLY = DSPFixed(src[0x3]);
    m_cameraLZ = DSPFixed(src[0x4]);
    m_absolutePriority = src[0x3] >> 16 & 0xFFFF;
    m_cameraVX = Signed12(src[0x5] >> 16);
    m_cameraVY = Signed12(src[0x5] & 0xFFFF);
    m_cameraZoom = DSPFloat(uint32_t(src[0x6]));
    m_cameraVR = int(DSPFloat(uint32_t(src[0x7])) * m_cameraZoom - 0.5f);
    m_cameraVL = int(DSPFloat(uint32_t(src[0x8])) * m_cameraZoom - 0.5f);
    m_cameraVU = int(DSPFloat(uint32_t(src[0x9])) * m_cameraZoom - 0.5f);
    m_cameraVD = int(DSPFloat(uint32_t(src[0xA])) * m_cameraZoom - 0.5f);
    m_reflection = src[0x2] >> 16 & 0x30;
    m_cullFlip = m_reflection == 0x10 || m_reflection == 0x20;
    if (BIT(unsigned(m_reflection), 4))
      std::swap(m_cameraVL, m_cameraVR);
    if (BIT(unsigned(m_reflection), 5))
      std::swap(m_cameraVU, m_cameraVD);
    m_viewMatrix[0][0] = DSPFixed(src[0x0C]);
    m_viewMatrix[1][0] = DSPFixed(src[0x0D]);
    m_viewMatrix[2][0] = DSPFixed(src[0x0E]);
    m_viewMatrix[0][1] = DSPFixed(src[0x0F]);
    m_viewMatrix[1][1] = DSPFixed(src[0x10]);
    m_viewMatrix[2][1] = DSPFixed(src[0x11]);
    m_viewMatrix[0][2] = DSPFixed(src[0x12]);
    m_viewMatrix[1][2] = DSPFixed(src[0x13]);
    m_viewMatrix[2][2] = DSPFixed(src[0x14]);
    ApplyReflection(m_viewMatrix);
    m_czAdjust = 0;
    m_objectShift = 0;
    m_objectFlags = 0;
  }

  void CPolygons::HandlePrimitive(const int32_t *src, int code)
  {
    // 5: a primitive in point RAM; 45 and up: in point ROM
    if (code == 0x5 || code >= 0x45)
    {
      float m[4][4];
      Identity(m);
      m[0][0] = DSPFixed(src[0x1]);
      m[1][0] = DSPFixed(src[0x2]);
      m[2][0] = DSPFixed(src[0x3]);
      m[0][1] = DSPFixed(src[0x4]);
      m[1][1] = DSPFixed(src[0x5]);
      m[2][1] = DSPFixed(src[0x6]);
      m[0][2] = DSPFixed(src[0x7]);
      m[1][2] = DSPFixed(src[0x8]);
      m[2][2] = DSPFixed(src[0x9]);
      m[3][0] = float(Signed24(src[0xA]));
      m[3][1] = float(Signed24(src[0xB]));
      m[3][2] = float(Signed24(src[0xC]));
      Multiply(m, m_viewMatrix);
      BlitPolyObject(code, m);
    }
    else if (code != 0 && code != 2)
      DebugLog("Namco System 22: unknown primitive code %X\n", code);
  }

  void CPolygons::HandleViewTransform(const int32_t *src)
  {
    m_viewMatrix[0][0] = DSPFixed(src[1]);
    m_viewMatrix[1][0] = DSPFixed(src[2]);
    m_viewMatrix[2][0] = DSPFixed(src[3]);
    m_viewMatrix[0][1] = DSPFixed(src[4]);
    m_viewMatrix[1][1] = DSPFixed(src[5]);
    m_viewMatrix[2][1] = DSPFixed(src[6]);
    m_viewMatrix[0][2] = DSPFixed(src[7]);
    m_viewMatrix[1][2] = DSPFixed(src[8]);
    m_viewMatrix[2][2] = DSPFixed(src[9]);
    ApplyReflection(m_viewMatrix);
  }

  void CPolygons::HandleRenderOptions(const int32_t *src)
  {
    m_czAdjust = src[1] & 0xFFFFFF;
    m_objectShift = src[2] & 0xFFFFFF;
    m_objectFlags = src[3] >> 21 & 7;
  }

  void CPolygons::SimulateSlave()
  {
    const int32_t *ram = reinterpret_cast<const int32_t *>(m_mem.polygonRAM);
    int index = m_mem.super ? 0x304 : 0x300 - 1;   // (Super 22: after FFFE 0400)
    for (;;)
    {
      const uint16_t code = uint16_t(ram[index & 0x7FFF]);
      const uint16_t len = uint16_t(ram[(index + 1) & 0x7FFF]);
      index += 2;
      // Alpine Racer 2's title screen: PDP commands (run by the PDP as the list was
      // built) in the list; skipped (MAME's hack)
      if (m_mem.alpineRacer2 && code == 0xFFF8)
      {
        index += 0x56;
        continue;
      }
      if (index + len >= 0x7FFF)
      {
        DebugLog("Namco System 22: display list overflow (len %X code %X at %X)\n", len, code, index);
        return;
      }
      const int32_t *src = &ram[index];
      switch (len)
      {
      case 0x15: HandleViewport(src); break;
      case 0x10: HandleRenderOptions(src); break;
      case 0x0A: HandleViewTransform(src); break;
      case 0x0D: HandlePrimitive(src, code); break;
      default:
        DebugLog("Namco System 22: unknown display list entry (len %X code %X at %X)\n", len, code, index);
        return;
      }
      // then FFFF (goto) and the next entry
      const int next = ram[(index + len + 1) & 0x7FFF] & 0x7FFF;
      if (next != index + len + 1 + 1)
      {
        if (next != index + len)   // (normally a "goto self")
          DebugLog("Namco System 22: display list ends unexpectedly at %X (next %X)\n", index + len, next);
        return;
      }
      if (next == 0x7FFF)
        return;
      index = next;
    }
  }


  /****************************************************************************
   The render device (poly3d_drawquad, renderscanline_poly)
  ****************************************************************************/

  CPolygons::QuadState CPolygons::GetQuadState(const Quad &q, const SuperMixer *mix) const
  {
    QuadState st;
    st.cx = 320 + q.vx;
    st.cy = 240 + q.vy;
    st.clipLeft = std::max(0, st.cx + q.vl);
    st.clipRight = std::min(SCREEN_WIDTH - 1, st.cx - q.vr - 1);
    st.clipTop = std::max(0, st.cy + q.vu);
    st.clipBottom = std::min(SCREEN_HEIGHT - 1, st.cy - q.vd - 1);

    int pens = (q.color & 0x7F) << 8;
    int cmode = q.cmode;
    st.shade = true;
    st.texture = true;
    int fogFactor = 0;
    st.fogColor = 0;
    st.prioverchar = (q.cmode & 7) == 1 ? 1 : 0;

    if (m_mem.super && mix)
    {
      st.prioverchar |= 2;
      if (BIT(unsigned(mix->flags), 0))   // the global fade
      {
        st.invFade = 0xFF - mix->fadeFactor;
        st.fadeColor = mix->fade;
      }
      st.polyFade = mix->polyFadeEnabled;
      st.polyColor = mix->polyFade;
      st.invAlpha = 0xFF - mix->alphaFactor;
      st.alphaEnabled = (q.color & 0x7F) != mix->alphaColor;
      st.alphaPen = mix->alphaPen;
      // poly fog: the czram bank of the polygon's type, if on
      if (!BIT(unsigned(q.color), 7))
      {
        const uint16_t *cz = m_mem.czAttr;
        const int bank = cz[6] >> (q.czType * 2) & 3;
        if (cz[4] >> (bank * 4) & 4)
        {
          int16_t delta = int16_t(cz[bank]);
          if (delta < 0)
            delta = int16_t(delta | 0xFF00);
          else
            delta &= 0x00FF;
          st.fogColor = mix->fog;
          fogFactor = std::clamp(int(m_recalcCZ[bank][q.czValue & 0x1FFF]) + delta, 0, 0xFF);
        }
      }
    }
    else if (!BIT(unsigned(q.color), 7))   // poly fog
    {
      const uint8_t *mixer = m_mem.mixer;
      const int czColor = q.czType & mixer[0x84 + q.czType];
      st.fogColor = uint32_t(mixer[0x100 + czColor]) << 16 | uint32_t(mixer[0x180 + czColor]) << 8 | mixer[0x200 + czColor];
      fogFactor = m_mem.czRAM[(q.czType << 13 | q.czValue) & 0x7FFF];
    }

    // object flags: no texture, no shading (and maybe more)
    if (q.objectFlags)
    {
      st.texture = false;
      cmode = 0;
      if (q.objectFlags & 6)
      {
        pens = q.czAdjust & 0x7FFF;   // (an absolute pen)
        st.shade = false;
      }
      else
        pens += (q.czAdjust >> 16 & 0x7F) & (q.color | 0x1F);   // (unknown masking)
    }
    if (BIT(unsigned(q.czAdjust), 23))
      fogFactor = 0;   // (and no spot light)
    st.spotLight = m_mem.super && mix && !BIT(unsigned(q.czAdjust), 23);

    st.penMask = 0xFF;
    st.penShift = 0;
    if (cmode & 4)
    {
      pens += 0xEC + ((cmode & 8) << 1);
      st.penMask = 0x03;
      st.penShift = 2 * (~cmode & 3);
    }
    else if (cmode & 2)
    {
      pens += 0xE0 + ((cmode & 8) << 1);
      st.penMask = 0x0F;
      st.penShift = 4 * (~cmode & 1);
    }
    st.penBase = pens;
    st.invFog = 0xFF - fogFactor;
    st.bank = q.textureBank * 0x1000;
    return st;
  }

  void CPolygons::DrawQuad(const Quad &q, uint32_t *image, uint8_t *pri, const SuperMixer *mix, const uint8_t *spotLight)
  {
    const QuadState st = GetQuadState(q, mix);
    const int clipLeft = st.clipLeft, clipRight = st.clipRight, clipTop = st.clipTop, clipBottom = st.clipBottom;
    if (clipLeft > clipRight || clipTop > clipBottom)
      return;

    RVertex corners[MAX_CORNERS] = {};
    for (int i = 0; i < q.corners; i++)
    {
      const ScreenCorner &corner = q.corner[i];
      corners[i].x = corner.x;
      corners[i].y = corner.y;
      for (int k = 0; k < 4; k++)
        corners[i].p[k] = corner.p[k];
    }

    const uint32_t *pens = m_pens;
    const int penBase = st.penBase, penShift = st.penShift, penMask = st.penMask;
    const bool textureEnabled = st.texture, shadeEnabled = st.shade;
    const int invFog = st.invFog;
    const uint32_t fogColor = st.fogColor;
    const int prioverchar = st.prioverchar;
    const int bn = st.bank;
    const uint8_t *ttdata = m_mem.textile;
    const uint16_t *ttmap = m_tilemap.data();
    const uint8_t *ttattr = m_tileAttr.data();

    const bool super = m_mem.super && mix;
    const int invFade = st.invFade, invAlpha = st.invAlpha, alphaPen = st.alphaPen;
    const bool polyFade = st.polyFade, alphaEnabled = st.alphaEnabled;
    const uint32_t fadeColor = st.fadeColor, polyColor = st.polyColor;
    const uint32_t polyDepth = MixerDepth(q.zsort);
    if (!st.spotLight)
      spotLight = nullptr;
    const float uBase = q.base[0];
    const float vBase = q.base[1];
    const float briBase = q.base[2];
    ScanConvert(corners, q.corners, clipLeft, clipRight, clipTop, clipBottom,
      [&](int y, int istartx, int istopx, const double *param, const double *dpdx)
    {
      // renderscanline_poly (Super 22: renderscanline_poly_ss22)
      double z = param[0], u = param[1], vv = param[2], i = param[3];
      uint32_t *dest = &image[size_t(y) * SCREEN_WIDTH];
      uint8_t *prirow = &pri[size_t(y) * SCREEN_WIDTH];
      int pen = 0;
      for (int x = istartx; x < istopx; x++)
      {
        const float ooz = 1.0f / float(z);
        if (textureEnabled)
        {
          const int tx = int(uBase + u * ooz) & 0xFFF;
          const int ty = (int(vBase + vv * ooz) & 0xFFF) | bn;
          const int to = (ty << 4 & 0xFFF00) | (tx >> 4);
          pen = ttdata[(size_t(ttmap[to]) << 8) | m_ayxToPixel[(ttattr[to] << 8) | (ty << 4 & 0xF0) | (tx & 0xF)]];
        }
        uint32_t rgb = pens[(penBase + ((pen >> penShift) & penMask)) & 0x7FFF];
        if (!super)
        {
          // fog, then shading
          if (invFog != 0xFF)
            rgb = Blend(rgb, fogColor, invFog);
          if (shadeEnabled)
            rgb = ScaleClamp(rgb, int(briBase + i * ooz) << 2);
        }
        else
        {
          // shading, fog, the polygon fade, the global fade, alpha
          if (shadeEnabled)
            rgb = ScaleClamp(rgb, int(briBase + i * ooz) << 2);
          if (invFog != 0xFF)
            rgb = Blend(rgb, fogColor, invFog);
          if (spotLight)
            rgb = ScaleClamp(rgb, 0x100 - spotLight[size_t(y) * SCREEN_WIDTH + size_t(x)]);
          if (polyFade)
            rgb = ScaleClampRGB(rgb, polyColor);
          if (invFade != 0xFF)
            rgb = Blend(rgb, fadeColor, invFade);
          if (invAlpha != 0xFF && (alphaEnabled || pen == alphaPen))
            rgb = Blend(rgb, dest[x], invAlpha);
          m_polyDepth[size_t(y) * SCREEN_WIDTH + size_t(x)] = polyDepth;
        }
        dest[x] = rgb;
        prirow[x] = uint8_t((prirow[x] & ~1) | prioverchar);
        u += dpdx[1];
        vv += dpdx[2];
        i += dpdx[3];
        z += dpdx[0];
      }
    });
  }

  // the pens (the palette before gamma)
  void CPolygons::UpdatePens()
  {
    const uint8_t *pal = m_mem.paletteRAM;
    for (int i = 0; i < 0x8000; i++)
      m_pens[i] = uint32_t(pal[i]) << 16 | uint32_t(pal[i + 0x8000]) << 8 | pal[i + 0x10000];
  }

  // back to front: the largest depth first; equal depths, the last added first
  void CPolygons::SortScene()
  {
    std::sort(m_scene.begin(), m_scene.end(), [](const Quad &a, const Quad &b)
    {
      if (a.zsort != b.zsort)
        return a.zsort > b.zsort;
      return a.seq > b.seq;
    });
  }

  void CPolygons::Render(uint32_t *image, uint8_t *pri, const uint8_t *spotLight)
  {
    UpdatePens();
    SortScene();
    if (m_mem.super)
    {
      RecalcCZ();
      const SuperMixer mix = ReadSuperMixer();

      // the polygons, back to front; then the sprite layer, the last in the
      // list first (the first in the list on top: a sprite pixel replaces the
      // one under it, so alpha mixes a sprite only with the polygons); then
      // the two layers mixed per pixel by depth
      const size_t n = size_t(SCREEN_WIDTH) * SCREEN_HEIGHT;
      m_polyDepth.assign(n, 0xFFFFFFFF);
      m_spriteRGB.assign(n, 0);
      m_spriteDepth.assign(n, 0);
      m_spriteAlpha.assign(n, 0xFF);
      m_spritePri.assign(n, 0);
      std::vector<const Quad *> sprites;
      for (const Quad &q: m_scene)
        if (q.sprite >= 0)
          sprites.push_back(&q);
      std::sort(sprites.begin(), sprites.end(), [](const Quad *a, const Quad *b) { return a->sprite > b->sprite; });
      // the sprite layer: all the sprites, the first in the list on top
      for (const Quad *q: sprites)
        DrawSprite(m_sprites[size_t(q->sprite)], mix, MixerDepth(q->zsort));
      // their pixels of one priority class mixed in where nearer than the polygons
      auto mixSprites = [&](int spriteClass)
      {
        for (size_t i = 0; i < n; i++)
        {
          if (!m_spritePri[i] || (m_spritePri[i] & 1) != spriteClass || m_spriteDepth[i] >= m_polyDepth[i])
            continue;
          image[i] = m_spriteAlpha[i] != 0xFF ? Blend(m_spriteRGB[i], image[i], m_spriteAlpha[i]) : m_spriteRGB[i];
          pri[i] = uint8_t((pri[i] & ~1) | (m_spritePri[i] & 3));
        }
      };
      // the polygons and sprites under the text layer, by depth; then the ones
      // over it, by depth among themselves, over all of those (a translucent
      // polygon over the text layer blends with a sprite under it, as the
      // video test's screen #04 on a PCB)
      for (int overText = 0; overText < 2; overText++)
      {
        m_polyDepth.assign(n, 0xFFFFFFFF);
        for (const Quad &q: m_scene)
          if (q.sprite < 0 && ((q.cmode & 7) == 1 ? 1 : 0) == overText)
            DrawQuad(q, image, pri, &mix, spotLight);
        mixSprites(overText);
      }
    }
    else
      for (const Quad &q: m_scene)
        DrawQuad(q, image, pri, nullptr);
    m_scene.clear();
    m_sprites.clear();
    m_seq = 0;
  }


  /****************************************************************************
   Super System 22 (namcos22_v.cpp: update_mixer, recalc_czram, draw_sprites,
   render_sprite, poly3d_drawsprite, renderscanline_sprite)
  ****************************************************************************/

  CPolygons::SuperMixer CPolygons::ReadSuperMixer() const
  {
    const uint8_t *m = m_mem.mixer;
    auto rgb = [m](int at) { return uint32_t(m[at]) << 16 | uint32_t(m[at + 1]) << 8 | m[at + 2]; };
    SuperMixer mix;
    mix.polyFade = rgb(0x00);
    mix.polyFadeEnabled = mix.polyFade != 0xFFFFFF;
    mix.fog = rgb(0x05);
    mix.alphaColor = m[0x0F];
    mix.alphaPen = m[0x10];
    mix.alphaFactor = m[0x11];
    mix.fade = rgb(0x16);
    mix.fadeFactor = m[0x19];
    mix.flags = m[0x1A];
    return mix;
  }

  // The czram banks are compare tables (a depth for each of 256 fog
  // factors): made into lookups by depth, as MAME's
  void CPolygons::RecalcCZ()
  {
    for (int bank = 0; bank < 4; bank++)
    {
      if (!m_mem.czWritten[bank])
        continue;
      const uint16_t *czram = m_mem.czBank[bank];
      uint8_t *table = m_recalcCZ[bank];
      const int reverse = (m_mem.czAttr[4] >> (bank * 4) & 2) ? 0xFF : 0;
      int smallVal = 0x2000, smallOffset = reverse;
      int largeVal = 0, largeOffset = reverse ^ 0xFF;
      int prev = 0;
      for (int i = 0; i < 0x100; i++)
      {
        const int factor = i ^ reverse;
        const int val = std::min<int>(czram[factor], 0x2000);
        const int start = prev, end = val;
        if (i > 0)
        {
          if (start >= end)   // (the compare function doesn't match)
            continue;
          for (int j = start; j < end; j++)
            table[j] = uint8_t(factor);
        }
        if (val < smallVal)
        {
          smallVal = val;
          smallOffset = factor;
        }
        if (val > largeVal)
        {
          largeVal = val;
          largeOffset = factor;
        }
        prev = val;
      }
      for (int j = 0; j < smallVal; j++)
        table[j] = uint8_t(smallOffset);
      for (int j = largeVal; j < 0x2000; j++)
        table[j] = uint8_t(largeOffset);
      m_mem.czWritten[bank] = 0;
    }
  }

  /*
   * The sprite chip (C374). Sprite RAM: 0-F control (0: bit 0 = sprites
   * off, bit 2 = low y resolution; 2: first sprite; 4: last; 6, A: x
   * offsets; C: y offset), 200-23F the clip windows, 800-FFF the link
   * table, 4000- 8 words a sprite. Attribute RAM: 4 words a sprite.
   */
  void CPolygons::AddSprites()
  {
    const bool spritesOn = !BIT(SpriteWord(0), 0);
    const bool yLowRes = !BIT(SpriteWord(0), 2);
    const int deltaX = SpriteWord(3) + SpriteWord(5) + 0x2D;
    const int deltaY = SpriteWord(6) + (0x2A >> (yLowRes ? 1 : 0));
    const int base = SpriteWord(1);
    const int numSprites = (SpriteWord(2) - base) + 1;
    if (!spritesOn || numSprites <= 0 || numSprites >= 0x400)
      return;
    for (int i = 0; i < numSprites; i++)
    {
      const unsigned s = 0x4000 / 2 + unsigned(base + i) * 8;   // (word index)
      const unsigned a = unsigned(base + i) * 4;
      if (s + 7 >= 0x4000 || a + 3 >= 0x500)   // (MAME doesn't check)
        break;
      const uint16_t src[8] = { SpriteWord(s), SpriteWord(s + 1), SpriteWord(s + 2), SpriteWord(s + 3),
                                SpriteWord(s + 4), SpriteWord(s + 5), SpriteWord(s + 6), SpriteWord(s + 7) };
      const uint16_t attr[4] = { AttrWord(a), AttrWord(a + 1), AttrWord(a + 2), AttrWord(a + 3) };
      Sprite sp = {};
      int xpos = src[0] - deltaX;
      int ypos = src[1] - deltaY;
      int sizex = src[2];
      int sizey = src[3];
      sp.flipy = BIT(src[5], 3);
      sp.rows = src[5] & 7;
      sp.linktype = src[4] & 0xFF;
      sp.flipx = BIT(src[5], 7);
      sp.cols = src[5] >> 4 & 7;
      sp.tile = src[6];
      sp.alpha = src[7] >> 8 & 0xFF;
      const uint32_t zcoord = uint32_t(attr[0] & 0xFF) << 16 | attr[1];
      sp.color = attr[2] & 0xFF;
      sp.cz = attr[3] & 0xFF;
      sp.fadeEnabled = BIT(attr[3], 15);
      sp.prioverchar = sp.cz == 0xFE ? 1 : 0;   // (over the text layer)

      // the clip window
      const unsigned clip = src[4] >> 6 & 0x1C;
      sp.cxMin = -deltaX + int16_t(SpriteWord(0x100 | clip));
      sp.cxMax = -deltaX + int16_t(SpriteWord(0x101 | clip));
      sp.cyMin = -deltaY + int16_t(SpriteWord(0x102 | clip));
      sp.cyMax = -deltaY + int16_t(SpriteWord(0x103 | clip));
      if (sp.rows == 0)
        sp.rows = 8;
      if (sp.cols == 0)
        sp.cols = 8;
      if (BIT(src[5], 9))   // right justified
        xpos -= sizex * sp.cols - 1;
      if (BIT(src[5], 8))   // bottom justified
        ypos -= sizey * sp.rows - 1;
      if (sp.flipy)
      {
        ypos += sizey * sp.rows - 1;
        sizey = -sizey;
      }
      if (sp.flipx)
      {
        xpos += sizex * sp.cols - 1;
        sizex = -sizex;
      }
      if (yLowRes)
      {
        sizey *= 2;
        ypos *= 2;
      }
      if (sizex && sizey)
      {
        sp.xpos = xpos;
        sp.ypos = ypos;
        sp.sizex = sizex;
        sp.sizey = sizey;
        Quad q = {};
        q.zsort = zcoord;
        q.seq = m_seq++;
        q.sprite = int(m_sprites.size());
        m_sprites.push_back(sp);
        m_scene.push_back(q);
      }
    }
  }

  void CPolygons::DrawSprite(const Sprite &s, const SuperMixer &mix, uint32_t depth)
  {
    const int clipLeft = std::max(0, s.cxMin), clipRight = std::min(SCREEN_WIDTH - 1, s.cxMax);
    const int clipTop = std::max(0, s.cyMin), clipBottom = std::min(SCREEN_HEIGHT - 1, s.cyMax);
    if (clipLeft > clipRight || clipTop > clipBottom)
      return;
    const int scaleX = s.sizex * 0x10000 / 32, scaleY = s.sizey * 0x10000 / 32;
    const int width = (scaleX * 32 + 0x8000) >> 16;
    const int height = (scaleY * 32 + 0x8000) >> 16;
    if (!width || !height)
      return;
    const uint32_t *pens = &m_pens[(s.color & 0x7F) << 8];

    // the fade, the fog (cz), alpha
    int invFade = 0xFF;
    uint32_t fadeColor = 0;
    if (BIT(unsigned(mix.flags), 1) || s.fadeEnabled)
    {
      invFade = 0xFF - mix.fadeFactor;
      fadeColor = mix.fade;
    }
    int invFog = 0xFF;
    if (!BIT(unsigned(s.color), 7) && s.cz > 0)
      invFog = 0xFF - s.cz;
    const int alphaFactor = 0xFF - s.alpha;
    const bool alphaEnabled = (s.color & 0x7F) != mix.alphaColor;
    const int alphaPen = mix.alphaPen;
    const uint8_t prioverchar = uint8_t(0x80 | 2 | s.prioverchar);   // (0x80: a sprite here)

    int offset = 0;
    for (int row = 0; row < s.rows; row++)
    {
      for (int col = 0; col < s.cols; col++)
      {
        int code = s.tile;
        if (s.linktype == 0xFF)
          code += offset;
        else
          code += SpriteWord(unsigned(0x800 / 2 + offset + s.linktype * 4) & 0x3FFF);
        offset++;
        const uint8_t *source = &m_mem.spriteROM[size_t(unsigned(code) % 0x4000) * 32 * 32];

        // MAME's poly3d_drawsprite: a quad, texel x and y interpolated
        const double sx = s.xpos + col * s.sizex, sy = s.ypos + row * s.sizey;
        RVertex v[4] = {};
        v[0].x = sx;          v[0].y = sy;          v[0].p[0] = 0;  v[0].p[1] = 0;
        v[1].x = sx + width;  v[1].y = sy;          v[1].p[0] = 32; v[1].p[1] = 0;
        v[2].x = sx + width;  v[2].y = sy + height; v[2].p[0] = 32; v[2].p[1] = 32;
        v[3].x = sx;          v[3].y = sy + height; v[3].p[0] = 0;  v[3].p[1] = 32;
        ScanConvert(v, 4, clipLeft, clipRight, clipTop, clipBottom,
          [&](int y, int istartx, int istopx, const double *param, const double *dpdx)
        {
          const int yIndex = std::clamp(int(param[1] - s.flipy), 0, 31);   // (MAME doesn't clamp)
          float xIndex = float(param[0] - s.flipx);
          const float dx = float(dpdx[0]);
          const uint8_t *line = source + yIndex * 32;
          const size_t row = size_t(y) * SCREEN_WIDTH;
          for (int x = istartx; x < istopx; x++)
          {
            const int pen = line[std::clamp(int(xIndex), 0, 31)];
            if (pen != 0xFF)
            {
              uint32_t rgb = pens[pen];
              if (invFog != 0xFF)
                rgb = Blend(rgb, mix.fog, invFog);
              if (invFade != 0xFF)
                rgb = Blend(rgb, fadeColor, invFade);
              const size_t i = row + size_t(x);
              m_spriteRGB[i] = rgb;
              m_spriteAlpha[i] = uint8_t(alphaFactor != 0xFF && (alphaEnabled || pen == alphaPen) ? alphaFactor : 0xFF);
              m_spriteDepth[i] = depth;
              m_spritePri[i] = prioverchar;
            }
            xIndex += dx;
          }
        });
      }
    }
  }

  /*
   * The GPU renderer's polygons: their corners on the screen, for the shader to
   * work out each scan line's span from, and triangles that cover them. The
   * colour set up in data:
   *  [0] pen base (bits 0-14), pen shift (16-19), pen mask (20-27), texture (28), shade (29), over the text (30),
   *      a sprite tile (31)
   *  [1] texture bank * 0x1000 (bits 0-15; a sprite: its tile), 0xFF - fog factor (16-23),
   *      0xFF - alpha factor (24-31; FF: none)
   *  [2] fog colour 0xRRGGBB; Super 22 (24), alpha on for all pens (25), the global fade (26),
   *      the polygon fade (27), a sprite's x flip (28) and y flip (29); not convex (30)
   *  [3] Super 22: the depth the mixer compares (MixerDepth)
   *
   * Super 22's sprites (DrawSprite): a quad for each tile, z = 1, the texel
   * x and y in u and v.
   */
  void CPolygons::AddGPUPolygon(GPUFrame &gpu, GPUVertex &gv, const ScreenCorner *corner, int corners)
  {
    gv.corners[0] = uint32_t(gpu.corners.size() / 8);
    gv.corners[1] = uint32_t(corners);

    // the ways it turns from corner to corner, and the rectangle around it
    bool turnsLeft = false;
    bool turnsRight = false;
    float x0 = corner[0].x;
    float x1 = x0;
    float y0 = corner[0].y;
    float y1 = y0;
    for (int i = 0; i < corners; i++)
    {
      const ScreenCorner &a = corner[i];
      const ScreenCorner &b = corner[(i + 1) % corners];
      const ScreenCorner &c = corner[(i + 2) % corners];
      gpu.corners.insert(gpu.corners.end(), { a.x, a.y, 0.0f, 0.0f, a.p[0], a.p[1], a.p[2], a.p[3] });

      const double turn = (double(b.x) - a.x) * (double(c.y) - b.y) - (double(b.y) - a.y) * (double(c.x) - b.x);
      turnsLeft |= turn < 0.0;
      turnsRight |= turn > 0.0;
      x0 = std::min(x0, a.x);
      x1 = std::max(x1, a.x);
      y0 = std::min(y0, a.y);
      y1 = std::max(y1, a.y);
    }

    auto put = [&](float x, float y)
    {
      gv.x = x;
      gv.y = y;
      gpu.vertices.push_back(gv);
    };

    const uint32_t notConvex = 1u << 30;
    if (turnsLeft && turnsRight)
    {
      // Not convex on the screen (a quad bent in space): the rectangle around
      // it, and the shader leaves out what's beyond the spans
      gv.data[2] |= notConvex;
      put(x0, y0);
      put(x1, y0);
      put(x1, y1);
      put(x0, y0);
      put(x1, y1);
      put(x0, y1);
      return;
    }

    gv.data[2] &= ~notConvex;
    for (int i = 1; i + 1 < corners; i++)
    {
      put(corner[0].x, corner[0].y);
      put(corner[i].x, corner[i].y);
      put(corner[i + 1].x, corner[i + 1].y);
    }
  }

  void CPolygons::AddGPUSprite(GPUFrame &gpu, const Sprite &s, const SuperMixer &mix, uint32_t depth)
  {
    const int clipLeft = std::max(0, s.cxMin), clipRight = std::min(SCREEN_WIDTH - 1, s.cxMax);
    const int clipTop = std::max(0, s.cyMin), clipBottom = std::min(SCREEN_HEIGHT - 1, s.cyMax);
    if (clipLeft > clipRight || clipTop > clipBottom)
      return;
    const int scaleX = s.sizex * 0x10000 / 32, scaleY = s.sizey * 0x10000 / 32;
    const int width = (scaleX * 32 + 0x8000) >> 16;
    const int height = (scaleY * 32 + 0x8000) >> 16;
    if (!width || !height)
      return;
    const bool fadeOn = BIT(unsigned(mix.flags), 1) || s.fadeEnabled;
    const int invFog = !BIT(unsigned(s.color), 7) && s.cz > 0 ? 0xFF - s.cz : 0xFF;
    const int invAlpha = 0xFF - s.alpha;
    const bool alphaEnabled = (s.color & 0x7F) != mix.alphaColor;

    GPUVertex gv;
    gv.clip[0] = WideLeft(clipLeft);
    gv.clip[1] = float(clipTop);
    gv.clip[2] = WideRight(clipRight);
    gv.clip[3] = float(clipBottom);
    gv.data[0] = uint32_t((s.color & 0x7F) << 8) | 0xFFu << 20 | (s.prioverchar ? 1u << 30 : 0) | 1u << 31;
    gv.data[2] = (mix.fog & 0xFFFFFF) | 1u << 24 | (alphaEnabled ? 1u << 25 : 0) | (fadeOn ? 1u << 26 : 0) |
                 (s.flipx ? 1u << 28 : 0) | (s.flipy ? 1u << 29 : 0);
    gv.data[3] = depth;
    gv.base[0] = 0.0f;
    gv.base[1] = 0.0f;
    gv.base[2] = 0.0f;
    int offset = 0;
    for (int row = 0; row < s.rows; row++)
    {
      for (int col = 0; col < s.cols; col++)
      {
        int code = s.tile;
        if (s.linktype == 0xFF)
          code += offset;
        else
          code += SpriteWord(unsigned(0x800 / 2 + offset + s.linktype * 4) & 0x3FFF);
        offset++;
        gv.data[1] = (unsigned(code) % 0x4000) | uint32_t(invFog & 0xFF) << 16 | uint32_t(invAlpha & 0xFF) << 24;
        const float sx = float(s.xpos + col * s.sizex), sy = float(s.ypos + row * s.sizey);
        const float right = sx + float(width);
        const float bottom = sy + float(height);
        const ScreenCorner corner[4] =
        {
          { sx,    sy,     { 1.0f, 0.0f,  0.0f,  0.0f } },
          { right, sy,     { 1.0f, 32.0f, 0.0f,  0.0f } },
          { right, bottom, { 1.0f, 32.0f, 32.0f, 0.0f } },
          { sx,    bottom, { 1.0f, 0.0f,  32.0f, 0.0f } }
        };
        AddGPUPolygon(gpu, gv, corner, 4);
      }
    }
  }

  void CPolygons::BuildGPU(GPUFrame &gpu)
  {
    UpdatePens();
    SortScene();
    gpu.vertices.clear();
    gpu.corners.clear();
    const bool super = m_mem.super;
    SuperMixer mix = {};
    if (super)
    {
      RecalcCZ();
      mix = ReadSuperMixer();
    }
    std::vector<const Quad *> sprites;
    // Super 22: the polygons under the text layer, then the ones over it (as Render()'s)
    gpu.priorityClasses = super;
    for (int overText = 0; overText < (super ? 2 : 1); overText++)
    {
      if (overText)
        gpu.overTextStart = gpu.vertices.size();
      for (const Quad &q: m_scene)
      {
        if (q.sprite >= 0)
        {
          if (!overText)
            sprites.push_back(&q);
          continue;
        }
        if (super && ((q.cmode & 7) == 1 ? 1 : 0) != overText)
          continue;
        const QuadState st = GetQuadState(q, super ? &mix : nullptr);
        if (st.clipLeft > st.clipRight || st.clipTop > st.clipBottom)
          continue;
        GPUVertex gv;
        for (int i = 0; i < 3; i++)
          gv.base[i] = q.base[i];
        gv.clip[0] = WideLeft(st.clipLeft);
        gv.clip[1] = float(st.clipTop);
        gv.clip[2] = WideRight(st.clipRight);
        gv.clip[3] = float(st.clipBottom);
        gv.data[0] = uint32_t(st.penBase & 0x7FFF) | uint32_t(st.penShift) << 16 | uint32_t(st.penMask) << 20 |
                     (st.texture ? 1u << 28 : 0) | (st.shade ? 1u << 29 : 0) | ((st.prioverchar & 1) ? 1u << 30 : 0);
        gv.data[1] = uint32_t(st.bank & 0xFFFF) | uint32_t(st.invFog & 0xFF) << 16 | uint32_t(st.invAlpha & 0xFF) << 24;
        gv.data[2] = st.fogColor & 0xFFFFFF;
        if (super)
          gv.data[2] |= 1u << 24 | (st.alphaEnabled ? 1u << 25 : 0) | (st.invFade != 0xFF ? 1u << 26 : 0) | (st.polyFade ? 1u << 27 : 0) |
                        (st.spotLight ? 1u << 28 : 0);
        gv.data[3] = super ? MixerDepth(q.zsort) : 0;
        AddGPUPolygon(gpu, gv, q.corner, q.corners);
      }
    }
    // the sprite layer, as Render()'s
    gpu.spriteStart = gpu.vertices.size();
    if (!super)
      gpu.overTextStart = gpu.spriteStart;
    std::sort(sprites.begin(), sprites.end(), [](const Quad *a, const Quad *b) { return a->sprite > b->sprite; });
    for (const Quad *q: sprites)
      AddGPUSprite(gpu, m_sprites[size_t(q->sprite)], mix, MixerDepth(q->zsort));
    gpu.pens = m_pens;
    gpu.textile = m_mem.textile;
    gpu.tilemap = m_tileCombined.data();
    if (super)
    {
      gpu.spriteROM = m_mem.spriteROM;
      gpu.invFade = 0xFF - mix.fadeFactor;
      gpu.fadeColor = mix.fade;
      gpu.polyFade = mix.polyFade;
      gpu.alphaPen = mix.alphaPen;
    }
    m_scene.clear();
    m_sprites.clear();
    m_seq = 0;
  }
}
