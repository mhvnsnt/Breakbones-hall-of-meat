"""The sequences of a level: random ones run by the PC program and by ours.

The unit test me_kismet_graphs_for_the_pc_bench writes the sequences and what ours did (ME_KISMET_GRAPHS). Here the same
sequences are built in the memory of the emulated PC program, with the vtables of its own classes, and its own code gets
the same events and the same steps of time: the event 0x00e123d0, the sequence 0x00e12300 with its run 0x00e11ae0, the
queue 0x00e0e530, and the actions: Toggle 0x00e1c7d0, the common part 0x00e12820, Delay, Switch, Gate, Increment, Compare,
DelaySwitch, SetInt, SetFloat, ForceMaterialMipsResident, Matinee without tracks, Finish, PlaySound and the sequence inside a sequence. Before each step
of an action its linked variables are read (0x00e0e240): sums, flags and random numbers. Compared after each step: the order in which actions start, the actors whose
handler runs, every flag, count, variable, impulse and disabled link.

    python graphs.py FILE [...]    (KISMET_BENCH_PC names the folder of ui_tree_bench)

PC_BENCH_EXE and PC_BENCH_CLASSES name the program and its class table, as for the function bench. all.sh runs everything.
"""
import collections, os, pathlib, struct, sys

HERE = pathlib.Path(__file__).resolve().parent
sys.path.insert(0, os.environ.get('KISMET_BENCH_PC', str(HERE.parent / 'ui_tree_bench')))
import bench, pc as program  # noqa: E401,E402
from bench import Tree, PROCESS_EVENT  # noqa: E402
from unicorn import UC_HOOK_CODE  # noqa: E402
from unicorn.x86_const import UC_X86_REG_ESP  # noqa: E402

if 'PC_BENCH_EXE' in os.environ:
    program.EXE = pathlib.Path(os.environ['PC_BENCH_EXE'])
if 'PC_BENCH_CLASSES' in os.environ:
    bench.TABLE = os.environ['PC_BENCH_CLASSES']

FIND_OR_NONE, WORLD, SECONDS, INFO = 0x1109010, 0x1FFBCA4, 0xB83190, 0xB822C0
RUN_STARTS = 0xE11D42  # the run comes back here from the start of an action
FIRE, STEP, ACTIVATED, GONE = 0x180, 0x158, 0x15C, 0x44  # slots
IS_CLIENT, BEGUN = 0xB81700, 0xB83130
FIND_DATA = 0xE4DF70
FUNCTIONS = {0xE1C7D0: 'Toggle', 0xE12820: 'the common part of an action', 0xE123D0: 'an event', 0xE12300: 'the step of a sequence',
             0xE1EBF0: 'DelaySwitch', 0xE1ECD0: 'its clock', 0xE19750: 'CompareFloat', 0xE0BD80: 'RandomSwitch', 0xE36500: 'ActivateRemoteEvent',
             0xE0E240: 'the linked variables', 0xE1D000: 'floats', 0xE1D370: 'whole numbers', 0xE1CDC0: 'flags', 0xE0CEC0: 'a random float',
             0xE0BBE0: 'the time of ForceMaterialMipsResident',
             0xE11AE0: 'the run of its actions', 0xE0E530: 'the queue', 0xE37C50: 'a sequence starts', 0xE12CA0: 'Finish', 0xE18890: 'SetInt', 0xE187D0: 'SetFloat', 0xE52070: 'a Matinee starts', 0xE522E0: 'its inputs', 0xE51DD0: 'its clock', 0xE44F80: 'its end',
             0xE27EA0: 'PlaySound', 0xE282E0: 'the step of PlaySound'}
IN, OUT, VAR, EVENTS = 0x20, 0x2C, 0x40, 0x24  # sizes of a link
FLOATS = {'RemainingTime', 'SoundDuration', 'SwitchDelay', 'NextLinkTime', 'FloatValue', 'Position', 'PlayRate', 'ForceStartPosition', 'InterpLength', 'Duration'}
LINKS = {'vars': [('Bool', 'USeqVar_Bool')], 'delay': [('Delay', 'USeqVar_Float'), ('Active Link', 'USeqVar_Int')]}


