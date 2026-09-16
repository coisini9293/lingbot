#include "armrobot_esp32_dm_hardware/serial_port.hpp"

#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <poll.h>
#include <termios.h>
#include <unistd.h>

namespace armrobot_esp32_dm_hardware
{

SerialPort::~SerialPort()
{
  close_device();
}

bool SerialPort::open_device(const std::string & path, std::string & error)
{
  close_device();
  fd_ = ::open(path.c_str(), O_RDWR | O_NOCTTY | O_NONBLOCK | O_CLOEXEC);
  if (fd_ < 0) {
    error = "open(" + path + "): " + std::strerror(errno);
    return false;
  }

  termios options{};
  if (::tcgetattr(fd_, &options) != 0) {
    error = "tcgetattr(" + path + "): " + std::strerror(errno);
    close_device();
    return false;
  }

  ::cfmakeraw(&options);
  ::cfsetispeed(&options, B115200);
  ::cfsetospeed(&options, B115200);
  options.c_cflag &= static_cast<tcflag_t>(~(CSIZE | PARENB | PARODD | CSTOPB | CRTSCTS));
  options.c_cflag |= static_cast<tcflag_t>(CS8 | CLOCAL | CREAD);
  options.c_cc[VMIN] = 0;
  options.c_cc[VTIME] = 0;
  if (::tcsetattr(fd_, TCSANOW, &options) != 0) {
    error = "tcsetattr(" + path + "): " + std::strerror(errno);
    close_device();
    return false;
  }

  ::tcflush(fd_, TCIOFLUSH);
  return true;
}

void SerialPort::close_device()
{
  if (fd_ >= 0) {
    ::close(fd_);
    fd_ = -1;
  }
}

bool SerialPort::is_open() const
{
  return fd_ >= 0;
}

bool SerialPort::write_all(
  const uint8_t * data, std::size_t length, std::string & error)
{
  if ((fd_ < 0) || (data == nullptr)) {
    error = "serial device is not open";
    return false;
  }

  std::size_t offset = 0;
  while (offset < length) {
    const ssize_t written = ::write(fd_, data + offset, length - offset);
    if (written > 0) {
      offset += static_cast<std::size_t>(written);
      continue;
    }
    if ((written < 0) && (errno == EINTR)) {
      continue;
    }
    if ((written < 0) && ((errno == EAGAIN) || (errno == EWOULDBLOCK))) {
      pollfd descriptor{fd_, POLLOUT, 0};
      if (::poll(&descriptor, 1, 20) > 0) {
        continue;
      }
    }
    error = "write: " + std::string(std::strerror(errno));
    return false;
  }
  return true;
}

long SerialPort::read_available(
  uint8_t * data, std::size_t capacity, std::string & error)
{
  if ((fd_ < 0) || (data == nullptr) || (capacity == 0)) {
    error = "serial device is not open";
    return -1;
  }

  const ssize_t count = ::read(fd_, data, capacity);
  if (count >= 0) {
    return static_cast<long>(count);
  }
  if ((errno == EAGAIN) || (errno == EWOULDBLOCK) || (errno == EINTR)) {
    return 0;
  }
  error = "read: " + std::string(std::strerror(errno));
  return -1;
}

}  // namespace armrobot_esp32_dm_hardware
