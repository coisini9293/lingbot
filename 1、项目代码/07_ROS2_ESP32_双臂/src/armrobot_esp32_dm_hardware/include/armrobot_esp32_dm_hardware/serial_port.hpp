#ifndef ARMROBOT_DM_HARDWARE__SERIAL_PORT_HPP_
#define ARMROBOT_DM_HARDWARE__SERIAL_PORT_HPP_

#include <cstddef>
#include <cstdint>
#include <string>

namespace armrobot_esp32_dm_hardware
{

class SerialPort
{
public:
  SerialPort() = default;
  ~SerialPort();

  SerialPort(const SerialPort &) = delete;
  SerialPort & operator=(const SerialPort &) = delete;

  bool open_device(const std::string & path, std::string & error);
  void close_device();
  bool is_open() const;
  bool write_all(const uint8_t * data, std::size_t length, std::string & error);
  long read_available(uint8_t * data, std::size_t capacity, std::string & error);

private:
  int fd_{-1};
};

}  // namespace armrobot_esp32_dm_hardware

#endif  // ARMROBOT_DM_HARDWARE__SERIAL_PORT_HPP_
