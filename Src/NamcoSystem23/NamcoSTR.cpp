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
 * NamcoSTR.cpp
 *
 * The steering wheel's motor board of Race On!. See NamcoSTR.h. The addresses are
 * its program's.
 */

#include "NamcoSystem23/NamcoSTR.h"
#include "BlockFile.h"
#include <algorithm>
#include <cstdlib>

void CNamcoSTR::Init(const uint8_t *rom, size_t romSize)
{
  m_rom = rom;
  m_romSize = romSize;
  Reset();
}

void CNamcoSTR::Reset()
{
  m_state = EState::Waiting;
  m_powerLine = false;
  m_testLeft = 0;

  m_marks = 0;
  m_messageBytes = 0;
  m_replies.clear();

  ClearCommand();
  m_lastR = 0;
  m_pushTicks = 0;

  m_wheel = 512.0f;
  m_wheelStep = 0.0f;
  m_wheelTicks = 0;
  m_lastPosition = 512;
  m_moved = 0;
  m_speedTicks = SPEED_TICKS;
  m_speed = 0;

  m_forceSum = 0;
  m_forceTicks = 0;
}

int CNamcoSTR::Table(uint32_t table, int index) const
{
  const size_t offset = size_t(int64_t(table) + 2 * index);
  if (offset + 1 >= m_romSize)
    return 0;
  return int16_t(m_rom[offset] | (m_rom[offset + 1] << 8));
}

void CNamcoSTR::Say(const char *code)
{
  for (int time = 0; time < 2; time++)
  {
    for (const char *c = code; *c; c++)
      m_replies.push_back(uint8_t(*c));
  }
}

void CNamcoSTR::ClearCommand()
{
  m_home = 0x1FF;
  m_k = 0;
  m_d = 0;
  m_r = 0;
}

uint8_t CNamcoSTR::TakeReply()
{
  const uint8_t data = m_replies.front();
  m_replies.pop_front();
  return data;
}

// The receive interrupt (F00C5E): two FFs, then the message
void CNamcoSTR::Receive(uint8_t data)
{
  if (m_marks < 2)
  {
    m_marks = (data == 0xFF) ? m_marks + 1 : 0;
    m_messageBytes = 0;
    return;
  }

  m_message[m_messageBytes++] = data;
  if (m_messageBytes == MESSAGE_SIZE)
  {
    TakeMessage();
    m_marks = 0;
  }
}

void CNamcoSTR::TakeMessage()
{
  // A middle too far from the last one is a mistake (F00D19)
  const int home = m_message[0] | (m_message[1] << 8);
  if (std::abs(home - m_home) < 0x70)
    m_home = home;
  m_k = m_message[2];
  m_d = m_message[4];
  m_r = int8_t(m_message[6]);

  const int position = int(m_wheel);
  m_replies.push_back('H');
  m_replies.push_back(uint8_t(position >> 8));
  m_replies.push_back(uint8_t(position));
}

void CNamcoSTR::SetWheel(int position, int ticks)
{
  m_wheelTicks = std::max(ticks, 1);
  m_wheelStep = (float(position) - m_wheel) / float(m_wheelTicks);
}

void CNamcoSTR::UpdateState()
{
  switch (m_state)
  {
  case EState::Waiting:
    if (m_powerLine)
    {
      m_state = EState::Testing;
      m_testLeft = TEST_TICKS;
    }
    break;
  case EState::Testing:
    if (--m_testLeft <= 0)
    {
      Say("E00");
      m_state = EState::Tested;
    }
    break;
  case EState::Tested:
  case EState::On:
    if (!m_powerLine)
    {
      Say("C06");
      ClearCommand();
      m_state = EState::Off;
    }
    break;
  case EState::Off:
    if (m_powerLine)
    {
      Say("C01");
      m_state = EState::On;
    }
    break;
  }
}

// How fast the wheel turns (F00DC1): how far it goes in 15 ticks, times 63, a
// quarter of the way to it each time
void CNamcoSTR::UpdateSpeed(int position)
{
  if (--m_speedTicks > 0)
    m_moved += position - m_lastPosition;
  else
  {
    const int moved = (std::abs(m_moved) == 1) ? 0 : m_moved;
    m_speed += (63 * moved - m_speed) >> 2;
    m_moved = 0;
    m_speedTicks = SPEED_TICKS;
  }
  m_lastPosition = position;
}

