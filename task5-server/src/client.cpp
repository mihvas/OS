
#include "common.h"

#include <iostream>
#include <string>
#include <fstream>
#include <filesystem>
#include <cstdio>
#include <cstring>
#include <cstdlib>
#include <algorithm>

#ifdef _WIN32
    #define NOMINMAX
    #include <windows.h>
#else
    #include <cerrno>
    #include <sys/socket.h>
#endif

int hex_value(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

std::string url_decode(const std::string& value) {
    std::string result;

    for (size_t i = 0; i < value.size(); i++) {
        if (value[i] == '%' && i + 2 < value.size()) {
            int high = hex_value(value[i + 1]);
            int low = hex_value(value[i + 2]);

            if (high >= 0 && low >= 0) {
                result += static_cast<char>(high * 16 + low);
                i += 2;
                continue;
            }
        }

        result += value[i];
    }

    return result;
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

    size_t host_start = prefix.size();
    size_t path_start = url.find('/', host_start);

    if (path_start == std::string::npos) {
        return false;
    }

    std::string address = url.substr(
        host_start,
        path_start - host_start
    );

    size_t colon = address.rfind(':');

    if (colon == std::string::npos) {
        return false;
    }

    host = address.substr(0, colon);

    try {
        port = std::stoi(address.substr(colon + 1));
    }
    catch (...) {
        return false;
    }

    if (host.empty() || port < 1 || port > 65535) {
        return false;
    }

    path = url_decode(url.substr(path_start));

    return true;
}

bool receive_file(
    Socket socket,
    unsigned long long file_size,
    const std::string& filename
) {
    std::string temporary = filename + ".part";

    std::ofstream output(temporary, std::ios::binary);

    if (!output) {
        std::cerr << "Cannot create file: " << temporary << '\n';
        return false;
    }

    char buffer[BUFFER_SIZE];

    unsigned long long received = 0;

    while (received < file_size) {
        size_t chunk = static_cast<size_t>(
            std::min<unsigned long long>(
                BUFFER_SIZE,
                file_size - received
            )
        );

        int result = recv(socket, buffer, static_cast<int>(chunk), 0);

#ifdef _WIN32
        if (result == SOCKET_ERROR) {
            if (WSAGetLastError() == WSAEINTR) {
                continue;
            }

            std::cerr << "\nReceive error: "
                      << WSAGetLastError() << '\n';
            break;
        }
#else
        if (result < 0) {
            if (errno == EINTR) {
                continue;
            }

            std::cerr << "\nReceive error\n";
            break;
        }
#endif

        if (result == 0) {
            break;
        }

        output.write(buffer, result);

        if (!output) {
            std::cerr << "\nFile write error\n";
            break;
        }

        received += result;

        int percent = static_cast<int>(
            received * 100 / file_size
        );

        std::cout << "\rDownloading: "
                  << percent << "%" << std::flush;
    }

    output.close();

    if (received != file_size || !output) {
        std::remove(temporary.c_str());
        std::cerr << "\nDownload failed\n";
        return false;
    }

#ifdef _WIN32
    if (!MoveFileExA(
        temporary.c_str(),
        filename.c_str(),
        MOVEFILE_REPLACE_EXISTING
    )) {
        std::cerr << "\nCannot move downloaded file\n";
        std::remove(temporary.c_str());
        return false;
    }
#else
    if (std::rename(temporary.c_str(), filename.c_str()) != 0) {
        std::cerr << "\nCannot move downloaded file\n";
        std::remove(temporary.c_str());
        return false;
    }
#endif

    std::cout << "\nDownload completed: "
              << filename << '\n';

    return true;
}

int main(int argc, char* argv[]) {
    if (network_init() != 0) {
        std::cerr << "Network initialization failed\n";
        return 1;
    }

    if (argc < 2) {
        std::cerr << "Usage: client <myprot://host:port/path>\n";
        network_cleanup();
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
        std::cerr << "Connection failed\n";
        network_cleanup();
        return 1;
    }

    std::string request = "GET " + path + "\n";

    if (send_all(server, request.c_str(), request.size()) != 0) {
        std::cerr << "Cannot send request\n";
        #ifdef _WIN32
    std::cerr << "Cannot send request. Winsock error: "
              << WSAGetLastError() << '\n';
#endif
        close_socket(server);
        network_cleanup();
        return 1;
    }

    char response[MAX_REQUEST_SIZE];

    if (receive_line(server, response, sizeof(response)) != 0) {
        std::cerr << "Cannot receive server response\n";
        close_socket(server);
        network_cleanup();
        return 1;
    }

    if (std::strncmp(response, "ERR ", 4) == 0) {
        std::cerr << "Server error: " << response << '\n';
        close_socket(server);
        network_cleanup();
        return 1;
    }

    unsigned long long file_size;

    if (std::sscanf(response, "OK %llu", &file_size) != 1) {
        std::cerr << "Invalid server response: "
                  << response << '\n';

        close_socket(server);
        network_cleanup();
        return 1;
    }

    size_t slash = path.find_last_of('/');

    std::string filename = path.substr(slash + 1);

    if (filename.empty()) {
        std::cerr << "Invalid filename\n";
        close_socket(server);
        network_cleanup();
        return 1;
    }

    std::filesystem::path exe_path;

#ifdef _WIN32
    char exe_buffer[MAX_PATH];

    DWORD length = GetModuleFileNameA(
        nullptr,
        exe_buffer,
        MAX_PATH
    );

    if (length == 0 || length >= MAX_PATH) {
        std::cerr << "Cannot determine executable path\n";
        close_socket(server);
        network_cleanup();
        return 1;
    }

    exe_path = std::filesystem::path(exe_buffer);
#else
    exe_path = std::filesystem::absolute(argv[0]);
#endif

    std::filesystem::path download_dir =
        exe_path.parent_path() / "downloads";

    std::error_code error;

    std::filesystem::create_directories(download_dir, error);

    if (error) {
        std::cerr << "Cannot create downloads directory: "
                  << error.message() << '\n';

        close_socket(server);
        network_cleanup();
        return 1;
    }

    std::filesystem::path output_path =
        download_dir / filename;

    std::string output_filename = output_path.string();

    std::cout << "File: " << filename << '\n';
    std::cout << "Size: " << file_size << " bytes\n";
    std::cout << "Saving to: " << output_filename << '\n';

    bool success = receive_file(
        server,
        file_size,
        output_filename
    );

    close_socket(server);
    network_cleanup();

    return success ? 0 : 1;
}
