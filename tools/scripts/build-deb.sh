#!/usr/bin/env bash
set -euo pipefail

repo_root=$(git rev-parse --show-toplevel)
output_dir=${1:-"$repo_root/dist"}
version=$(sed -n 's/^version = "\(.*\)"/\1/p' "$repo_root/tools/asteroid-cli/pyproject.toml" | head -n 1)
qnx_env_script=${QNX_ENV_SCRIPT:-"$HOME/qnx800/qnxsdp-env.sh"}

if [[ -z "$version" ]]; then
    echo "Could not read the CLI version from pyproject.toml." >&2
    exit 1
fi
if [[ "${ASTEROID_QNX_REDISTRIBUTION_AUTHORIZED:-}" != "yes" ]]; then
    echo "Set ASTEROID_QNX_REDISTRIBUTION_AUTHORIZED=yes after confirming your QNX redistribution rights." >&2
    exit 1
fi
if [[ ! -f "$qnx_env_script" ]]; then
    echo "QNX environment script not found: $qnx_env_script" >&2
    exit 1
fi

source "$qnx_env_script"
if [[ -z "${QNX_HOST:-}" || -z "${QNX_TARGET:-}" ]]; then
    echo "QNX_HOST and QNX_TARGET were not set by $qnx_env_script." >&2
    exit 1
fi

temporary=$(mktemp -d)
trap 'rm -rf "$temporary"' EXIT
state_root="$temporary/state"
public_key="$temporary/release-template.pub"

ssh-keygen -q -t ed25519 -N '' -f "$temporary/release-template"
ASTEROID_ROOT="$repo_root" \
ASTEROID_PACKAGE_MODE=1 \
ASTEROID_STATE_DIR="$state_root" \
uv run --project "$repo_root/tools/asteroid-cli" --frozen asteroid robot create release-template \
    --profile "$repo_root/profiles/virtual-humanoid/robot_profile.json" \
    --safety-policy "$repo_root/profiles/virtual-humanoid/safety_policy.conf" \
    --ssh-public-key "$public_key"
ASTEROID_ROOT="$repo_root" \
ASTEROID_PACKAGE_MODE=1 \
ASTEROID_STATE_DIR="$state_root" \
uv run --project "$repo_root/tools/asteroid-cli" --frozen asteroid image build \
    --robot release-template --release-template

image_output="$state_root/robots/release-template/image/output"
image_workspace="$state_root/robots/release-template/image"
package_root="$temporary/package"
runtime_output="$package_root/opt/asteroid/runtime/qnx-reference/output"
python_target="$package_root/opt/asteroid/python"
developer_build="$temporary/asteroid-developer-build"
mkdir -p "$runtime_output" "$python_target" "$package_root/DEBIAN" \
    "$package_root/usr/bin" "$package_root/usr/share/doc/asteroid" \
    "$package_root/usr/share/applications" "$package_root/usr/share/icons/hicolor/scalable/apps"

for name in disk-qemu.vmdk disk-qemu ifs.bin; do
    if [[ ! -f "$image_output/$name" ]]; then
        echo "Release image is missing $name." >&2
        exit 1
    fi
    install -m 0644 "$image_output/$name" "$runtime_output/$name"
done
if find "$image_workspace/local" -type f \( \
    -name 'ssh-ident' -o -name 'ssh_host_*_key' -o -name 'id_ed25519' -o -name 'id_rsa' \
    \) -print -quit 2>/dev/null | grep -q .; then
    echo "Refusing to package local SSH identities or pre-generated host keys." >&2
    exit 1
fi

uv build --project "$repo_root/tools/asteroid-cli" --wheel --out-dir "$temporary/wheels"
uv export --project "$repo_root/tools/asteroid-cli" --frozen --format requirements.txt \
    --no-dev --no-emit-project --no-annotate --no-header \
    --output-file "$temporary/requirements.txt"
