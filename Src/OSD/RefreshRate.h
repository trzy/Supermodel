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
 * RefreshRate.h
 *
 * The RefreshRate setting: the rate at which frames are shown, in Hz. Each
 * shown frame runs one frame of the emulated system, so the setting also sets
 * the speed of the game and its sound.
 *
 * 0 selects the system's own rate (IEmulator::GetNativeRefreshRateHz()).
 * Other values must be in MIN_HZ..MAX_HZ.
 */

#ifndef INCLUDED_REFRESHRATE_H
#define INCLUDED_REFRESHRATE_H

#include "Util/NewConfig.h"
#include <string>

namespace RefreshRate
{
  constexpr float NATIVE = 0.0f;        // the system's own rate
  constexpr float DEFAULT_HZ = 60.0f;   // used for a value that is not valid
  constexpr float MIN_HZ = 50.0f;
  constexpr float MAX_HZ = 120.0f;

  // Returns a valid setting for the value: NATIVE, or a rate in
  // MIN_HZ..MAX_HZ. A rate out of range is limited to the range. A negative
  // value, or text that is not a number, gives DEFAULT_HZ. If logErrors is
  // set, an invalid value writes a message to the error log.
  float Check(double hz, bool logErrors);
  float Check(const std::string &value, bool logErrors);

  // Replaces the RefreshRate setting in the config with a valid value, and
  // logs an invalid value.
  void CheckConfig(Util::Config::Node &config);

  // The rate to use, in Hz, from the RefreshRate setting in the config. Main
  // replaces NATIVE with the system's own rate before the emulator starts. If
  // the setting is still NATIVE, or is missing, gives DEFAULT_HZ.
  double GetHz(const Util::Config::Node &config);
}

#endif  // INCLUDED_REFRESHRATE_H
