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
 * MC6850.h
 *
 * The serial chip behind the main CPU's RS-232 port, as far as Race On! uses it:
 * the status, a byte each way and the interrupt. A character takes the time of
 * 10 bits.
 */

#ifndef INCLUDED_MC6850_H
#define INCLUDED_MC6850_H

#include "BlockFile.h"
#include <cstdint>

class CMC6850
{
public:
  void Reset()
  {
    m_control = 0;
    m_received = 0;
    m_receiveFull = false;
    m_transmit = 0;
    m_transmitEmpty = true;
    m_shift = 0;
    m_shifting = false;
    m_left = 0.0f;
  }

  uint8_t ReadStatus() const
  {
    return uint8_t((m_receiveFull ? 0x01 : 0) | (m_transmitEmpty ? 0x02 : 0) | (IRQ() ? 0x80 : 0));
  }

  uint8_t ReadData()
  {
    m_receiveFull = false;
    return m_received;
  }

  void WriteControl(uint8_t data)
  {
    if ((data & 3) == 3)      // the master reset
      Reset();
    m_control = data;
  }

  void WriteData(uint8_t data)
  {
    m_transmit = data;
    m_transmitEmpty = false;
  }

  bool IRQ() const
  {
    const bool receive = (m_control & 0x80) && m_receiveFull;
    const bool transmit = (m_control & 0x60) == 0x20 && m_transmitEmpty;
    return receive || transmit;
  }

  // A byte from the other end. (It waits for the last one to be read: the chip
  // would lose one.)
  bool CanReceive() const { return !m_receiveFull; }
  void Receive(uint8_t data)
  {
    m_received = data;
    m_receiveFull = true;
  }

  // Time goes by, in characters. True when a byte has gone: it's in "data"
  bool Run(float characters, uint8_t &data)
  {
    bool sent = false;
    if (m_shifting)
    {
      m_left -= characters;
      if (m_left <= 0.0f)
      {
        data = m_shift;
        m_shifting = false;
        sent = true;
      }
    }
    if (!m_shifting && !m_transmitEmpty)
    {
      m_shift = m_transmit;
      m_transmitEmpty = true;
      m_shifting = true;
      m_left = 1.0f;
    }
    return sent;
  }

  void SaveState(CBlockFile *file) const
  {
    file->Write(m_control);
    file->Write(m_received);
    file->Write(m_receiveFull);
    file->Write(m_transmit);
    file->Write(m_transmitEmpty);
    file->Write(m_shift);
    file->Write(m_shifting);
    file->Write(m_left);
  }

  void LoadState(CBlockFile *file)
  {
    file->Read(m_control);
    file->Read(m_received);
    file->Read(m_receiveFull);
    file->Read(m_transmit);
    file->Read(m_transmitEmpty);
    file->Read(m_shift);
    file->Read(m_shifting);
    file->Read(m_left);
  }

private:
  uint8_t m_control = 0;
  uint8_t m_received = 0;
  bool m_receiveFull = false;
  uint8_t m_transmit = 0;
  bool m_transmitEmpty = true;
  uint8_t m_shift = 0;          // the byte on the line
  bool m_shifting = false;
  float m_left = 0.0f;          // how much of it, in characters
};

#endif  // INCLUDED_MC6850_H
