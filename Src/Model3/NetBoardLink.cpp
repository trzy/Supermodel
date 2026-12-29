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
 * NetBoardLink.cpp
 *
 * Implementation of the CNetBoardLink class. Refer to NetBoardLink.h.
 */

#include "NetBoardLink.h"

#include "OSD/Logger.h"
#include <cstring>

// Join is only a MessageHeader (with LinkType::joinID). Data is a
// MessageHeader (with LinkType::dataID), then the block of data.
using NetProtocol::MessageHeader;


/******************************************************************************
 Send and Receive
******************************************************************************/

void CNetBoardLink::Send(const void *data, size_t length)
{
  std::shared_ptr<CTCPConnection> output;
  {
    std::lock_guard<std::mutex> lock(m_mutex);
    output = m_output;
  }
  if (!output)
    return;
  MessageHeader header(m_type.dataID, sizeof(MessageHeader) + length);
  std::vector<uint8_t> message(header.size);
  memcpy(message.data(), &header, sizeof(header));
  if (length > 0)
    memcpy(message.data() + sizeof(header), data, length);
  output->Send(std::move(message));
}

// Caller must hold m_mutex
bool CNetBoardLink::LinkBroken(void) const
{
  return !m_input || (m_output && !m_output->IsOpen());
}

std::vector<uint8_t> &CNetBoardLink::Receive(void)
{
  std::unique_lock<std::mutex> lock(m_mutex);
  m_condition.wait(lock, [this] { return !m_queue.empty() || LinkBroken(); });
  if (m_queue.empty())
    m_received.clear();
  else
  {
    m_received = std::move(m_queue.front());
    m_queue.pop_front();
  }
  return m_received;
}

bool CNetBoardLink::CheckDataAvailable(void)
{
  std::lock_guard<std::mutex> lock(m_mutex);
  return !m_queue.empty();
}


/******************************************************************************
 Connections
******************************************************************************/

bool CNetBoardLink::Connect(void)
{
  {
    std::lock_guard<std::mutex> lock(m_mutex);
    if (m_output && m_output->IsOpen())
      return true;
  }
  std::shared_ptr<CTCPConnection> output = m_server->Connect(m_address, m_port);
  if (!output)
    return false;
  output->Send(MessageHeader(m_type.joinID, sizeof(MessageHeader)));
  std::lock_guard<std::mutex> lock(m_mutex);
  m_output = output;
  return true;
}

bool CNetBoardLink::Connected(void)
{
  std::lock_guard<std::mutex> lock(m_mutex);
  return m_input && m_output && m_output->IsOpen();
}

bool CNetBoardLink::OnJoin(const std::shared_ptr<CTCPConnection> &connection)
{
  std::lock_guard<std::mutex> lock(m_mutex);
  if (m_input && m_input != connection && m_input->IsOpen())
  {
    ErrorLog("%s: %s tried to link, but %s is the previous machine. Make sure that each machine has a different next machine.", m_type.name, connection->GetPeerName().c_str(), m_input->GetPeerName().c_str());
    return false;
  }
  m_input = connection;
  m_condition.notify_all();
  return true;
}

bool CNetBoardLink::OnData(const std::shared_ptr<CTCPConnection> &connection, const uint8_t *message, size_t size)
{
  std::lock_guard<std::mutex> lock(m_mutex);
  if (connection != m_input)
  {
    ErrorLog("%s: %s sent data before it linked.", m_type.name, connection->GetPeerName().c_str());
    return false;
  }
  m_queue.emplace_back(message + sizeof(MessageHeader), message + size);
  m_condition.notify_all();
  return true;
}

void CNetBoardLink::OnDisconnect(const std::shared_ptr<CTCPConnection> &connection)
{
  std::lock_guard<std::mutex> lock(m_mutex);
  if (connection == m_input)
    m_input.reset();
  m_condition.notify_all();   // also for the output connection
}

CNetBoardLink::CNetBoardLink(std::shared_ptr<CNetServer> server, const LinkType &type, const std::string &address, uint16_t port)
  : m_server(std::move(server)),
    m_type(type),
    m_address(address),
    m_port(port)
{
  m_joinHandler = m_server->RegisterHandler(m_type.joinID, [this](const std::shared_ptr<CTCPConnection> &connection, const uint8_t *, size_t size)
  {
    return size == sizeof(MessageHeader) && OnJoin(connection);
  });
  m_dataHandler = m_server->RegisterHandler(m_type.dataID, [this](const std::shared_ptr<CTCPConnection> &connection, const uint8_t *message, size_t size)
  {
    return OnData(connection, message, size);
  });
  m_disconnectHandler = m_server->RegisterDisconnectHandler([this](const std::shared_ptr<CTCPConnection> &connection)
  {
    OnDisconnect(connection);
  });

  // Only now: the server closes a connection whose Join has no handler yet. If
  // it cannot listen, emulation continues.
  m_server->Start();
}

CNetBoardLink::~CNetBoardLink(void)
{
  m_joinHandler.Reset();
  m_dataHandler.Reset();
  m_disconnectHandler.Reset();
  if (m_output)
    m_output->Close();
}
