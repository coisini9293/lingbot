import os

from ament_index_python.packages import get_package_share_directory
from launch import LaunchDescription
from launch.actions import DeclareLaunchArgument, OpaqueFunction
from launch.conditions import IfCondition
from launch.substitutions import LaunchConfiguration
from launch_ros.actions import Node
from moveit_configs_utils import MoveItConfigsBuilder


def launch_setup(context):
    serial_port = LaunchConfiguration("serial_port").perform(context)
    package_share = get_package_share_directory("armrobot_esp32_moveit_config")
    initial_positions = os.path.join(package_share, "config", "initial_positions.yaml")
    controllers = os.path.join(package_share, "config", "ros2_controllers.yaml")
    rviz_config = os.path.join(package_share, "config", "moveit.rviz")

    moveit_config = (
        MoveItConfigsBuilder("armrobot", package_name="armrobot_esp32_moveit_config")
        .robot_description(
            file_path="config/armrobot.esp32.urdf.xacro",
            mappings={
                "serial_port": serial_port,
                "initial_positions_file": initial_positions,
            },
        )
        .trajectory_execution(file_path="config/moveit_controllers.yaml")
        .planning_pipelines(pipelines=["ompl"])
        .to_moveit_configs()
    )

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
            package="controller_manager",
            executable="spawner",
            output="screen",
            arguments=["left_arm_controller", "--controller-manager", "/controller_manager"],
        ),
        Node(
            package="moveit_ros_move_group",
            executable="move_group",
            output="screen",
            parameters=[moveit_config.to_dict(), {"moveit_manage_controllers": False}],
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
            package="rqt_joint_trajectory_controller",
            executable="rqt_joint_trajectory_controller",
            output="screen",
            condition=IfCondition(LaunchConfiguration("joint_sliders")),
        ),
    ]


def generate_launch_description():
    return LaunchDescription(
        [
            DeclareLaunchArgument(
                "serial_port",
                default_value="/dev/ttyUSB0",
                description="USB serial device of the ROS sender ESP32.",
            ),
            DeclareLaunchArgument("use_rviz", default_value="true"),
            DeclareLaunchArgument("joint_sliders", default_value="true"),
            OpaqueFunction(function=launch_setup),
        ]
    )
