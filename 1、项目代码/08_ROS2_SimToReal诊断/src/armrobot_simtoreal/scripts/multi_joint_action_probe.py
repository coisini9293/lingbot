#!/usr/bin/env python3

from math import isfinite
from typing import Dict, Optional

import rclpy
from control_msgs.action import FollowJointTrajectory
from rclpy.action import ActionClient
from rclpy.node import Node
from sensor_msgs.msg import JointState
from trajectory_msgs.msg import JointTrajectoryPoint


JOINTS = [
    "shoulder_pitch",
    "shoulder_roll",
    "upper_arm_yaw",
    "elbow",
    "wrist_yaw",
    "wrist_pitch",
    "wrist_roll",
]

DEFAULT_DELTAS = [0.04, 0.08, 0.05, 0.10, 0.05, 0.04, 0.05]
LOWER_LIMITS = [-0.5235988, -0.17, -1.57, 0.0, -1.57, -0.78, -1.57]
UPPER_LIMITS = [0.5235988, 3.3, 1.57, 2.2, 1.57, 0.78, 1.57]


class MultiJointActionProbe(Node):
    def __init__(self) -> None:
        super().__init__("multi_joint_action_probe")
        self.declare_parameter("execute", False)
        self.declare_parameter("duration", 5.0)
        self.declare_parameter("deltas", DEFAULT_DELTAS)

        self.positions: Dict[str, float] = {}
        self.done = False
        self.outcome_ok = False
        self.last_feedback_ns = 0
        self.client = ActionClient(
            self,
            FollowJointTrajectory,
            "/arm_controller/follow_joint_trajectory",
        )
        self.create_subscription(JointState, "/joint_states", self._joint_state_cb, 20)

    def _joint_state_cb(self, msg: JointState) -> None:
        for name, position in zip(msg.name, msg.position):
            if name in JOINTS and isfinite(position):
                self.positions[name] = position

    def ready(self) -> bool:
        return all(name in self.positions for name in JOINTS)

    def send(self) -> bool:
        deltas = [float(value) for value in self.get_parameter("deltas").value]
        if len(deltas) != len(JOINTS):
            self.get_logger().error(
                f"Parameter 'deltas' must contain {len(JOINTS)} values, got {len(deltas)}"
            )
            self.done = True
            return False

        starts = [self.positions[name] for name in JOINTS]
        targets = [
            min(upper, max(lower, start + delta))
            for start, delta, lower, upper in zip(
                starts, deltas, LOWER_LIMITS, UPPER_LIMITS
            )
        ]
        for name, start, target in zip(JOINTS, starts, targets):
            self.get_logger().info(f"{name}: {start:+.4f} -> {target:+.4f} rad")

        if not bool(self.get_parameter("execute").value):
            self.get_logger().warn(
                "Safety mode: target validated but not sent. Set execute:=true to run once."
            )
            self.outcome_ok = True
            self.done = True
            return True
        if not self.client.wait_for_server(timeout_sec=5.0):
            self.get_logger().error("FollowJointTrajectory action server is unavailable")
            self.done = True
            return False

        duration = max(1.0, float(self.get_parameter("duration").value))
        goal = FollowJointTrajectory.Goal()
        goal.trajectory.joint_names = list(JOINTS)
        point = JointTrajectoryPoint()
        point.positions = targets
        seconds = int(duration)
        point.time_from_start.sec = seconds
        point.time_from_start.nanosec = int((duration - seconds) * 1.0e9)
        goal.trajectory.points = [point]

        self.get_logger().warn(
            f"Sending one seven-joint trajectory with duration {duration:.2f}s"
        )
        future = self.client.send_goal_async(goal, feedback_callback=self._feedback_cb)
        future.add_done_callback(self._goal_response_cb)
        return True

    def _feedback_cb(self, feedback_msg) -> None:
        now_ns = self.get_clock().now().nanoseconds
        if now_ns - self.last_feedback_ns < int(0.5e9):
            return
        self.last_feedback_ns = now_ns
        feedback = feedback_msg.feedback
        errors = list(getattr(feedback.error, "positions", []))
        actual = list(getattr(feedback.actual, "positions", []))
        if errors and actual:
            self.get_logger().info(
                f"feedback max_error={max(abs(value) for value in errors):.6f} "
                f"actual={[round(value, 4) for value in actual]}"
            )

    def _goal_response_cb(self, future) -> None:
        goal_handle = future.result()
        if not goal_handle.accepted:
            self.get_logger().error("Controller rejected the seven-joint trajectory")
            self.done = True
            return
        self.get_logger().info("Controller accepted the seven-joint trajectory")
        result_future = goal_handle.get_result_async()
        result_future.add_done_callback(self._result_cb)

    def _result_cb(self, future) -> None:
        wrapped = future.result()
        result = wrapped.result
        if result.error_code == FollowJointTrajectory.Result.SUCCESSFUL:
            self.get_logger().info("Seven-joint trajectory completed successfully")
            self.outcome_ok = True
        else:
            self.get_logger().error(
                f"Seven-joint trajectory failed: error_code={result.error_code} "
                f"error_string={result.error_string!r}"
            )
        self.done = True


def main() -> None:
    rclpy.init()
    node = MultiJointActionProbe()
    deadline_ns = node.get_clock().now().nanoseconds + int(5.0e9)
    while rclpy.ok() and not node.ready() and node.get_clock().now().nanoseconds < deadline_ns:
        rclpy.spin_once(node, timeout_sec=0.1)

    if not node.ready():
        node.get_logger().error("Incomplete seven-joint /joint_states after 5 seconds")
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
