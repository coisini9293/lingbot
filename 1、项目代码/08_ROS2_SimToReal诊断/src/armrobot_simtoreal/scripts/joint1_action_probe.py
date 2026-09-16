#!/usr/bin/env python3

from math import isfinite
from typing import Dict, Optional

import rclpy
from control_msgs.action import FollowJointTrajectory
from rclpy.action import ActionClient
from rclpy.node import Node
from sensor_msgs.msg import JointState
from trajectory_msgs.msg import JointTrajectoryPoint


RIGHT_ARM_JOINTS = [
    "shoulder_pitch",
    "shoulder_roll",
    "upper_arm_yaw",
    "elbow",
    "wrist_yaw",
    "wrist_pitch",
    "wrist_roll",
]


class Joint1ActionProbe(Node):
    def __init__(self) -> None:
        super().__init__("joint1_action_probe")
        self.declare_parameter("execute", False)
        self.declare_parameter("delta", 0.08)
        self.declare_parameter("duration", 4.0)
        self.declare_parameter("joint_min", -0.5235988)
        self.declare_parameter("joint_max", 0.5235988)

        self.positions: Dict[str, float] = {}
        self.result_code: Optional[int] = None
        self.result_text = ""
        self.done = False
        self.outcome_ok = False
        self.client = ActionClient(
            self,
            FollowJointTrajectory,
            "/arm_controller/follow_joint_trajectory",
        )
        self.create_subscription(JointState, "/joint_states", self._joint_state_cb, 20)

    def _joint_state_cb(self, msg: JointState) -> None:
        for name, position in zip(msg.name, msg.position):
            if name in RIGHT_ARM_JOINTS and isfinite(position):
                self.positions[name] = position

    def ready(self) -> bool:
        return all(name in self.positions for name in RIGHT_ARM_JOINTS)

    def send(self) -> bool:
        if not bool(self.get_parameter("execute").value):
            self.get_logger().warn(
                "Safety mode: no goal sent. Add --ros-args -p execute:=true to run once."
            )
            self.outcome_ok = True
            self.done = True
            return True
        if not self.client.wait_for_server(timeout_sec=5.0):
            self.get_logger().error("FollowJointTrajectory action server is unavailable")
            self.done = True
            return False

        delta = float(self.get_parameter("delta").value)
        duration = max(1.0, float(self.get_parameter("duration").value))
        lower = float(self.get_parameter("joint_min").value)
        upper = float(self.get_parameter("joint_max").value)
        start = self.positions["shoulder_pitch"]
        target = min(upper, max(lower, start + delta))

        goal = FollowJointTrajectory.Goal()
        goal.trajectory.joint_names = list(RIGHT_ARM_JOINTS)
        point = JointTrajectoryPoint()
        point.positions = [self.positions[name] for name in RIGHT_ARM_JOINTS]
        point.positions[0] = target
        seconds = int(duration)
        point.time_from_start.sec = seconds
        point.time_from_start.nanosec = int((duration - seconds) * 1.0e9)
        goal.trajectory.points = [point]

        self.get_logger().warn(
            f"Sending one joint1 goal: {start:+.4f} -> {target:+.4f} rad in {duration:.2f}s"
        )
        future = self.client.send_goal_async(goal, feedback_callback=self._feedback_cb)
        future.add_done_callback(self._goal_response_cb)
        return True

    def _feedback_cb(self, feedback_msg) -> None:
        feedback = feedback_msg.feedback
        desired = getattr(feedback, "desired", None)
        actual = getattr(feedback, "actual", None)
        error = getattr(feedback, "error", None)
        if desired and actual and desired.positions and actual.positions:
            err = error.positions[0] if error and error.positions else desired.positions[0] - actual.positions[0]
            self.get_logger().info(
                f"feedback desired={desired.positions[0]:+.4f} "
                f"actual={actual.positions[0]:+.4f} error={err:+.4f}"
            )

    def _goal_response_cb(self, future) -> None:
        goal_handle = future.result()
        if not goal_handle.accepted:
            self.get_logger().error("Controller rejected the trajectory goal")
            self.outcome_ok = False
            self.done = True
            return
        self.get_logger().info("Controller accepted the trajectory goal")
        result_future = goal_handle.get_result_async()
        result_future.add_done_callback(self._result_cb)

    def _result_cb(self, future) -> None:
        wrapped = future.result()
        self.result_code = wrapped.result.error_code
        self.result_text = wrapped.result.error_string
        if self.result_code == FollowJointTrajectory.Result.SUCCESSFUL:
            self.get_logger().info("Joint1 action completed successfully")
            self.outcome_ok = True
        else:
            self.get_logger().error(
                f"Joint1 action failed: error_code={self.result_code} "
                f"error_string={self.result_text!r}"
            )
            self.outcome_ok = False
        self.done = True


def main() -> None:
    rclpy.init()
    node = Joint1ActionProbe()
    deadline_ns = node.get_clock().now().nanoseconds + int(5.0e9)
    while rclpy.ok() and not node.ready() and node.get_clock().now().nanoseconds < deadline_ns:
        rclpy.spin_once(node, timeout_sec=0.1)

    if not node.ready():
        node.get_logger().error("Incomplete /joint_states after 5 seconds")
        exit_code = 2
    elif not node.send():
        exit_code = 3
    else:
        while rclpy.ok() and not node.done:
            rclpy.spin_once(node, timeout_sec=0.1)
        exit_code = 0 if node.outcome_ok else 4

    node.destroy_node()
    rclpy.shutdown()
    raise SystemExit(exit_code)


if __name__ == "__main__":
    main()
