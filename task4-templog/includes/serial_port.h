#ifndef SERIAL_PORT_H
#define SERIAL_PORT_H

#include <string>
#include <cstdint>

#ifdef _WIN32
using SerialPortHandle = std::intptr_t;
#else
using SerialPortHandle = int;
#endif

const SerialPortHandle SERIAL_PORT_INVALID = -1;

SerialPortHandle open_serial_port(const std::string& port);

int serial_read_line(SerialPortHandle fd, std::string& line);

bool serial_write(SerialPortHandle fd, const std::string& data);

void close_serial_port(SerialPortHandle fd);

#endif