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
 * NamcoFCA1.cpp
 *
 * Namco's FCA-1 JVS I/O board, at the packet level. See NamcoFCA1.h.
 *
 * Based on original work by smf in MAME. Portions Copyright (c) smf, used
 * under the BSD 3-Clause License: see Docs/README.txt.
 */

#include "NamcoSystem23/NamcoFCA1.h"
#include "BlockFile.h"
#include <algorithm>
#include <cstring>
#include <iterator>

namespace
{
  constexpr uint8_t SYNC = 0xE0, ESCAPE = 0xD0;

  // the status of a reply, and the report of each command in it
  constexpr uint8_t STATUS_NORMAL = 1, STATUS_UNKNOWN_COMMAND = 2, STATUS_CHECKSUM_ERROR = 3, STATUS_OVERFLOW = 4;
  constexpr uint8_t REPORT_NORMAL = 1, REPORT_PARAMETER_COUNT = 2, REPORT_INVALID_PARAMETER = 3;

  // the board (MAME's namco_fca_11_device and namco_fca_10_device)
  // (MAME's string has no "namco ltd.;", but the dumped Namco boards' all do,
  // and Angler King stops with "Please connect FCA-1 PCB" without it. The main
  // board sends Namco's own command, 70, to the boards that have it.)
  const char ID[] = "namco ltd.;FCA-1;Ver1.00;JPN,Multipurpose + Rotary Encoder";
  constexpr int PLAYERS = 1, SWITCHES = 16, COIN_SLOTS = 2, ANALOG_CHANNELS = 7, ANALOG_BITS = 0;
  constexpr int ROTARY_CHANNELS = 2, OUTPUT_SLOTS = 6, ANALOG_OUTPUTS = 4;
}

void CNamcoFCA1::Reset()
{
  m_address = 0xFF;
  m_output = 0;
  m_coinCount[0] = m_coinCount[1] = 0;
  m_rxLength = m_rxIndex = 0;
  m_rxSync = m_rxEscape = false;
  m_txLength = m_txSafeLength = 0;
  std::fill(std::begin(m_retransmit), std::end(m_retransmit), uint8_t(0));
  m_retransmit[2] = STATUS_NORMAL;
  m_retransmitLength = 3;
  m_wireLength = m_wireIndex = 0;
  m_bitsToNext = 0;
  m_driving = false;
  m_senseInit = false;
}

// A coin counts on its switch's rising edge (MAME looks at 120 Hz)
void CNamcoFCA1::SetInputs(const SInputs &in)
{
  m_in = in;
  for (int i = 0; i < COIN_SLOTS; i++)
  {
    if (in.coin[i] && !m_coinWas[i])
      m_coinCount[i] = uint16_t((m_coinCount[i] + 1) & 0x3FFF);
    m_coinWas[i] = in.coin[i];
  }
}

// A reply starts 10 bit times after the packet; each byte takes 10. The
// board drives the bus from its first byte to its last, and the sense line
// shows it initialized once it has sent one (MAME's tx_timer_callback).
void CNamcoFCA1::Run(int bits)
{
  while (bits > 0 && m_wireIndex < m_wireLength)
  {
    const int step = std::min(bits, m_bitsToNext);
    m_bitsToNext -= step;
    bits -= step;
    if (m_bitsToNext > 0)
      break;
    if (!m_driving)
    {
      m_driving = true;
      m_bitsToNext = 10;
      continue;
    }
    m_host->JVSFromIO(m_wire[m_wireIndex++]);
    if (m_wireIndex < m_wireLength)
      m_bitsToNext = 10;
    else
    {
      m_driving = false;
      m_senseInit = true;
      m_wireLength = m_wireIndex = 0;
    }
  }
}

void CNamcoFCA1::JVSToIO(uint8_t data)
{
  if (data == SYNC)
  {
    m_rxLength = 0;
    m_rxSync = true;
    m_rxEscape = false;
    return;
  }
  if (!m_rxSync)
    return;
  if (data == ESCAPE)
  {
    m_rxEscape = true;
    return;
  }
  if (m_rxEscape)
  {
    data = uint8_t(data + 1);
    m_rxEscape = false;
  }
  m_rx[m_rxLength++] = data;
  if (m_rxLength >= 2 && m_rxLength == m_rx[1] + 2)
  {
    PacketReceived();
    m_rxLength = 0;
    m_rxSync = false;
  }
  else if (m_rxLength == int(sizeof(m_rx)))
  {
    m_rxLength = 0;
    m_rxSync = false;
  }
}

