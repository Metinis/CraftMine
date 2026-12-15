#ifndef CRAFTMINE_NETWORKCLIENT_H
#define CRAFTMINE_NETWORKCLIENT_H
#pragma once

#include <cstdint>
#include <string>
#include <vector>
#include <queue>
#include <mutex>
#include <condition_variable>
#include <thread>
#include <atomic>
#include "Connection.h"

// Wide enough for the sockets of every system (see Sockets.h).
using SocketHandle = intptr_t;
constexpr SocketHandle NO_SOCKET = -1;

// A packet connection over TCP. Frames are [u16 length (big-endian)][u8 type][payload].
class NetworkClient : public Connection {
public:
    // Connects in the background, see state().
    NetworkClient(const std::string& host, uint16_t port);
    // Takes over a connected socket (see TcpListener).
    explicit NetworkClient(SocketHandle connectedSocket);
    ~NetworkClient() override;

    State state() override { return currentState; }
    std::string closeReason() override;
    void disconnect() override;

    void sendPacket(uint8_t type, const std::vector<uint8_t>& payload) override;
    std::vector<Packet> processIncoming() override;
    size_t pendingBytes() override { return queuedBytes; }

private:
    static constexpr int CONNECT_TIMEOUT_MS = 8000;
    static constexpr size_t MAX_QUEUED_PACKETS = 100000; // the main thread has stopped reading

    void connectThreadFunc(const std::string& host, uint16_t port);
    void recvThreadFunc();
    void sendThreadFunc();

    void close(const std::string& reason);
    bool readExact(uint8_t* buffer, size_t length);

    std::atomic<SocketHandle> sockFd{NO_SOCKET};
    std::atomic<State> currentState;
    std::atomic<bool> shutdownRequested{false};
    std::atomic<size_t> queuedBytes{0};

    std::thread recvThread; // also makes the connection
    std::thread sendThread;

    std::string reason;
    std::mutex reasonMutex;

    std::vector<Packet> incomingQueue;
    std::mutex incomingMutex;

    std::queue<Packet> sendQueue;
    std::mutex sendMutex;
    std::condition_variable sendCv;
};

// Accepts guests from the local network.
class TcpListener : public Listener {
public:
    explicit TcpListener(uint16_t port);
    ~TcpListener() override;

    bool listening() const { return sockFd != NO_SOCKET; }
    std::vector<std::unique_ptr<Connection>> accept() override;

private:
    SocketHandle sockFd = NO_SOCKET;
};

#endif //CRAFTMINE_NETWORKCLIENT_H
