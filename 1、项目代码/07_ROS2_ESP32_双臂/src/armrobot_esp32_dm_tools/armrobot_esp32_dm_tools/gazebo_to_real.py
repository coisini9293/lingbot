import math
import time

import rclpy
from rclpy.executors import ExternalShutdownException
from rclpy.node import Node
from sensor_msgs.msg import JointState
import serial

from armrobot_esp32_dm_tools.protocol import (
    FrameParser,
    MSG_DISABLE,
    MSG_ENABLE,
    MSG_HELLO,
    MSG_STATE,
    STATUS_COMMAND_FRESH,
    STATUS_ENABLED,
    STATUS_HOME_VALID,
    decode_state,
    make_command,
    make_frame,
)


class GazeboToReal(Node):
    def __init__(self) -> None:
        super().__init__("gazebo_to_real")
        self.declare_parameter("port", "/dev/ttyUSB0")
        self.declare_parameter("joint_names", ["shoulder_pitch"])
        self.declare_parameter("source_topic", "/joint_states")
        self.declare_parameter("feedback_topic", "/real_joint_states")
        self.declare_parameter("publish_rate_hz", 100.0)
        self.declare_parameter("position_limit_rad", 0.5235988)

        self.port = str(self.get_parameter("port").value)
        self.joint_names = list(self.get_parameter("joint_names").value)
        self.position_limit = float(self.get_parameter("position_limit_rad").value)
        rate = float(self.get_parameter("publish_rate_hz").value)
        topic = str(self.get_parameter("source_topic").value)
        feedback_topic = str(self.get_parameter("feedback_topic").value)

        try:
            self.serial = serial.Serial(
                self.port, baudrate=115200, timeout=0.0, write_timeout=0.05
            )
        except (OSError, serial.SerialException) as error:
            self.get_logger().fatal(f"Cannot open UART {self.port}: {error}")
            raise
        self.parser = FrameParser()
        self.sequence = 0
        self.state_received = False
        self.ready = False
        self.enabled = False
        self.command_fresh = False
        self.positions: dict[str, float] = {}
        self.last_logged_targets: list[float] | None = None
        self.last_hello = 0.0
        self.last_enable = 0.0
        self.last_state = 0.0
        self.last_wait_log = 0.0
        self.last_fault_mask = 0

        self.subscription = self.create_subscription(JointState, topic, self.on_joint_state, 20)
        self.feedback_publisher = self.create_publisher(JointState, feedback_topic, 20)
        self.timer = self.create_timer(1.0 / rate, self.on_timer)
        self.send(MSG_HELLO)
        self.get_logger().info(f"Gazebo mirror opened {self.port}; waiting for STM32 READY")

    def send(self, message_type: int, payload: bytes = b"") -> None:
        self.serial.write(make_frame(message_type, self.sequence, payload))
        self.sequence = (self.sequence + 1) & 0xFFFF

    def on_joint_state(self, message: JointState) -> None:
        for name, position in zip(message.name, message.position):
            if name in self.joint_names and math.isfinite(position):
                self.positions[name] = float(position)

    def read_stm32(self) -> None:
        waiting = self.serial.in_waiting
        if waiting <= 0:
            return
        for message_type, _, payload in self.parser.push(self.serial.read(waiting)):
            if message_type != MSG_STATE:
                continue
            state = decode_state(payload)
            if state is None:
                continue
            feedback_count = min(len(self.joint_names), int(state["count"]))
            if feedback_count:
                feedback = JointState()
                feedback.header.stamp = self.get_clock().now().to_msg()
                feedback.name = self.joint_names[:feedback_count]
                feedback.position = state["positions"][:feedback_count]
                feedback.velocity = state["velocities"][:feedback_count]
                feedback.effort = state["efforts"][:feedback_count]
                self.feedback_publisher.publish(feedback)
            now = time.monotonic()
            required_mask = (1 << len(self.joint_names)) - 1
            ready = bool(
                state["count"] >= len(self.joint_names)
                and state["ready_mask"] & required_mask == required_mask
                and state["status"] & STATUS_HOME_VALID
            )
            enabled = bool(state["status"] & STATUS_ENABLED)
            command_fresh = bool(state["status"] & STATUS_COMMAND_FRESH)
            first_state = not self.state_received
            was_enabled = self.enabled
            was_command_fresh = self.command_fresh
            state_changed = (
                ready != self.ready
                or enabled != self.enabled
                or command_fresh != self.command_fresh
            )

            self.state_received = True
            self.last_state = now
            self.ready = bool(ready)
            self.enabled = enabled
            self.command_fresh = command_fresh

            if first_state or state_changed:
                self.get_logger().info(
                    "STM32 state: "
                    f"ready={self.ready}, enabled={self.enabled}, "
                    f"command_fresh={self.command_fresh}, "
                    f"ready_mask=0x{state['ready_mask']:04X}, "
                    f"fault_mask=0x{state['fault_mask']:04X}, "
                    f"status=0x{state['status']:02X}"
                )
            if self.enabled and not was_enabled:
                self.get_logger().info(
                    "STM32 acknowledged ENABLE; Gazebo-to-real output is active"
                )
            if self.command_fresh and not was_command_fresh:
                self.get_logger().info("STM32 acknowledged fresh joint commands")
            if state["fault_mask"] != self.last_fault_mask:
                self.last_fault_mask = state["fault_mask"]
                if self.last_fault_mask:
                    self.get_logger().error(
                        f"STM32 motor fault mask: 0x{self.last_fault_mask:04X}"
                    )

    def on_timer(self) -> None:
        try:
            self.read_stm32()
            now = time.monotonic()
            if self.state_received and now - self.last_state > 0.5:
                if self.ready or self.enabled:
                    self.get_logger().warning("STM32 state stream timed out")
                self.ready = False
                self.enabled = False
                self.command_fresh = False

            if not self.ready:
                if now - self.last_hello > 1.0:
                    self.send(MSG_HELLO)
                    self.last_hello = now
                if now - self.last_wait_log > 3.0:
                    if self.state_received:
                        self.get_logger().warning(
                            "Waiting for STM32 motor READY/home-valid state"
                        )
                    else:
                        self.get_logger().warning(
                            "No valid STM32 state received; check CH341 RXD <- PE8, "
                            "GND, 115200 8N1, and the selected serial port"
                        )
                    self.last_wait_log = now
                return

            if not self.enabled:
                if now - self.last_enable > 0.5:
                    self.send(MSG_ENABLE)
                    self.last_enable = now
                if now - self.last_wait_log > 3.0:
                    self.get_logger().warning(
                        "ENABLE sent but not acknowledged by STM32; check "
                        "CH341 TXD -> PE7 (UART7_RX) and the common GND"
                    )
                    self.last_wait_log = now
                return

            if not all(name in self.positions for name in self.joint_names):
                if now - self.last_wait_log > 3.0:
                    self.get_logger().warning(
                        f"Waiting for {self.joint_names} on the joint-state topic"
                    )
                    self.last_wait_log = now
                return

            targets = [
                max(-self.position_limit, min(self.position_limit, self.positions[name]))
                for name in self.joint_names
            ]
            self.serial.write(make_command(self.sequence, targets))
            self.sequence = (self.sequence + 1) & 0xFFFF
            if self.last_logged_targets is None or any(
                abs(current - previous) >= 0.001
                for current, previous in zip(targets, self.last_logged_targets)
            ):
                target_text = ", ".join(
                    f"{name}={target:+.3f} rad"
                    for name, target in zip(self.joint_names, targets)
                )
                self.get_logger().info(f"Mirroring target: {target_text}")
                self.last_logged_targets = targets.copy()
        except (OSError, serial.SerialException, serial.SerialTimeoutException) as error:
            self.get_logger().error(f"UART serial error: {error}")
            self.timer.cancel()

    def destroy_node(self) -> bool:
        try:
            if self.serial.is_open:
                self.send(MSG_DISABLE)
                self.serial.close()
        except (OSError, serial.SerialException):
            pass
        return super().destroy_node()


def main(args=None) -> None:
    rclpy.init(args=args)
    node = None
    try:
        node = GazeboToReal()
        rclpy.spin(node)
    except (KeyboardInterrupt, ExternalShutdownException):
        pass
    finally:
        if node is not None:
            node.destroy_node()
        if rclpy.ok():
            rclpy.shutdown()
