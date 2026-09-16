#include <chrono>
#include <cstdlib>
#include <memory>
#include <string>
#include <thread>

#include <moveit/move_group_interface/move_group_interface.hpp>
#include <moveit_msgs/msg/move_it_error_codes.hpp>
#include <rclcpp/rclcpp.hpp>

namespace
{
template <typename T>
T parameter_or_declare(
  const rclcpp::Node::SharedPtr& node, const std::string& name, const T& default_value)
{
  if (!node->has_parameter(name)) {
    return node->declare_parameter<T>(name, default_value);
  }
  return node->get_parameter(name).get_value<T>();
}
}

int main(int argc, char** argv)
{
  rclcpp::init(argc, argv);

  rclcpp::NodeOptions options;
  options.automatically_declare_parameters_from_overrides(true);
  auto node = std::make_shared<rclcpp::Node>("joint_goal_once", options);
  const auto logger = node->get_logger();

  rclcpp::executors::SingleThreadedExecutor executor;
  executor.add_node(node);
  std::thread spin_thread([&executor]() { executor.spin(); });

  auto finish = [&](int code) {
    executor.cancel();
    if (spin_thread.joinable()) {
      spin_thread.join();
    }
    rclcpp::shutdown();
    return code;
  };

  const std::string group_name = parameter_or_declare<std::string>(node, "group_name", "arm");
  const std::string target_name = parameter_or_declare<std::string>(node, "target_name", "pose_1");
  const double planning_time = parameter_or_declare<double>(node, "planning_time", 10.0);
  const double velocity_scaling = parameter_or_declare<double>(node, "velocity_scaling", 0.10);
  const double acceleration_scaling =
    parameter_or_declare<double>(node, "acceleration_scaling", 0.10);
  const bool execute = parameter_or_declare<bool>(node, "execute", false);

  moveit::planning_interface::MoveGroupInterface move_group(node, group_name);
  move_group.setStartStateToCurrentState();
  move_group.setPlanningTime(planning_time);
  move_group.setMaxVelocityScalingFactor(velocity_scaling);
  move_group.setMaxAccelerationScalingFactor(acceleration_scaling);

  const auto joint_names = move_group.getJointNames();
  RCLCPP_INFO(
    logger, "Planning group '%s' contains %zu joints", group_name.c_str(), joint_names.size());
  if (joint_names.size() != 7U) {
    RCLCPP_ERROR(logger, "Expected exactly 7 joints; refusing to plan or execute");
    return finish(EXIT_FAILURE);
  }
  if (!move_group.setNamedTarget(target_name)) {
    RCLCPP_ERROR(logger, "Unknown or invalid SRDF target '%s'", target_name.c_str());
    return finish(EXIT_FAILURE);
  }

  moveit::planning_interface::MoveGroupInterface::Plan plan;
  RCLCPP_INFO(logger, "Planning once to named target '%s'", target_name.c_str());
  const auto plan_result = move_group.plan(plan);
  if (plan_result.val != moveit_msgs::msg::MoveItErrorCodes::SUCCESS) {
    RCLCPP_ERROR(logger, "Planning failed with MoveIt error code %d", plan_result.val);
    return finish(EXIT_FAILURE);
  }

  const auto& trajectory = plan.trajectory.joint_trajectory;
  if (trajectory.joint_names.size() != 7U || trajectory.points.empty()) {
    RCLCPP_ERROR(
      logger, "Invalid planned trajectory: joints=%zu points=%zu",
      trajectory.joint_names.size(), trajectory.points.size());
    return finish(EXIT_FAILURE);
  }
  const auto& final_point = trajectory.points.back();
  const double final_time = static_cast<double>(final_point.time_from_start.sec) +
                            static_cast<double>(final_point.time_from_start.nanosec) * 1.0e-9;
  RCLCPP_INFO(
    logger, "Plan succeeded: joints=%zu points=%zu duration=%.3fs",
    trajectory.joint_names.size(), trajectory.points.size(), final_time);

  if (!execute) {
    RCLCPP_WARN(
      logger, "Plan-only safety mode: no trajectory sent. Set execute:=true to execute once.");
    return finish(EXIT_SUCCESS);
  }

  RCLCPP_WARN(logger, "Executing the planned seven-joint trajectory exactly once");
  const auto execute_result = move_group.execute(plan);
  if (execute_result.val != moveit_msgs::msg::MoveItErrorCodes::SUCCESS) {
    RCLCPP_ERROR(logger, "Execution failed with MoveIt error code %d", execute_result.val);
    return finish(EXIT_FAILURE);
  }

  RCLCPP_INFO(logger, "MoveIt seven-joint Plan/Execute completed successfully");
  return finish(EXIT_SUCCESS);
}
