from launch import LaunchDescription
from launch.actions import DeclareLaunchArgument
from launch.substitutions import LaunchConfiguration
from launch_ros.actions import Node
from launch_ros.parameter_descriptions import ParameterValue
from moveit_configs_utils import MoveItConfigsBuilder


def generate_launch_description():
    moveit_config = (
        MoveItConfigsBuilder("armrobot", package_name="armrobot_moveit_config")
        .robot_description(file_path="config/armrobot.urdf.xacro")
        .robot_description_semantic(file_path="config/armrobot.srdf")
        .robot_description_kinematics(file_path="config/kinematics.yaml")
        .planning_pipelines(pipelines=["ompl"])
        .to_moveit_configs()
    )

    return LaunchDescription(
        [
            DeclareLaunchArgument("group_name", default_value="arm"),
            DeclareLaunchArgument("tip_link", default_value="wrist_3"),
            DeclareLaunchArgument("dx", default_value="0.0"),
            DeclareLaunchArgument("dy", default_value="0.0"),
            DeclareLaunchArgument("dz", default_value="0.01"),
            DeclareLaunchArgument("eef_step", default_value="0.005"),
            DeclareLaunchArgument("minimum_fraction", default_value="0.98"),
            DeclareLaunchArgument("velocity_scaling", default_value="0.10"),
            DeclareLaunchArgument("acceleration_scaling", default_value="0.10"),
            DeclareLaunchArgument("execute", default_value="false"),
            Node(
                package="armrobot_simtoreal",
                executable="cartesian_once",
                output="screen",
                parameters=[
                    moveit_config.robot_description,
                    moveit_config.robot_description_semantic,
                    moveit_config.robot_description_kinematics,
                    {
                        "group_name": LaunchConfiguration("group_name"),
                        "tip_link": LaunchConfiguration("tip_link"),
                        "dx": ParameterValue(LaunchConfiguration("dx"), value_type=float),
                        "dy": ParameterValue(LaunchConfiguration("dy"), value_type=float),
                        "dz": ParameterValue(LaunchConfiguration("dz"), value_type=float),
                        "eef_step": ParameterValue(
                            LaunchConfiguration("eef_step"), value_type=float
                        ),
                        "minimum_fraction": ParameterValue(
                            LaunchConfiguration("minimum_fraction"), value_type=float
                        ),
                        "velocity_scaling": ParameterValue(
                            LaunchConfiguration("velocity_scaling"), value_type=float
                        ),
                        "acceleration_scaling": ParameterValue(
                            LaunchConfiguration("acceleration_scaling"), value_type=float
                        ),
                        "execute": ParameterValue(
                            LaunchConfiguration("execute"), value_type=bool
                        ),
                    },
                ],
            ),
        ]
    )
