"""Test fixtures shared by launcher checks in the port repository."""
import json
from pathlib import Path


def example_spec(root):
    """Use the launcher base's example when present, else a valid project spec as the baseline."""
    example = root / "examples/homm5.port.json"
    if example.is_file():
        return json.loads(example.read_text(encoding="utf-8"))

    project_spec = root.parents[1] / "android/port.json"
    spec = json.loads(project_spec.read_text(encoding="utf-8"))
    # These generic checks use the launcher-base fixture, not this port's UI schema.
    # In particular its generated FPS option has no per-port section assignment.
    spec.pop("sections", None)
    # The generic test enables the counter after checking the default without a HUD.
    spec["app"].pop("performanceHud", None)
    # Begin with an unconverted source, so do not inherit this port's load-time note.
    spec.get("textures", {}).pop("atLoad", None)
    # The base checks exercise probe and driver-download manifest paths. The game port is GLES-only,
    # so add isolated test modes without changing its checked-in spec or selected default.
    modes = spec["renderers"]["modes"]
    if not any(mode.get("kind") in ("vulkan", "turnip", "panvk") for mode in modes):
        modes.extend([
            {"id": "launcher_test_vulkan", "kind": "vulkan", "title": "Test Vulkan",
             "vulkan": "1.1", "probe": "version"},
            {"id": "launcher_test_turnip", "kind": "turnip", "title": "Test Turnip",
             "driver": "libturnip.so"},
        ])
    return spec
