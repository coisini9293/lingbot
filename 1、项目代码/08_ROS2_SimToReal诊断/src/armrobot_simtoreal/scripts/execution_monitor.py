#!/usr/bin/env python3

from math import isfinite
from typing import Dict, Optional

import rclpy
from action_msgs.msg import GoalStatus, GoalStatusArray
from control_msgs.msg import JointTrajectoryControllerState
from rclpy.node import Node
from sensor_msgs.msg import JointState


STATUS_NAMES = {
    GoalStatus.STATUS_UNKNOWN: "UNKNOWN",
    GoalStatus.STATUS_ACCEPTED: "ACCEPTED",
    GoalStatus.STATUS_EXECUTING: "EXECUTING",
    GoalStatus.STATUS_CANCELING: "CANCELING",
    GoalStatus.STATUS_SUCCEEDED: "SUCCEEDED",
    GoalStatus.STATUS_CANCELED: "CANCELED",
    GoalStatus.STATUS_ABORTED: "ABORTED",
}


class ExecutionMonitor(Node):
    def __init__(self) -> None:
        super().__init__("armrobot_execution_monitor")
        self.declare_parameter("joint_name", "shoulder_pitch")
        self.declare_parameter("controller_name", "arm_controller")
        self.declare_parameter("warn_error", 0.08)
        self.declare_parameter("stale_timeout", 0.5)
        self.declare_parameter("startup_grace", 5.0)

        self.joint_name = str(self.get_parameter("joint_name").value)
        controller_name = str(self.get_parameter("controller_name").value).strip("/")
        self.warn_error = float(self.get_parameter("warn_error").value)
        self.stale_timeout = float(self.get_parameter("stale_timeout").value)
        self.startup_grace = float(self.get_parameter("startup_grace").value)

        self.actual: Optional[float] = None
        self.reference: Optional[float] = None
        self.controller_error: Optional[float] = None
        self.last_joint_state_ns = 0
        self.last_controller_state_ns = 0
        self.last_status: Optional[int] = None
        self.started_ns = self.get_clock().now().nanoseconds
        self.last_stale_report_ns = 0

        self.create_subscription(JointState, "/joint_states", self._joint_state_cb, 20)
        self.create_subscription(
            JointTrajectoryControllerState,
            f"/{controller_name}/controller_state",
            self._controller_state_cb,
            20,
        )
        self.create_subscription(
            GoalStatusArray,
            f"/{controller_name}/follow_joint_trajectory/_action/status",
            self._status_cb,
            20,
        )
        self.create_timer(0.5, self._report)
        self.get_logger().info(
            f"Monitoring {self.joint_name} and /{controller_name}/follow_joint_trajectory"
        )

    def _joint_state_cb(self, msg: JointState) -> None:
        values: Dict[str, float] = dict(zip(msg.name, msg.position))
        value = values.get(self.joint_name)
        if value is not None and isfinite(value):
            self.actual = value
            self.last_joint_state_ns = self.get_clock().now().nanoseconds

    @staticmethod
    def _point(msg: JointTrajectoryControllerState, preferred: str, fallback: str):
        point = getattr(msg, preferred, None)
        return point if point is not None else getattr(msg, fallback, None)

    def _controller_state_cb(self, msg: JointTrajectoryControllerState) -> None:
        if self.joint_name not in msg.joint_names:
            return
        index = msg.joint_names.index(self.joint_name)
        reference = self._point(msg, "reference", "desired")
        feedback = self._point(msg, "feedback", "actual")
        error = getattr(msg, "error", None)

        if reference is not None and index < len(reference.positions):
            self.reference = reference.positions[index]
        if feedback is not None and index < len(feedback.positions):
            self.actual = feedback.positions[index]
        if error is not None and index < len(error.positions):
            self.controller_error = error.positions[index]
        elif self.reference is not None and self.actual is not None:
            self.controller_error = self.reference - self.actual
        self.last_controller_state_ns = self.get_clock().now().nanoseconds

    def _status_cb(self, msg: GoalStatusArray) -> None:
        if not msg.status_list:
            return
        status = msg.status_list[-1].status
        if status != self.last_status:
            self.last_status = status
            self.get_logger().info(f"FollowJointTrajectory status={STATUS_NAMES.get(status, status)}")

    def _report(self) -> None:
        now_ns = self.get_clock().now().nanoseconds
        newest_ns = max(self.last_joint_state_ns, self.last_controller_state_ns)
        age = float("inf") if newest_ns == 0 else (now_ns - newest_ns) / 1.0e9
        if age > self.stale_timeout:
            startup_age = (now_ns - self.started_ns) / 1.0e9
            if startup_age < self.startup_grace:
                return
            if now_ns - self.last_stale_report_ns >= int(5.0e9):
                self.last_stale_report_ns = now_ns
                self.get_logger().error(
                    f"Feedback is stale: age={age:.3f}s, limit={self.stale_timeout:.3f}s"
                )
            return

        actual = "NA" if self.actual is None else f"{self.actual:+.4f}"
        reference = "NA" if self.reference is None else f"{self.reference:+.4f}"
        error = "NA" if self.controller_error is None else f"{self.controller_error:+.4f}"
        text = f"{self.joint_name}: reference={reference} actual={actual} error={error} age={age:.3f}s"
        if self.controller_error is not None and abs(self.controller_error) > self.warn_error:
            self.get_logger().warn(text)
        else:
            self.get_logger().info(text)


def main() -> None:
    rclpy.init()
    node = ExecutionMonitor()
    try:
        rclpy.spin(node)
    except KeyboardInterrupt:
        pass
    finally:
        node.destroy_node()
        rclpy.shutdown()


if __name__ == "__main__":
    main()
