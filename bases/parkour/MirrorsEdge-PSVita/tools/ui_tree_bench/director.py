"""The cuts of a director track and the view of the player: the PC program against ours.

    amr_me_ui <dir> director <seed> <count> > file ; python director.py file [...]

UInterpTrackDirector::UpdateTrack 0x00e42290 with the cut that has begun 0x00e3ce70 and the group of a name 0x00e3c540, and
UInterpTrackInstDirector::TermTrackInst 0x00e424a0. Each round is one Matinee with up to four cameras and one to five cuts, moved
to random times, often the very time of a cut, while actors are deleted and the player looks elsewhere. What is asked of
the controller must be the same, in the same order, with the same transition. What the controller answers when it is
asked for its view (slot 38C) is given here: that function is not compared.
"""
import pathlib, struct, sys

from bench import PROCESS_EVENT, Tree

UPDATE, TERMINATE, PLAYER_OF = 0xE42290, 0xE424A0, 0x5D95A0
GET_VIEW, SET_VIEW, PENDING_KILL = 0x38C, 0x404, 0x44  # slots
CONTROLLER, CAMERA, TRACK, INSTANCE = 'APlayerController', 'ACameraActor', 'UInterpTrackDirector', 'UInterpTrackInstDirector'
DELETED = 0x40  # the bit of bDeleteMe beside 0x3c


def compare(path):
    rows = [line.split('\t') for line in pathlib.Path(path).read_text(encoding='utf-8').splitlines()]
    pc = Tree()
    at, view = {}, [0]
    called = lambda a: next((n for n, v in at.items() if v == a), '?') if a else 'None'
    bits = lambda word: word & 0xFFFFFFFF

    def set_view(a):
        view[0] = a[0]
        pc.calls.append('view %s %d %d %d' % (called(a[0]), bits(a[1]), a[2] & 0xFF, bits(a[3])))
        return 0

    def notify(a):
        pc.calls.append('notify %d' % (pc.read(a[1], '<I') & 1))
        return 0
    pc.answer(PLAYER_OF, 1, lambda a: a[0] if a[0] == at['Player'] else 0, 0)

    def table(kind, slots):
        copy = pc.new('<400I', *pc.read(pc.native[kind]['vtable'], '<400I'))
        for slot, thunk in slots.items():
            pc.write(copy + slot, '<I', thunk)
        return copy
    deleted = pc.thunk(1, lambda a: pc.read(pc.this() + 0x3C, '<I') >> 6 & 1, 0)
    of_player = table(CONTROLLER, {GET_VIEW: pc.thunk(1, lambda a: view[0], 0), SET_VIEW: pc.thunk(4, set_view, 16),
                                   PROCESS_EVENT: pc.thunk(3, notify, 12), PENDING_KILL: deleted})
    of_camera = table(CAMERA, {PENDING_KILL: deleted})
    for kind in ('UInterpGroup', 'UInterpGroupDirector', 'UInterpGroupInst', TRACK, INSTANCE, 'USeqAct_Interp'):
        pc.type(kind)
    pc.mark()

    checked, wrong, order, done, cuts, op, track, instance = 0, 0, None, {}, [], 0, 0, 0

    def actor(name, kind, slots):
        at[name] = pc.object(kind)
        pc.write(at[name], '<I', slots)
        return at[name]

    def group(name, holds):
        one = pc.object('UInterpGroup')
        pc.write(one + 0x4C, '<II', pc.name(name), 0)
        held = pc.object('UInterpGroupInst')
        pc.write(held + 0x28, '<I', op)
        pc.write(held + 0x3C, '<II', one, holds)
        return one, held

    for line, row in enumerate(rows):
        what, v = row[0], row[1:]
        if what == 'round':
            pc.reset()
            at.clear(), cuts.clear()
            op = pc.object('USeqAct_Interp')
            player, view[0] = actor('Player', CONTROLLER, of_player), actor('Pawn', CAMERA, of_camera)
            held = [group('Cam%d' % i, actor('Actor%d' % i, CAMERA, of_camera) if int(there) else 0)[1] for i, there in enumerate(v)]
            own, mine = group('Director', player)
            pc.array(op, 'USeqAct_Interp', 'GroupInst', held + [mine])
            track, instance = pc.object(TRACK), pc.object(INSTANCE)
            pc.write(track + 0x28, '<I', own)
            pc.write(instance + 0x28, '<I', mine)
            pc.write(instance + 0x3C, '<I', 0)
        elif what == 'cut':
            cuts.append(struct.pack('<IIII', int(v[0]), int(v[1]), 0 if v[2] == 'None' else pc.name(v[2]), 0))
        elif what == 'delete':
            pc.write(at[v[0]] + 0x3C, '<I', pc.read(at[v[0]] + 0x3C, '<I') | DELETED)
        elif what == 'look':
            view[0] = at[v[0]]
        elif what == 'run':
            data = b''.join(cuts)
            pc.write(track + 0x58, '<III', pc.new('%ds' % len(data), data) if data else 0, len(cuts), len(cuts))
            pc.calls, order = [], (line + 1, *v)
            done[v[0]] = done.get(v[0], 0) + 1
            if v[0] == 'at':
                pc.call(UPDATE, track, int(v[1]), instance, 0)
            else:
                pc.call(TERMINATE, instance, track)
        else:
            if what == 'call':
                mine, v = [pc.calls.pop(0)] if pc.calls else ['nothing'], ['\t'.join(v)]
            elif what == 'done':
                mine = pc.calls
            elif what == 'view':
                mine = [called(view[0])]
            else:
                raise KeyError(what)
            checked += 1
            if mine != v:
                wrong += 1
                if wrong < 9:
                    print('  line', line + 1, 'after', order, what, '\n    ours', v, '\n    PC  ', mine)
    print(pathlib.Path(path).name, checked, 'values,', done, 'calls,', wrong, 'different')
    return wrong or not checked


if __name__ == '__main__':
    sys.exit(1 if sum(compare(p) for p in sys.argv[1:]) else 0)