// MAME's packet_received: the commands one after another, the reports in one
// reply (destination 0, length, status, reports, checksum)
void CNamcoFCA1::PacketReceived()
{
  std::fill(std::begin(m_tx), std::end(m_tx), uint8_t(0));
  m_txLength = 0;
  m_wireLength = m_wireIndex = 0;
  m_driving = false;
  if (m_rxLength < 4 || (m_rx[0] != 0xFF && m_rx[0] != m_address))
    return;
  m_tx[0] = 0x00;
  uint8_t sum = 0;
  for (int i = 0; i < m_rxLength - 1; i++)
    sum = uint8_t(sum + m_rx[i]);
  if (m_rx[m_rxLength - 1] != sum)
  {
    if (m_rx[0] != 0xFF)
    {
      m_tx[2] = STATUS_CHECKSUM_ERROR;
      m_txLength = 3;
    }
  }
  else
  {
    m_tx[2] = STATUS_NORMAL;
    m_rxIndex = 2;
    m_txLength = 3;
    while (m_tx[2] == STATUS_NORMAL && m_rxIndex < m_rxLength - 1)
    {
      m_txSafeLength = m_txLength;
      Execute();
    }
    if (m_txLength == 3 && m_tx[2] == STATUS_NORMAL)
      m_txLength = 0;   // (nothing to report: a reset)
    else
    {
      std::copy(m_tx, m_tx + m_txLength, m_retransmit);
      m_retransmitLength = m_txLength;
    }
  }
  if (m_txLength <= 0)
    return;
  m_tx[1] = uint8_t(m_txLength - 1);
  sum = 0;
  for (int i = 0; i < m_txLength; i++)
    sum = uint8_t(sum + m_tx[i]);
  m_tx[m_txLength++] = sum;

  // on the wire
  m_wire[m_wireLength++] = SYNC;
  for (int i = 0; i < m_txLength; i++)
  {
    if (m_tx[i] == SYNC || m_tx[i] == ESCAPE)
    {
      m_wire[m_wireLength++] = ESCAPE;
      m_wire[m_wireLength++] = uint8_t(m_tx[i] - 1);
    }
    else
      m_wire[m_wireLength++] = m_tx[i];
  }
  m_bitsToNext = 10;
}

bool CNamcoFCA1::Consume(int size, const uint8_t *&params)
{
  if (m_rxIndex + size < m_rxLength)
  {
    params = &m_rx[m_rxIndex];
    m_rxIndex += size;
    return true;
  }
  uint8_t *response;
  if (Produce(1, response))
    response[0] = REPORT_PARAMETER_COUNT;
  m_rxIndex = m_rxLength - 1;
  params = nullptr;
  return false;
}

bool CNamcoFCA1::Produce(int size, uint8_t *&response)
{
  if (m_txLength + size >= int(sizeof(m_tx)))
  {
    m_tx[2] = STATUS_OVERFLOW;
    m_txLength = m_txSafeLength;
  }
  if (m_tx[2] != STATUS_NORMAL)
  {
    response = nullptr;
    return false;
  }
  response = &m_tx[m_txLength];
  m_txLength += size;
  return true;
}

