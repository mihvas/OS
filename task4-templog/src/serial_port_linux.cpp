
#include "serial_port.h"

#include <iostream>
#include <unistd.h>
#include <fcntl.h>
#include <termios.h>

int open_serial_port(const std::string& port) {
    int fd = open(port.c_str(), O_RDWR | O_NOCTTY);

    if (fd == -1) {
        std::cerr << "Cannot open port: " << port << '\n';
        return -1;
    }

    termios tty{};

    tcgetattr(fd, &tty);
    cfmakeraw(&tty);
    tcsetattr(fd, TCSANOW, &tty);

    return fd;
}

int serial_read_line(int fd, std::string& line) {
    line.clear();

    char ch;

    while (read(fd, &ch, 1) > 0) {
        if (ch == '\n') {
            return 1;
        }

        if (ch != '\r') {
            line += ch;
        }
    }

    return -1;
}

bool serial_write(int fd, const std::string& data) {
    write(fd, data.c_str(), data.size());
    tcdrain(fd);

    return true;
}

void close_serial_port(int fd) {
    close(fd);
}
