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
 * NamcoS22Link.cpp
 *
 * The C139 SCI and the link between machines: see NamcoS22Link.h.
 */

#include "NamcoS22/NamcoS22Link.h"
#include "Model3/NetBoardLink.h"
#include "BlockFile.h"
#include "OSD/Logger.h"
#include "OSD/Thread.h"
#include <chrono>
#include <cstring>

namespace NamcoS22
{
  CLink::CLink()
    : m_ram{},
      m_reg{}
  {
  }

  CLink::~CLink()
  {
    m_quit = true;
    if (m_connectThread.joinable())
      m_connectThread.join();
  }

  void CLink::Init(std::shared_ptr<CNetServer> server, const std::string &address, uint16_t port, bool frameSync)
  {
    m_frameSync = frameSync;
    if (server)
    {
      m_link = std::make_unique<CNetBoardLink>(server, address, port);
      m_connectThread = std::thread(&CLink::ConnectProc, this);
    }
  }

  // As the Model 1 board's: the output connection, then the previous machine's
  void CLink::ConnectProc()
  {
    Thread::SetCurrentName("NamcoS22LinkConnect");
    while (!m_link->Connect())
    {
      if (m_quit)
        return;
    }
    while (!m_link->Connected())
    {
      if (m_quit)
        return;
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
      m_link->Connect();
    }
    InfoLog("Namco System 22 link: connected.");
    m_connected = true;
  }

  void CLink::Reset()
  {
    memset(m_reg, 0, sizeof(m_reg));
    m_reg[1] = 0xF;   // (everything masked until the game sets it up)
    m_received = false;
    m_txBusy = 0;
    m_sent.clear();
    m_incoming.clear();
  }

  void CLink::WriteRAM(unsigned index, uint16_t data, uint16_t mask)
  {
    uint16_t &w = m_ram[index & 0x1FFF];
    const uint16_t m = mask & 0x1FF;
    w = uint16_t((w & ~m) | (data & m));
    if ((m_reg[2] & 1) && (mask & 0xFF))   // the sync bit, from FIFO control
      w = uint16_t((w & 0xFF) | ((m_reg[2] & 2) ? 0x100 : 0));
  }

  uint16_t CLink::ReadRegister(unsigned reg) const
  {
    switch (reg & 7)
    {
    case 0:
      return uint16_t((m_received ? 2 : 0) | (m_txBusy ? 0 : 4));
    case 5:
      return m_txBusy ? m_reg[5] : 0;
    default:
      return m_reg[reg & 7];
    }
  }

  void CLink::WriteRegister(unsigned reg, uint16_t data, uint16_t mask)
  {
    reg &= 7;
    m_reg[reg] = uint16_t((m_reg[reg] & ~mask) | (data & mask));
    switch (reg)
    {
    case 0:
      if (!(m_reg[0] & 2))
        m_received = false;
      break;
    case 1:
      m_reg[1] &= 0xF;
      break;
    case 5:
      if ((m_reg[5] & 0x1FF) && !m_txBusy)
      {
        Transmit(m_reg[7] & 0x1FFF, m_reg[5] & 0x1FF);
        m_txBusy = 1;   // (done at the next tick)
      }
      break;
    default:
      break;
    }
  }

  void CLink::Transmit(unsigned pointer, unsigned count)
  {
    std::vector<uint16_t> frame(std::min(count, MAX_FRAME));
    for (unsigned i = 0; i < frame.size(); i++)
    {
      const unsigned index = pointer >= RING ? RING + ((pointer - RING + i) & 0xFFF) : ((pointer + i) & 0x1FFF);
      frame[i] = m_ram[index];
    }
    if (m_sent.size() >= MAX_QUEUE)
      m_sent.pop_front();
    m_sent.push_back(std::move(frame));
  }

  // A received frame, into the ring at the RX pointer
  void CLink::Place(const std::vector<uint16_t> &frame)
  {
    unsigned p = m_reg[6] & 0xFFF;
    for (uint16_t w : frame)
    {
      m_ram[RING + p] = w & 0x1FF;
      p = (p + 1) & 0xFFF;
    }
    m_reg[6] = uint16_t((m_reg[6] & 0xF000) | p);
    m_received = true;
  }

