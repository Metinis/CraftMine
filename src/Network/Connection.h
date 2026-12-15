#ifndef CRAFTMINE_CONNECTION_H
#define CRAFTMINE_CONNECTION_H
#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "PacketTypes.h"

// One end of a link that carries packets in order, whatever the transport (TCP, Steam, or the
// host's own link to the server inside its game). Used from the main thread only.
class Connection {
public:
    enum class State { Connecting, Connected, Closed };

    virtual ~Connection() = default;

    virtual State state() = 0;
    // Why the connection closed or could not be made; empty if unknown.
    virtual std::string closeReason() { return ""; }
    virtual void disconnect() = 0;

    virtual void sendPacket(uint8_t type, const std::vector<uint8_t>& payload) = 0;
    virtual std::vector<Packet> processIncoming() = 0;

    // Bytes that were sent but haven't left this computer. The host paces chunks with it.
    virtual size_t pendingBytes() { return 0; }
};

// Where a host gets its guests from.
class Listener {
public:
    virtual ~Listener() = default;
    virtual std::vector<std::unique_ptr<Connection>> accept() = 0;
};

#endif //CRAFTMINE_CONNECTION_H
