/**
 ** Supermodel
 ** A Sega Model 3 Arcade Emulator.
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
 * NamcoTextureDump.h
 *
 * Writes the textures of Namco Systems 22 and 23 as BMP files (the
 * DumpTextures option).
 */

#ifndef INCLUDED_NAMCOTEXTUREDUMP_H
#define INCLUDED_NAMCOTEXTUREDUMP_H

#include "Util/BMPFile.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

namespace NamcoTextureDump
{
  /*
   * The textures as the polygons see them: the tilemap puts the 16x16 tiles
   * together into banks of 4096x4096, a file each. A texture is 8-bit pens
   * (the polygon gives the palette), written as gray levels; some hold two
   * or four pictures, in the pens' upper and lower bits.
   *
   * tilemap: a tile and its attributes for each 16x16 pixels, 256 to a row.
   * texturePen(x, y): the renderer's texture lookup, with the bank in y's
   * bits 12 up.
   */
  template <typename TexturePen>
  void WriteBanks(const std::vector<uint32_t> &tilemap, TexturePen texturePen)
  {
    constexpr uint32_t bankSize = 4096;
    constexpr size_t bankTiles = size_t(bankSize / 16) * (bankSize / 16);
    const size_t numBanks = tilemap.size() / bankTiles;
    std::vector<uint8_t> image;

    for (size_t bank = 0; bank < numBanks; bank++)
    {
      // Banks with nothing in them (one tile all over), and copies of an
      // earlier bank, aren't written
      const auto first = tilemap.begin() + ptrdiff_t(bank * bankTiles);
      const auto last = first + ptrdiff_t(bankTiles);
      if (std::all_of(first, last, [&](uint32_t tile) { return tile == *first; }))
        continue;

      bool copy = false;
      for (size_t other = 0; other < bank && !copy; other++)
        copy = std::equal(first, last, tilemap.begin() + ptrdiff_t(other * bankTiles));
      if (copy)
        continue;

      image.resize(size_t(bankSize) * bankSize);
      uint8_t *dest = image.data();
      for (uint32_t y = 0; y < bankSize; y++)
        for (uint32_t x = 0; x < bankSize; x++)
          *dest++ = texturePen(x, uint32_t(bank) * bankSize + y);

      char file[32];
      snprintf(file, sizeof(file), "textures_%02u.bmp", unsigned(bank));
      if (!Util::WriteGraySurfaceToBMP(file, image.data(), int32_t(bankSize), int32_t(bankSize)))   // returns true on error
        printf("Wrote texture bank %u to '%s'\n", unsigned(bank), file);
    }
  }

  // The sprites' 32x32 tiles, in the ROMs' order. Pen FF is transparent
  inline void WriteSprites(const std::vector<uint8_t> &rom)
  {
    constexpr int width = 4096;
    constexpr int tileSize = 32;
    constexpr int tilesPerRow = width / tileSize;
    constexpr size_t tileBytes = size_t(tileSize) * tileSize;
    const size_t numTiles = rom.size() / tileBytes;
    if (numTiles == 0)
      return;

    const int height = int((numTiles + tilesPerRow - 1) / tilesPerRow) * tileSize;
    std::vector<uint8_t> image(size_t(width) * size_t(height) * 4, 0);
    for (size_t tile = 0; tile < numTiles; tile++)
    {
      const int x0 = int(tile % tilesPerRow) * tileSize;
      const int y0 = int(tile / tilesPerRow) * tileSize;
      const uint8_t *src = &rom[tile * tileBytes];
      for (int y = 0; y < tileSize; y++)
      {
        uint8_t *dest = &image[(size_t(y0 + y) * width + size_t(x0)) * 4];
        for (int x = 0; x < tileSize; x++)
        {
          const uint8_t pen = *src++;
          *dest++ = pen;
          *dest++ = pen;
          *dest++ = pen;
          *dest++ = pen == 0xFF ? 0 : 0xFF;
        }
      }
    }

    const char *file = "sprites.bmp";
    if (!Util::WriteSurfaceToBMP<Util::RGBA8>(file, image.data(), width, height, false))   // returns true on error
      printf("Wrote sprite tiles to '%s'\n", file);
  }
}

#endif  // INCLUDED_NAMCOTEXTUREDUMP_H
