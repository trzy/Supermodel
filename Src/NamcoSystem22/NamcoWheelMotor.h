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
 * NamcoWheelMotor.h
 *
 * The motor on the steering wheel of Namco's driving games, played as a constant
 * force on the player's wheel (the ForceFeedback setting).
 *
 * On System 22 the game works out the torque itself, and sends the motor board
 * one byte each frame:
 *
 *   bit 0      not used here (Ace Driver and Victory Lap set it)
 *   bit 1      the way: 1 turns the wheel right, 0 left
 *   bits 2-7   63 - the strength, its bits in reverse order
 *
 * FF is no force. This is what Rave Racer's program makes (at 029DC0), and the
 * other games' bytes turn the wheel back to the middle when read this way.
 *
 * A relay of its own turns the motor on, only while racing. The byte means
 * nothing while it is off: it is 0 (full strength) when the games start, and Rave
 * Racer leaves its last one there from the end of a race to the next.
 */

#ifndef INCLUDED_NAMCOWHEELMOTOR_H
#define INCLUDED_NAMCOWHEELMOTOR_H

#include "Inputs/Input.h"
#include "Inputs/Inputs.h"
#include "Inputs/InputTypes.h"
#include <algorithm>
#include <cstdint>

class CNamcoWheelMotor
{
public:
  static constexpr int MAX_FORCE = 63;

  void Init(CInputs *inputs, bool enabled)
  {
    m_inputs = inputs;
    m_enabled = enabled;
  }

  // The motor's force: -63 (left) to 63 (right), or to another maximum
  void SetForce(int force, int maximum = MAX_FORCE)
  {
    force = std::clamp(force, -maximum, maximum);
    if (force == m_force)
      return;
    Send(FFConstantForce, float(force) / float(maximum));
    m_force = force;
  }

  // System 22's byte, and the relay
  void SetCommand(uint8_t command, bool relay)
  {
    SetForce(relay ? Decode(command) : 0);
  }

  static int Decode(uint8_t command)
  {
    int reversed = 0;
    for (int bit = 0; bit < 6; bit++)
      reversed |= ((command >> (2 + bit)) & 1) << (5 - bit);

    const int strength = MAX_FORCE - reversed;
    return (command & 2) ? strength : -strength;
  }

  // Lets go of the wheel: until the next force, it would hold the last one
  void Stop()
  {
    Send(FFStop, 0.0f);
    m_force = 0;
  }

private:
  void Send(EForceFeedback effect, float force)
  {
    if (!m_enabled || !m_inputs || !m_inputs->steering)
      return;
    ForceFeedbackCmd command;
    command.id = effect;
    command.force = force;
    m_inputs->steering->SendForceFeedbackCmd(command);
  }

  CInputs *m_inputs = nullptr;
  bool m_enabled = false;
  int m_force = 0;
};

#endif  // INCLUDED_NAMCOWHEELMOTOR_H
