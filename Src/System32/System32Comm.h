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
 * System32Comm.h
 *
 * The System 32 communication (cabinet link) board, 837-9409 (Rad Rally, F1
 * Super Lap) and Multi 32's 837-8792 (OutRunners, Stadium Cross), ported
 * from MAME's s32comm with S32COMM_SIMULATION (Ariane Fugmann;
 * src/mame/sega/s32comm.cpp): the board's Z80, DMA and data link controller
 * are not run, its link protocol is simulated, as CModel1Comm's. The
 * cabinets make a ring; each passes every frame on to the next one:
 *
 *    FF id         link setup from the master; each slave takes the next id
 *    FE count      link established
 *    FD status     the master's 11 status bytes (shared memory 05-0F)
 *    FC            vsync, from the master once per frame
 *    id data...    one cabinet's data, which each cabinet stores in its slot
 *
 * Each board EPROM has its own layout of the 2 KB of shared memory (MAME's
 * comm_tick_14084, _15033 and _15612), the Link enum. Every System 32 board
 * has the board's memory and registers mapped (as MAME); only the games with
 * a link EPROM run the link.
 *
 * The frames go to the next machine through CNetBoardLink (the Network
 * options, as the Model 1 and 2 boards'). Without the network the board is
 * linked to itself, as MAME's default sockets: a master runs the link alone.
 *
 * Based on original work by Ariane Fugmann in MAME. Portions Copyright (c)
 * Ariane Fugmann, used under the BSD 3-Clause License: see Docs/README.txt.
 */

#ifndef INCLUDED_SYSTEM32COMM_H
#define INCLUDED_SYSTEM32COMM_H

#include "Network/NetServer.h"
#include <atomic>
#include <cstdint>
#include <deque>
#include <memory>
#include <string>
#include <thread>
#include <vector>

class CBlockFile;
class CNetBoardLink;

class CSystem32Comm
{
public:
  // The board EPROM (MAME's set_linktype)
  enum class Link
  {
    NONE,
    EPR14084,   // Rad Rally
    EPR15033,   // Stadium Cross, OutRunners
    EPR15612    // F1 Super Lap
  };

  // shared memory (800000-800FFF, low bytes), cn (801000), fg (801002)
  uint8_t ReadShared(unsigned offset) const { return m_shared[offset & 0x7ff]; }
  void    WriteShared(unsigned offset, uint8_t data) { m_shared[offset & 0x7ff] = data; }
  uint8_t ReadCN() const { return m_cn | 0xfe; }
  void    WriteCN(uint8_t data);
  uint8_t ReadFG() const { return (m_fg | (~m_zfg << 7) | 0x7e) & 0xff; }
  void    WriteFG(uint8_t data);

  // At the start of vblank (MAME's check_vint_irq)
  void Tick();

  void Reset();
  void SaveState(CBlockFile *file, const std::string &block);
  void LoadState(CBlockFile *file, const std::string &block);

  /*
   * Init(link, server, address, port, frameSync):
   *
   * With a server, frames go to the next machine at address:port; without
   * one the board is linked to itself. frameSync: MAME's -comm_framesync, the
   * machines wait for each other's vsync (lock step).
   */
  void Init(Link link, std::shared_ptr<CNetServer> server, const std::string &address, uint16_t port, bool frameSync);

  CSystem32Comm();
  ~CSystem32Comm();

private:
  // Where each EPROM keeps things in the shared memory
  struct Layout
  {
    int  status;          // the link status: linking, 1 established, FF failed
    int  failed;          // (15033 reports the failure in another byte)
    uint8_t linking;      // the status while linking
    int  mode;            // the game's role
    uint8_t master, slave, relay;
    int  id, count;       // the board's id and the number of cabinets
    int  ready;           // the game's ready-to-send flag (cleared each frame)
    int  txStart;         // this cabinet's data
    int  rxStart, rxBias; // cabinet n's data at rxStart + (n - rxBias) * frameSize
    int  frameSize;
  };
  static const Layout s_layouts[];

  void Handshake15033();
  int  ReadFrame(bool wait = false);
  void SendData(uint8_t frameType, int frameStart, int frameSize);
  void SendFrame();
  bool LinesOpen() const;
  void ConnectProc();
  void Established();

  Link     m_linkType = Link::NONE;
  const Layout *m_layout = nullptr;
  int      m_dataSize = 0;

  uint8_t  m_shared[0x800];
  uint8_t  m_zfg = 0;             // the Z80 side's flip gate (FG bit 7 reads its inverse)
  uint8_t  m_cn = 0;              // board enable
  uint8_t  m_fg = 0;              // the V60 side's flip gate
  uint8_t  m_buffer0[0x100];
  bool     m_frameSync = false;
  uint8_t  m_linkEnable = 0;
  uint16_t m_linkTimer = 0;
  uint8_t  m_linkAlive = 0;       // 0 linking, 1 established, 2 failed
  uint8_t  m_linkID = 0;
  uint8_t  m_linkCount = 0;

  // Linked to itself: the frames sent, received at the next read
  std::deque<std::vector<uint8_t>> m_loopback;

  // Linked to other machines
  std::unique_ptr<CNetBoardLink> m_link;
  std::thread m_connectThread;
  std::atomic_bool m_connected = false;
  std::atomic_bool m_quit = false;
};

#endif  // INCLUDED_SYSTEM32COMM_H