wheel=$(find "$temporary/wheels" -maxdepth 1 -type f -name "asteroid_cli-${version}-*.whl" -print -quit)
if [[ -z "$wheel" ]]; then
    echo "The Asteroid CLI wheel was not produced." >&2
    exit 1
fi
for python_minor in 3.12 3.13 3.14; do
    package_python=$(uv python find "$python_minor")
    uv pip install --target "$python_target/$python_minor" --python "$package_python" \
        --requirement "$temporary/requirements.txt" \
        "$wheel"
done

mkdir -p "$package_root/opt/asteroid/profiles" "$package_root/opt/asteroid/tools" \
    "$package_root/opt/asteroid/ai" "$package_root/opt/asteroid/bin"
cmake -S "$repo_root/tools/asteroid-developer" -B "$developer_build" \
    -DCMAKE_BUILD_TYPE=Release -DCMAKE_SKIP_RPATH=ON -DBUILD_TESTING=OFF
cmake --build "$developer_build" --parallel
highest_qt_minor=$(readelf --version-info "$developer_build/asteroid-developer" \
    | grep -oE 'Qt_6\.[0-9]+' | cut -d. -f2 | sort -nr | head -n1 || true)
if [[ -n "$highest_qt_minor" && "$highest_qt_minor" -gt 4 ]]; then
    echo "Qt build requires 6.$highest_qt_minor; build the release with Ubuntu 24.04 Qt 6.4 for package compatibility." >&2
    exit 1
fi
install -m 0755 "$developer_build/asteroid-developer" "$package_root/opt/asteroid/bin/asteroid-developer"
cp -a "$repo_root/profiles/virtual-humanoid" "$package_root/opt/asteroid/profiles/"
cp -a "$repo_root/ai/vla" "$package_root/opt/asteroid/ai/"
for name in asteroid-profile asteroid_profile.py asteroid-qnx-ssh asteroid_task_broker.py asteroid_vla.py; do
    install -m 0755 "$repo_root/tools/$name" "$package_root/opt/asteroid/tools/$name"
done
install -m 0755 "$repo_root/packaging/asteroid-wrapper" "$package_root/usr/bin/asteroid"
install -m 0755 "$repo_root/packaging/asteroid-setup-wrapper" "$package_root/usr/bin/asteroid-setup"
install -m 0755 "$repo_root/packaging/asteroid-developer-wrapper" "$package_root/usr/bin/asteroid-developer"
install -m 0644 "$repo_root/packaging/asteroid-developer.desktop" "$package_root/usr/share/applications/asteroid-developer.desktop"
install -m 0644 "$repo_root/packaging/asteroid-developer.svg" "$package_root/usr/share/icons/hicolor/scalable/apps/asteroid-developer.svg"
mkdir -p "$package_root/usr/share/doc/asteroid"
install -m 0644 "$repo_root/packaging/qnx-notice.txt" "$package_root/usr/share/doc/asteroid/QNX-NOTICE"
install -m 0644 "$repo_root/packaging/qnx-notice.txt" "$package_root/usr/share/doc/asteroid/copyright"
sed "s/@VERSION@/$version/" "$repo_root/packaging/debian/control.in" \
    > "$package_root/DEBIAN/control"
chmod 0644 "$package_root/DEBIAN/control"

find "$package_root" -type d -exec chmod 0755 {} +
find "$package_root" -type f -exec chmod 0644 {} +
chmod 0755 "$package_root/usr/bin/asteroid" \
    "$package_root/usr/bin/asteroid-setup" \
    "$package_root/usr/bin/asteroid-developer" \
    "$package_root/opt/asteroid/tools/asteroid-profile" \
    "$package_root/opt/asteroid/tools/asteroid-qnx-ssh" \
    "$package_root/opt/asteroid/bin/asteroid-developer"
mkdir -p "$output_dir"
dpkg-deb --build --root-owner-group -Zzstd -z1 "$package_root" "$output_dir/asteroid_${version}_amd64.deb"
echo "Built $output_dir/asteroid_${version}_amd64.deb"
