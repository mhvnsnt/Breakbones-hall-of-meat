---
title: The menus start a game with the console commands of the PC
kind: rule
scope: engine
status: host-proven
commits: [bc58012d]
files: [src/core/ui/base.cpp, src/core/ui/base_natives.cpp, src/core/ui/runtime.cpp]
games: [Mirror's Edge]
---
## Problem
New Game and the chapter pages ran their scripts to the end, and nothing started.

## Cause
The scripts give the map to the console of the viewport. Our viewport had no console, and our player accepts only the
commands of scripts.

## Change
The viewport of the menus gets the console class that the configuration of the game names, as in the PC function that
sets up the viewport. `start`, `open`, `disconnect`, `quit` and `exit` go to `Runtime::command`. Other commands go to
the scripts of the player, as before. The end of the menus gives the console function of the game back.

## Why it is safe
It lives only as long as a session of menus, and the present game has none.

## Proof
MEASURED on the host with the scenes of the player and pad keys: Main menu, New Game, difficulty gives
`start tutorial_p?Game=TdGame.TdSPTutorialGame?AllowCPSaving=TRUE?...`; chapter 1, second checkpoint gives
`start edge_p?LoadCheckpoint=After_Intro?Game=TdGame.TdSpStoryGame`; Pause, Quit gives the map of the main menu.
The scripts of the game write these texts, not us.

## Limits and reuse
`MeMenus` turns the command into an order for the loop of the program, see rule-interface-in-a-level.md.
