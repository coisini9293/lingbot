#include <chrono>
#include <cmath>
#include <cstdlib>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#include <geometry_msgs/msg/pose.hpp>
#include <moveit/move_group_interface/move_group_interface.hpp>
#include <moveit/robot_trajectory/robot_trajectory.hpp>
#include <moveit/trajectory_processing/time_optimal_trajectory_generation.hpp>
#include <moveit_msgs/msg/robot_trajectory.hpp>
#include <rclcpp/rclcpp.hpp>

namespace
{
constexpr double kMinimumTranslation = 1.0e-5;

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
  auto node = std::make_shared<rclcpp::Node>("cartesian_once", options);
  const auto logger = node->get_logger();

  rclcpp::executors::SingleThreadedExecutor executor;
  executor.add_node(node);
  std::thread spin_thread([&executor]() { executor.spin(); });

  const std::string group_name = parameter_or_declare<std::string>(node, "group_name", "arm");
  const std::string tip_link = parameter_or_declare<std::string>(node, "tip_link", "wrist_3");
  const double dx = parameter_or_declare<double>(node, "dx", 0.0);
  const double dy = parameter_or_declare<double>(node, "dy", 0.0);
  const double dz = parameter_or_declare<double>(node, "dz", 0.01);
  const double eef_step = parameter_or_declare<double>(node, "eef_step", 0.005);
  const double minimum_fraction = parameter_or_declare<double>(node, "minimum_fraction", 0.98);
  const double velocity_scaling = parameter_or_declare<double>(node, "velocity_scaling", 0.10);
  const double acceleration_scaling = parameter_or_declare<double>(node, "acceleration_scaling", 0.10);
  const bool execute = parameter_or_declare<bool>(node, "execute", false);

  auto finish = [&](int code) {
    executor.cancel();
    if (spin_thread.joinable()) {
      spin_thread.join();
    }
    rclcpp::shutdown();
    return code;
  };

  if (std::hypot(dx, std::hypot(dy, dz)) < kMinimumTranslation) {
    RCLCPP_ERROR(logger, "dx, dy and dz are all zero; no Cartesian motion was requested");
    return finish(EXIT_FAILURE);
  }
  if (eef_step <= 0.0 || minimum_fraction <= 0.0 || minimum_fraction > 1.0) {
    RCLCPP_ERROR(logger, "Invalid eef_step or minimum_fraction parameter");
    return finish(EXIT_FAILURE);
  }

  moveit::planning_interface::MoveGroupInterface move_group(node, group_name);
  move_group.setEndEffectorLink(tip_link);
  move_group.setStartStateToCurrentState();

  const auto current_state = move_group.getCurrentState(5.0);
  if (!current_state) {
    RCLCPP_ERROR(logger, "No current robot state received within 5 seconds");
    return finish(EXIT_FAILURE);
  }

  const auto start_pose_stamped = move_group.getCurrentPose(tip_link);
  geometry_msgs::msg::Pose target_pose = start_pose_stamped.pose;
  target_pose.position.x += dx;
  target_pose.position.y += dy;
  target_pose.position.z += dz;

  std::vector<geometry_msgs::msg::Pose> waypoints{ target_pose };
  moveit_msgs::msg::RobotTrajectory trajectory_msg;
  const double fraction = move_group.computeCartesianPath(waypoints, eef_step, trajectory_msg);

  RCLCPP_INFO(
    logger, "Cartesian path: group=%s tip=%s delta=[%.4f, %.4f, %.4f] fraction=%.1f%%",
    group_name.c_str(), tip_link.c_str(), dx, dy, dz, fraction * 100.0);

  if (fraction < minimum_fraction || trajectory_msg.joint_trajectory.points.empty()) {
    RCLCPP_ERROR(
      logger, "Cartesian path rejected: required fraction %.1f%%, achieved %.1f%%",
      minimum_fraction * 100.0, fraction * 100.0);
    return finish(EXIT_FAILURE);
  }

  robot_trajectory::RobotTrajectory robot_trajectory(move_group.getRobotModel(), group_name);
  robot_trajectory.setRobotTrajectoryMsg(*current_state, trajectory_msg);
  trajectory_processing::TimeOptimalTrajectoryGeneration time_parameterization;
  if (!time_parameterization.computeTimeStamps(
        robot_trajectory, velocity_scaling, acceleration_scaling)) {
    RCLCPP_ERROR(logger, "Failed to time-parameterize the Cartesian trajectory");
    return finish(EXIT_FAILURE);
  }
  robot_trajectory.getRobotTrajectoryMsg(trajectory_msg);

  const auto& final_point = trajectory_msg.joint_trajectory.points.back();
  const double final_time = static_cast<double>(final_point.time_from_start.sec) +
                            static_cast<double>(final_point.time_from_start.nanosec) * 1.0e-9;
  RCLCPP_INFO(
    logger, "Prepared one trajectory with %zu points; final time %.3f s",
    trajectory_msg.joint_trajectory.points.size(), final_time);

  if (!execute) {
    RCLCPP_WARN(
      logger, "Plan-only safety mode: no command was sent. Re-run with -p execute:=true after inspection");
    return finish(EXIT_SUCCESS);
  }

  RCLCPP_WARN(logger, "Executing exactly once through MoveIt FollowJointTrajectory");
  const auto result = move_group.execute(trajectory_msg);
  if (!result) {
    RCLCPP_ERROR(logger, "Cartesian execution failed with MoveIt error code %d", result.val);
    return finish(EXIT_FAILURE);
  }

  RCLCPP_INFO(logger, "Cartesian execution completed successfully; no repeat command will be sent");
  return finish(EXIT_SUCCESS);
}
