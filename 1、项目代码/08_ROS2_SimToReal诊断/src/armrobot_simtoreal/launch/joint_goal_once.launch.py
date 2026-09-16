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
            DeclareLaunchArgument("target_name", default_value="pose_1"),
            DeclareLaunchArgument("planning_time", default_value="10.0"),
            DeclareLaunchArgument("velocity_scaling", default_value="0.10"),
            DeclareLaunchArgument("acceleration_scaling", default_value="0.10"),
            DeclareLaunchArgument("execute", default_value="false"),
            Node(
                package="armrobot_simtoreal",
                executable="joint_goal_once",
                output="screen",
                parameters=[
                    moveit_config.robot_description,
                    moveit_config.robot_description_semantic,
                    moveit_config.robot_description_kinematics,
                    {
                        "group_name": LaunchConfiguration("group_name"),
                        "target_name": LaunchConfiguration("target_name"),
                        "planning_time": ParameterValue(
                            LaunchConfiguration("planning_time"), value_type=float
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