// The rest of the timer's interrupt (F00E2F), and the limit (F0029B)
int CNamcoSTR::Force(int position)
{
  // a push starts when its way changes
  const bool sameWay = (m_r > 0 && m_lastR >= 0) || (m_r < 0 && m_lastR < 0);
  if (!sameWay)
    m_pushTicks = 0;
  m_lastR = m_r;

  const int push = Table(TABLE_R, uint8_t(m_r));
  int pushAmount = 0;
  if (m_pushTicks < PUSH_TICKS)
  {
    pushAmount = 0x0980;
    m_pushTicks++;
  }
  else
  {
    m_r = 0;
    m_lastR = 0;
  }

  if (m_k == 0 && m_d == 0 && m_r == 0)
    return 0;

  const int away = std::clamp(position - m_home, -0x200, 0x1FF) >> 1;
  const int speed = std::clamp(m_speed, -0x400, 0x3FF) >> 2;
  int64_t sum = 0;
  sum += int64_t(Table(TABLE_K, std::min<int>(m_k, 0x7F))) * Table(TABLE_POSITION, away);
  sum += int64_t(Table(TABLE_D, std::min<int>(m_d, 0x7F))) * Table(TABLE_SPEED, speed);
  sum += int64_t(push) * pushAmount;

  // (rounded, then kept to 16 bits)
  const int result = int(std::clamp<int64_t>((sum + 0x800) >> 12, -0x8000, 0x7FFF));
  return std::clamp(result >> 6, -MAX_FORCE, MAX_FORCE);
}

void CNamcoSTR::Tick()
{
  UpdateState();

  if (m_wheelTicks > 0)
  {
    m_wheel += m_wheelStep;
    m_wheelTicks--;
  }
  const int position = std::clamp(int(m_wheel), 0, 0x3FF);
  UpdateSpeed(position);

  if (m_state == EState::On)
    m_forceSum += Force(position);
  m_forceTicks++;
}

int CNamcoSTR::TakeForce()
{
  const int force = m_forceTicks ? m_forceSum / m_forceTicks : 0;
  m_forceSum = 0;
  m_forceTicks = 0;
  return force;
}

void CNamcoSTR::SaveState(CBlockFile *file) const
{
  file->Write(m_state);
  file->Write(m_powerLine);
  file->Write(m_testLeft);

  file->Write(m_message);
  file->Write(m_marks);
  file->Write(m_messageBytes);
  file->Write(uint32_t(m_replies.size()));
  for (uint8_t data : m_replies)
    file->Write(data);

  file->Write(m_home);
  file->Write(m_k);
  file->Write(m_d);
  file->Write(m_r);
  file->Write(m_lastR);
  file->Write(m_pushTicks);

  file->Write(m_wheel);
  file->Write(m_wheelStep);
  file->Write(m_wheelTicks);
  file->Write(m_lastPosition);
  file->Write(m_moved);
  file->Write(m_speedTicks);
  file->Write(m_speed);
}

void CNamcoSTR::LoadState(CBlockFile *file)
{
  Reset();
  file->Read(m_state);
  file->Read(m_powerLine);
  file->Read(m_testLeft);

  file->Read(m_message);
  file->Read(m_marks);
  file->Read(m_messageBytes);
  uint32_t replies = 0;
  file->Read(replies);
  for (uint32_t i = 0; i < replies; i++)
  {
    uint8_t data = 0;
    file->Read(data);
    m_replies.push_back(data);
  }

  file->Read(m_home);
  file->Read(m_k);
  file->Read(m_d);
  file->Read(m_r);
  file->Read(m_lastR);
  file->Read(m_pushTicks);

  file->Read(m_wheel);
  file->Read(m_wheelStep);
  file->Read(m_wheelTicks);
  file->Read(m_lastPosition);
  file->Read(m_moved);
  file->Read(m_speedTicks);
  file->Read(m_speed);
}
