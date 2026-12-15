#include "Sockets.h"

#include "NetworkClient.h"

#include <cstring>
#include <iostream>
#include <utility>

NetworkClient::NetworkClient(const std::string& host, const uint16_t port) : currentState(State::Connecting) {
    recvThread = std::thread(&NetworkClient::connectThreadFunc, this, host, port);
}

NetworkClient::NetworkClient(const SocketHandle connectedSocket) : sockFd(connectedSocket), currentState(State::Connected) {
    sockets::configure(static_cast<sockets::Handle>(connectedSocket));
    sendThread = std::thread(&NetworkClient::sendThreadFunc, this);
    recvThread = std::thread(&NetworkClient::recvThreadFunc, this);
}

NetworkClient::~NetworkClient() {
    NetworkClient::disconnect();
}

void NetworkClient::connectThreadFunc(const std::string& host, const uint16_t port) {
    sockets::start();
    addrinfo hints{};
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;
    addrinfo* addresses = nullptr;
    if (getaddrinfo(host.c_str(), std::to_string(port).c_str(), &hints, &addresses) != 0 || addresses == nullptr) {
        close("Unknown address: " + host);
        return;
    }
    const sockets::Handle fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd == sockets::NONE) {
        freeaddrinfo(addresses);
        close("Could not create a socket");
        return;
    }
    sockFd = static_cast<SocketHandle>(fd);
    sockets::configure(fd);

    // Non-blocking, so that the attempt can be cancelled and doesn't take a minute to fail.
    sockets::setBlocking(fd, false);
    int error = ::connect(fd, addresses->ai_addr, static_cast<socklen_t>(addresses->ai_addrlen)) == 0 ? 0 : sockets::lastError();
    freeaddrinfo(addresses);
    if (sockets::connecting(error)) {
        error = sockets::TIMED_OUT;
        for (int waited = 0; waited < CONNECT_TIMEOUT_MS && !shutdownRequested; waited += 50) {
            if (!sockets::waitConnected(fd, 50)) continue;
            socklen_t size = sizeof(error);
            getsockopt(fd, SOL_SOCKET, SO_ERROR, reinterpret_cast<char*>(&error), &size);
            break;
        }
    }
    if (shutdownRequested) return;
    if (error != 0) {
        close("No server at " + host + " (" + sockets::describe(error) + ")");
        return;
    }
    sockets::setBlocking(fd, true);
    std::cout << "[Network] Connected to " << host << ":" << port << std::endl;
    {
        // disconnect() joins this thread before it looks at sendThread.
        sendThread = std::thread(&NetworkClient::sendThreadFunc, this);
        State expected = State::Connecting;
        currentState.compare_exchange_strong(expected, State::Connected);
    }
    recvThreadFunc();
}

// Called by the threads when the connection ends; disconnect() cleans up.
void NetworkClient::close(const std::string& why) {
    {
        std::lock_guard<std::mutex> lock(reasonMutex);
        if (currentState == State::Closed) return;
        reason = why;
        currentState = State::Closed;
    }
    { std::lock_guard<std::mutex> lock(sendMutex); }
    sendCv.notify_all();
    if (!shutdownRequested) std::cerr << "[Network] " << why << std::endl;
}

std::string NetworkClient::closeReason() {
    std::lock_guard<std::mutex> lock(reasonMutex);
    return reason;
}

void NetworkClient::disconnect() {
    {
        std::lock_guard<std::mutex> lock(sendMutex);
        shutdownRequested = true;
    }
    sendCv.notify_all();
    if (sockFd != NO_SOCKET) shutdown(static_cast<sockets::Handle>(sockFd.load()), sockets::SHUT_BOTH); // wakes the threads
    if (recvThread.joinable()) recvThread.join();
    if (sendThread.joinable()) sendThread.join();
    const SocketHandle fd = sockFd.exchange(NO_SOCKET);
    if (fd != NO_SOCKET) sockets::close(static_cast<sockets::Handle>(fd));
    currentState = State::Closed;
}

void NetworkClient::sendPacket(const uint8_t type, const std::vector<uint8_t>& payload) {
    if (currentState == State::Closed) return;
    if (1 + payload.size() > UINT16_MAX) {
        std::cerr << "[Network] Packet 0x" << std::hex << static_cast<int>(type) << std::dec
                  << " is too large: " << payload.size() << " bytes" << std::endl;
        return;
    }
    {
        std::lock_guard<std::mutex> lock(sendMutex);
        sendQueue.push({type, payload});
        queuedBytes += 3 + payload.size();
    }
    sendCv.notify_one();
}

