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

#ifndef INCLUDED_GAMEINFO_H
#define INCLUDED_GAMEINFO_H

#include "Game.h"
#include "Util/Format.h"

#include <iostream>
#include <set>
#include <string>

// Prints the game's information on the console when it starts. extraHardware:
// what the game uses besides the hardware all of the system's games have
inline void PrintGameInfo(const Game &game, const std::set<std::string> &extraHardware)
{
  std::string title = game.title;
  if (!game.version.empty())
    title += " (" + game.version + ")";

  std::string extra = "None";
  if (!extraHardware.empty())
    extra = Util::Format(", ").Join(extraHardware).str();

  std::cout << "    Title:          " << title << std::endl;
  std::cout << "    ROM Set:        " << game.name << std::endl;
  std::cout << "    Developer:      " << game.manufacturer << std::endl;
  std::cout << "    Year:           " << game.year << std::endl;
  std::cout << "    Hardware:       " << Game::SteppingName(game.stepping) << std::endl;
  std::cout << "    Extra Hardware: " << extra << std::endl;
  std::cout << std::endl;
}

#endif  // INCLUDED_GAMEINFO_H
