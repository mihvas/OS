
#include "common.h"

#include <iostream>
#include <string>
#include <thread>
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <cstdlib>
#include <csignal>
#include <filesystem>

#ifdef _WIN32
    #include <windows.h>
#else
    #include <unistd.h>
    #include <cerrno>
    #include <sys/select.h>
    #include <arpa/inet.h>
    #include <netinet/in.h>
#endif

namespace fs = std::filesystem;

const char* DATA_DIR = "data";

volatile sig_atomic_t working = 1;

fs::path data_root;

void signal_handler(int) {
    working = 0;
}

std::string url_encode(const std::string& value) {
    const char* hex = "0123456789ABCDEF";
    std::string result;

    for (size_t i = 0; i < value.size(); i++) {
        unsigned char ch = value[i];

        if (
            (ch >= 'a' && ch <= 'z') ||
            (ch >= 'A' && ch <= 'Z') ||
            (ch >= '0' && ch <= '9') ||
            ch == '-' || ch == '_' || ch == '.' || ch == '~'
        ) {
            result += ch;
        }
        else {
            result += '%';
            result += hex[ch >> 4];
            result += hex[ch & 15];
        }
    }

    return result;
}

std::string html_escape(const std::string& value) {
    std::string result;

    for (char ch : value) {
        switch (ch) {
            case '&': result += "&amp;"; break;
            case '<': result += "&lt;"; break;
            case '>': result += "&gt;"; break;
            case '"': result += "&quot;"; break;
            case '\'': result += "&#39;"; break;
            default: result += ch;
        }
    }

    return result;
}

bool get_safe_file(const std::string& request_path, std::string& file_path) {
    if (request_path.compare(0, 6, "/data/") != 0) {
        return false;
    }

    std::string relative_path = request_path.substr(6);

    if (relative_path.empty()) {
        return false;
    }

    std::error_code error;

    fs::path resolved = fs::canonical(
        data_root / fs::path(relative_path),
        error
    );

    if (error) {
        return false;
    }

    fs::path relative = resolved.lexically_relative(data_root);

    if (
        relative.empty() ||
        relative.is_absolute() ||
        *relative.begin() == ".."
    ) {
        return false;
    }

    if (!fs::is_regular_file(resolved, error) || error) {
        return false;
    }

    file_path = resolved.string();

    return true;
}

void send_error(Socket client, int code, const char* message) {
    std::string response =
        "ERR " + std::to_string(code) + " " + message + "\n";

    send_all(client, response.data(), response.size());
}

void handle_custom_client(Socket client, const std::string& request) {
    if (request.compare(0, 4, "GET ") != 0) {
        send_error(client, 400, "Bad request");
        return;
    }

    std::string path = request.substr(4);
    std::string file_path;

    if (!get_safe_file(path, file_path)) {
        send_error(client, 404, "File not found");
        return;
    }

    FILE* file = fopen(file_path.c_str(), "rb");

    if (file == nullptr) {
        send_error(client, 404, "File not found");
        return;
    }

#ifdef _WIN32
    _fseeki64(file, 0, SEEK_END);
    long long file_size = _ftelli64(file);
    _fseeki64(file, 0, SEEK_SET);
#else
    fseeko(file, 0, SEEK_END);
    off_t file_size = ftello(file);
    fseeko(file, 0, SEEK_SET);
#endif

    if (file_size < 0) {
        fclose(file);
        send_error(client, 500, "File error");
        return;
    }

    std::string response =
        "OK " + std::to_string((unsigned long long)file_size) + "\n";

    if (send_all(client, response.data(), response.size()) != 0) {
        fclose(file);
        return;
    }

    char buffer[BUFFER_SIZE];

    unsigned long long remaining = file_size;

    while (remaining > 0) {
        size_t chunk = remaining < BUFFER_SIZE
            ? (size_t)remaining
            : BUFFER_SIZE;

        size_t bytes_read = fread(buffer, 1, chunk, file);

        if (bytes_read == 0) {
            break;
        }

        if (send_all(client, buffer, bytes_read) != 0) {
            break;
        }

        remaining -= bytes_read;
    }

    fclose(file);
}

void send_http_response(
    Socket client,
    int status,
    const char* status_text,
    const std::string& content
) {
    std::string header =
        "HTTP/1.1 " + std::to_string(status) + " " + status_text + "\r\n"
        "Content-Type: text/html; charset=utf-8\r\n"
        "Content-Length: " + std::to_string(content.size()) + "\r\n"
        "Connection: close\r\n"
        "\r\n";

    send_all(client, header.data(), header.size());
    send_all(client, content.data(), content.size());
}

