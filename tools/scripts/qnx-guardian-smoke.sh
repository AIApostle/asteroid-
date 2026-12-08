#!/bin/sh
set -eu

if [ "$(id -u)" -ne 0 ]; then
    echo "guardian smoke check must run as root in the QNX guest" >&2
    exit 1
fi

config="/tmp/asteroid-guardian.$$.conf"
log="/tmp/asteroid-guardian.$$.log"
guardian_pid=""
supervisor_pid=""

cleanup() {
    if [ -n "$guardian_pid" ]; then
        kill "$guardian_pid" 2>/dev/null || true
        wait "$guardian_pid" 2>/dev/null || true
    fi
    rm -f "$config" "$log"
}
trap cleanup EXIT HUP INT TERM

umask 077
cat >"$config" <<'EOF'
schema_version 1
service ipc asteroid.skill-manager asteroid-ipc /data/asteroid/bin/asteroid_ipc_server - never
EOF

start_guardian() {
    : >"$log"
    /data/asteroid/bin/asteroid_guardian \
        /data/asteroid/bin/asteroid_supervisor \
        --platform-config "$config" \
        --identity-policy /etc/asteroid/identities.conf >"$log" 2>&1 &
    guardian_pid=$!

    attempt=0
    while [ "$attempt" -lt 50 ]; do
        if grep -q 'Guardian watching supervisor' "$log"; then
            break
        fi
        if ! kill -0 "$guardian_pid" 2>/dev/null; then
            cat "$log" >&2
            echo "guardian exited before starting the Supervisor" >&2
            return 1
        fi
        sleep 1
        attempt=$((attempt + 1))
    done

    supervisor_pid=$(sed -n \
        's/^Guardian watching supervisor pid=\([0-9][0-9]*\).*/\1/p' "$log" |
        tail -n 1)
    if [ -z "$supervisor_pid" ]; then
        cat "$log" >&2
        echo "guardian did not report the managed Supervisor PID" >&2
        return 1
    fi

    attempt=0
    while [ "$attempt" -lt 10 ]; do
        if /data/asteroid/bin/asteroid_ipc_client health >/dev/null 2>&1; then
            return 0
        fi
        sleep 1
        attempt=$((attempt + 1))
    done
    cat "$log" >&2
    echo "managed IPC service did not become available" >&2
    return 1
}

if ! start_guardian; then
    exit 1
fi

kill -KILL "$supervisor_pid"
if wait "$guardian_pid"; then
    echo "guardian returned success after an unexpected Supervisor crash" >&2
    exit 1
else
    guardian_status=$?
fi
guardian_pid=""

if /data/asteroid/bin/asteroid_ipc_client health >/dev/null 2>&1; then
    cat "$log" >&2
    echo "managed IPC service survived Supervisor crash cleanup" >&2
    exit 1
fi

if ! start_guardian; then
    exit 1
fi
kill "$guardian_pid"
if ! wait "$guardian_pid"; then
    cat "$log" >&2
    echo "guardian failed during graceful shutdown" >&2
    exit 1
fi
guardian_pid=""

if /data/asteroid/bin/asteroid_ipc_client health >/dev/null 2>&1; then
    cat "$log" >&2
    echo "managed IPC service survived graceful guardian shutdown" >&2
    exit 1
fi

cat "$log"
echo "guardian contained managed processes after Supervisor crash and graceful shutdown (crash exit $guardian_status)"
