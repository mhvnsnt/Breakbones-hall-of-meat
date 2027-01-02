---
title: A text of the player's files reads as on the PC, in every language
kind: rule
scope: engine
status: host-proven
commits: [715319ac, 50c94bb0]
files: [src/core/config.h, src/core/config.cpp, src/core/natives_core.cpp, src/host/amr_me_ui_data.cpp, tests/unit/test_ui_data.cpp]
games: [Mirror's Edge]
---
## Problem
The real menus name their texts by file, section and key. The scripts asked for a text with `Localize` and got a
mark such as `<?int?Section.Key?>`, only English and French could be loaded, and escapes stayed in the text.

## Cause
We had read the localisation files as configuration files, for the values of classes only.

## Change
`load_pc_config` takes any language folder of the player, over the English one, key by key.
`localized_text` is the end of the PC reader 0x0113AB20, and `localize` is Core.Object.Localize 0x010E41D0. Five
facts that a guess would have missed: without quotes only `\n`, `\r` and `\t` in small letters are signs; inside
quotes a `\` that is not before `\` or `"` takes two hexadecimal digits, so `"\n"` is lost with the letter after it;
of two lines with one key the last counts; a carriage return alone ends a line; a text that no file has is empty.
`apply_object_config` gives one object its own section, such as `[SP01a UIDataProvider_TdMaps]`: the values first,
then the texts, which enter the elements that the values made (0x01110260).

## Why it is safe
English and French load the same files in the same order as before. The classes keep their values: the new rule for
lists with texts runs for one object only.

## Proof
MEASURED with `amr_me_ui_data texts`: the PC reader runs whole on each file of the 14 languages of the player, and
every text is compared. About 12,500 texts for each language. All are the same, but for two keys of the editor
(`...` and `- None -`), 40 notes of a test program in Japanese, and four English texts below.
Unit tests: `ui_data_localized_text`, `ui_data_localize_order`; their answers come from the PC reader.

## Limits and reuse
A file without a mark is read by the PC as bytes and by us as Windows text: a curved quote and a trademark sign are
drawn, where the PC has a control character. That is written in KNOWN_DIVERGENCES and kept. `apply_object_config` has no bench yet.