// MAME's jvs_hle_device::execute
void CNamcoFCA1::Execute()
{
  const uint8_t command = m_rx[m_rxIndex++];
  const uint8_t *p;
  uint8_t *r;
  switch (command)
  {
  case 0xF0:    // reset
    // (no reply; as MAME's device_reset, it drops the rest of the packet)
    if (Consume(1, p) && p[0] == 0xD9)
    {
      Reset();
      m_tx[2] = STATUS_NORMAL;
      m_txLength = 3;
    }
    break;

  case 0xF1:    // set the address
    if (Consume(1, p) && m_address == 0xFF && Produce(1, r))
    {
      m_address = p[0];
      r[0] = REPORT_NORMAL;
    }
    break;

  case 0x10:    // the board's ID
  {
    const int len = int(sizeof(ID));   // (with the 0)
    if (Produce(1 + len, r))
    {
      r[0] = REPORT_NORMAL;
      std::memcpy(&r[1], ID, len);
    }
    break;
  }

  case 0x11:    // the command format's revision
    if (Produce(2, r)) { r[0] = REPORT_NORMAL; r[1] = 0x13; }
    break;
  case 0x12:    // JVS's revision
    if (Produce(2, r)) { r[0] = REPORT_NORMAL; r[1] = 0x30; }
    break;
  case 0x13:    // the communication's version
    if (Produce(2, r)) { r[0] = REPORT_NORMAL; r[1] = 0x10; }
    break;

  case 0x14:    // the features
    if (Produce(1, r))
    {
      r[0] = REPORT_NORMAL;
      const uint8_t features[][4] =
      {
        { 0x01, PLAYERS, SWITCHES, 0 },
        { 0x02, COIN_SLOTS, 0, 0 },
        { 0x03, ANALOG_CHANNELS, ANALOG_BITS, 0 },
        { 0x04, ROTARY_CHANNELS, 0, 0 },
        { 0x12, OUTPUT_SLOTS, 0, 0 },
        { 0x13, ANALOG_OUTPUTS, 0, 0 }
      };
      for (const auto &f: features)
        if (Produce(4, r))
          std::memcpy(r, f, 4);
      if (Produce(1, r))
        r[0] = 0x00;
    }
    break;

  case 0x15:    // the main board's ID: taken and forgotten
  {
    int length = 0;
    while (m_rxIndex + length < m_rxLength - 1 && m_rx[m_rxIndex + length])
      length++;
    if (Consume(length + 1, p) && Produce(1, r))
      r[0] = REPORT_NORMAL;
    break;
  }

  case 0x20:    // the switches: the system byte, then each player's bytes
    if (Consume(2, p))
    {
      const int players = p[0], bytes = p[1];
      if (players <= PLAYERS && bytes <= (SWITCHES + 7) / 8)
      {
        if (Produce(players * bytes + 2, r))
        {
          r[0] = REPORT_NORMAL;
          r[1] = m_in.system;
          for (int i = 0; i < players; i++)
            for (int j = 0; j < bytes; j++)
              r[2 + i * bytes + j] = uint8_t(m_in.player >> (j * 8));
        }
      }
      else if (Produce(1, r))
        r[0] = REPORT_INVALID_PARAMETER;
    }
    break;

  case 0x21:    // the coin counters
    if (Consume(1, p))
    {
      const int count = p[0];
      if (count <= COIN_SLOTS)
      {
        if (Produce(count * 2 + 1, r))
        {
          r[0] = REPORT_NORMAL;
          for (int i = 0; i < count; i++)
          {
            r[1 + i * 2] = uint8_t((m_coinCount[i] >> 8) & 0x3F);
            r[2 + i * 2] = uint8_t(m_coinCount[i]);
          }
        }
      }
      else if (Produce(1, r))
        r[0] = REPORT_INVALID_PARAMETER;
    }
    break;

  case 0x22:    // the analog inputs, 16 bits each
    if (Consume(1, p))
    {
      const int count = p[0];
      if (count <= ANALOG_CHANNELS)
      {
        if (Produce(count * 2 + 1, r))
        {
          r[0] = REPORT_NORMAL;
          for (int i = 0; i < count; i++)
          {
            r[1 + i * 2] = uint8_t(m_in.analog[i] >> 8);
            r[2 + i * 2] = uint8_t(m_in.analog[i]);
          }
        }
      }
      else if (Produce(1, r))
        r[0] = REPORT_INVALID_PARAMETER;
    }
    break;

  case 0x23:    // the rotary encoders
    if (Consume(1, p))
    {
      const int count = p[0];
      if (count <= ROTARY_CHANNELS)
      {
        if (Produce(count * 2 + 1, r))
        {
          r[0] = REPORT_NORMAL;
          for (int i = 0; i < count; i++)
          {
            r[1 + i * 2] = uint8_t(m_in.rotary[i] >> 8);
            r[2 + i * 2] = uint8_t(m_in.rotary[i]);
          }
        }
      }
      else if (Produce(1, r))
        r[0] = REPORT_INVALID_PARAMETER;
    }
    break;

  case 0x2F:    // send the last reply again
    std::copy(m_retransmit, m_retransmit + m_retransmitLength, m_tx);
    m_txLength = m_retransmitLength;
    break;

  case 0x30:    // take from a coin counter
  case 0x35:    // add to one
    if (Consume(3, p))
    {
      const int index = p[0] - 1;
      const unsigned amount = (unsigned(p[1]) << 8) | p[2];
      if (index >= 0 && index < COIN_SLOTS)
      {
        if (Produce(1, r))
        {
          if (command == 0x30)
            m_coinCount[index] = uint16_t(m_coinCount[index] < amount ? 0 : m_coinCount[index] - amount);
          else
            m_coinCount[index] = uint16_t((m_coinCount[index] + amount) & 0x3FFF);
          r[0] = REPORT_NORMAL;
        }
      }
      else if (Produce(1, r))
        r[0] = REPORT_INVALID_PARAMETER;
    }
    break;

  case 0x32:    // the outputs, a byte for each 8
    if (Consume(1, p))
    {
      const int count = p[0];
      if (Consume(count, p))
      {
        if (count <= (OUTPUT_SLOTS + 7) / 8)
        {
          if (Produce(1, r))
          {
            if (count)
              m_output = uint8_t(p[0] & 0xFC);    // (6 outputs: the top bits)
            r[0] = REPORT_NORMAL;
          }
        }
        else if (Produce(1, r))
          r[0] = REPORT_INVALID_PARAMETER;
      }
    }
    break;

  case 0x33:    // the analog outputs (the motors: not emulated)
    if (Consume(1, p))
    {
      const int count = p[0];
      if (Consume(count * 2, p))
      {
        if (count <= ANALOG_OUTPUTS)
        {
          if (Produce(1, r))
            r[0] = REPORT_NORMAL;
        }
        else if (Produce(1, r))
          r[0] = REPORT_INVALID_PARAMETER;
      }
    }
    break;

  case 0x37:    // one output byte
    if (Consume(2, p))
    {
      const int index = p[0] - 1;
      if (index == 0)
      {
        if (Produce(1, r))
        {
          m_output = uint8_t(p[1] & 0xFC);
          r[0] = REPORT_NORMAL;
        }
      }
      else if (Produce(1, r))
        r[0] = REPORT_INVALID_PARAMETER;
    }
    break;

  case 0x38:    // one output: off, on or flipped
    if (Consume(2, p))
    {
      const int index = p[0], op = p[1];
      if (index < OUTPUT_SLOTS && op <= 2)
      {
        if (Produce(1, r))
        {
          const uint8_t bit = uint8_t(0x80 >> index);
          if (op == 2 || ((m_output & bit) != 0) != (op == 1))
            m_output ^= bit;
          r[0] = REPORT_NORMAL;
        }
      }
      else if (Produce(1, r))
        r[0] = REPORT_INVALID_PARAMETER;
    }
    break;

  // Namco's own commands: 70, then which one. The replies are those of the
  // boards whose programs are dumped (TSS-I/O, ASCA-3 and MIU-I/O).
  case 0x70:
    if (Consume(1, p))
    {
      switch (p[0])
      {
      case 0x02:  // the date and time of the board's program, in BCD: year,
      {           // month, day, day of the week, hour, minute, second
        // (not known, as the program isn't dumped: a date in 1998)
        static const uint8_t date[8] = { 0x19, 0x98, 0x04, 0x01, 0x03, 0x12, 0x00, 0x00 };
        if (Produce(1 + int(sizeof(date)), r))
        {
          r[0] = REPORT_NORMAL;
          std::memcpy(&r[1], date, sizeof(date));
        }
        break;
      }
      case 0x04:
        if (Produce(3, r))
        {
          r[0] = REPORT_NORMAL;
          r[1] = 0xFF;
          r[2] = 0xFF;
        }
        break;
      case 0x18:  // "PL" and two bytes
        if (Consume(4, p) && Produce(2, r))
        {
          r[0] = REPORT_NORMAL;
          r[1] = 1;
        }
        break;
      default:
        m_tx[2] = STATUS_UNKNOWN_COMMAND;
        break;
      }
    }
    break;

  default:
    m_tx[2] = STATUS_UNKNOWN_COMMAND;
    break;
  }
}

