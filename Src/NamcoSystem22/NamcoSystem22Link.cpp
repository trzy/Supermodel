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
 * NamcoSystem22Link.cpp
 *
 * The C139 SCI and the link between machines: see NamcoSystem22Link.h.
 */

#include "NamcoSystem22/NamcoSystem22Link.h"
#include "Model3/NetBoardLink.h"
#include "BlockFile.h"
#include "OSD/Logger.h"
#include "OSD/Thread.h"
#include <algorithm>
#include <chrono>
#include <cstring>
#include <utility>

namespace NamcoSystem22
{
  /*
   * The block of data that one machine sends to the next once a video frame
   * (System 21, 22 and 23: each has its LinkTypes entry). Little endian, as all network messages
   * (NetProtocol.h). If the format changes, change the IDs.
   *
   *    BlockHeader
   *    For each frame: FrameHeader, then FrameHeader::words 16-bit words
   *
   * The block is never empty: an empty block tells that the link is broken.
   */
  namespace LinkProtocol
  {
#pragma pack(push, 1)

    struct BlockHeader
    {
      uint8_t frames;       // number of frames that follow
    };

    struct FrameHeader
    {
      uint16_t words;       // number of words in the frame (at most MAX_FRAME)
    };

#pragma pack(pop)

    static_assert(sizeof(BlockHeader) == 1, "BlockHeader must be 1 byte");
    static_assert(sizeof(FrameHeader) == 2, "FrameHeader must be 2 bytes");
  }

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

  void CLink::Init(std::shared_ptr<CNetServer> server, const CNetBoardLink::LinkType &type, const std::string &address, uint16_t port, bool frameSync)
  {
    m_frameSync = frameSync;
    m_name = type.name;
    if (server)
    {
      m_link = std::make_unique<CNetBoardLink>(server, type, address, port);
      m_connectThread = std::thread(&CLink::ConnectProc, this);
    }
  }

  // As the Model 1 board's: the output connection, then the previous machine's
  void CLink::ConnectProc()
  {
    Thread::SetCurrentName("NamcoSystem22LinkConnect");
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
    InfoLog("%s: connected.", m_name);
    m_connected = true;
  }

  void CLink::Reset()
  {
    memset(m_reg, 0, sizeof(m_reg));
    m_reg[1] = 0xF;   // (everything masked until the game sets it up)
    m_received = false;
    m_request = false;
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
      m_request = false;
      if (!(m_reg[0] & 2))
        m_received = false;
      break;
    case 1:
      m_reg[1] &= 0xF;
      break;
    case 5:
      if ((m_reg[5] & 0x1FF) && !m_txBusy)
      {
        const unsigned pointer = m_reg[7] & 0x1FFF;
        const unsigned count = m_reg[5] & 0x1FF;

        Transmit(pointer, count);

        // The pointer moves on with the words sent
        m_reg[7] = uint16_t((m_reg[7] & 0xF000) | ((pointer + count) & 0xFFF));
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
      const unsigned index = (pointer & RING) | ((pointer + i) & 0xFFF);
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
    {
      m_reg[1] |= causes;
      m_request = true;
    }
  }

  void CLink::FrameSync()
  {
    if (!m_link || !m_connected)
    {
      m_sent.clear();   // (no cable: nobody hears it)
      return;
    }
    if (m_role == Role::Relay)
    {
      // what arrives is this machine's, and goes on to the next (its own
      // transmitter isn't on the cable)
      m_sent.clear();
      std::deque<std::vector<uint16_t>> got;
      if (m_frameSync || m_link->CheckDataAvailable())
        if (!ReceiveBlock(got))
          return;
      for (const auto &frame : got)
      {
        if (m_incoming.size() >= MAX_QUEUE)
          m_incoming.pop_front();
        m_incoming.push_back(frame);
      }
      SendBlock(got);
      return;
    }
    SendBlock(m_sent);
    m_sent.clear();
    if (!m_frameSync && !m_link->CheckDataAvailable())
      return;
    std::deque<std::vector<uint16_t>> dropped;
    do
    {
      if (!ReceiveBlock(m_role == Role::Sender ? dropped : m_incoming))
        return;
      dropped.clear();
    } while (!m_frameSync && m_link->CheckDataAvailable());
  }

  // Between machines, one block a frame (LinkProtocol)
  void CLink::SendBlock(const std::deque<std::vector<uint16_t>> &frames)
  {
    using namespace LinkProtocol;
    static_assert(MAX_QUEUE <= 0xFF && MAX_FRAME <= 0xFFFF, "The counts must fit in the headers");

    size_t size = sizeof(BlockHeader);
    for (const auto &frame : frames)
      size += sizeof(FrameHeader) + frame.size() * sizeof(uint16_t);
    std::vector<uint8_t> block(size);
    uint8_t *out = block.data();
    BlockHeader blockHeader = { uint8_t(frames.size()) };
    memcpy(out, &blockHeader, sizeof(blockHeader));
    out += sizeof(blockHeader);
    for (const auto &frame : frames)
    {
      FrameHeader frameHeader = { uint16_t(frame.size()) };
      memcpy(out, &frameHeader, sizeof(frameHeader));
      out += sizeof(frameHeader);
      if (!frame.empty())
        memcpy(out, frame.data(), frame.size() * sizeof(uint16_t));
      out += frame.size() * sizeof(uint16_t);
    }
    m_link->Send(block.data(), block.size());
  }

  bool CLink::ReceiveBlock(std::deque<std::vector<uint16_t>> &frames)
  {
    using namespace LinkProtocol;

    std::vector<uint8_t> &in = m_link->Receive();
    if (in.empty())
    {
      if (!m_lost)
        ErrorLog("%s: connection lost.", m_name);
      m_lost = true;
      m_connected = false;
      return false;
    }
    BlockHeader blockHeader;
    memcpy(&blockHeader, in.data(), sizeof(blockHeader));
    size_t p = sizeof(blockHeader);
    for (unsigned i = 0; i < blockHeader.frames; i++)
    {
      FrameHeader frameHeader;
      if (p + sizeof(frameHeader) > in.size())
        break;
      memcpy(&frameHeader, &in[p], sizeof(frameHeader));
      p += sizeof(frameHeader);
      const size_t bytes = frameHeader.words * sizeof(uint16_t);
      if (p + bytes > in.size() || frameHeader.words > MAX_FRAME)
        break;
      std::vector<uint16_t> frame(frameHeader.words);
      if (bytes > 0)
        memcpy(frame.data(), &in[p], bytes);
      p += bytes;
      if (frames.size() >= MAX_QUEUE)
        frames.pop_front();
      frames.push_back(std::move(frame));
    }
    return true;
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
