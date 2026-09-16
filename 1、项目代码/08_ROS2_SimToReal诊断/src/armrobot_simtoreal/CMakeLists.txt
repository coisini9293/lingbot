cmake_minimum_required(VERSION 3.8)
project(armrobot_simtoreal)

if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
  add_compile_options(-Wall -Wextra -Wpedantic)
endif()

find_package(ament_cmake REQUIRED)
find_package(geometry_msgs REQUIRED)
find_package(moveit_core REQUIRED)
find_package(moveit_msgs REQUIRED)
find_package(moveit_ros_planning_interface REQUIRED)
find_package(rclcpp REQUIRED)

add_executable(cartesian_once src/cartesian_once.cpp)
target_compile_features(cartesian_once PUBLIC cxx_std_17)
ament_target_dependencies(
  cartesian_once
  geometry_msgs
  moveit_core
  moveit_msgs
  moveit_ros_planning_interface
  rclcpp
)

add_executable(joint_goal_once src/joint_goal_once.cpp)
target_compile_features(joint_goal_once PUBLIC cxx_std_17)
ament_target_dependencies(
  joint_goal_once
  moveit_msgs
  moveit_ros_planning_interface
  rclcpp
)

install(TARGETS cartesian_once joint_goal_once DESTINATION lib/${PROJECT_NAME})

install(
  PROGRAMS
    scripts/execution_monitor.py
    scripts/joint1_action_probe.py
    scripts/multi_joint_action_probe.py
  DESTINATION lib/${PROJECT_NAME}
)

install(DIRECTORY config launch DESTINATION share/${PROJECT_NAME})

ament_package()
