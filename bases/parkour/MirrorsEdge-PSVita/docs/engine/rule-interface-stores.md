---
title: The stores behind the menus answer as the PC stores do
kind: rule
scope: engine
status: host-proven
commits: [37ca7b5d]
files: [src/core/ui/data.h, src/core/ui/data.cpp, src/core/ui/data_stores.cpp, src/core/ui/data_fields.cpp, src/core/ui/data_resources.cpp, src/core/ui/data_profile.cpp, src/host/ui_field_bench.cpp, tools/ui_tree_bench/texts.py, tools/ui_tree_bench/rows.py, tools/ui_tree_bench/fields.py]
games: [Mirror's Edge]
---
## Problem
The widgets name what they show with a text such as `<Store:list;2.field>`. A store finds the value and takes the new one.

## Cause
The stores are native classes of the PC. The scripts only declare them.

## Change
One small class for each kind of store, found by the name of its script class: texts and pictures, key names, lists of
options, fields made by the scripts, rows read from the sections of the configuration files, profile and settings, races,
objectives and unlocks. The online stores give an empty answer.
Facts that a guess would have missed: the rows have the order of the file, because the PC reverses it twice; the name of
a section is cut at its first blank, and a section named None makes no row; a store without a tag is not kept.

## Why it is safe
The stores exist only with the real menus, which are behind their flag. The native map of the rows is emptied when a
store starts again.

## Proof
MEASURED on the host, the functions of the PC running beside ours on random stores: `texts.py` 93706 answers of seeds 1 to
3, `rows.py` 60640 of seeds 1 to 4, `fields.py` 5000 calls. 0 different. The list of the functions, with the few that are only
read, is in the working notes and not here.

## Limits and reuse
Other games have other rows, read by reflection, and their own stores to add. The saved profile has its own rule. Not run
on the console.
