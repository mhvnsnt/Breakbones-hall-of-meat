# Presence check

Finds objects the PC game shows and the port does not, without anyone looking
at a picture. The PC recorder plays a scene and lists every mesh component it
draws, with its materials. This script looks each one up in our cooked files.

    python presence_check.py --pc office.drawn.tsv \
      --scene <chapter>/E2/scene <chapter>/E3/scene --characters <chapter>/characters \
      --reports <cast cook of the zone> --exceptions flight_office_exceptions.tsv

Exit code 1 names what is missing, or has a material without its texture.
Exit code 2 is an input error. Exceptions are debt, not approval.

The PC list comes from `tools/pc_oracle/tapes/sp01_office_presence.tape`. It
holds names from the game, so it stays out of the repository.

| Files of the Flight office | Red |
|---|---|
| Before `cast.list` | the sheet of paper Faith takes, nine flags on the roofs (and Kate, who was drawn but not listed) |
| With `cast.list` | none |

## The other half, in the game

A cooked file proves nothing if the game skips it. `Sp01VitaCharacters::undrawn`
names every cinematic or animated actor, and every pawn in play, that has no mesh to draw. The console
logs it as `SP01 cast not drawn: ...`, and two unit tests with game data fail on
it. Any such line in a device log is a red result.

## What a level can make

A recording holds only what was on the screen. `loose_meshes.py` reads the level packages of a chapter instead. It lists every mesh that an actor
factory names and every placed `KAsset`, and is red when `cast.list` or the scenes lack one. It is also red for each actor with a skeleton that no
`cast-*.tsv` names: the cook did not see its level. It runs for Flight and for every chapter package.

    python loose_meshes.py <plain packages> <chapter table> SP01b <chapter>/characters [<chapter>/E3/scene ...]

| Characters of | Before the factories were cooked | Now |
|---|---|---|
| Flight | the dead rat of `Escape_Intro_Spt` | none |
| Chapter 2 | the dead rat of `Stormdrain_StdP_Spt` | none |

## What it does not prove

* Fixed meshes are compared by asset, not by placement: one missing copy among
  several is not found.
* It does not compare position, pose, colour or light. `tools/image_check` does
  that for the scenery.
* Sprites, particles, decals and the sky are not listed.
* It covers what the tape plays. A new scene needs its own tape.
