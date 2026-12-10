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
#include "Util/Format.h"
#include <algorithm>
#include <cmath>
#include <cstdlib>

namespace RefreshRate
{
  static void LogInvalid(const std::string &value, const char *problem, double used)
  {
    ErrorLog("RefreshRate=%s %s. Use 0 (the system's own rate) or %g to %g Hz. Using %g Hz.", value.c_str(), problem, MIN_HZ, MAX_HZ, used);
  }

  float Check(double hz, bool logErrors)
  {
    if (!std::isfinite(hz) || hz < 0.0)
    {
      if (logErrors)
        LogInvalid(Util::Format() << hz, "is not valid", DEFAULT_HZ);
      return DEFAULT_HZ;
    }
    if (hz == NATIVE)
      return NATIVE;
    float valid = std::clamp(float(hz), MIN_HZ, MAX_HZ);
    if (valid != float(hz) && logErrors)
      LogInvalid(Util::Format() << hz, "is out of range", valid);
    return valid;
  }

  float Check(const std::string &value, bool logErrors)
  {
    const char *start = value.c_str();
    char *end = nullptr;
    double hz = std::strtod(start, &end);
    while (*end == ' ' || *end == '\t')
      end++;
    if (end == start || *end != '\0')
    {
      if (logErrors)
        LogInvalid(value, "is not a number", DEFAULT_HZ);
      return DEFAULT_HZ;
    }
    return Check(hz, logErrors);
  }

  // The setting as a float is exact; as text it is parsed and checked
  static float CheckNode(const Util::Config::Node &node, bool logErrors)
  {
    if (node.GetValue()->Is<float>())
      return Check(double(node.ValueAs<float>()), logErrors);
    return Check(node.ValueAs<std::string>(), logErrors);
  }

  void CheckConfig(Util::Config::Node &config)
  {
    if (config["RefreshRate"].Empty())
      return;
    config.Set("RefreshRate", CheckNode(config["RefreshRate"], true));
  }

  double GetHz(const Util::Config::Node &config)
  {
    const Util::Config::Node &node = config["RefreshRate"];
    if (node.Empty())
      return DEFAULT_HZ;
    float hz = CheckNode(node, false);
    return hz == NATIVE ? DEFAULT_HZ : hz;
  }
}