std::vector<Packet> NetworkClient::processIncoming() {
    std::lock_guard<std::mutex> lock(incomingMutex);
    return std::exchange(incomingQueue, {});
}

bool NetworkClient::readExact(uint8_t* buffer, const size_t length) {
    size_t totalRead = 0;
    while (totalRead < length) {
        if (shutdownRequested || currentState == State::Closed) return false;
        const auto n = recv(static_cast<sockets::Handle>(sockFd.load()), reinterpret_cast<char*>(buffer + totalRead),
                            static_cast<int>(length - totalRead), 0);
        if (n < 0 && sockets::interrupted()) continue;
        if (n <= 0) return false;
        totalRead += static_cast<size_t>(n);
    }
    return true;
}

void NetworkClient::recvThreadFunc() {
    while (!shutdownRequested) {
        uint8_t header[2];
        if (!readExact(header, 2)) break;
        const size_t length = static_cast<size_t>(header[0]) << 8 | header[1];
        if (length < 1) {
            close("Invalid data received");
            return;
        }
        std::vector<uint8_t> data(length);
        if (!readExact(data.data(), length)) break;

        std::lock_guard<std::mutex> lock(incomingMutex);
        if (incomingQueue.size() >= MAX_QUEUED_PACKETS) break;
        incomingQueue.push_back({data[0], std::vector<uint8_t>(data.begin() + 1, data.end())});
    }
    close("Connection lost");
}

void NetworkClient::sendThreadFunc() {
    while (true) {
        Packet packet;
        {
            std::unique_lock<std::mutex> lock(sendMutex);
            sendCv.wait(lock, [this] {
                return !sendQueue.empty() || shutdownRequested || currentState == State::Closed;
            });
            if (shutdownRequested || currentState == State::Closed) return;
            packet = std::move(sendQueue.front());
            sendQueue.pop();
        }
        const size_t length = 1 + packet.payload.size();
        std::vector<uint8_t> frame;
        frame.reserve(2 + length);
        frame.push_back(static_cast<uint8_t>(length >> 8));
        frame.push_back(static_cast<uint8_t>(length & 0xFF));
        frame.push_back(packet.type);
        frame.insert(frame.end(), packet.payload.begin(), packet.payload.end());

        size_t totalSent = 0;
        while (totalSent < frame.size()) {
            const auto n = send(static_cast<sockets::Handle>(sockFd.load()), reinterpret_cast<const char*>(frame.data() + totalSent),
                                static_cast<int>(frame.size() - totalSent), sockets::SEND_FLAGS);
            if (n < 0 && sockets::interrupted()) continue;
            if (n <= 0) {
                close("Connection lost");
                return;
            }
            totalSent += static_cast<size_t>(n);
        }
        queuedBytes -= frame.size();
    }
}

TcpListener::TcpListener(const uint16_t port) {
    sockets::start();
    const sockets::Handle fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd == sockets::NONE) return;
#ifdef _WIN32
    // SO_REUSEADDR means something else on Windows: another program could take over the port.
    sockets::setOption(fd, SOL_SOCKET, SO_EXCLUSIVEADDRUSE, 1);
#else
    sockets::setOption(fd, SOL_SOCKET, SO_REUSEADDR, 1);
#endif
    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_port = htons(port);
    address.sin_addr.s_addr = htonl(INADDR_ANY);
    if (bind(fd, reinterpret_cast<sockaddr*>(&address), sizeof(address)) != 0 || listen(fd, 8) != 0) {
        std::cerr << "[Network] Port " << port << " is not available: " << sockets::describe(sockets::lastError()) << std::endl;
        sockets::close(fd);
        return;
    }
    sockets::setBlocking(fd, false);
    sockFd = static_cast<SocketHandle>(fd);
    std::cout << "[Network] Listening on port " << port << std::endl;
}

TcpListener::~TcpListener() {
    if (listening()) sockets::close(static_cast<sockets::Handle>(sockFd));
}

std::vector<std::unique_ptr<Connection>> TcpListener::accept() {
    std::vector<std::unique_ptr<Connection>> connections;
    while (listening()) {
        const sockets::Handle fd = ::accept(static_cast<sockets::Handle>(sockFd), nullptr, nullptr);
        if (fd == sockets::NONE) break;
        sockets::setBlocking(fd, true); // some systems copy this from the listening socket
        connections.push_back(std::make_unique<NetworkClient>(static_cast<SocketHandle>(fd)));
    }
    return connections;
}
