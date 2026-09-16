import os
import xml.etree.ElementTree as ET

from ament_index_python.packages import get_package_share_directory
from launch import LaunchDescription
from launch.actions import DeclareLaunchArgument, OpaqueFunction
from launch.conditions import IfCondition
from launch.substitutions import LaunchConfiguration
from launch_ros.actions import Node
from moveit_configs_utils import MoveItConfigsBuilder


RIGHT_ARM_JOINTS = (
    "shoulder_pitch",
    "shoulder_roll",
    "upper_arm_yaw",
    "elbow",
    "wrist_yaw",
    "wrist_pitch",
    "wrist_roll",
)


def validate_seven_dof(robot_description):
    xml_text = robot_description.get("robot_description", "")
    root = ET.fromstring(xml_text)
    joint_types = {joint.get("name"): joint.get("type") for joint in root.findall("joint")}
    invalid = [name for name in RIGHT_ARM_JOINTS if joint_types.get(name) != "revolute"]
    if invalid:
        details = ", ".join(f"{name}={joint_types.get(name, 'missing')}" for name in invalid)
        raise RuntimeError(
            "The installed armrobot_description is not the required 7-DOF model: " + details
        )


def launch_setup(context):
    serial_port = LaunchConfiguration("serial_port").perform(context)
    base_share = get_package_share_directory("armrobot_moveit_config")
    overlay_share = get_package_share_directory("armrobot_simtoreal")
    initial_positions = os.path.join(base_share, "config", "initial_positions.yaml")
    controllers = os.path.join(overlay_share, "config", "ros2_controllers.yaml")
    moveit_controllers = os.path.join(overlay_share, "config", "moveit_controllers.yaml")
    rviz_config = os.path.join(base_share, "config", "moveit.rviz")

    moveit_config = (
        MoveItConfigsBuilder("armrobot", package_name="armrobot_moveit_config")
        .robot_description(
            file_path="config/armrobot.real.urdf.xacro",
            mappings={
                "serial_port": serial_port,
                "initial_positions_file": initial_positions,
            },
        )
        .trajectory_execution(file_path=moveit_controllers)
        .planning_pipelines(pipelines=["ompl"])
        .to_moveit_configs()
    )
    validate_seven_dof(moveit_config.robot_description)

    execution_parameters = {
        "moveit_manage_controllers": False,
        "trajectory_execution.allowed_execution_duration_scaling": 2.5,
        "trajectory_execution.allowed_goal_duration_margin": 5.0,
        "trajectory_execution.allowed_start_tolerance": 0.03,
    }

    return [
        Node(
            package="robot_state_publisher",
            executable="robot_state_publisher",
            output="screen",
            parameters=[moveit_config.robot_description],
        ),
        Node(
            package="controller_manager",
            executable="ros2_control_node",
            output="screen",
            parameters=[moveit_config.robot_description, controllers],
        ),
        Node(
            package="controller_manager",
            executable="spawner",
            output="screen",
            arguments=["joint_state_broadcaster", "--controller-manager", "/controller_manager"],
        ),
        Node(
            package="controller_manager",
            executable="spawner",
            output="screen",
            arguments=["arm_controller", "--controller-manager", "/controller_manager"],
        ),
        Node(
            package="moveit_ros_move_group",
            executable="move_group",
            output="screen",
            parameters=[moveit_config.to_dict(), execution_parameters],
        ),
        Node(
            package="rviz2",
            executable="rviz2",
            output="screen",
            condition=IfCondition(LaunchConfiguration("use_rviz")),
            arguments=["-d", rviz_config],
            parameters=[moveit_config.to_dict()],
        ),
        Node(
            package="armrobot_simtoreal",
            executable="execution_monitor.py",
            output="screen",
            condition=IfCondition(LaunchConfiguration("monitor")),
        ),
    ]


def generate_launch_description():
    return LaunchDescription(
        [
            DeclareLaunchArgument(
                "serial_port",
                default_value="/dev/ttyUSB0",
                description="USB-to-TTL adapter connected to STM32 UART7 (115200 8N1).",
            ),
            DeclareLaunchArgument("use_rviz", default_value="true"),
            DeclareLaunchArgument("monitor", default_value="true"),
            OpaqueFunction(function=launch_setup),
        ]
    )
