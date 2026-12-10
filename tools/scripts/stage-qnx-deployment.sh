#!/bin/sh
set -eu

if [ "$#" -ne 2 ] && [ "$#" -ne 4 ]; then
    echo "usage: stage-qnx-deployment.sh <qnx-build-directory> <empty-staging-directory> [<robot-profile.json> <safety-policy.conf>]" >&2
    exit 2
fi

build_dir=$(cd "$1" && pwd)
stage_root=$2
cmake_bin=${CMAKE:-cmake}
source_root=$(CDPATH= cd -- "$(dirname "$0")/../.." && pwd)
robot_profile=${3:-"$source_root/profiles/virtual-humanoid/robot_profile.json"}
safety_policy=${4:-"$source_root/profiles/virtual-humanoid/safety_policy.conf"}

robot_profile_dir=$(CDPATH= cd -- "$(dirname "$robot_profile")" && pwd)
robot_profile="$robot_profile_dir/$(basename "$robot_profile")"
safety_policy_dir=$(CDPATH= cd -- "$(dirname "$safety_policy")" && pwd)
safety_policy="$safety_policy_dir/$(basename "$safety_policy")"
if [ ! -f "$robot_profile" ] || [ ! -f "$safety_policy" ]; then
    echo "robot profile and Safety policy must be regular files" >&2
    exit 1
fi

profile_result=$("$source_root/tools/asteroid-profile" validate \
    --profile "$robot_profile" --safety-policy "$safety_policy")
adapter_id=$(printf '%s' "$profile_result" |
    python3 -c 'import json,sys; print(json.load(sys.stdin)["hardware_adapter"]["id"])')

if [ ! -x "$build_dir/asteroid_supervisor" ] ||
   [ ! -x "$build_dir/asteroid_guardian" ] ||
   [ ! -x "$build_dir/asteroid_virtual_hardware_service" ] ||
   [ ! -x "$build_dir/asteroid_safety_service" ] ||
   [ ! -x "$build_dir/asteroid_actionctl" ] ||
   [ ! -x "$build_dir/asteroid_observationctl" ] ||
   [ ! -x "$build_dir/asteroid_humanoid_wave_action" ] ||
   [ ! -x "$build_dir/asteroid_profile_motion_action" ] ||
   [ ! -x "$build_dir/asteroid_gripper_action" ] ||
   [ ! -f "$source_root/tools/scripts/qnx-guardian-smoke.sh" ]; then
    echo "build directory is missing QNX platform binaries" >&2
    exit 1
fi

if [ "$adapter_id" = "mujoco.tcp" ] &&
   [ ! -x "$build_dir/asteroid_hardware_service" ]; then
    echo "build directory is missing the MuJoCo test hardware service" >&2
    exit 1
fi
if [ "$adapter_id" != "mujoco.tcp" ] &&
   [ "$adapter_id" != "asteroid.virtual.reference" ]; then
    echo "unsupported hardware adapter for QNX deployment: $adapter_id" >&2
    exit 1
fi

mkdir -p "$stage_root"
stage_root=$(cd "$stage_root" && pwd)
if find "$stage_root" -mindepth 1 -print -quit | grep -q .; then
    echo "staging directory must be empty: $stage_root" >&2
    exit 1
fi

DESTDIR="$stage_root" "$cmake_bin" --install "$build_dir" --prefix /

# Replace the reference defaults with the selected profile and matching policy.
cp "$robot_profile" "$stage_root/etc/asteroid/robot_profile.json"
cp "$safety_policy" "$stage_root/etc/asteroid/safety_policy.conf"

# Non-root service identities need to traverse and read the deployment tree.
find "$stage_root/data/asteroid" -type d -exec chmod 755 {} \;
find "$stage_root/data/asteroid" -type f -exec chmod a+r {} \;
find "$stage_root/data/asteroid/bin" -type f -exec chmod 755 {} \;
chmod 644 "$stage_root/etc/asteroid/identities.conf"
chmod 644 "$stage_root/etc/asteroid/safety_policy.conf"
chmod 644 "$stage_root/etc/asteroid/robot_profile.json"

echo "QNX deployment staged at $stage_root"
echo "Extract its contents at the QNX guest root as root to install /data/asteroid and /etc/asteroid."