void CNamcoFCA1::SaveState(CBlockFile *file)
{
  file->NewBlock("Namco FCA-1", __FILE__);
  file->Write(m_coinWas);
  file->Write(m_coinCount);
  file->Write(m_address);
  file->Write(m_output);
  file->Write(m_rx);
  file->Write(m_rxLength);
  file->Write(m_rxIndex);
  file->Write(m_rxSync);
  file->Write(m_rxEscape);
  file->Write(m_retransmit);
  file->Write(m_retransmitLength);
  file->Write(m_wire);
  file->Write(m_wireLength);
  file->Write(m_wireIndex);
  file->Write(m_bitsToNext);
  file->Write(m_driving);
  file->Write(m_senseInit);
}

void CNamcoFCA1::LoadState(CBlockFile *file)
{
  if (file->FindBlock("Namco FCA-1") != Result::OKAY)
    return;
  file->Read(m_coinWas);
  file->Read(m_coinCount);
  file->Read(m_address);
  file->Read(m_output);
  file->Read(m_rx);
  file->Read(m_rxLength);
  file->Read(m_rxIndex);
  file->Read(m_rxSync);
  file->Read(m_rxEscape);
  file->Read(m_retransmit);
  file->Read(m_retransmitLength);
  file->Read(m_wire);
  file->Read(m_wireLength);
  file->Read(m_wireIndex);
  file->Read(m_bitsToNext);
  file->Read(m_driving);
  file->Read(m_senseInit);
  // (lengths from a damaged state kept inside the buffers)
  m_rxLength = std::clamp(m_rxLength, 0, int(sizeof(m_rx)) - 1);
  m_rxIndex = std::clamp(m_rxIndex, 0, int(sizeof(m_rx)) - 1);
  m_retransmitLength = std::clamp(m_retransmitLength, 0, int(sizeof(m_retransmit)));
  m_wireLength = std::clamp(m_wireLength, 0, int(sizeof(m_wire)));
  m_wireIndex = std::clamp(m_wireIndex, 0, m_wireLength);
}
