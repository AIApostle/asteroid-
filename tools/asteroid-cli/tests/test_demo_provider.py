import pytest

from asteroid_cli.demo_provider import DemoProposalError, propose


def test_demo_selector_only_proposes_available_catalog_actions() -> None:
    assert propose("Wave once", {"humanoid.wave"}) == "wave"
    with pytest.raises(DemoProposalError, match="does not offer"):
        propose("open gripper", {"humanoid.wave"})
    with pytest.raises(DemoProposalError, match="understands"):
        propose("set elbow to 8 radians", {"humanoid.wave"})
