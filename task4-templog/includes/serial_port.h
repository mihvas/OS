
#ifndef SERIAL_PORT_H
#define SERIAL_PORT_H

#include <string>

int open_serial_port(const std::string& port);
int serial_read_line(int fd, std::string& line);
bool serial_write(int fd, const std::string& data);
void close_serial_port(int fd);

#endif
