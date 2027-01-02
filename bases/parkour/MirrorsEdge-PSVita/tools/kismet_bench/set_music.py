"""SeqAct_SetMusicTrack: the bank after it, in the PC program and in ours.

The unit test me_set_music_track_for_the_pc_bench gives random banks and tracks to the action of the title and writes the
bank before, the track and the bank after (ME_SET_MUSIC). Here the PC's Activated 0x00fbb730 and its write 0x00fb9fb0 get
the same. We answer only for the search of the linked variables and of the bank by its name.

    python set_music.py FILE    (environment as for graphs.py)
"""
import pathlib, sys

import music

ACTIVATED, WRITE, LINKED_BANK, NAMED_BANK, LINKED_TRACK, ROW = 0xFBB730, 0xFB9FB0, 0xFBAC20, 0xFBAD20, 0xFBAEA0, 9


def main(path):
    pc = music.Pc()
    linked, named, track = [0], [0], [0]
    pc.answer(LINKED_BANK, 2, lambda a: linked[0], 0)
    pc.answer(NAMED_BANK, 1, lambda a: named[0], 0)
    pc.answer(LINKED_TRACK, 2, lambda a: track[0], 0)
    op, _ = pc.make('SeqAct_SetMusicTrack')
    cases, bad, values, added, ways = 0, 0, 0, 0, [0, 0, 0]
    for line, row in enumerate(pathlib.Path(path).read_text().splitlines(), 1):
        way, before, new, after = row.split('\t')[:4]
        rows = [int(x) for x in before.split(',') if x]
        bank, count = pc.alloc(0x100), len(rows) // ROW
        pc.write(bank + 0x9C, '<III', pc.new(f'<{len(rows)}I', *rows) if rows else 0, count, count)
        track[0] = 0
        if new != '-':
            track[0] = pc.alloc(0x100)
            pc.write(track[0] + 0x9C, '<9I', *(int(x) for x in new.split(',') if x))
        way = int(way)
        ways[way] += 1
        linked[0], named[0] = bank if way == 0 else 0, bank if way == 1 else 0
        pc.call(ACTIVATED, op)
        data, n = pc.read(bank + 0x9C, '<II')
        theirs = list(pc.read(data, f'<{ROW * n}I')) if n else []
        ours = [int(x) for x in after.split(',') if x]
        cases, values, added = cases + 1, values + max(len(ours), len(theirs)), added + (n > count)
        if ours != theirs:
            bad += 1
            if bad < 4:
                print(f'  line {line}: ours {ours}\n    PC {theirs}')
    print(f'{pathlib.Path(path).name}: {cases} cases (bank linked, by name, none: {ways}), {added} tracks added, {values} values, {bad} cases differ')
    return bool(bad) or not cases or not added


if __name__ == '__main__':
    sys.exit(main(sys.argv[1]))