class Pc(Tree):
    def __init__(self):
        super().__init__()
        self.bits, self.made, self.order, self.scripts, self.who = {}, {}, [], {}, {}
        self.world, self.info = self.alloc(0x100), self.alloc(0x1000)
        self.write(WORLD, '<I', self.world)
        self.write(self.info + 0xC2C, '<f', 1.)  # TimeDilation
        self.uc.mem_write(SECONDS, b'\xd9\x05' + struct.pack('<I', self.info + 0xC34) + b'\xc3')
        self.answer(INFO, 1, lambda a: self.info, 0)
        self.answer(IS_CLIENT, 1, lambda a: 1, 0)
        self.answer(BEGUN, 1, lambda a: 1, 0)
        self.answer(FIND_OR_NONE, 3, self.find, 12)
        self.ran, self.dead = self.thunk(3, self.run_script, 12), self.thunk(1, lambda a: self.this() in self.gone, 0)
        self.gone, self.data = set(), {}
        self.answer(FIND_DATA, 1, lambda a: self.data[self.this()], 0)
        self.dice = 0
        self.write(self.imports['rand'], '<I', self.thunk(0, self.rand, 0))

    def rand(self, _):
        self.dice = (self.dice * 214013 + 2531011) & 0xFFFFFFFF
        return self.dice >> 16 & 0x7FFF

    def key(self, name):
        return next((p + name for p in 'UA' if p + name in self.native), None)

    def learn_chain(self, names):
        for name, above in reversed(list(zip(names, names[1:]))):
            if not self.key(name):
                up = self.key(above)
                self.native[up[0] + name] = {**self.native[up], 'fields': [], 'super': up}

    def flag(self, kind, name):
        """The word and the bit of a flag."""
        if (kind, name) not in self.bits:
            at = kind
            while True:
                row = next(((f[0], int(part.split(':')[1])) for f in self.native[at]['fields'] for part in f[4].split()
                            if part.startswith(name + ':')), None)
                if row:
                    break
                at = self.native[at]['super']
            self.bits[kind, name] = row
        return self.bits[kind, name]

    def make(self, name):
        kind = self.key(name)
        if kind not in self.made:
            table = self.made[kind] = self.new('<240I', *self.read(self.native[kind]['vtable'], '<240I'))
            self.write(table + PROCESS_EVENT, '<I', self.ran)
            self.write(table + GONE, '<I', self.dead)
        at = self.object(kind)
        self.write(at, '<I', self.made[kind])
        return at, kind

    def get(self, at, kind, name):
        if name[0] == 'b' and name[1].isupper() and name != 'bValue':
            word, bit = self.flag(kind, name)
            return self.read(at + word, '<I') >> bit & 1
        if name in ('Indices', 'AutoDisabledIndices'):
            data, count = self.read(at + self.offset(kind, name), '<II')
            return '[' + ','.join(str(self.read(data + 4 * i, '<i')) for i in range(count))
        value = self.read(at + self.offset(kind, name), '<I' if name in FLOATS else '<i')
        return int(value != 0) if name == 'bValue' else value  # the PC writes the bit of the field back, 0x00e1cf10

    def set(self, at, kind, name, text):
        if name == 'cue':
            return self.write(at + self.offset(kind, 'PlaySound'), '<I', self.make('SoundCue')[0] if text == '1' else 0)
        if name[0] == 'b' and name[1].isupper() and name != 'bValue':
            word, bit = self.flag(kind, name)
            old = self.read(at + word, '<I')
            self.write(at + word, '<I', old & ~(1 << bit) | int(text) << bit)
        elif name == 'EventName':
            self.write(at + self.offset(kind, name), '<II', self.name(text) if text != 'None' else 0, 0)
        elif text[0] == '[':
            self.array(at, kind, name, [int(x) & 0xFFFFFFFF for x in text[1:].split(',') if x])
        else:
            self.write(at + self.offset(kind, name), '<I', int(text) & 0xFFFFFFFF)

    def find(self, a):
        """A script function of a target, for its handler."""
        kind = self.kinds[self.read(self.this() + 0x34, '<I')]
        name = self.names.get(a[0], '?')
        if name != 'OnToggle':
            raise ValueError('asks for ' + name)
        return self.scripts.get(kind, 0)

    def function(self, owner, count, parameter):
        at, field, cls = self.alloc(0xC0), self.alloc(0x100), self.alloc(0x100)
        self.write(at + 0xA1, '<B', count)
        self.write(at + 0x70, '<I', field if count else 0)
        self.write(field + 0x34, '<I', cls)
        self.write(cls + 0xE4, '<I', 0x10000 if parameter != '-' else 0)
        if parameter != '-':
            self.write(field + 0x84, '<I', self.type(self.key(parameter)))
        self.scripts[self.key(owner)] = at

    def run_script(self, a):
        this = self.this()
        if this in self.pool:
            self.order.append('>%d' % self.pool[this])
        return 0

    def starts(self, uc, at, size, _):
        """The native code of an action begins. Toggle and others call the common part themselves: that is no start."""
        this = self.this()
        if this in self.who and not self.who[this][1].startswith('USeqEvent') and self.read(self.read(this, '<I') + ACTIVATED, '<I') == at:
            number, kind = self.who[this]
            if kind == 'USeqAct_PlaySound' and self.read(uc.reg_read(UC_X86_REG_ESP), '<I') != RUN_STARTS:
                return  # its own step starts the sound again
            data, count = self.read(this + 0x88, '<II')
            # A sequence starts once for all its inputs; ours calls it once for each.
            inputs = sum(self.read(data + IN * i + 0xC, '<I') & 1 for i in range(count)) if kind == 'USequence' else 1
            self.order += [str(number)] * inputs


