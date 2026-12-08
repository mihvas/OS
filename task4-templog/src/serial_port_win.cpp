
#include "serial_port.h"

#include <iostream>

int open_serial_port(const std::string& port, int baud_rate) {
    std::cerr << "Windows serial port implementation is not ready yet\n";
    return -1;
}

int serial_read_line(int fd, std::string& line) {
    return -1;
}

bool serial_write(int fd, const std::string& data) {
    return false;
}

void close_serial_port(int fd) {
}
