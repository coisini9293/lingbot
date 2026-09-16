#ifndef ARMROBOT_DM_HARDWARE__DM_SERIAL_SYSTEM_HPP_
#define ARMROBOT_DM_HARDWARE__DM_SERIAL_SYSTEM_HPP_

#include "armrobot_esp32_dm_hardware/protocol.hpp"
#include "armrobot_esp32_dm_hardware/serial_port.hpp"

#include <hardware_interface/system_interface.hpp>
#include <rclcpp_lifecycle/state.hpp>

#include <chrono>
#include <cstdint>
#include <string>
#include <vector>

namespace armrobot_esp32_dm_hardware
{

class DmSerialSystem : public hardware_interface::SystemInterface
{
public:
  hardware_interface::CallbackReturn on_init(
    const hardware_interface::HardwareInfo & info) override;
  hardware_interface::CallbackReturn on_configure(
    const rclcpp_lifecycle::State & previous_state) override;
  hardware_interface::CallbackReturn on_activate(
    const rclcpp_lifecycle::State & previous_state) override;
  hardware_interface::CallbackReturn on_deactivate(
    const rclcpp_lifecycle::State & previous_state) override;

  hardware_interface::return_type read(
    const rclcpp::Time & time, const rclcpp::Duration & period) override;
  hardware_interface::return_type write(
    const rclcpp::Time & time, const rclcpp::Duration & period) override;

private:
  bool send_message(uint8_t type, const std::vector<uint8_t> & payload = {});
  bool poll_serial();
  void handle_frame(const protocol::Frame & frame);
  void handle_state(const std::vector<uint8_t> & payload);
  bool all_joints_ready(uint16_t ready_mask) const;
  bool validate_joint_mapping() const;

  SerialPort serial_;
  protocol::FrameParser parser_;
  std::string port_name_;
  std::size_t joint_count_{0};
  int startup_timeout_ms_{5000};
  int state_timeout_ms_{1000};
  uint16_t tx_sequence_{0};
  uint16_t ready_mask_{0};
  uint16_t fault_mask_{0};
  uint16_t reported_fault_mask_{0};
  uint8_t status_flags_{0};
  bool active_{false};
  bool state_ready_{false};
  bool enabled_reported_{false};
  bool serial_error_{false};

  std::vector<double> positions_;
  std::vector<double> velocities_;
  std::vector<double> efforts_;
  std::chrono::steady_clock::time_point last_state_time_{};
};

}  // namespace armrobot_esp32_dm_hardware

#endif  // ARMROBOT_DM_HARDWARE__DM_SERIAL_SYSTEM_HPP_
