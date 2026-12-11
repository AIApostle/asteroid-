"""Small deterministic demo selector for built-in Asteroid actions.

This is a command mapper, not a trained model or a VLA. The selected command
still enters Asteroid's action catalog and QNX Safety path.
"""

from __future__ import annotations


class DemoProposalError(ValueError):
    pass


def propose(instruction: str, available_actions: set[str]) -> str:
    normalized = " ".join(instruction.lower().strip().split())
    choices = {
        "wave": ("humanoid.wave", "wave"),
        "wave once": ("humanoid.wave", "wave"),
        "open gripper": ("humanoid.gripper.set_opening", "open"),
        "close gripper": ("humanoid.gripper.set_opening", "close"),
    }
    choice = choices.get(normalized)
    if choice is None:
        raise DemoProposalError(
            "The local demo selector understands: wave, wave once, "
            "open gripper, and close gripper."
        )
    action_id, command = choice
    if action_id not in available_actions:
        raise DemoProposalError(f"The active robot does not offer {action_id}.")
    return command
