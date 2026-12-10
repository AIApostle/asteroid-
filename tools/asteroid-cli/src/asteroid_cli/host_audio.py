from __future__ import annotations

import select
import shutil
import subprocess
import sys
import time


class HostAudioError(RuntimeError):
    pass


class HostAudioAdapter:
    """Asteroid's development audio adapter for host microphone and speaker devices."""

    def capture_instruction(self) -> bytes:
        try:
            import sounddevice as sd
        except (ImportError, OSError) as error:
            raise HostAudioError(
                "Asteroid host microphone support is unavailable. Reinstall Asteroid "
                "and ensure the PortAudio runtime is installed."
            ) from error
        if not sys.stdin.isatty():
            raise HostAudioError("Voice capture requires an interactive terminal.")
        try:
            input("Press Enter to begin microphone capture...")
        except EOFError as error:
            raise HostAudioError(
                "Microphone capture was cancelled before it started."
            ) from error

        sample_rate = 16_000
        frames_per_read = 1_600
        maximum_seconds = 30
        maximum_bytes = sample_rate * 2 * maximum_seconds
        audio = bytearray()
        try:
            with sd.RawInputStream(
                samplerate=sample_rate,
                channels=1,
                dtype="int16",
                blocksize=frames_per_read,
            ) as stream:
                print("Recording; press Enter to finish (maximum 30 seconds).")
                started = time.monotonic()
                while (
                    len(audio) < maximum_bytes
                    and time.monotonic() - started < maximum_seconds
                ):
                    chunk, overflowed = stream.read(frames_per_read)
                    if overflowed:
                        raise HostAudioError(
                            "Microphone input overflowed; retry in a quieter system load."
                        )
                    audio.extend(chunk)
                    if select.select([sys.stdin], [], [], 0)[0]:
                        sys.stdin.readline()
                        break
        except sd.PortAudioError as error:
            raise HostAudioError(f"Microphone capture failed: {error}") from error
        if len(audio) < 3_200:
            raise HostAudioError(
                "Microphone capture was too short; record at least 0.1 seconds."
            )
        return bytes(audio)

    def speak(self, text: str) -> None:
        speaker = shutil.which("espeak-ng") or shutil.which("espeak")
        if speaker is None:
            raise HostAudioError(
                "Asteroid host speech output requires eSpeak NG. Install the host "
                "package `espeak-ng` and retry."
            )
        try:
            spoken = subprocess.run(
                [speaker, "--stdin"],
                input=text,
                check=False,
                text=True,
                capture_output=True,
                timeout=30,
            )
        except (OSError, subprocess.TimeoutExpired) as error:
            raise HostAudioError(f"Speech output failed: {error}") from error
        if spoken.returncode:
            raise HostAudioError(
                f"Speech output failed with exit code {spoken.returncode}: "
                f"{spoken.stderr.strip()}"
            )