  void CLink::Tick(const std::function<bool()> &raiseIRQ)
  {
    if (m_txBusy)
      m_txBusy--;
    if (!m_received && !m_incoming.empty())
    {
      Place(m_incoming.front());
      m_incoming.pop_front();
    }
    uint16_t causes = 0;
    if (m_received && !(m_reg[1] & 2))
      causes |= 2;
    if (!m_txBusy && !(m_reg[1] & 4))
      causes |= 4;
    if (causes && raiseIRQ())
      m_reg[1] |= causes;
  }

  /*
   * Between machines, one block a frame: a count, then for each frame its
   * length and its words (little-endian 16-bit). The block is never empty
   * (an empty one means the link is broken).
   */
  void CLink::FrameSync()
  {
    if (!m_link || !m_connected)
    {
      m_sent.clear();   // (no cable: nobody hears it)
      return;
    }
    std::vector<uint8_t> block;
    block.push_back(uint8_t(m_sent.size()));
    for (const auto &frame : m_sent)
    {
      block.push_back(uint8_t(frame.size()));
      block.push_back(uint8_t(frame.size() >> 8));
      for (uint16_t w : frame)
      {
        block.push_back(uint8_t(w));
        block.push_back(uint8_t(w >> 8));
      }
    }
    m_sent.clear();
    m_link->Send(block.data(), block.size());

    if (!m_frameSync && !m_link->CheckDataAvailable())
      return;
    do
    {
      std::vector<uint8_t> &in = m_link->Receive();
      if (in.empty())
      {
        if (!m_lost)
          ErrorLog("Namco System 22 link: connection lost.");
        m_lost = true;
        m_connected = false;
        return;
      }
      size_t p = 1;
      for (unsigned i = 0; i < in[0]; i++)
      {
        if (p + 2 > in.size())
          break;
        const unsigned n = in[p] | in[p + 1] << 8;
        p += 2;
        if (p + 2 * n > in.size() || n > MAX_FRAME)
          break;
        std::vector<uint16_t> frame(n);
        for (unsigned k = 0; k < n; k++, p += 2)
          frame[k] = uint16_t(in[p] | in[p + 1] << 8);
        if (m_incoming.size() >= MAX_QUEUE)
          m_incoming.pop_front();
        m_incoming.push_back(std::move(frame));
      }
    } while (!m_frameSync && m_link->CheckDataAvailable());
  }

  void CLink::SaveState(CBlockFile *file)
  {
    // (the buffer is in the board's block)
    file->NewBlock("Namco System 22 link", __FILE__);
    file->Write(m_reg, sizeof(m_reg));
    file->Write(m_received);
    file->Write(m_txBusy);
    uint32_t n = uint32_t(m_incoming.size());
    file->Write(n);
    for (const auto &frame : m_incoming)
    {
      uint32_t size = uint32_t(frame.size());
      file->Write(size);
      file->Write(frame.data(), size * sizeof(uint16_t));
    }
  }

  void CLink::LoadState(CBlockFile *file)
  {
    // (older states have no link: it starts again)
    if (Result::OKAY != file->FindBlock("Namco System 22 link"))
    {
      Reset();
      return;
    }
    file->Read(m_reg, sizeof(m_reg));
    file->Read(m_received);
    file->Read(m_txBusy);
    uint32_t n = 0;
    file->Read(n);
    m_incoming.clear();
    m_sent.clear();
    for (uint32_t i = 0; i < n && i < MAX_QUEUE; i++)
    {
      uint32_t size = 0;
      file->Read(size);
      std::vector<uint16_t> frame(std::min<uint32_t>(size, MAX_FRAME));
      file->Read(frame.data(), uint32_t(frame.size() * sizeof(uint16_t)));
      m_incoming.push_back(std::move(frame));
    }
  }
}