def up(pc, kind):
    while kind:
        yield kind
        kind = pc.native.get(kind, {}).get('super')


class Run:
    """One file. A graph that differs goes on from another state, so only its first step that differs counts."""
    KINDS = ('Sequence', 'SeqAct_Toggle', 'SeqAct_Delay', 'SeqAct_Switch', 'SeqAct_Gate', 'SeqCond_Increment', 'SeqCond_CompareBool',
             'SeqAct_FinishSequence', 'SeqEvent_RemoteEvent', 'SeqEvent_SequenceActivated', 'SeqAct_DelaySwitch',
             'SeqCond_CompareFloat', 'SeqAct_ForceMaterialMipsResident', 'SeqAct_RandomSwitch',
             'SeqAct_ActivateRemoteEvent', 'SeqAct_Interp', 'SeqAct_PlaySound', 'SeqAct_SetInt', 'SeqAct_SetFloat', 'InterpData', 'SeqVar_RandomFloat', 'SeqVar_Bool', 'SeqVar_Int', 'SeqVar_Float')

    def __init__(self):
        pc = self.pc = Pc()
        self.entered = collections.Counter()
        for address in FUNCTIONS:
            pc.uc.hook_add(UC_HOOK_CODE, lambda uc, at, size, _: self.entered.update([at]), begin=address, end=address)
        for address in {pc.read(pc.native['U' + k]['vtable'] + ACTIVATED, '<I') for k in self.KINDS if not k.startswith(('SeqVar', 'InterpData'))}:
            pc.uc.hook_add(UC_HOOK_CODE, pc.starts, begin=address, end=address)
        pc.pool, self.pool, self.graph, self.steps, self.values = {}, [], 0, 0, 0
        self.bad, self.first, self.lost = collections.defaultdict(set), {}, None

    def begin(self):
        pc = self.pc
        if not self.graph:  # the actors stay, the actions of a graph go
            for at, (_, name, other, _) in self.pool:
                if int(other) >= 0:
                    controller = 'AController' in up(pc, pc.key(name))
                    pc.write(at + (0x1C0 if controller else 0x1CC), '<I', self.pool[int(other)][0])
            for name in self.KINDS:
                pc.make(name)
            pc.name('OnToggle')
            pc.mark()
        pc.reset()
        pc.who, pc.order, pc.data = {}, [], {}
        self.graph += 1
        pc.dice = self.graph
        self.named = collections.defaultdict(list)
        self.ops, self.links, self.lists, self.step, self.now, self.lost, self.joined = {}, [], [], 0, 0., None, False

    def join(self):
        """Links the actions of a graph, when all of them exist."""
        pc, ops, rows_of = self.pc, self.ops, collections.defaultdict(list)
        pc.data = {at: ops[number][0] for at, number in pc.data.items()}
        for op, field, *row in self.links:
            rows_of[int(op), field].append(row)
        for (op, field), rows in rows_of.items():
            at, kind, _ = ops[op]
            size = IN if field == 'InputLinks' else OUT
            data = pc.alloc(size * len(rows))
            for i, (off, late, hook, *to) in enumerate(rows):
                link, hook = data + size * i, ops[int(hook)][0] if int(hook) >= 0 else 0
                if size == IN:
                    pc.write(link + 0xC, '<II', int(off) << 1, hook)
                    pc.write(link + 0x1C, '<I', int(late))
                else:
                    to = [int(x) if n % 2 else ops[int(x)][0] for n, x in enumerate(to)]
                    pc.write(link, '<III', pc.new('<%dI' % len(to), *to) if to else 0, len(to) // 2, len(to) // 2)
                    pc.write(link + 0x18, '<II', int(off) << 1, hook)
                    pc.write(link + 0x20, '<I', int(late))
            pc.put(at, kind, field, '<III', data, len(rows), len(rows))
        for op, rows in self.named.items():
            at, kind, _ = ops[op]
            data = pc.alloc(VAR * len(rows))
            for i, (field, variable, *ids) in enumerate(rows):
                link, what = data + VAR * i, pc.alloc(0x100)  # the property, as a search by name would leave it in the link
                flag = field[0] == 'b'
                offset, bit = pc.flag(kind, field) if flag else (pc.offset(kind, field), 0)
                pc.write(what + 0x34, '<I', pc.type({'Float': 'UFloatProperty', 'Bool': 'UBoolProperty', 'Int': 'UIntProperty'}[variable[7:]]))
                pc.write(what + 0x64, '<I', offset)
                pc.write(what + 0x84, '<I', 1 << bit)
                pc.write(link, '<I', pc.type('U' + variable))
                pc.write(link + 16, '<III', *pc.string(field))
                pc.write(link + 0x24, '<II', pc.name(field), 0)
                pc.write(link + 0x3C, '<I', what)
                self.lists.append((link + 4, ids))
            pc.put(at, kind, 'VariableLinks', '<III', data, len(rows), len(rows))
        for at, ids in self.lists:
            to = [ops[int(x)][0] for x in ids]
            pc.write(at, '<III', pc.new('<%dI' % len(to), *to) if to else 0, len(to), len(to))
        inside = collections.defaultdict(list)
        for at, kind, parent in ops.values():
            if parent >= 0:
                inside[parent].append((at, kind))
                pc.write(at + 0x44, '<I', ops[parent][0])
        for parent, children in inside.items():
            pc.array(ops[parent][0], 'USequence', 'SequenceObjects', [a for a, _ in children])
            pc.array(ops[parent][0], 'USequence', 'NestedSequences', [a for a, k in children if k == 'USequence'])
        self.joined = True

    def check(self, what, line, ours, theirs):
        self.values += 1
        if ours == theirs or self.lost not in (None, self.step):
            return
        self.lost = self.step
        self.bad[what].add(self.graph)
        same = len(os.path.commonprefix([ours.split(), theirs.split()]))  # what follows the first difference
        ours, theirs = (' '.join(['...'] * (same > 8) + x.split()[max(0, same - 8):same + 12]) for x in (ours, theirs))
        self.first.setdefault(what, f'    graph {self.graph}, step {self.step}, line {line}\n      ours {ours}\n      PC   {theirs}')

    def build(self, kind, v):
        pc = self.pc
        if kind == 'chain':
            pc.learn_chain(v)
            pc.type(pc.key(v[0]))
        elif kind == 'pool':
            at, _ = pc.make(v[1])
            pc.pool[at] = len(self.pool)
            self.pool.append((at, v))
            if int(v[3]):
                pc.gone.add(at)
        elif kind == 'function':
            pc.function(v[0], int(v[1]), v[2])
        elif kind == 'graph':
            self.begin()
        elif kind == 'link':
            self.links.append(v)
        elif kind == 'op':
            at, name = pc.make(v[1])
            self.ops[int(v[0])] = at, name, int(v[2])
            pc.who[at] = int(v[0]), name
            for pair in v[3:]:
                pc.set(at, name, *pair.split('='))
            if name == 'USeqAct_Toggle':  # the name that 0x00e12670 makes from the class
                pc.write(at + 0xC4, '<II', pc.name('OnToggle'), 0)
        else:
            at, name, _ = self.ops[int(v[0])]
            if kind == 'named':
                return self.named[int(v[0])].append(v[1:])
            if kind == 'data':
                pc.data[at] = int(v[1])  # the packages save no InterpData: the action finds it
                return
            if kind == 'targets':
                return pc.array(at, name, 'Targets', [self.pool[int(x)][0] if int(x) >= 0 else 0 for x in v[1:]])
            if kind == 'index':  # the second link of the row before
                return self.lists.append((pc.read(at + pc.offset(name, 'VariableLinks'), '<I') + VAR + 4, v[1:]))
            links = LINKS.get(kind, [])
            data = pc.alloc(VAR * max(1, len(links)))
            self.lists.append((data + 4, v[1:]))
            for i, (what, variable) in enumerate(links):
                pc.write(data + VAR * i + 16, '<III', *pc.string(what))
                pc.write(data + VAR * i, '<I', pc.type(variable))
            count = max(1, len(links))
            pc.put(at, name, 'VariableLinks' if links else 'EventLinks', '<III', data, count, count)

    def play(self, kind, v, line):
        pc, slot = self.pc, lambda at, n: self.pc.read(self.pc.read(at, '<I') + n, '<I')
        if kind == 'fire':
            at, name, _ = self.ops[int(v[0])]
            enabled = pc.get(at, name, 'bEnabled')
            only = 0 if v[1] == '-1' else pc.new('<III', pc.new('<I', int(v[1])), 1, 1)
            ran = pc.call(slot(at, FIRE), at, pc.info, 0, 0, only, 0)  # its answer does not say that an event is off
            self.check('whether an event runs', line, v[2], str(int(ran != 0 and enabled)))
        elif kind == 'tick':
            dt = struct.unpack('<f', struct.pack('<I', int(v[0])))[0]
            self.now, self.steps = self.now + dt, self.steps + 1
            pc.write(pc.info + 0xC34, '<f', self.now)
            root = self.ops[0][0]
            pc.call(slot(root, STEP), root, dt)
        elif kind == 'order':
            self.step += 1
            same = sorted(pc.order) == sorted(v)
            self.check('the order, same actions' if same else 'which actions run', line, ' '.join(v), ' '.join(pc.order))
            pc.order = []
        elif kind == 'is':
            at, name, _ = self.ops[int(v[0])]
            for field, value in (pair.split('=') for pair in v[1:]):
                if field == 'links':
                    mine = ''
                    for rows, size, where in (('InputLinks', IN, 0xC), ('OutputLinks', OUT, 0x18)):
                        data, count = pc.read(at + pc.offset(name, rows), '<II')
                        mine += ''.join(str(pc.read(data + size * i + where, '<I') & 3) for i in range(count)) + '.'
                else:
                    mine = str(pc.get(at, name, field))
                self.check(f'{name[1:]}.{field}', line, value, mine)
        else:
            raise ValueError(kind)

    def file(self, path):
        for line, row in enumerate(pathlib.Path(path).read_text(encoding='utf-8').splitlines(), 1):
            kind, *v = row.split('\t')
            if kind in ('chain', 'pool', 'function', 'graph', 'link', 'op', 'data', 'targets', 'vars', 'delay', 'index', 'events', 'named'):
                self.build(kind, v)
            else:
                if not self.joined:
                    self.join()
                try:
                    self.play(kind, v, line)
                except RuntimeError as e:
                    raise SystemExit(f'graph {self.graph}, line {line}: {e}')
        wrong = set().union(*self.bad.values())
        print(f'{pathlib.Path(path).name}: {self.graph} graphs, {self.steps} steps, {self.values} values, {len(wrong)} graphs differ')
        for what, where in sorted(self.bad.items(), key=lambda x: -len(x[1])):
            print(f'  {what}: {len(where)} graphs\n{self.first[what]}')
        print('  the PC ran: ' + ', '.join(f'{name} {self.entered[a]}' for a, name in FUNCTIONS.items()))
        return bool(wrong) or not self.values


if __name__ == '__main__':
    sys.exit(1 if sum(Run().file(p) for p in sys.argv[1:]) else 0)
