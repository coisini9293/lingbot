#!/usr/bin/env python3
from pathlib import Path
import ast
import re
import struct
import sys
import xml.etree.ElementTree as ET


ROOT = Path(__file__).resolve().parents[1]
RIGHT_JOINTS = [
    "shoulder_pitch",
    "shoulder_roll",
    "upper_arm_yaw",
    "elbow",
    "wrist_yaw",
    "wrist_pitch",
    "wrist_roll",
]
LEFT_JOINTS = [f"left_{name}" for name in RIGHT_JOINTS]
EXPECTED_JOINTS = RIGHT_JOINTS + LEFT_JOINTS


def controller_joint_lists(path: Path) -> list[list[str]]:
    text = path.read_text(encoding="utf-8")
    matches = re.findall(r"(?m)^    joints:\s*\n((?:      - [^\n]+\n)+)", text)
    if not matches:
        raise AssertionError(f"No controller joint lists in {path}")
    return [
        [line.split("-", 1)[1].strip() for line in match.splitlines()]
        for match in matches
    ]


def validate_syntax() -> None:
    for path in (ROOT / "src").rglob("*.py"):
        ast.parse(path.read_text(encoding="utf-8"), filename=str(path))

    xml_suffixes = {".xml", ".xacro", ".srdf", ".urdf"}
    for path in (ROOT / "src").rglob("*"):
        if path.is_file() and path.suffix in xml_suffixes:
            ET.parse(path)


def validate_description() -> None:
    description = ROOT / "src/armrobot_description/urdf"
    arm = ET.parse(description / "arm.xacro").getroot()
    joints = {
        node.attrib["name"]: node.attrib["type"]
        for node in arm.findall(".//joint")
    }
    template_joints = [f"${{prefix}}{name}" for name in RIGHT_JOINTS]
    active = [name for name, joint_type in joints.items() if joint_type == "revolute"]
    assert active == template_joints, active
    assert joints["${prefix}wrist_roll"] == "revolute"

    robot = ET.parse(description / "armrobot.urdf.xacro").getroot()
    xacro_namespace = "{http://www.ros.org/wiki/xacro}"
    prefixes = [
        node.attrib["prefix"]
        for node in robot.findall(f"{xacro_namespace}arm_chain")
    ]
    assert prefixes == ["", "left_"], prefixes

    expanded = ET.parse(description / "armrobot.urdf").getroot()
    link_names = [node.attrib["name"] for node in expanded.findall("link")]
    expanded_joints = expanded.findall("joint")
    movable = [
        node.attrib["name"]
        for node in expanded_joints
        if node.attrib["type"] == "revolute"
    ]
    child_links = [node.find("child").attrib["link"] for node in expanded_joints]
    roots = [name for name in link_names if name not in child_links]
    assert len(link_names) == len(set(link_names)) == 19
    assert movable == EXPECTED_JOINTS, movable
    assert roots == ["world"], roots


def validate_moveit_contract() -> None:
    config = ROOT / "src/armrobot_moveit_config/config"
    expected_controllers = [RIGHT_JOINTS, LEFT_JOINTS]
    ros2_controller_path = config / "ros2_controllers.yaml"
    moveit_controller_path = config / "moveit_controllers.yaml"
    assert controller_joint_lists(ros2_controller_path) == expected_controllers
    assert controller_joint_lists(moveit_controller_path) == expected_controllers

    ros2_controller_text = ros2_controller_path.read_text(encoding="utf-8")
    moveit_controller_text = moveit_controller_path.read_text(encoding="utf-8")
    assert ros2_controller_text.count("allow_partial_joints_goal: false") == 2
    assert moveit_controller_text.count("action_ns: follow_joint_trajectory") == 2
    assert moveit_controller_text.count("allowed_execution_duration_scaling: 2.0") == 2
    assert moveit_controller_text.count("allowed_goal_duration_margin: 3.0") == 2

    for launch_name in (
        "demo.launch.py",
        "gazebo_moveit.launch.py",
        "moveit_real_joint1.launch.py",
    ):
        launch_text = (
            ROOT / "src/armrobot_moveit_config/launch" / launch_name
        ).read_text(encoding="utf-8")
        assert 'arguments=["arm_controller"' in launch_text
        assert 'arguments=["left_arm_controller"' in launch_text
        assert '"moveit_manage_controllers": False' in launch_text

    initial_text = (config / "initial_positions.yaml").read_text(encoding="utf-8")
    initial_names = re.findall(r"(?m)^  ([a-z_]+):", initial_text)
    assert initial_names == EXPECTED_JOINTS, initial_names

    srdf = ET.parse(config / "armrobot.srdf").getroot()
    groups = {group.attrib["name"]: group for group in srdf.findall("group")}
    assert list(groups) == ["arm", "left_arm", "dual_arm"], list(groups)
    assert groups["arm"].find("chain").attrib == {
        "base_link": "base_link",
        "tip_link": "wrist_3",
    }
    assert groups["left_arm"].find("chain").attrib == {
        "base_link": "left_base_link",
        "tip_link": "left_wrist_3",
    }
    assert [node.attrib["name"] for node in groups["dual_arm"].findall("group")] == [
        "arm",
        "left_arm",
    ]

    expected_by_group = {
        "arm": RIGHT_JOINTS,
        "left_arm": LEFT_JOINTS,
        "dual_arm": EXPECTED_JOINTS,
    }
    for state in srdf.findall("group_state"):
        state_joints = [joint.attrib["name"] for joint in state.findall("joint")]
        expected = expected_by_group[state.attrib["group"]]
        assert state_joints == expected, (state.attrib["name"], state_joints)


