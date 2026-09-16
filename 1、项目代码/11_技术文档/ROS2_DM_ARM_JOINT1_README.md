# ROS 2 Jazzy -> STM32 -> DAMIAO joint1

This commissioning build controls one DM-J4310-2EC motor:

- ROS joint: `joint1`
- STM32 bus: FDCAN1
- motor CAN ID: `0x01`
- feedback/master ID: `0x11`
- motor mode: MIT
- PC link: STM32 UART7 through a CH341 USB-to-TTL adapter
- UART7 pins: `PE8=TX`, `PE7=RX`, `115200 8N1`
- Linux device: normally `/dev/ttyUSB0`

The ROS workspace is `ros2/dm_arm_jazzy_ws`. The STM32 project is
`H7_arm8_v2_8`.

## Safety limits in this build

- The motor position at STM32 startup is ROS position `0 rad`.
- ROS joint1 is limited to `-0.5235988 .. +0.5235988 rad` (about +/-30 deg).
- This is a relative limit around the startup position. For example, a startup
  motor position of `-0.2696 rad` gives a positive absolute endpoint near
  `+0.2540 rad`; there is no separate `0.254 rad` limit in the code.
- STM32 applies a `1 rad/s` target slew limit.
- MIT gains start at `kp=20`, `kd=1`.
- A command timeout holds the last applied target. It does not return home.
- A reported motor error removes position stiffness and leaves damping.
- CAN feedback older than `100 ms` clears READY and is reported as a fault.

Before powering the mechanism, remove the load where possible, provide a
physical emergency stop, and verify that the motor's configured MIT ranges are
`P_MAX=12.5`, `V_MAX=30`, and `T_MAX=10`. The firmware packing and feedback
decoding must use the same values as the motor.

## Ubuntu 24.04 / ROS 2 Jazzy dependencies

```bash
sudo apt update
sudo apt install -y \
  ros-jazzy-desktop \
  ros-jazzy-moveit \
  ros-jazzy-ros2-control \
  ros-jazzy-ros2-controllers \
  ros-jazzy-ros-gz \
  ros-jazzy-gz-ros2-control \
  python3-colcon-common-extensions \
  python3-rosdep \
  python3-serial
```

Build in the Linux filesystem, rather than directly inside a VMware shared
Windows folder:

```bash
source /opt/ros/jazzy/setup.bash
cp -r /path/to/shared/ros_contral/ros2/dm_arm_jazzy_ws ~/dm_arm_jazzy_ws
cd ~/dm_arm_jazzy_ws
rosdep install --from-paths src --ignore-src -r -y --rosdistro jazzy
colcon build --symlink-install
source install/setup.bash
```

## VMware CH341 connection

1. Flash the STM32 firmware and keep the motor power off.
2. Wire CH341 `TXD -> PE7`, `RXD -> PE8`, and `GND -> GND`. Use 3.3 V TTL and
   do not connect the adapter VCC when the STM32 is powered separately.
3. In VMware Workstation 17 Pro, connect the CH341 `USB Serial` device to the
   Ubuntu VM instead of the Windows host.
4. In Ubuntu, check the device:

```bash
ls -l /dev/ttyUSB*
dmesg | tail -n 30
```

5. Give the current user serial access, then log out and back in:

```bash
sudo usermod -aG dialout "$USER"
```

The expected adapter is normally `1a86:7523` and uses the Linux `ch341` driver.
Both ROS and STM32 are configured for `115200 8N1`.

With motor power still off, verify that STM32 state frames are arriving:

```bash
stty -F /dev/ttyUSB0 115200 cs8 -cstopb -parenb raw -echo
timeout 2 dd if=/dev/ttyUSB0 bs=1 count=120 status=none | xxd -g 1
```

The output should repeatedly contain the frame prefix `aa 55 01 11`.

## Test order

### 1. Direct position test

Use the official forward command controller before opening MoveIt:

```bash
ros2 launch dm_arm_bringup real.launch.py \
  serial_port:=/dev/ttyUSB0 \
  controller:=joint1_position_controller
```

