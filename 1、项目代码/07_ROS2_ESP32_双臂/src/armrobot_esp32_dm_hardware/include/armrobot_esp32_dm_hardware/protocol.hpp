#ifndef ARMROBOT_DM_HARDWARE__PROTOCOL_HPP_
#define ARMROBOT_DM_HARDWARE__PROTOCOL_HPP_

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <utility>
#include <vector>

namespace armrobot_esp32_dm_hardware::protocol
{

constexpr uint8_t kMagic0 = 0xAA;
constexpr uint8_t kMagic1 = 0x55;
constexpr uint8_t kVersion = 0x01;
constexpr std::size_t kHeaderSize = 8;
constexpr std::size_t kCrcSize = 2;
constexpr std::size_t kMaxPayloadSize = 224;
constexpr std::size_t kMaxJointCount = 14;

constexpr uint8_t kMsgHello = 0x01;
constexpr uint8_t kMsgEnable = 0x02;
constexpr uint8_t kMsgDisable = 0x03;
constexpr uint8_t kMsgCommand = 0x10;
constexpr uint8_t kMsgState = 0x11;

constexpr uint8_t kStatusEnabled = 0x01;
constexpr uint8_t kStatusCommandFresh = 0x02;
constexpr uint8_t kStatusHomeValid = 0x04;

struct Frame
{
  uint8_t type{0};
  uint16_t sequence{0};
  std::vector<uint8_t> payload;
};

inline uint16_t read_u16(const uint8_t * data)
{
  return static_cast<uint16_t>(data[0]) |
         static_cast<uint16_t>(static_cast<uint16_t>(data[1]) << 8U);
}

inline void append_u16(std::vector<uint8_t> & data, uint16_t value)
{
  data.push_back(static_cast<uint8_t>(value & 0xFFU));
  data.push_back(static_cast<uint8_t>(value >> 8U));
}

inline float read_float(const uint8_t * data)
{
  float value = 0.0F;
  std::memcpy(&value, data, sizeof(value));
  return value;
}

inline void append_float(std::vector<uint8_t> & data, float value)
{
  const auto * bytes = reinterpret_cast<const uint8_t *>(&value);
  data.insert(data.end(), bytes, bytes + sizeof(value));
}

inline uint16_t crc16_ccitt(const uint8_t * data, std::size_t length)
{
  uint16_t crc = 0xFFFFU;
  for (std::size_t i = 0; i < length; ++i) {
    crc ^= static_cast<uint16_t>(data[i]) << 8U;
    for (uint8_t bit = 0; bit < 8U; ++bit) {
      crc = (crc & 0x8000U) != 0U ?
        static_cast<uint16_t>((crc << 1U) ^ 0x1021U) :
        static_cast<uint16_t>(crc << 1U);
    }
  }
  return crc;
}

inline std::vector<uint8_t> make_frame(
  uint8_t type, uint16_t sequence, const std::vector<uint8_t> & payload = {})
{
  std::vector<uint8_t> frame;
  if (payload.size() > kMaxPayloadSize) {
    return frame;
  }

  frame.reserve(kHeaderSize + payload.size() + kCrcSize);
  frame.push_back(kMagic0);
  frame.push_back(kMagic1);
  frame.push_back(kVersion);
  frame.push_back(type);
  append_u16(frame, sequence);
  append_u16(frame, static_cast<uint16_t>(payload.size()));
  frame.insert(frame.end(), payload.begin(), payload.end());
  append_u16(frame, crc16_ccitt(frame.data() + 2, 6 + payload.size()));
  return frame;
}

class FrameParser
{
public:
  std::vector<Frame> push(const uint8_t * data, std::size_t length)
  {
    buffer_.insert(buffer_.end(), data, data + length);
    std::vector<Frame> frames;

    while (true) {
      const auto magic = std::search(buffer_.begin(), buffer_.end(), kMagic, kMagic + 2);
      if (magic == buffer_.end()) {
        if (!buffer_.empty() && buffer_.back() == kMagic0) {
          buffer_.assign(1, kMagic0);
        } else {
          buffer_.clear();
        }
        break;
      }
      if (magic != buffer_.begin()) {
        buffer_.erase(buffer_.begin(), magic);
      }
      if (buffer_.size() < kHeaderSize) {
        break;
      }

      const std::size_t payload_length = read_u16(buffer_.data() + 6);
      if ((buffer_[2] != kVersion) || (payload_length > kMaxPayloadSize)) {
        buffer_.erase(buffer_.begin());
        continue;
      }

      const std::size_t frame_length = kHeaderSize + payload_length + kCrcSize;
      if (buffer_.size() < frame_length) {
        break;
      }

      const uint16_t expected_crc = read_u16(buffer_.data() + kHeaderSize + payload_length);
      const uint16_t actual_crc = crc16_ccitt(buffer_.data() + 2, 6 + payload_length);
      if (expected_crc != actual_crc) {
        buffer_.erase(buffer_.begin());
        continue;
      }

      Frame frame;
      frame.type = buffer_[3];
      frame.sequence = read_u16(buffer_.data() + 4);
      frame.payload.assign(
        buffer_.begin() + static_cast<std::ptrdiff_t>(kHeaderSize),
        buffer_.begin() + static_cast<std::ptrdiff_t>(kHeaderSize + payload_length));
      frames.push_back(std::move(frame));
      buffer_.erase(buffer_.begin(), buffer_.begin() + static_cast<std::ptrdiff_t>(frame_length));
    }
    return frames;
  }

  void reset()
  {
    buffer_.clear();
  }

private:
  inline static constexpr uint8_t kMagic[2] = {kMagic0, kMagic1};
  std::vector<uint8_t> buffer_;
};

}  // namespace armrobot_esp32_dm_hardware::protocol

#endif  // ARMROBOT_DM_HARDWARE__PROTOCOL_HPP_