def validate_motor_mapping() -> None:
    config = ROOT / "src/armrobot_moveit_config/config"
    mapping_text = (config / "dm_motor_mapping.yaml").read_text(encoding="utf-8")
    assert re.search(r"(?m)^active_joint_count:\s*1\s*$", mapping_text)
    indices = [int(value) for value in re.findall(r"protocol_index:\s*(\d+)", mapping_text)]
    joints = re.findall(r"(?m)^    joint:\s*([^\s]+)", mapping_text)
    buses = [int(value) for value in re.findall(r"(?m)^    can_bus:\s*(\d+)", mapping_text)]
    assert indices == list(range(14)), indices
    assert joints == EXPECTED_JOINTS, joints
    assert buses == ([1] * 7 + [2] * 7), buses
    assert "locked_in_urdf" not in mapping_text

    first_motor = re.search(
        r"protocol_index:\s*0[\s\S]*?joint:\s*shoulder_pitch"
        r"[\s\S]*?state:\s*active[\s\S]*?can_bus:\s*1"
        r"[\s\S]*?can_id:\s*0x01[\s\S]*?master_id:\s*0x11",
        mapping_text,
    )
    assert first_motor is not None


def validate_ros2_control() -> None:
    config = ROOT / "src/armrobot_moveit_config/config"
    for filename in (
        "armrobot.mock.ros2_control.xacro",
        "armrobot.gazebo.ros2_control.xacro",
    ):
        root = ET.parse(config / filename).getroot()
        controlled = [node.attrib["name"] for node in root.findall(".//joint")]
        assert controlled == EXPECTED_JOINTS, (filename, controlled)

    real = ET.parse(config / "armrobot.real.ros2_control.xacro").getroot()
    components = real.findall(".//ros2_control")
    assert len(components) == 2
    physical = [node.attrib["name"] for node in components[0].findall("joint")]
    reserved = [node.attrib["name"] for node in components[1].findall("joint")]
    assert physical == ["shoulder_pitch"], physical
    assert reserved == EXPECTED_JOINTS[1:], reserved


def validate_serial_protocol() -> None:
    sys.path.insert(0, str(ROOT / "src/armrobot_dm_tools"))
    from armrobot_dm_tools.protocol import (  # pylint: disable=import-outside-toplevel
        FrameParser,
        MSG_COMMAND,
        STATUS_COMMAND_FRESH,
        STATUS_ENABLED,
        STATUS_HOME_VALID,
        decode_state,
        make_command,
    )

    command = make_command(0x1234, [0.1])
    parser = FrameParser()
    frames = parser.push(command[:5]) + parser.push(command[5:])
    assert len(frames) == 1
    message_type, sequence, payload = frames[0]
    assert message_type == MSG_COMMAND
    assert sequence == 0x1234
    assert payload[:3] == b"\x01\x01\x00"

    status = STATUS_ENABLED | STATUS_COMMAND_FRESH | STATUS_HOME_VALID
    state_payload = struct.pack("<BHHBfffBB", 1, 1, 0, status, 0.2, 0.3, 0.4, 35, 36)
    state = decode_state(state_payload)
    assert state is not None
    assert state["count"] == 1
    assert abs(state["positions"][0] - 0.2) < 1.0e-6
    assert state["status"] == status


def main() -> int:
    try:
        validate_syntax()
        validate_description()
        validate_moveit_contract()
        validate_motor_mapping()
        validate_ros2_control()
        validate_serial_protocol()
    except (AssertionError, OSError, SyntaxError, ET.ParseError) as error:
        print(f"validation failed: {error}", file=sys.stderr)
        return 1
    print("armrobot 14-joint source validation passed")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
