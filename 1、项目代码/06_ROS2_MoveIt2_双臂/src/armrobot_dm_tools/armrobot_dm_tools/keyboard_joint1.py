import select
import sys
import termios
import tty

import rclpy
from rclpy.duration import Duration
from rclpy.node import Node
from trajectory_msgs.msg import JointTrajectory, JointTrajectoryPoint


class ShoulderPitchKeyboard(Node):
    def __init__(self) -> None:
        super().__init__("shoulder_pitch_keyboard")
        self.declare_parameter("command_topic", "/arm_controller/joint_trajectory")
        self.declare_parameter("step_rad", 0.05)
        self.declare_parameter("limit_rad", 0.5235988)
        self.declare_parameter("move_time_sec", 0.35)

        topic = str(self.get_parameter("command_topic").value)
        self.step = float(self.get_parameter("step_rad").value)
        self.limit = float(self.get_parameter("limit_rad").value)
        self.move_time = float(self.get_parameter("move_time_sec").value)
        self.target = 0.0
        self.publisher = self.create_publisher(JointTrajectory, topic, 10)
        self.timer = self.create_timer(0.03, self.poll_keyboard)
        print("shoulder_pitch: A = negative, D = positive, 0 = home, Q = quit")

    def poll_keyboard(self) -> None:
        readable, _, _ = select.select([sys.stdin], [], [], 0.0)
        if not readable:
            return
        key = sys.stdin.read(1).lower()
        if key == "q":
            raise KeyboardInterrupt
        if key == "a":
            self.target = max(-self.limit, self.target - self.step)
        elif key == "d":
            self.target = min(self.limit, self.target + self.step)
        elif key == "0":
            self.target = 0.0
        else:
            return

        message = JointTrajectory()
        message.joint_names = ["shoulder_pitch"]
        point = JointTrajectoryPoint()
        point.positions = [self.target]
        point.time_from_start = Duration(seconds=self.move_time).to_msg()
        message.points = [point]
        self.publisher.publish(message)
        print(f"shoulder_pitch target: {self.target:+.3f} rad")


def main(args=None) -> None:
    rclpy.init(args=args)
    original_settings = termios.tcgetattr(sys.stdin)
    tty.setcbreak(sys.stdin.fileno())
    node = ShoulderPitchKeyboard()
    try:
        rclpy.spin(node)
    except KeyboardInterrupt:
        pass
    finally:
        termios.tcsetattr(sys.stdin, termios.TCSADRAIN, original_settings)
        node.destroy_node()
        rclpy.shutdown()
