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
 * NamcoGMEN.cpp
 *
 * The GMEN (camera) board, at the level of its messages. See NamcoGMEN.h.
 */

#include "NamcoSystem23/NamcoGMEN.h"
#include "BlockFile.h"
#include <algorithm>
#include <iterator>

namespace
{
  constexpr uint32_t RAM = 0x0E700000;
  constexpr uint32_t START = 0x0E400000;
  constexpr uint32_t DOORBELL = 0x0E600000;

  constexpr uint32_t READY = 0x04, WHICH = 0x06, TAKEN = 0x08, ANSWER = 0x10, COMMAND = 0x20, PARAMETER = 0x24;
  constexpr uint32_t CONVERSATION = 0x100;   // its size
  constexpr uint32_t PICTURES = 0x8000;
  constexpr uint16_t GREY = 0x39CE;

  // the commands that matter here
  constexpr uint16_t SET_CAMERA = 0x20, GET_CAMERA = 0x21;
  constexpr uint16_t CAMERA_OFF = 0, CAMERA_ON = 3, CAMERA_SHOOT = 4;
}

void CNamcoGMEN::Reset()
{
  std::fill(std::begin(m_ram), std::end(m_ram), uint16_t(0));
  m_loading = false;
  m_mode = CAMERA_OFF;
}

// A picture for each frame, once the game is done with the one before
void CNamcoGMEN::VBlank()
{
  if (m_loading || m_mode != CAMERA_ON)
    return;

  Word(TAKEN) = 0;
  if (Word(READY) == 0)
  {
    Word(WHICH) ^= 1;
    Word(READY) = 1;
  }
}

uint16_t CNamcoGMEN::Read16(uint32_t addr)
{
  if (addr >= RAM && addr < RAM + 0x10000)
  {
    const uint32_t offset = addr - RAM;
    if (m_loading && offset == 2)
      return ++Word(2);
    return Word(offset);
  }

  if (addr == START)
  {
    // The boot program runs. The game has just written it from 0 on, so the
    // words of the conversation still have parts of it
    std::fill(std::begin(m_ram), std::begin(m_ram) + CONVERSATION / 2, uint16_t(0));
    m_loading = true;
    m_mode = CAMERA_OFF;
  }
  else if (addr == DOORBELL)
    Command();
  return addr == DOORBELL ? 1 : 0;
}

void CNamcoGMEN::Write16(uint32_t addr, uint16_t data, uint16_t mask)
{
  if (addr < RAM || addr >= RAM + 0x10000)
    return;
  const uint32_t offset = addr - RAM;
  Word(offset) = uint16_t((Word(offset) & ~mask) | (data & mask));

  // a block of the program (the low half comes second)
  if (m_loading && offset == TAKEN + 2)
  {
    m_loading = Word(TAKEN) != 0xFFFF;
    Word(TAKEN) = 0;
    Word(TAKEN + 2) = 0;
  }
}

void CNamcoGMEN::Command()
{
  const uint16_t command = Word(COMMAND);
  uint16_t answer = 0;
  switch (command)
  {
  case SET_CAMERA:
    // (a photo taken, the camera stops)
    m_mode = Word(PARAMETER + 2);
    if (m_mode == CAMERA_SHOOT)
      m_mode = CAMERA_OFF;
    if (m_mode == CAMERA_ON)
      std::fill(std::begin(m_ram) + PICTURES / 2, std::end(m_ram), GREY);
    break;
  case GET_CAMERA:
    answer = m_mode;
    break;
  default:
    break;
  }
  Word(ANSWER) = 0;
  Word(ANSWER + 2) = answer;
  Word(COMMAND) = 0;
}

void CNamcoGMEN::SaveState(CBlockFile *file)
{
  file->NewBlock("Namco GMEN", __FILE__);
  file->Write(m_ram);
  file->Write(m_loading);
  file->Write(m_mode);
}

void CNamcoGMEN::LoadState(CBlockFile *file)
{
  if (file->FindBlock("Namco GMEN") != Result::OKAY)
    return;
  file->Read(m_ram);
  file->Read(m_loading);
  file->Read(m_mode);
}
