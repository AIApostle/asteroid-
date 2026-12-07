#!/bin/sh
set -eu

server_log="/tmp/asteroid-ipc-server.$$.log"
server_pid=""

cleanup() {
    if [ -n "$server_pid" ]; then
        kill "$server_pid" 2>/dev/null || true
        wait "$server_pid" 2>/dev/null || true
    fi
    rm -f "$server_log"
}
trap cleanup EXIT HUP INT TERM

./asteroid_ipc_server >"$server_log" 2>&1 &
server_pid=$!

attempt=0
while [ "$attempt" -lt 10 ]; do
    if grep -q 'registered asteroid-ipc' "$server_log"; then
        break
    fi
    sleep 1
    attempt=$((attempt + 1))
done

if ! grep -q 'registered asteroid-ipc' "$server_log"; then
    cat "$server_log"
    echo "IPC server did not register its service name" >&2
    exit 1
fi

./asteroid_ipc_client ping "smoke-test"

if ./asteroid_ipc_client invalid-operation; then
    echo "IPC server accepted an unsupported operation" >&2
    exit 1
fi

./asteroid_ipc_client health

if ./asteroid_ipc_client unknown; then
    echo "IPC client accepted an unknown local command" >&2
    exit 1
fi

./asteroid_ipc_client shutdown
wait "$server_pid"
server_pid=""
printf 'status\nstop\n' | ./asteroid_supervisor asteroid-ipc ./asteroid_ipc_server
echo "QNX IPC smoke check passed"
