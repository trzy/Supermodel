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
 * NamcoSystem22Link.h
 *
 * The C139 SCI, the serial chip that links System 22 cabinets (Ridge Racer 2,
 * Rave Racer, Ace Driver, Victory Lap, Cyber Commando, Cyber Cycles, Tokyo Wars;
 * Dirt Dash, Aqua Jet and Air Combat 22 send nothing by it). MAME has no model of it
 * (its register 0 reads 4, writes are ignored); this one is worked out from
 * Ridge Racer 2's driver (the interrupt handler at 1BE4C, the frame builder at
 * 1C5CA, the sender at 1BF38) and agrees with the model of the
 * namco22-decompile project (Cyber Sled's "masked interrupt" mode).
 *
 * The buffer: 0x2000 words of 9 bits (an 8K x 9 SRAM). Words 0000-0FFF are
 * where a game builds what it sends; 1000-1FFF are the receive ring. Bit 8
 * marks the last word of a frame: with FIFO control bit 0 set, a write takes
 * bit 8 from FIFO control bit 1 (the game sets it for the checksum word),
 * otherwise from the data.
 *
 * The registers (16-bit, at 0, 2, ... E):
 *   0 status        read: 1 frame error, 2 a frame received, 4 the
 *                   transmitter idle. Writing clears "received" (bit 1 = 0).
 *   1 interrupt     mask, 1 = masked: bit 1 received, bit 2 transmitter
 *                   idle. The chip interrupts for each unmasked cause and
 *                   masks it as it does; the game unmasks them again.
 *   2 FIFO control  bit 0 the sync bit from bit 1 (see above)
 *   3 TX control    stored (the game sets bit 0 around a transfer)
 *   4               stored
 *   5 TX size       writing n starts sending n words from the TX pointer;
 *                   reads n while busy, then 0
 *   6 RX pointer    the receive ring's next word (low 12 bits)
 *   7 TX pointer    the first word to send (0000-1FFF; a pointer into the
 *                   ring relays a received frame). It wraps inside its half of
 *                   the buffer: Ridge Racer's three monitor version uses all of
 *                   0000-0FFF as a ring for what it sends. It moves on with
 *                   the words sent: Time Crisis II sends a message of more
 *                   than FF words in pieces and sets it for the first only
 *
 * The cabinets make a ring: each one's transmitter feeds the next one's
 * receiver, and the game relays the frames of the others. Between machines,
 * the frames sent during a video frame go to the next machine at its end
 * through CNetBoardLink (the Network options); with frame sync the machines
 * run in lock step. Without the network the receiver gets nothing, as a
 * cabinet with no link cable.
 */

#ifndef INCLUDED_NAMCOSYSTEM22LINK_H
#define INCLUDED_NAMCOSYSTEM22LINK_H

#include "Network/NetServer.h"
#include "Model3/NetBoardLink.h"
#include <atomic>
#include <cstdint>
#include <deque>
#include <functional>
#include <memory>
#include <string>
#include <thread>
#include <vector>

class CBlockFile;

namespace NamcoSystem22
{
  class CLink
  {
  public:
    // the buffer, by word (0-1FFF)
    uint16_t ReadRAM(unsigned index) const { return m_ram[index & 0x1FFF]; }
    void     WriteRAM(unsigned index, uint16_t data, uint16_t mask);
    uint16_t *RAM() { return m_ram; }      // (0x4000 bytes: saved with the board's state)

    // the registers (0-7)
    uint16_t ReadRegister(unsigned reg) const;
    void     WriteRegister(unsigned reg, uint16_t data, uint16_t mask);

    /*
     * Tick(raiseIRQ):
     *
     * Once a scan line: finishes a transfer, takes a received frame into the
     * ring, and interrupts for the unmasked causes. raiseIRQ raises the
     * board's SCI interrupt and returns false if the game has it disabled
     * (the chip tries again at the next tick).
     */
    void Tick(const std::function<bool()> &raiseIRQ);

    // An interrupt raised and not yet cleared by writing the status (register
    // 0): the chip's interrupt output, held until then (System 21's C148 sees
    // it as a level, so an acknowledge alone doesn't lose it)
    bool RequestPending() const { return m_request; }

    // Once a video frame: the frames sent go to the next machine, and the
    // previous machine's arrive
    void FrameSync();

    void Reset();
    void SaveState(CBlockFile *file);
    void LoadState(CBlockFile *file);

    /*
     * Init(server, type, address, port, frameSync):
     *
     * With a server, frames go to the next machine at address:port; without
     * one nothing is received. frameSync: the machines wait for each other at
     * each frame (lock step).
     */
    void Init(std::shared_ptr<CNetServer> server, const CNetBoardLink::LinkType &type, const std::string &address, uint16_t port, bool frameSync);

    /*
     * The machine's place on the cable. Ring (System 22): each machine's
     * transmitter feeds the next one's receiver. Sender and Relay (Driver's
     * Eyes and Ridge Racer's three monitor version, one transmitter wired to
     * the other machines' receivers): the
     * sender's frames go round the ring of instances, each relay taking them
     * and passing them on; what comes back to the sender is dropped.
     */
    enum class Role { Ring, Sender, Relay };
    void SetRole(Role role) { m_role = role; }

    CLink();
    ~CLink();

  private:
    static constexpr unsigned RING = 0x1000;          // the receive ring's first word
    static constexpr unsigned MAX_FRAME = 0x200;      // words in one transfer
    static constexpr size_t   MAX_QUEUE = 64;         // frames held each way

    void Transmit(unsigned pointer, unsigned count);
    void Place(const std::vector<uint16_t> &frame);
    void ConnectProc();
    void SendBlock(const std::deque<std::vector<uint16_t>> &frames);
    bool ReceiveBlock(std::deque<std::vector<uint16_t>> &frames);

    uint16_t m_ram[0x2000];
    uint16_t m_reg[8];
    bool     m_received = false;    // a frame is in the ring, not yet acknowledged
    unsigned m_txBusy = 0;          // ticks until the transfer is done
    std::deque<std::vector<uint16_t>> m_sent;      // to the next machine
    std::deque<std::vector<uint16_t>> m_incoming;  // from the previous machine

    std::unique_ptr<CNetBoardLink> m_link;
    std::thread m_connectThread;
    std::atomic_bool m_connected = false;
    std::atomic_bool m_quit = false;
    bool m_frameSync = true;
    bool m_lost = false;
    const char *m_name = "";   // the type of link, for the log
    Role m_role = Role::Ring;
    bool m_request = false;
  };
}

#endif  // INCLUDED_NAMCOSYSTEM22LINK_H
