"""Shared configuration for qualification tools copied into a sealed kit."""
ARM_ORDER = (
    "boot-workers", "london-alc3-bits", "london-audio-threaded",
    "w1-fight-bits", "w1-fight-timing",
    "w1-start", "w1-start-control", "w1-warm", "w1-reload", "w1-soak",
    "ee-cycles-raw", "ee-cycles-bundle", "ee-overlap-raw", "ee-overlap-bundle",
    "c1-natural", "c2-natural", "w1-memory", "c2-touch", "w1-particle-cook",
)
PROFILES = ("london", "w1fight", "w1")


def arm_profile(stem):
    if stem == "boot-workers" or stem.startswith("london-"):
        return "london"
    return "w1fight" if stem.startswith("w1-fight-") else "w1"


def read_config(path):
    cfg = {}
    for line in path.read_text().splitlines():
        line = line.strip()
        if not line or line.startswith("#"):
            continue
        parts = line.split("=", 1) if "=" in line else line.split(maxsplit=1)
        if len(parts) == 2:
            key, value = parts
            cfg[key.strip()] = value.strip()
    return cfg


def session_plan(arms):
    if "boot-workers" not in arms:
        raise ValueError("the boot-workers smoke arm is required")
    ordered = [arm for arm in ARM_ORDER if arm in arms]
    ordered += sorted(arms.keys() - set(ARM_ORDER))
    for profile in PROFILES:
        selected = [arm for arm in ordered if arms[arm] == profile]
        if selected:
            yield "stage", profile
            for arm in selected:
                yield "run", arm
