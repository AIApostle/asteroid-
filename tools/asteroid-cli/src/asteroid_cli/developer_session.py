"""Managed virtual-reference CLI session for the developer desktop."""

from __future__ import annotations

import queue
import subprocess
import sys
import threading


class SessionError(RuntimeError):
    pass


class DeveloperSession:
    def __init__(self) -> None:
        self.process: subprocess.Popen[str] | None = None
        self.robot_id: str | None = None
        self.events: queue.Queue[str] = queue.Queue()
        self.ready = False
        self.target_ready = False
        self.log: list[str] = []
        self.available_actions: set[str] = set()

    def start(self, robot_id: str) -> None:
        if self.process is not None and self.process.poll() is None:
            raise SessionError("A virtual robot session is already running.")
        self.ready = False
        self.target_ready = False
        self.log.clear()
        self.available_actions.clear()
        self.robot_id = robot_id
        try:
            self.process = subprocess.Popen(
                [sys.executable, "-u", "-m", "asteroid_cli.main", "start", robot_id,
                 "--no-configure-ai"],
                stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                stderr=subprocess.STDOUT, text=True, bufsize=1,
            )
        except OSError as error:
            raise SessionError(f"Could not launch Asteroid: {error}") from error
        threading.Thread(target=self._read_output, daemon=True).start()

    def _read_output(self) -> None:
        process = self.process
        if process is None or process.stdout is None:
            return
        try:
            for line in process.stdout:
                self.events.put(line.rstrip())
        finally:
            code = process.wait()
            self.events.put(f"Asteroid session exited (code {code}).")

    def drain(self) -> list[str]:
        new: list[str] = []
        while True:
            try:
                line = self.events.get_nowait()
            except queue.Empty:
                break
            self.log.append(line)
            if len(self.log) > 2000:
                del self.log[:len(self.log) - 2000]
            if line.startswith("Asteroid ready:"):
                self.target_ready = True
            if line.startswith("Available built-in actions:"):
                self.available_actions = {
                    action.strip() for action in line.partition(":")[2].split(",")
                    if action.strip()
                }
                self.ready = self.target_ready and bool(self.available_actions)
            if line.startswith("Asteroid session exited"):
                self.ready = False
            new.append(line)
        return new

    def command(self, value: str) -> None:
        if not self.ready or self.process is None or self.process.poll() is not None:
            raise SessionError("Start the virtual robot before sending a command.")
        if self.process.stdin is None:
            raise SessionError("Asteroid command channel is unavailable.")
        try:
            self.process.stdin.write(value + "\n")
            self.process.stdin.flush()
        except OSError as error:
            raise SessionError(f"Could not send command: {error}") from error

    def stop(self) -> None:
        process = self.process
        if process is None or process.poll() is not None:
            self.ready = False
            return
        if process.stdin is not None:
            try:
                process.stdin.write("quit\n")
                process.stdin.flush()
                process.wait(timeout=15)
            except (OSError, subprocess.TimeoutExpired):
                process.terminate()
                try:
                    process.wait(timeout=10)
                except subprocess.TimeoutExpired:
                    process.kill()
                    process.wait(timeout=5)
        self.ready = False
