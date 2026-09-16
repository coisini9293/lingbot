from ament_index_python.packages import get_package_share_directory
from launch import LaunchDescription
from launch.actions import DeclareLaunchArgument, IncludeLaunchDescription
from launch.launch_description_sources import PythonLaunchDescriptionSource
from launch.substitutions import LaunchConfiguration


def generate_launch_description():
    package_share = get_package_share_directory("armrobot_moveit_config")
    base_launch = f"{package_share}/launch/moveit_real_joint1.launch.py"

    return LaunchDescription(
        [
            DeclareLaunchArgument(
                "serial_port",
                default_value="/dev/ttyACM0",
                description="STM32 native USB CDC virtual serial port.",
            ),
            DeclareLaunchArgument("use_rviz", default_value="true"),
            DeclareLaunchArgument("joint_sliders", default_value="true"),
            IncludeLaunchDescription(
                PythonLaunchDescriptionSource(base_launch),
                launch_arguments={
                    "serial_port": LaunchConfiguration("serial_port"),
                    "use_rviz": LaunchConfiguration("use_rviz"),
                    "joint_sliders": LaunchConfiguration("joint_sliders"),
                }.items(),
            ),
        ]
    )