std::string make_index_page() {
    std::string html =
        "<!DOCTYPE html>"
        "<html lang=\"ru\">"
        "<head>"
        "<meta charset=\"UTF-8\">"
        "<title>File server</title>"
        "</head>"
        "<body>"
        "<h1>Available files</h1>"
        "<ul>";

    std::error_code error;

    fs::directory_iterator directory(DATA_DIR, error);

    if (error) {
        return "<html><body><h1>Cannot open data directory</h1></body></html>";
    }

    for (const auto& entry : directory) {
        if (!entry.is_regular_file(error) || error) {
            error.clear();
            continue;
        }

        std::string name = entry.path().filename().string();

        html += "<li><a href=\"myprot://127.0.0.1:";
        html += std::to_string(SERVER_PORT);
        html += "/data/";
        html += url_encode(name);
        html += "\">";
        html += html_escape(name);
        html += "</a></li>";
    }

    html += "</ul></body></html>";

    return html;
}

void handle_http_client(Socket client, const std::string& request) {
    size_t first_space = request.find(' ');
    size_t second_space = request.find(' ', first_space + 1);

    if (
        first_space == std::string::npos ||
        second_space == std::string::npos
    ) {
        send_http_response(client, 400, "Bad Request", "Bad request");
        return;
    }

    std::string method = request.substr(0, first_space);
    std::string path = request.substr(
        first_space + 1,
        second_space - first_space - 1
    );

    if (method != "GET" || (path != "/" && path != "/index.html")) {
        send_http_response(client, 404, "Not Found", "Page not found");
        return;
    }

    char header[MAX_REQUEST_SIZE];

    while (true) {
        if (receive_line(client, header, sizeof(header)) != 0) {
            return;
        }

        if (header[0] == '\0') {
            break;
        }
    }

    std::string page = make_index_page();

    send_http_response(client, 200, "OK", page);
}

void handle_client(Socket client) {
    char request[MAX_REQUEST_SIZE];

    if (receive_line(client, request, sizeof(request)) != 0) {
        close_socket(client);
        return;
    }

    std::string line = request;

    std::cout << "Request: [" << line << "]\n";

    if (line.find(" HTTP/") != std::string::npos) {
        handle_http_client(client, line);
    }
    else {
        handle_custom_client(client, line);
    }

    close_socket(client);
}

int main() {
    std::signal(SIGINT, signal_handler);

    if (network_init() != 0) {
        std::cerr << "Cannot initialize network\n";
        return 1;
    }

    std::error_code error;

    fs::create_directories(DATA_DIR, error);

    if (error) {
        std::cerr << "Cannot create data directory\n";
        network_cleanup();
        return 1;
    }

    data_root = fs::canonical(DATA_DIR, error);

    if (error) {
        std::cerr << "Cannot open data directory\n";
        network_cleanup();
        return 1;
    }

    Socket server = create_server_socket(SERVER_PORT);

    if (server == INVALID_SOCKET) {
        std::cerr << "Cannot create server socket\n";
        network_cleanup();
        return 1;
    }

    std::cout << "Server started on port " << SERVER_PORT << "\n";
    std::cout << "Data directory: " << data_root.string() << "\n";

    while (working) {
        fd_set read_set;
        FD_ZERO(&read_set);
        FD_SET(server, &read_set);

        struct timeval timeout{};
        timeout.tv_sec = 1;

#ifdef _WIN32
        int ready = select(0, &read_set, nullptr, nullptr, &timeout);
#else
        int ready = select(server + 1, &read_set, nullptr, nullptr, &timeout);
#endif

        if (ready == SOCKET_ERROR) {
#ifdef _WIN32
            if (WSAGetLastError() == WSAEINTR) {
                continue;
            }
#else
            if (errno == EINTR) {
                continue;
            }
#endif
            break;
        }

        if (ready == 0) {
            continue;
        }

        struct sockaddr_in client_addr{};

#ifdef _WIN32
        int client_len = sizeof(client_addr);
#else
        socklen_t client_len = sizeof(client_addr);
#endif

        Socket client = accept(
            server,
            (struct sockaddr*)&client_addr,
            &client_len
        );

        if (client == INVALID_SOCKET) {
#ifdef _WIN32
            if (WSAGetLastError() == WSAEINTR || !working) {
                continue;
            }
#else
            if (errno == EINTR || !working) {
                continue;
            }
#endif
            continue;
        }

        char ip[INET_ADDRSTRLEN];

#ifdef _WIN32
        InetNtopA(AF_INET, &client_addr.sin_addr, ip, sizeof(ip));
#else
        inet_ntop(AF_INET, &client_addr.sin_addr, ip, sizeof(ip));
#endif

        std::cout << "Client connected: " << ip
                  << ":" << ntohs(client_addr.sin_port) << "\n";

        std::thread(handle_client, client).detach();
    }

    close_socket(server);
    network_cleanup();

    std::cout << "\nServer stopped\n";

    return 0;
}
