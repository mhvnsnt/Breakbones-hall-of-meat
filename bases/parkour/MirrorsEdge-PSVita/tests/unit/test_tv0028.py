"""TV-0028 W1 weapon announcement and VorpalBlade chalkboard, on amr_world.

Runs the W1 blade-approach start for 860 ticks with ordinary UI buttons and
checks the Kismet trace the native UI drives. Needs AMR_W1_FIGHT_PACKAGES,
AMR_W1_COALESCED and AMR_W1_COLLISION_CACHE; skips without them.
"""
import os
import re
import subprocess
import sys

# One tape for both cases. The announcement opens at f781 and listens 15 ticks
# later: Cross at f789 comes too early, Circle (key 27) at f804 closes it on its
# release. Cross on the one-page chalkboard closes it on release at f824.
INPUT = "forward:25-44,ui_accept:789-789,ui_back:804-804,ui_accept:823-823"


def main():
    world = sys.argv[1]
    env = {k: os.environ.get(k) for k in ("AMR_W1_FIGHT_PACKAGES", "AMR_W1_COALESCED", "AMR_W1_COLLISION_CACHE")}
    if not all(env.values()) or not all(os.path.exists(v) for v in env.values()):
        print("SKIP: TV-0028 needs AMR_W1_FIGHT_PACKAGES, AMR_W1_COALESCED and AMR_W1_COLLISION_CACHE")
        return 0
    run = subprocess.run([world, env["AMR_W1_FIGHT_PACKAGES"], "--coalesced", env["AMR_W1_COALESCED"],
                          "--level", "Chapter1_W1_P", "--start", "w1_blade_approach",
                          "--level-collision-cache", env["AMR_W1_COLLISION_CACHE"], "--level-collision", "2",
                          "--ticks", "860", "--kismet-trace", "--input", INPUT],
                         capture_output=True, text=True, errors="replace")
    lines = run.stdout.splitlines()
    failures = []

    def frames_of(pattern):
        return [int(m[1]) for line in lines for m in [re.search(r"^ *f(\d+) " + pattern, line)] if m]

    def check(ok, what):
        if not ok:
            failures.append(what)

    check(run.returncode == 0, f"amr_world exit {run.returncode}")
    # vorpal-announcement-waits-for-key: the native weaponFound movie opens,
    # receives found("1"), ignores the early Cross and closes on Circle.
    check(frames_of(r"activate GFxUI\.GFxAction_OpenMovie GFxAction_OpenMovie_1 ") == [781], "announcement open")
    check(frames_of(r"activate GFxUI\.GFxAction_Invoke GFxAction_Invoke_0 ") == [781], 'found("1") invoke')
    check(frames_of(r'out GFxUI\.GFxAction_OpenMovie GFxAction_OpenMovie_1 \[Main_Sequence\] \[0\] "Success"') == [781],
          "announcement Success output")
    closes = frames_of(r'event GFxUI\.GFxEvent_FsCommand GFxEvent_FsCommand_1 \[Main_Sequence\] \[0\] "Out"$')
    check(closes == [805], f"announcement onClose {closes}")
    # The onClose handler opens the chalkboard on the next sequence update.
    check(frames_of(r"activate GFxUI\.GFxAction_OpenMovie GFxAction_OpenMovie_0 ") == [806], "chalkboard open")
    # vorpal-chalk-close-unlocks-in-order: 678 ToggleUI_1, then 647 -> 649 -> 650 -> 648.
    chalk = frames_of(r'event GFxUI\.GFxEvent_FsCommand GFxEvent_FsCommand_0 \[Main_Sequence\] \[0\] "Out"$')
    check(chalk == [824], f"chalkboard onClose {chalk}")
    outs = [re.sub(r"^ *f\d+ ", "", l) for l in lines if 'GFxEvent_FsCommand_0 [Main_Sequence] [0] "Out" ->' in l]
    check([o.split("-> ")[1].split(" ")[1] for o in outs] == ["SeqAct_ToggleUI_1", "SeqAct_AliceAbilityControl_0"],
          f"chalkboard outputs {outs}")
    chain = [m[1] for l in lines for m in [re.search(r"activate AliceGame\.SeqAct_AliceAbilityControl (\S+)", l)] if m]
    check(chain[:4] == ["SeqAct_AliceAbilityControl_0", "SeqAct_AliceAbilityControl_2",
                        "SeqAct_AliceAbilityControl_9", "SeqAct_AliceAbilityControl_1"], f"ability chain {chain[:4]}")
    for failure in failures:
        print("FAIL", failure)
    print(f"TV-0028 W1 GFx checks: {len(failures)} failed")
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
