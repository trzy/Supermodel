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
 * RefreshRate.cpp
 *
 * The RefreshRate setting. See RefreshRate.h.
 */

#include "RefreshRate.h"
#include "OSD/Logger.h"
#include <algorithm>
#include <atomic>
#include <cmath>

namespace RefreshRate
{
  // Set when an invalid value was logged; GetHz() is called by more than one
  // thread (the sound board can run on its own thread)
  static std::atomic<bool> s_warned = false;

  double GetHz(const Util::Config::Node &config, double nativeHz)
  {
    float hz = config["RefreshRate"].ValueAsDefault<float>(DEFAULT_HZ);
    if (hz == NATIVE)
    {
      s_warned = false;
      return nativeHz;
    }
    float valid = (!std::isfinite(hz) || hz < 0.0f) ? DEFAULT_HZ : std::clamp(hz, MIN_HZ, MAX_HZ);
    if (valid == hz)
      s_warned = false;
    else if (!s_warned.exchange(true))
      ErrorLog("A refresh rate of %g Hz is invalid. Must be 0 (emulated system native rate) or %g-%g Hz. Using %g Hz.", hz, MIN_HZ, MAX_HZ, valid);
    return valid;
  }
}
