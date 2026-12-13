
#include "common.h"

#include <iostream>
#include <string>
#include <thread>
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <cstdlib>
#include <csignal>

#include <unistd.h>
#include <dirent.h>
#include <fcntl.h>
#include <limits.h>
#include <cerrno>

#include <sys/stat.h>
#include <sys/types.h>
#include <sys/select.h>
#include <arpa/inet.h>

// Server settings
const char* DATA_DIR = "data";

volatile sig_atomic_t working = 1;

char data_root[PATH_MAX];

// Signal handler
void signal_handler(int) {
    working = 0;
}

// Encode URL characters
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

// Escape HTML characters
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

// Check file path
bool get_safe_file(const std::string& request_path, std::string& file_path) {
    if (request_path.compare(0, 6, "/data/") != 0) {
        return false;
    }

    std::string full_path = "data" + request_path.substr(5);

    char resolved[PATH_MAX];

    if (realpath(full_path.c_str(), resolved) == nullptr) {
        return false;
    }

    size_t root_size = strlen(data_root);

    if (
        strncmp(resolved, data_root, root_size) != 0 ||
        resolved[root_size] != '/'
    ) {
        return false;
    }

    struct stat info{};

    if (stat(resolved, &info) != 0 || !S_ISREG(info.st_mode)) {
        return false;
    }

    file_path = resolved;
    return true;
}

// Send custom protocol error
void send_error(Socket client, int code, const char* message) {
    std::string response =
        "ERR " + std::to_string(code) + " " + message + "\n";

    send_all(client, response.data(), response.size());
}

// Handle custom protocol request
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

    // Get file size
    fseeko(file, 0, SEEK_END);
    off_t file_size = ftello(file);
    fseeko(file, 0, SEEK_SET);

    if (file_size < 0) {
        fclose(file);
        send_error(client, 500, "File error");
        return;
    }

    // Send file size
    std::string response =
        "OK " + std::to_string((uint64_t)file_size) + "\n";

    if (send_all(client, response.data(), response.size()) != 0) {
        fclose(file);
        return;
    }

    // Send file data
    char buffer[BUFFER_SIZE];

    uint64_t remaining = file_size;

    while (remaining > 0) {
        size_t chunk = remaining < BUFFER_SIZE
            ? remaining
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

// Send HTTP response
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

// Create HTML index page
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

    DIR* directory = opendir(DATA_DIR);

    if (directory == nullptr) {
        return "<html><body><h1>Cannot open data directory</h1></body></html>";
    }

    struct dirent* entry;

    while ((entry = readdir(directory)) != nullptr) {
        std::string name = entry->d_name;

        if (name == "." || name == "..") {
            continue;
        }

        std::string file_path = "data/" + name;

        struct stat info{};

        if (stat(file_path.c_str(), &info) != 0 || !S_ISREG(info.st_mode)) {
            continue;
        }

        html += "<li><a href=\"myprot://127.0.0.1:";
        html += std::to_string(SERVER_PORT);
        html += "/data/";
        html += url_encode(name);
        html += "\">";
        html += html_escape(name);
        html += "</a></li>";
    }

    closedir(directory);

    html += "</ul></body></html>";

    return html;
}

// Handle HTTP request
void handle_http_client(Socket client, const std::string& request) {
    size_t first_space = request.find(' ');
    size_t second_space = request.find(' ', first_space + 1);

    if (first_space == std::string::npos ||
        second_space == std::string::npos) {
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

    // Read remaining HTTP headers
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

// Handle connected client
void handle_client(Socket client) {
    char request[MAX_REQUEST_SIZE];

    if (receive_line(client, request, sizeof(request)) != 0) {
        close_socket(client);
        return;
    }

    std::string line = request;

    if (line.find(" HTTP/") != std::string::npos) {
        handle_http_client(client, line);
    }
    else {
        handle_custom_client(client, line);
    }

    close_socket(client);
}

// Main
int main() {
    signal(SIGINT, signal_handler);

    network_init();

    // Create data directory
    mkdir(DATA_DIR, 0755);

    if (realpath(DATA_DIR, data_root) == nullptr) {
        std::cerr << "Cannot open data directory\n";
        return 1;
    }

    // Create server socket
    Socket server = create_server_socket(SERVER_PORT);

    if (server == INVALID_SOCKET) {
        std::cerr << "Cannot create server socket\n";
        return 1;
    }

    std::cout << "Server started on port " << SERVER_PORT << "\n";
    std::cout << "Data directory: " << data_root << "\n";
    std::cout << "Press Ctrl+C to stop\n";

    // Main server loop
    while (working) {
        fd_set read_set;
        FD_ZERO(&read_set);
        FD_SET(server, &read_set);

        struct timeval timeout{};
        timeout.tv_sec = 1;

        int ready = select(server + 1, &read_set, nullptr, nullptr, &timeout);

        if (ready < 0) {
            if (errno == EINTR) {
                continue;
            }

            break;
        }

        if (ready == 0) {
            continue;
        }

        // Accept client
        struct sockaddr_in client_addr{};
        socklen_t client_len = sizeof(client_addr);

        Socket client = accept(
            server,
            (struct sockaddr*)&client_addr,
            &client_len
        );

        if (client == INVALID_SOCKET) {
            if (errno == EINTR) {
                continue;
            }

            if (!working) {
                break;
            }

            continue;
        }

        char ip[INET_ADDRSTRLEN];

        inet_ntop(
            AF_INET,
            &client_addr.sin_addr,
            ip,
            sizeof(ip)
        );

        std::cout << "Client connected: " << ip
                  << ":" << ntohs(client_addr.sin_port) << "\n";

        // Read first request line
        char request[MAX_REQUEST_SIZE];

        if (receive_line(client, request, sizeof(request)) != 0) {
            close_socket(client);
            continue;
        }

        std::thread(
            handle_client,
            client
        ).detach();
    }

    close_socket(server);
    network_cleanup();

    std::cout << "\nServer stopped\n";

    return 0;
}
