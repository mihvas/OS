
#include "common.h"

#include <iostream>
#include <string>
#include <fstream>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#ifdef _WIN32
    #include <windows.h>
#else
    #include <cerrno>
    #include <sys/socket.h>
#endif

int hex_value(char ch) {
    if (ch >= '0' && ch <= '9') {
        return ch - '0';
    }

    if (ch >= 'A' && ch <= 'F') {
        return ch - 'A' + 10;
    }

    if (ch >= 'a' && ch <= 'f') {
        return ch - 'a' + 10;
    }

    return -1;
}

bool url_decode(const std::string& value, std::string& result) {
    result.clear();

    for (size_t i = 0; i < value.size(); i++) {
        if (value[i] != '%') {
            result += value[i];
            continue;
        }

        if (i + 2 >= value.size()) {
            return false;
        }

        int high = hex_value(value[i + 1]);
        int low = hex_value(value[i + 2]);

        if (high < 0 || low < 0) {
            return false;
        }

        char ch = high * 16 + low;

        if (ch == '\0' || ch == '\n' || ch == '\r') {
            return false;
        }

        result += ch;
        i += 2;
    }

    return true;
}

bool parse_url(
    const std::string& url,
    std::string& host,
    int& port,
    std::string& path
) {
    const std::string prefix = "myprot://";

    if (url.compare(0, prefix.size(), prefix) != 0) {
        return false;
    }

    std::string address = url.substr(prefix.size());

    size_t slash = address.find('/');

    if (slash == std::string::npos) {
        return false;
    }

    std::string server = address.substr(0, slash);
    std::string encoded_path = address.substr(slash);

    size_t colon = server.rfind(':');

    port = SERVER_PORT;

    if (colon != std::string::npos) {
        host = server.substr(0, colon);
        port = atoi(server.substr(colon + 1).c_str());
    }
    else {
        host = server;
    }

    if (host.empty() || port < 1 || port > 65535) {
        return false;
    }

    if (!url_decode(encoded_path, path)) {
        return false;
    }

    return path.compare(0, 6, "/data/") == 0;
}

bool receive_file(Socket socket, unsigned long long file_size, const std::string& filename) {
    std::string temporary = filename + ".part";

    std::ofstream file(temporary, std::ios::binary);

    if (!file.is_open()) {
        std::cerr << "Cannot create file\n";
        return false;
    }

    char buffer[BUFFER_SIZE];
    unsigned long long received = 0;

    while (received < file_size) {
        size_t chunk = file_size - received < BUFFER_SIZE
            ? (size_t)(file_size - received)
            : BUFFER_SIZE;

        int result = recv(socket, buffer, (int)chunk, 0);

#ifdef _WIN32
        if (result == SOCKET_ERROR) {
            if (WSAGetLastError() == WSAEINTR) {
                continue;
            }

            break;
        }
#else
        if (result < 0) {
            if (errno == EINTR) {
                continue;
            }

            break;
        }
#endif

        if (result == 0) {
            break;
        }

        file.write(buffer, result);

        if (!file) {
            break;
        }

        received += result;

        double progress = (double)received * 100.0 / file_size;

        std::cout << "\rDownloading: "
                  << (int)progress << "%";

        std::cout.flush();
    }

    file.close();

    if (received != file_size || !file) {
        std::remove(temporary.c_str());

        std::cout << "\nDownload failed\n";
        return false;
    }

#ifdef _WIN32
    if (!MoveFileExA(
        temporary.c_str(),
        filename.c_str(),
        MOVEFILE_REPLACE_EXISTING
    )) {
        std::remove(temporary.c_str());

        std::cout << "\nCannot rename downloaded file\n";
        return false;
    }
#else
    if (std::rename(temporary.c_str(), filename.c_str()) != 0) {
        std::remove(temporary.c_str());

        std::cout << "\nCannot rename downloaded file\n";
        return false;
    }
#endif

    std::cout << "\nDownload completed: " << filename << "\n";

    return true;
}

int main(int argc, char* argv[]) {
    if (argc != 2) {
        std::cout << "Usage: client myprot://host:port/data/file\n";
        return 1;
    }

    if (network_init() != 0) {
        std::cerr << "Cannot initialize network\n";
        return 1;
    }

    std::string host;
    std::string path;
    int port;

    if (!parse_url(argv[1], host, port, path)) {
        std::cerr << "Invalid URL\n";
        network_cleanup();
        return 1;
    }

    Socket server = connect_to_server(host.c_str(), port);

    if (server == INVALID_SOCKET) {
        std::cerr << "Cannot connect to server\n";
        network_cleanup();
        return 1;
    }

    std::string request = "GET " + path + "\n";

    if (send_all(server, request.data(), request.size()) != 0) {
        std::cerr << "Cannot send request\n";
        close_socket(server);
        network_cleanup();
        return 1;
    }

    char response[MAX_REQUEST_SIZE];

    if (receive_line(server, response, sizeof(response)) != 0) {
        std::cerr << "Cannot receive response\n";
        close_socket(server);
        network_cleanup();
        return 1;
    }

    if (strncmp(response, "ERR ", 4) == 0) {
        std::cerr << "Server error: " << response << "\n";
        close_socket(server);
        network_cleanup();
        return 1;
    }

    unsigned long long file_size;

    if (sscanf(response, "OK %llu", &file_size) != 1) {
        std::cerr << "Invalid server response\n";
        close_socket(server);
        network_cleanup();
        return 1;
    }

    size_t slash = path.find_last_of('/');

    std::string filename = path.substr(slash + 1);

    std::cout << "File: " << filename << "\n";
    std::cout << "Size: " << file_size << " bytes\n";

    bool success = receive_file(server, file_size, filename);

    close_socket(server);
    network_cleanup();

    return success ? 0 : 1;
}
