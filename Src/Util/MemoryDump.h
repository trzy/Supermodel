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
 * MemoryDump.h
 *
 * Writes a memory region to a file, for the DumpMemory setting.
 */

#ifndef INCLUDED_UTIL_MEMORYDUMP_H
#define INCLUDED_UTIL_MEMORYDUMP_H

#include "OSD/Logger.h"
#include <cstdio>
#include <vector>

namespace Util
{
  // Writes the region in host byte order (little endian, as the V60 and the
  // i960 see it). An empty region is not written.
  template <typename T>
  inline void DumpMemory(const char *name, const char *file, const std::vector<T> &buf)
  {
    if (buf.empty())
      return;
    FILE *fp = fopen(file, "wb");
    if (fp == nullptr)
    {
      ErrorLog("Unable to open '%s' for writing.", file);
      return;
    }
    fwrite(buf.data(), sizeof(T), buf.size(), fp);
    fclose(fp);
    printf("Wrote %s to '%s'\n", name, file);
  }
}

#endif  // INCLUDED_UTIL_MEMORYDUMP_H
