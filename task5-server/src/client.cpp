
#include "common.h"

#include <iostream>
#include <fstream>
#include <sstream>
#include <string>
#include <filesystem>
#include <algorithm>
#include <cctype>
#include <cstdio>

namespace fs = std::filesystem;

// --------------------------------------------------
// URL parsing
// --------------------------------------------------

int hex_value(char ch) {
    if (ch >= '0' && ch <= '9') {
        return ch - '0';
    }

    if (ch >= 'a' && ch <= 'f') {
        return ch - 'a' + 10;
    }

    if (ch >= 'A' && ch <= 'F') {
        return ch - 'A' + 10;
    }

    return -1;
}

bool url_decode(const std::string& input, std::string& output) {
    output.clear();

    for (size_t i = 0; i < input.size(); ++i) {
        if (input[i] != '%') {
            output += input[i];
            continue;
        }

        if (i + 2 >= input.size()) {
            return false;
        }

        int high = hex_value(input[i + 1]);
        int low = hex_value(input[i + 2]);

        if (high < 0 || low < 0) {
            return false;
        }

        char decoded = static_cast<char>((high << 4) | low);

        if (decoded == '\0' || decoded == '\n' || decoded == '\r') {
            return false;
        }

        output += decoded;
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

    if (url.rfind(prefix, 0) != 0) {
        return false;
    }

    std::string address = url.substr(prefix.size());

    size_t slash = address.find('/');

    if (slash == std::string::npos) {
        return false;
    }

    std::string authority = address.substr(0, slash);
    std::string encoded_path = address.substr(slash);

    if (
        authority.empty() ||
        authority.find('@') != std::string::npos ||
        authority.find('?') != std::string::npos ||
        authority.find('#') != std::string::npos
    ) {
        return false;
    }

    size_t colon = authority.rfind(':');

    if (colon == std::string::npos) {
        host = authority;
        port = CUSTOM_PORT;
    } else {
        host = authority.substr(0, colon);

        std::string port_string = authority.substr(colon + 1);

        if (
            port_string.empty() ||
            !std::all_of(
                port_string.begin(),
                port_string.end(),
                [](unsigned char ch) {
                    return std::isdigit(ch);
                }
            )
        ) {
            return false;
        }

        try {
            size_t used = 0;
            long value = std::stol(port_string, &used);

            if (used != port_string.size() || value < 1 || value > 65535) {
                return false;
            }

            port = static_cast<int>(value);
        }
        catch (...) {
            return false;
        }
    }

    if (host.empty()) {
        return false;
    }

    if (
        encoded_path.find('?') != std::string::npos ||
        encoded_path.find('#') != std::string::npos
    ) {
        return false;
    }

    if (!url_decode(encoded_path, path)) {
        return false;
    }

    if (path.rfind("/data/", 0) != 0) {
        return false;
    }

    return true;
}

// --------------------------------------------------
// File receiving
// --------------------------------------------------

int receive_file(
    Socket socket,
    std::ofstream& file,
    uint64_t file_size
) {
    char buffer[BUFFER_SIZE];

    uint64_t received = 0;

    while (received < file_size) {
        size_t chunk = static_cast<size_t>(
            std::min<uint64_t>(
                file_size - received,
                sizeof(buffer)
            )
        );

#ifdef _WIN32
        int result = recv(
            socket,
            buffer,
            static_cast<int>(chunk),
            0
        );
#else
        ssize_t result = recv(
            socket,
            buffer,
            chunk,
            0
        );
#endif

        if (result == 0) {
            std::cerr << "Connection closed during download\n";
            return NET_CONNECTION_CLOSED;
        }

        if (result < 0) {
#ifdef _WIN32
            if (WSAGetLastError() == WSAEINTR) {
                continue;
            }
#else
            if (errno == EINTR) {
                continue;
            }
#endif

            return NET_ERROR;
        }

        file.write(buffer, result);

        if (!file) {
            std::cerr << "Cannot write to local file\n";
            return NET_ERROR;
        }

        received += static_cast<uint64_t>(result);

        double progress = file_size == 0
            ? 100.0
            : static_cast<double>(received) * 100.0 / file_size;

        std::cout << "\rDownloaded: "
                  << received << " / " << file_size
                  << " bytes (" << static_cast<int>(progress) << "%)"
                  << std::flush;
    }

    std::cout << '\n';

    return NET_SUCCESS;
}

// --------------------------------------------------
// Main
// --------------------------------------------------

int main(int argc, char* argv[]) {
    if (argc != 2) {
        std::cerr
            << "Usage: client myprot://host:port/data/file\n";

        return 1;
    }

    std::string host;
    std::string path;
    int port = CUSTOM_PORT;

    if (!parse_url(argv[1], host, port, path)) {
        std::cerr << "Invalid URL\n";
        return 1;
    }

    if (network_init() != NET_SUCCESS) {
        std::cerr << "Network initialization failed\n";
        return 1;
    }

    Socket server = connect_to_server(host.c_str(), port);

    if (server == SOCKET_INVALID) {
        std::cerr << "Cannot connect to server\n";

        network_cleanup();
        return 1;
    }

    std::string request = "GET " + path + "\n";

    if (send_all(server, request.data(), request.size()) != NET_SUCCESS) {
        std::cerr << "Cannot send request\n";

        close_socket(server);
        network_cleanup();

        return 1;
    }

    char response[MAX_REQUEST_SIZE + 1]{};

    if (receive_line(server, response, sizeof(response)) != NET_SUCCESS) {
        std::cerr << "Cannot receive server response\n";

        close_socket(server);
        network_cleanup();

        return 1;
    }

    std::istringstream input(response);

    std::string status;
    input >> status;

    if (status == "ERR") {
        std::string message;
        std::getline(input, message);

        std::cerr << "Server error:" << message << '\n';

        close_socket(server);
        network_cleanup();

        return 1;
    }

    if (status != "OK") {
        std::cerr << "Invalid server response\n";

        close_socket(server);
        network_cleanup();

        return 1;
    }

    uint64_t file_size = 0;

    std::string size_string;
    std::string extra;

    input >> size_string;

    if (size_string.empty() || (input >> extra)) {
        std::cerr << "Invalid file size\n";

        close_socket(server);
        network_cleanup();

        return 1;
    }

    try {
        size_t used = 0;

        file_size = std::stoull(size_string, &used);

        if (used != size_string.size()) {
            throw std::invalid_argument("Invalid size");
        }
    }
    catch (...) {
        std::cerr << "Invalid file size\n";

        close_socket(server);
        network_cleanup();

        return 1;
    }

    // Получаем имя файла.
    fs::path filename = fs::path(path).filename();

    if (filename.empty() || filename == "." || filename == "..") {
        std::cerr << "Invalid filename\n";

        close_socket(server);
        network_cleanup();

        return 1;
    }

    fs::path temporary = filename.string() + ".part";

    std::ofstream file(
        temporary,
        std::ios::binary | std::ios::trunc
    );

    if (!file) {
        std::cerr << "Cannot create local file: "
                  << temporary << '\n';

        close_socket(server);
        network_cleanup();

        return 1;
    }

    std::cout << "Connected to " << host << ':' << port << '\n';
    std::cout << "File: " << filename << '\n';
    std::cout << "Size: " << file_size << " bytes\n";

    int result = receive_file(server, file, file_size);

    file.close();
    close_socket(server);
    network_cleanup();

    if (result != NET_SUCCESS || !file) {
        file.close();

        fs::remove(temporary);

        std::cerr << "Download failed\n";

        return 1;
    }

    std::error_code error;

    fs::rename(temporary, filename, error);

    if (error) {
        fs::remove(temporary);

        std::cerr << "Cannot rename downloaded file: "
                  << error.message() << '\n';

        return 1;
    }

    std::cout << "Download completed: " << filename << '\n';

    return 0;
}
