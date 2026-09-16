from setuptools import find_packages, setup


package_name = "armrobot_esp32_dm_tools"

setup(
    name=package_name,
    version="0.1.0",
    packages=find_packages(exclude=["test"]),
    data_files=[
        ("share/ament_index/resource_index/packages", ["resource/" + package_name]),
        ("share/" + package_name, ["package.xml"]),
    ],
    install_requires=["setuptools", "pyserial"],
    zip_safe=True,
    maintainer="JOJO",
    maintainer_email="jojo@example.com",
    description="armrobot dual-ESP32 link commissioning and Gazebo-to-real tools.",
    license="Apache-2.0",
    entry_points={
        "console_scripts": [
            "keyboard_shoulder_pitch = armrobot_esp32_dm_tools.keyboard_joint1:main",
            "gazebo_to_real = armrobot_esp32_dm_tools.gazebo_to_real:main",
        ],
    },
)