In another sourced terminal, command `+0.03 rad`, then return to zero:

```bash
ros2 topic pub --once /joint1_position_controller/commands \
  std_msgs/msg/Float64MultiArray "{data: [0.03]}"

ros2 topic pub --once /joint1_position_controller/commands \
  std_msgs/msg/Float64MultiArray "{data: [0.0]}"
```

### 2. MoveIt real-hardware test

Stop the direct test launch, then run:

```bash
ros2 launch dm_arm_moveit_config moveit_real.launch.py \
  serial_port:=/dev/ttyUSB0
```

In RViz MotionPlanning, select group `arm`. For this one-axis stage, choose the
named goal `positive_20deg`, `negative_20deg`, or `home`, then click **Plan** and
**Execute**. Dragging an arbitrary 6D pose is intentionally limited because the
current model has only one movable joint.

The included MoveIt commander provides a repeatable command-line test:

```bash
ros2 run dm_arm_commander joint1_moveit --ros-args -p target:=0.20
ros2 run dm_arm_commander joint1_moveit --ros-args -p target:=0.0
```

### 3. Gazebo only

```bash
ros2 launch dm_arm_bringup gazebo.launch.py mirror_to_real:=false
```

In another sourced terminal:

```bash
ros2 run dm_arm_tools keyboard_joint1
```

Use `A`, `D`, and `0` to move simulated joint1.

### 4. Gazebo mirrored to the real motor

After the simulation-only test and direct real-motor test both pass, stop them
and launch the mirror:

```bash
ros2 launch dm_arm_bringup gazebo.launch.py \
  mirror_to_real:=true \
  serial_port:=/dev/ttyUSB0
```

Run `keyboard_joint1` again. Gazebo publishes simulated `joint1`; the mirror
node sends that position to STM32. Do not run this launch together with
`moveit_real.launch.py`, because only one process may own `/dev/ttyUSB0`.

The mirror waits for acknowledgements from STM32 instead of assuming that a
write succeeded. The expected startup state sequence is:

- `status=0x04`: motor feedback and startup home are valid; STM32-to-PC works.
- `status=0x05`: STM32 received `ENABLE`; PC-to-STM32 also works.
- `status=0x07`: STM32 is receiving fresh joint commands from the mirror.

In the current firmware, the enabled bit is set only after the motor feedback
state changes to `1` (enabled). State `0` is disabled and state `2` reports an
uncalibrated output encoder. STM32 retries the real CAN MIT enable frame while
ROS enable is requested and the motor remains in state `0`.

If the state remains at `0x04`, check `CH341 TXD -> PE7 (UART7_RX)` and the
common ground. If it remains at `0x05`, check that `/joint_states` contains
`joint1`. If it reaches `0x07` but the motor does not move after an `A` or `D`
command, the serial path is complete and the remaining checks are STM32 CAN
output, motor mode/IDs, motor power, and whether the requested position differs
from zero. Do not run `dd`, `minicom`, or another serial reader while the mirror
owns `/dev/ttyUSB0`.

## Useful checks

```bash
ros2 control list_hardware_interfaces -v
ros2 control list_controllers
ros2 topic echo /joint_states
ros2 topic hz /clock
ros2 node list | grep gazebo_to_real
ros2 param get /gazebo_to_real port
```

If the ROS hardware plugin reports no STM32 `READY` state, check CH341
passthrough, crossed UART wiring, common ground, `115200 8N1`, `dialout`
permissions, CAN 1 Mbps wiring/termination, MIT mode, CAN ID `0x01`, and master
ID `0x11`.

## Expansion to 14 joints

The serial frame already carries a joint count, 16-bit valid/ready/fault masks, and
arrays for up to 14 positions. The ROS hardware plugin sizes itself from the
`<ros2_control>` joint list. Expansion therefore consists of adding URDF joints
and controller names, then changing the STM32 active count and replacing the
single joint control blocks with loops over CAN1 indices `0..6` and CAN2 indices
`7..13`.
