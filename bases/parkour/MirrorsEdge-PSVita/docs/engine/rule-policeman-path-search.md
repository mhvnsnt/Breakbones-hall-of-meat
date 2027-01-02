---
title: A policeman without a way to the goal gets no route
kind: rule
scope: game
status: host-proven
commits: [5271d858]
files: [src/core/me_path.cpp, src/core/me_navigation.cpp, src/core/me_navigation.h]
games: [Mirror's Edge]
---
## Problem
When no path led to the goal, a policeman walked to the node nearest to it. On the PC he gets no route, and his script
chooses something else.

## Cause
Ours obeyed the parameter `bReturnPartial` of the script. The search of the PC (0x012359c0) never reads it.

## Change
`find_path` follows 0x012359c0:
- No route when no path leads to the end. The route he had is emptied only when the search starts.
- No second search in the tick where he found no node to start from (`FindAnchorFailedTime`).
- The end for a pawn (0x00f35730, 0x00f2e490): the node it stands on, else the node it goes to, else the last one found
  for it, if that is less than 0.25 s old (1 s in a fall) and in its sight. A node found by the search is noted on it.
- A pawn that flies pays 4,000 more for each node that is not made for flying.
- Both ends at one node: "is he there" goes through 0x00f2e3c0, so while he steps aside (`bAdjusting`) the goal is only a
  place and he gets the node. Ours asked with the goal and gave no route. Bench: `far_goal_crate`, `far_goal_roof`, 10 of 6,000 inputs.
- One that can crouch passes where only a crouched man fits (0x00fb0bbf). No policeman has this by default.
- Each search takes the dead off their nodes (0x00ebaa80), so another man can use them.

This changes the game, and it was not played yet.

## Why it is safe
The scripts are those of the PC and were written for a search that can fail. The rows of the nodes keep the direct
access; the two new fields are in the test that allows it.

## Proof
The function of the PC against ours (`tools/pc_function_bench` of `me/bot-pawn-bench`), six nodes and ten links, 4,000
inputs each, same, bit for bit: `bot_path` (to a pawn, 228 of 458 branches), `bot_path_node`, `bot_path_place`. Each
search is compared by its end, its length, the nodes it goes through, who holds which node and the times noted.

Older test changed: `me_sp01_bot_directed_routes_and_usage` expected that a failed search clears `RouteGoal` and `RouteDist`.
On the PC only 0x011ef6a0 writes them, for a route that was found; 0x012359c0 and 0x00fa93b0 do not. Proven by the functions,
not by a recording.

## Limits and reuse
Bench only: no whole level, no console. The nearest node, the sight of a node and the cutting of the route (0x011ef6a0)
are answered in the bench. While the goal falls, the PC tells its search of the nearest node so (0x00f35820); ours
does not.
Cost: one more field read per node and search; not measured.
