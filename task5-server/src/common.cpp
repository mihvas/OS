
#include "common.h"

#include <unistd.h>
#include <signal.h>
#include <cerrno>
#include <cstring>
#include <cstdio>
#include <sys/socket.h>
#include <netinet/in.h>
#include <netdb.h>
#include <arpa/inet.h>

// Initialization
int network_init() {
    signal(SIGPIPE, SIG_IGN);
    return 0;
}

void network_cleanup() {
}

// Close socket
void close_socket(Socket socket) {
    if (socket != INVALID_SOCKET) {
        close(socket);
    }
}

// Create server socket
Socket create_server_socket(int port) {
    Socket server = socket(AF_INET, SOCK_STREAM, 0);

    if (server == INVALID_SOCKET) {
        return -1;
    }

    int opt = 1;

    setsockopt(server, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));

    struct sockaddr_in address{};

    address.sin_family = AF_INET;
    address.sin_port = htons(port);
    address.sin_addr.s_addr = INADDR_ANY;

    if (bind(server, (struct sockaddr*)&address, sizeof(address)) < 0) {
        close_socket(server);
        return -1;
    }

    if (listen(server, BACKLOG) < 0) {
        close_socket(server);
        return -1;
    }

    return server;
}

// Connect to server
Socket connect_to_server(const char* host, int port) {
    struct addrinfo hints{};
    struct addrinfo* result = nullptr;

    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;

    char port_str[10];
    snprintf(port_str, sizeof(port_str), "%d", port);

    if (getaddrinfo(host, port_str, &hints, &result) != 0) {
        return INVALID_SOCKET;
    }

    Socket connected = INVALID_SOCKET;

    for (struct addrinfo* addr = result; addr != nullptr; addr = addr->ai_next) {
        Socket candidate = socket(addr->ai_family, addr->ai_socktype, 0);

        if (candidate == INVALID_SOCKET) {
            continue;
        }

        if (connect(candidate, addr->ai_addr, addr->ai_addrlen) == 0) {
            connected = candidate;
            break;
        }

        close_socket(candidate);
    }

    freeaddrinfo(result);

    return connected;
}

// Send all data
int send_all(Socket socket, const void* data, size_t size) {
    const char* buffer = (const char*)data;
    size_t sent = 0;

    while (sent < size) {
        int result = send(
            socket,
            buffer + sent,
            size - sent,
            MSG_NOSIGNAL
        );

        if (result < 0) {
            if (errno == EINTR) {
                continue;
            }

            return -1;
        }

        if (result == 0) {
            return -1;
        }

        sent += result;
    }

    return 0;
}

// Receive one line
int receive_line(Socket socket, char* buffer, size_t size) {
    size_t received = 0;

    while (received < size - 1) {
        char ch;

        int result = recv(socket, &ch, 1, 0);

        if (result < 0) {
            if (errno == EINTR) {
                continue;
            }

            return -1;
        }

        if (result == 0) {
            return -1;
        }

        if (ch == '\n') {
            buffer[received] = '\0';

            if (received > 0 && buffer[received - 1] == '\r') {
                buffer[received - 1] = '\0';
            }

            return 0;
        }

        buffer[received++] = ch;
    }

    buffer[received] = '\0';
    return -1;
}
