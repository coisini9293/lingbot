import os

from ament_index_python.packages import get_package_share_directory
from launch import LaunchDescription
from launch.actions import DeclareLaunchArgument, IncludeLaunchDescription, OpaqueFunction
from launch.conditions import IfCondition
from launch.launch_description_sources import PythonLaunchDescriptionSource
from launch.substitutions import LaunchConfiguration
from launch_ros.actions import Node
from moveit_configs_utils import MoveItConfigsBuilder


def launch_setup(context):
    serial_port = LaunchConfiguration("serial_port").perform(context)
    package_share = get_package_share_directory("armrobot_esp32_moveit_config")
    controllers = os.path.join(package_share, "config", "ros2_controllers.yaml")
    rviz_config = os.path.join(package_share, "config", "moveit.rviz")

    moveit_config = (
        MoveItConfigsBuilder("armrobot", package_name="armrobot_esp32_moveit_config")
        .robot_description(
            file_path="config/armrobot.gazebo.urdf.xacro",
            mappings={"controllers_file": controllers},
        )
        .trajectory_execution(file_path="config/moveit_controllers.yaml")
        .planning_pipelines(pipelines=["ompl"])
        .to_moveit_configs()
    )

    gazebo = IncludeLaunchDescription(
        PythonLaunchDescriptionSource(
            os.path.join(
                get_package_share_directory("ros_gz_sim"),
                "launch",
                "gz_sim.launch.py",
            )
        ),
        launch_arguments={"gz_args": "empty.sdf -r"}.items(),
    )

    return [
        gazebo,
        Node(
            package="ros_gz_bridge",
            executable="parameter_bridge",
            name="clock_bridge",
            output="screen",
            arguments=["/clock@rosgraph_msgs/msg/Clock[gz.msgs.Clock"],
        ),
        Node(
            package="robot_state_publisher",
            executable="robot_state_publisher",
            output="screen",
            parameters=[moveit_config.robot_description, {"use_sim_time": True}],
        ),
        Node(
            package="ros_gz_sim",
            executable="create",
            output="screen",
            arguments=["-topic", "robot_description", "-name", "armrobot", "-z", "0.0"],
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
            parameters=[
                moveit_config.to_dict(),
                {"use_sim_time": True, "moveit_manage_controllers": False},
            ],
        ),
        Node(
            package="rviz2",
            executable="rviz2",
            output="screen",
            condition=IfCondition(LaunchConfiguration("use_rviz")),
            arguments=["-d", rviz_config],
            parameters=[moveit_config.to_dict(), {"use_sim_time": True}],
        ),
        Node(
            package="rqt_joint_trajectory_controller",
            executable="rqt_joint_trajectory_controller",
            output="screen",
            condition=IfCondition(LaunchConfiguration("joint_sliders")),
        ),
        Node(
            package="armrobot_esp32_dm_tools",
            executable="gazebo_to_real",
            name="armrobot_esp32_gazebo_to_real",
            output="screen",
            condition=IfCondition(LaunchConfiguration("mirror_to_real")),
            parameters=[
                {
                    "port": serial_port,
                    "joint_names": ["shoulder_pitch"],
                    "source_topic": "/joint_states",
                    "feedback_topic": "/real_joint_states",
                    "position_limit_rad": 0.5235988,
                }
            ],
        ),
    ]


def generate_launch_description():
    return LaunchDescription(
        [
            DeclareLaunchArgument(
                "mirror_to_real",
                default_value="false",
                description="Mirror Gazebo shoulder_pitch to the UART7 motor.",
            ),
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
