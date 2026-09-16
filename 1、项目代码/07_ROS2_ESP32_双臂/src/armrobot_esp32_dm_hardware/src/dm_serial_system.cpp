#include "armrobot_esp32_dm_hardware/dm_serial_system.hpp"

#include <hardware_interface/types/hardware_interface_type_values.hpp>
#include <pluginlib/class_list_macros.hpp>
#include <rclcpp/rclcpp.hpp>

#include <algorithm>
#include <cmath>
#include <limits>
#include <stdexcept>
#include <thread>

namespace armrobot_esp32_dm_hardware
{

namespace
{

bool has_state_interface(
  const hardware_interface::ComponentInfo & joint, const std::string & interface_name)
{
  return std::any_of(
    joint.state_interfaces.begin(), joint.state_interfaces.end(),
    [&interface_name](const auto & interface) {return interface.name == interface_name;});
}

std::string parameter_or(
  const hardware_interface::ComponentInfo & joint,
  const std::string & name,
  const std::string & fallback)
{
  const auto parameter = joint.parameters.find(name);
  return parameter == joint.parameters.end() ? fallback : parameter->second;
}

}  // namespace

hardware_interface::CallbackReturn DmSerialSystem::on_init(
  const hardware_interface::HardwareInfo & info)
{
  if (hardware_interface::SystemInterface::on_init(info) !=
    hardware_interface::CallbackReturn::SUCCESS)
  {
    return hardware_interface::CallbackReturn::ERROR;
  }

  joint_count_ = info_.joints.size();
  if ((joint_count_ == 0) || (joint_count_ > protocol::kMaxJointCount)) {
    RCLCPP_ERROR(
      rclcpp::get_logger("DmSerialSystem"),
      "Expected 1..%zu physical joints, got %zu",
      protocol::kMaxJointCount, joint_count_);
    return hardware_interface::CallbackReturn::ERROR;
  }

  const auto port = info_.hardware_parameters.find("port");
  if (port == info_.hardware_parameters.end()) {
    RCLCPP_ERROR(rclcpp::get_logger("DmSerialSystem"), "Missing hardware parameter 'port'");
    return hardware_interface::CallbackReturn::ERROR;
  }
  port_name_ = port->second;

  try {
    const auto startup_timeout = info_.hardware_parameters.find("startup_timeout_ms");
    if (startup_timeout != info_.hardware_parameters.end()) {
      startup_timeout_ms_ = std::stoi(startup_timeout->second);
    }
    const auto state_timeout = info_.hardware_parameters.find("state_timeout_ms");
    if (state_timeout != info_.hardware_parameters.end()) {
      state_timeout_ms_ = std::stoi(state_timeout->second);
    }
  } catch (const std::exception & error) {
    RCLCPP_ERROR(
      rclcpp::get_logger("DmSerialSystem"), "Invalid timeout parameter: %s", error.what());
    return hardware_interface::CallbackReturn::ERROR;
  }

  if ((startup_timeout_ms_ <= 0) || (state_timeout_ms_ <= 0)) {
    RCLCPP_ERROR(rclcpp::get_logger("DmSerialSystem"), "Timeouts must be positive");
    return hardware_interface::CallbackReturn::ERROR;
  }

  for (const auto & joint : info_.joints) {
    if ((joint.command_interfaces.size() != 1) ||
      (joint.command_interfaces[0].name != hardware_interface::HW_IF_POSITION))
    {
      RCLCPP_ERROR(
        rclcpp::get_logger("DmSerialSystem"),
        "Joint '%s' must expose exactly one position command interface", joint.name.c_str());
      return hardware_interface::CallbackReturn::ERROR;
    }
    if (!has_state_interface(joint, hardware_interface::HW_IF_POSITION) ||
      !has_state_interface(joint, hardware_interface::HW_IF_VELOCITY) ||
      !has_state_interface(joint, hardware_interface::HW_IF_EFFORT))
    {
      RCLCPP_ERROR(
        rclcpp::get_logger("DmSerialSystem"),
        "Joint '%s' must expose position, velocity and effort state interfaces",
        joint.name.c_str());
      return hardware_interface::CallbackReturn::ERROR;
    }
  }

  if (!validate_joint_mapping()) {
    return hardware_interface::CallbackReturn::ERROR;
  }

  positions_.assign(joint_count_, 0.0);
  velocities_.assign(joint_count_, 0.0);
  efforts_.assign(joint_count_, 0.0);
  return hardware_interface::CallbackReturn::SUCCESS;
}

hardware_interface::CallbackReturn DmSerialSystem::on_configure(
  const rclcpp_lifecycle::State & previous_state)
{
  (void)previous_state;
  std::string error;
  if (!serial_.open_device(port_name_, error)) {
    RCLCPP_ERROR(rclcpp::get_logger("DmSerialSystem"), "%s", error.c_str());
    return hardware_interface::CallbackReturn::ERROR;
  }

  parser_.reset();
  serial_error_ = false;
  state_ready_ = false;
  enabled_reported_ = false;
  if (!send_message(protocol::kMsgHello)) {
    serial_.close_device();
    return hardware_interface::CallbackReturn::ERROR;
  }

  const auto deadline = std::chrono::steady_clock::now() +
    std::chrono::milliseconds(startup_timeout_ms_);
  while (std::chrono::steady_clock::now() < deadline) {
    if (!poll_serial()) {
      serial_.close_device();
      return hardware_interface::CallbackReturn::ERROR;
    }
    if (state_ready_) {
      RCLCPP_INFO(
        rclcpp::get_logger("DmSerialSystem"),
        "STM32 ready on %s with %zu physical joint(s)", port_name_.c_str(), joint_count_);
      return hardware_interface::CallbackReturn::SUCCESS;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
  }

  RCLCPP_ERROR(
    rclcpp::get_logger("DmSerialSystem"),
    "No ready state received from STM32 within %d ms", startup_timeout_ms_);
  serial_.close_device();
  return hardware_interface::CallbackReturn::ERROR;
}

hardware_interface::CallbackReturn DmSerialSystem::on_activate(
  const rclcpp_lifecycle::State & previous_state)
{
  (void)previous_state;
  if (!state_ready_) {
    RCLCPP_ERROR(rclcpp::get_logger("DmSerialSystem"), "Cannot activate before STM32 is ready");
    return hardware_interface::CallbackReturn::ERROR;
  }

  active_ = send_message(protocol::kMsgEnable);
  if (active_) {
    RCLCPP_INFO(rclcpp::get_logger("DmSerialSystem"), "Sent real motor ENABLE request");
  }
  return active_ ? hardware_interface::CallbackReturn::SUCCESS :
         hardware_interface::CallbackReturn::ERROR;
}

hardware_interface::CallbackReturn DmSerialSystem::on_deactivate(
  const rclcpp_lifecycle::State & previous_state)
{
  (void)previous_state;
  active_ = false;
  enabled_reported_ = false;
  (void)send_message(protocol::kMsgDisable);
  RCLCPP_INFO(rclcpp::get_logger("DmSerialSystem"), "Sent real motor DISABLE request");
  return hardware_interface::CallbackReturn::SUCCESS;
}

hardware_interface::return_type DmSerialSystem::read(
  const rclcpp::Time & time, const rclcpp::Duration & period)
{
  (void)time;
  (void)period;
  if (!poll_serial()) {
    return hardware_interface::return_type::ERROR;
  }

  if (last_state_time_.time_since_epoch().count() != 0) {
    const auto age = std::chrono::duration_cast<std::chrono::milliseconds>(
      std::chrono::steady_clock::now() - last_state_time_).count();
    if (age > state_timeout_ms_) {
      RCLCPP_ERROR(
        rclcpp::get_logger("DmSerialSystem"),
        "STM32 state timeout: %ld ms", static_cast<long>(age));
      return hardware_interface::return_type::ERROR;
    }
  }

  const uint16_t required_mask = static_cast<uint16_t>((1U << joint_count_) - 1U);
  if ((fault_mask_ & required_mask) != 0U) {
    return hardware_interface::return_type::ERROR;
  }
  return hardware_interface::return_type::OK;
}

hardware_interface::return_type DmSerialSystem::write(
  const rclcpp::Time & time, const rclcpp::Duration & period)
{
  (void)time;
  (void)period;
  if (!active_ || !state_ready_) {
    return hardware_interface::return_type::OK;
  }

  std::vector<uint8_t> payload;
  payload.reserve(3 + joint_count_ * sizeof(float));
  payload.push_back(static_cast<uint8_t>(joint_count_));
  const uint16_t valid_mask = static_cast<uint16_t>((1U << joint_count_) - 1U);
  protocol::append_u16(payload, valid_mask);

  for (const auto & joint : info_.joints) {
    const double command = get_command(joint.name + "/position");
    if (!std::isfinite(command)) {
      return hardware_interface::return_type::OK;
    }
    protocol::append_float(payload, static_cast<float>(command));
  }

  return send_message(protocol::kMsgCommand, payload) ?
         hardware_interface::return_type::OK : hardware_interface::return_type::ERROR;
}

bool DmSerialSystem::send_message(
  uint8_t type, const std::vector<uint8_t> & payload)
{
  const auto frame = protocol::make_frame(type, tx_sequence_++, payload);
  if (frame.empty()) {
    return false;
  }

  std::string error;
  if (!serial_.write_all(frame.data(), frame.size(), error)) {
    RCLCPP_ERROR(rclcpp::get_logger("DmSerialSystem"), "%s", error.c_str());
    serial_error_ = true;
    return false;
  }
  return true;
}

bool DmSerialSystem::poll_serial()
{
  uint8_t buffer[256];
  std::string error;
  while (true) {
    const long count = serial_.read_available(buffer, sizeof(buffer), error);
    if (count < 0) {
      RCLCPP_ERROR(rclcpp::get_logger("DmSerialSystem"), "%s", error.c_str());
      serial_error_ = true;
      return false;
    }
    if (count == 0) {
      break;
    }
    for (const auto & frame : parser_.push(buffer, static_cast<std::size_t>(count))) {
      handle_frame(frame);
    }
    if (count < static_cast<long>(sizeof(buffer))) {
      break;
    }
  }
  return !serial_error_;
}

void DmSerialSystem::handle_frame(const protocol::Frame & frame)
{
  if (frame.type == protocol::kMsgState) {
    handle_state(frame.payload);
  }
}

void DmSerialSystem::handle_state(const std::vector<uint8_t> & payload)
{
  if (payload.size() < 6) {
    return;
  }

  const std::size_t count = payload[0];
  const std::size_t expected_size = 6 + count * 14;
  if ((count < joint_count_) || (count > protocol::kMaxJointCount) ||
    (payload.size() != expected_size))
  {
    return;
  }

  ready_mask_ = protocol::read_u16(payload.data() + 1);
  fault_mask_ = protocol::read_u16(payload.data() + 3);
  status_flags_ = payload[5];
  std::size_t offset = 6;

  for (std::size_t i = 0; i < count; ++i, offset += sizeof(float)) {
    if (i < joint_count_) {
      positions_[i] = protocol::read_float(payload.data() + offset);
      set_state(info_.joints[i].name + "/position", positions_[i]);
    }
  }
  for (std::size_t i = 0; i < count; ++i, offset += sizeof(float)) {
    if (i < joint_count_) {
      velocities_[i] = protocol::read_float(payload.data() + offset);
      set_state(info_.joints[i].name + "/velocity", velocities_[i]);
    }
  }
  for (std::size_t i = 0; i < count; ++i, offset += sizeof(float)) {
    if (i < joint_count_) {
      efforts_[i] = protocol::read_float(payload.data() + offset);
      set_state(info_.joints[i].name + "/effort", efforts_[i]);
    }
  }

  state_ready_ = all_joints_ready(ready_mask_) &&
    ((status_flags_ & protocol::kStatusHomeValid) != 0U);
  last_state_time_ = std::chrono::steady_clock::now();

  const bool motor_enabled = (status_flags_ & protocol::kStatusEnabled) != 0U;
  if (motor_enabled && !enabled_reported_) {
    RCLCPP_INFO(rclcpp::get_logger("DmSerialSystem"), "STM32 confirmed real motor enabled");
  } else if (!motor_enabled && enabled_reported_) {
    RCLCPP_WARN(rclcpp::get_logger("DmSerialSystem"), "STM32 no longer reports motor enabled");
  }
  enabled_reported_ = motor_enabled;

  if (fault_mask_ != reported_fault_mask_) {
    reported_fault_mask_ = fault_mask_;
    if (reported_fault_mask_ != 0U) {
      RCLCPP_ERROR(
        rclcpp::get_logger("DmSerialSystem"),
        "STM32 reported motor fault mask 0x%04X", reported_fault_mask_);
    } else {
      RCLCPP_INFO(rclcpp::get_logger("DmSerialSystem"), "STM32 motor fault cleared");
    }
  }
}

bool DmSerialSystem::all_joints_ready(uint16_t ready_mask) const
{
  const uint16_t required = static_cast<uint16_t>((1U << joint_count_) - 1U);
  return (ready_mask & required) == required;
}

bool DmSerialSystem::validate_joint_mapping() const
{
  for (std::size_t index = 0; index < info_.joints.size(); ++index) {
    const auto & joint = info_.joints[index];
    const std::string protocol_index = parameter_or(joint, "protocol_index", "");
    if (protocol_index.empty()) {
      RCLCPP_ERROR(
        rclcpp::get_logger("DmSerialSystem"),
        "Joint '%s' is missing required parameter 'protocol_index'", joint.name.c_str());
      return false;
    }

    try {
      if (std::stoul(protocol_index, nullptr, 0) != index) {
        RCLCPP_ERROR(
          rclcpp::get_logger("DmSerialSystem"),
          "Joint '%s' protocol_index must be %zu because protocol order is fixed",
          joint.name.c_str(), index);
        return false;
      }
    } catch (const std::exception & error) {
      RCLCPP_ERROR(
        rclcpp::get_logger("DmSerialSystem"),
        "Joint '%s' has invalid protocol_index '%s': %s",
        joint.name.c_str(), protocol_index.c_str(), error.what());
      return false;
    }

    RCLCPP_INFO(
      rclcpp::get_logger("DmSerialSystem"),
      "Physical map[%zu]: %s -> CAN%s control_id=%s master_id=%s",
      index,
      joint.name.c_str(),
      parameter_or(joint, "can_bus", "?").c_str(),
      parameter_or(joint, "can_id", "?").c_str(),
      parameter_or(joint, "master_id", "?").c_str());
  }
  return true;
}

}  // namespace armrobot_esp32_dm_hardware

PLUGINLIB_EXPORT_CLASS(
  armrobot_esp32_dm_hardware::DmSerialSystem, hardware_interface::SystemInterface)
