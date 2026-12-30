# The groups bar, end to end: clicks and keys played into a test build of the
# app (src/gui/gui_testdrive.inl), then what is on disk and in the lists.
#
#   python tests/filestest.py <test build of the app> [name ...]
#
# The build is app.exe's own command with -DCWEST_TEST_HOOKS. It runs from a
# throwaway folder with a throwaway workspace, and touches neither the clipboard
# nor the Recycle Bin.
import os, shutil, subprocess, sys, tempfile, time

EXE = os.path.abspath(sys.argv[1])
ONLY = sys.argv[2:]
ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
NOP = b'\x90\xeb\xfd'
ASM = b'start: nop\njmp start\n'

def fixture(ws):
    def put(p, b):
        p = os.path.join(ws, p); os.makedirs(os.path.dirname(p), exist_ok=True); open(p, 'wb').write(b)
    for g in ('Alpha', 'Bots/Beta', 'Bots/Old/Gamma'):
        for n in '12': put(f'survivors/{g}{n}', NOP); put(f'assembly/{g}{n}.asm', ASM)
    for z in ('zomA', 'Bots/zomBh'): put(f'survivors/{z}', NOP); put(f'assembly/{z}.asm', ASM)
    os.makedirs(os.path.join(ws, 'survivors/Empty')); os.makedirs(os.path.join(ws, 'assembly/Empty'))

def tree(ws):
    t = {}
    for d in ('survivors', 'assembly', 'zombies'):
        for r, ds, fs in os.walk(os.path.join(ws, d)):
            rel = os.path.relpath(r, ws).replace('\\', '/')
            if not ds and not fs: t[rel + '/'] = b''
            for f in fs: t[rel + '/' + f] = open(os.path.join(r, f), 'rb').read()
    return t

class Run:
    def __init__(s, script, prep=None, state=None):
        s.dir = tempfile.mkdtemp(prefix='cwfiles')
        s.ws = os.path.join(s.dir, 'ws')
        fixture(s.ws)
        if prep: prep(s.ws)
        if state:
            os.makedirs(s.ws + '/.cwest'); open(s.ws + '/.cwest/workspace.ini', 'w', newline='\n').write(state)
        s.before = tree(s.ws)
        exe = os.path.join(s.dir, 'cwtest.exe'); shutil.copy(EXE, exe)
        os.makedirs(s.dir + '/fonts')
        for f in ('Rubik-VariableFont_wght.ttf', 'IBMPlexMono-Regular.ttf'): shutil.copy(f'{ROOT}/assets/fonts/{f}', s.dir + '/fonts')
        open(s.dir + '/script.txt', 'w', newline='\n').write(script + '\nwait 30\ndump end\nquit\n')
        for tries in range(5):
            rc = subprocess.run([exe, '--folder', s.ws], cwd=s.dir, timeout=90).returncode
            if rc != 0xFFFFFFFF: break
            time.sleep(3)            # Windows gave it no window or no OpenGL (a locked screen, say): not a test result
        assert rc == 0, f'the app ended with {rc:#x}'
        assert not os.path.exists(s.dir + '/script.err'), open(s.dir + '/script.err').read()
        assert not os.path.exists(s.dir + '/crash.log'), open(s.dir + '/crash.log').read()
        s.after = tree(s.ws)
        s.dumps = {l.split(' ', 1)[1]: open(os.path.join(s.dir, l.split(' ', 1)[1])).read()
                   for l in (script + '\ndump end').split('\n') if l.startswith('dump ')}
        s.end = s.dump('end')
        s.state = open(s.ws + '/.cwest/workspace.ini').read()
        shutil.rmtree(s.dir, ignore_errors=True)
    def dump(s, n): return s.dumps[n]
    def same(s):
        d = {k for k in s.before.keys() | s.after.keys() if s.before.get(k) != s.after.get(k)}
        assert not d, f'disk differs: {sorted(d)}\n{s.end}'
    def has(s, *ps):
        for p in ps: assert p in s.after, f'missing {p}\n{sorted(s.after)}\n{s.end}'
    def hasnt(s, *ps):
        for p in ps: assert p not in s.after, f'still there: {p}\n{s.end}'

A, B, ZA, ZB, G = '0||alpha|-1', '0|bots|beta|-1', '1||zoma|0', '1|bots|zombbh|0', '0|bots/old|gamma|-1'
ZB = '1|bots|zombh|0'
BOTS, OLD, EMPTY = '2|bots||-1', '2|bots/old||-1', '2|empty||-1'
def files(g, ns='12'): return [f'survivors/{g}{n}' for n in ns] + [f'assembly/{g}{n}.asm' for n in ns]
def zfiles(z): return [f'survivors/{z}', f'assembly/{z}.asm']

def t_load():
    r = Run('')
    assert 'folder Bots shut' in r.end and 'folder Bots/Old shut' in r.end, r.end      # issue 3
    assert 'zombie |zomA' in r.end and 'zombie Bots|zomBh x2 heavy=1' in r.end, r.end
    assert 'group |zom' not in r.end, r.end
    r.same()
def t_delete_undo_redo():
    r = Run(f'click {A}\nkey del\ndump gone\nkey ctrl+z\ndump back\nkey ctrl+y\ndump again\nkey ctrl+z')
    assert 'group |Alpha' not in r.dump('gone') and 'group |Alpha' in r.dump('back'), r.dump('back')
    assert 'group |Alpha' not in r.dump('again'), r.dump('again')
    r.same()
def t_delete_folder_undo():
    r = Run(f'click {BOTS}\nkey del\nwait 20\ndump gone\nkey ctrl+z')
    assert 'Bots' not in r.dump('gone').split('\n', 1)[1], r.dump('gone')
    assert 'group Bots/Old|Gamma' in r.end and 'zombie Bots|zomBh x2 heavy=1' in r.end, r.end
    r.same()
def t_delete_one_survivor():
    r = Run('click 0||alpha|1\nkey del\ndump gone\nkey ctrl+z')
    assert 'group |Alpha 10' in r.dump('gone'), r.dump('gone')
    assert 'group |Alpha 11' in r.end, r.end
    r.same()
def t_copy_delete_paste():
    r = Run(f'click {A}\nkey ctrl+c\nkey del\nwait 5\nkey ctrl+v')
    assert 'group |Alpha 11' in r.end, r.end
    r.same()
def t_copy_delete_folder_paste():
    r = Run(f'click {BOTS}\nkey ctrl+c\nkey del\nkey ctrl+v')
    assert 'zombie Bots|zomBh x2 heavy=1' in r.end and 'group Bots/Old|Gamma 11' in r.end, r.end
    r.same()
def t_copy_paste_twice():
    r = Run(f'click {A}\nkey ctrl+c\nkey ctrl+v\nkey ctrl+v')
    r.has(*files('Alpha copy'), *files('Alpha copy 2_'), *files('Alpha'))
    r = Run(f'click {A}\nkey ctrl+c\nkey ctrl+v\nkey ctrl+v\nkey ctrl+z\nkey ctrl+z'); r.same()
def t_cut_paste():
    s = f'click {A}\nkey ctrl+x\ndump cut\nclick {EMPTY}\nkey ctrl+v'
    r = Run(s); r.has(*files('Empty/Alpha')); r.hasnt(*files('Alpha'))
    assert 'group |Alpha' in r.dump('cut'), 'a cut row stays until it is pasted'
    r = Run(s + '\nkey ctrl+z'); r.same()
def t_cut_one_survivor():
    r = Run(f'click 0||alpha|0\nkey ctrl+x\nclick {EMPTY}\nkey ctrl+v')
    r.has(*files('Empty/Alpha', '1'), *files('Alpha', '2')); r.hasnt(*files('Alpha', '1'))
def t_cut_folder():
    s = f'click {BOTS}\nkey ctrl+x\nclick {EMPTY}\nkey ctrl+v'
    r = Run(s); r.has(*files('Empty/Bots/Beta'), *files('Empty/Bots/Old/Gamma'), *zfiles('Empty/Bots/zomBh')); r.hasnt(*files('Bots/Beta'))
    r = Run(s + '\nkey ctrl+z'); r.same()
def t_cut_then_delete():
    r = Run(f'click {A}\nkey ctrl+x\nkey del\nclick {EMPTY}\nkey ctrl+v'); r.has(*files('Empty/Alpha')); r.hasnt(*files('Alpha'))
def t_zombie_like_a_file():
    s = f'click {ZA}\nkey ctrl+x\nclick {EMPTY}\nkey ctrl+v'
    r = Run(s); r.has(*zfiles('Empty/zomA')); r.hasnt(*zfiles('zomA')); assert 'zombie Empty|zomA' in r.end, r.end
    r = Run(s + '\nkey ctrl+z'); r.same(); assert 'zombie |zomA' in r.end, r.end
def t_zombie_drag():
    s = f'drag {ZA} => {EMPTY}'
    r = Run(s); r.has(*zfiles('Empty/zomA')); r.hasnt(*zfiles('zomA'))
    r = Run(s + f'\nblank\nkey ctrl+z'); r.same()
def t_zombie_shift():                                                                # issue 1
    r = Run(f'click {A}\nshiftclick {ZA}'); assert f'selected {A}' in r.end and f'selected {ZA}' in r.end, r.end
    r = Run(f'click {ZA}\nctrlclick {A}\nkey del\nkey ctrl+z'); r.same()
def t_zombie_rename():
    s = f'click {ZA}\nkey f2\nkey ctrl+a\ntype Bob\nkey enter\nwait 5'
    r = Run(s); r.has(*zfiles('Bob')); r.hasnt(*zfiles('zomA')); assert 'zombie |Bob' in r.end and '\tfile' in r.state, r.end
    r = Run(s + '\nkey ctrl+z'); r.same(); assert 'zombie |zomA' in r.end, r.end
def t_zombie_named_like_a_survivor():
    # the state file, not the name, says Alpha1 is a zombie here -- and zomC a group
    st = 'zombie\tAlpha1\t5\t1\t1\t255\t\tfile\ngroup\t\tzomA\t1\t3\t1193046\t1\t0\n'
    r = Run('', state=st)
    assert 'zombie |Alpha1 x5 heavy=1' in r.end and 'group |Alpha 01' in r.end and 'group |zomA' in r.end and 'zombie |zomA' not in r.end, r.end
    r = Run('click 1||alpha1|0\nkey ctrl+c\nkey del\nkey ctrl+v', state=st)
    assert 'zombie |Alpha1 x5 heavy=1' in r.end, r.end
    r = Run('click 1||alpha1|0\nkey del\nwait 40\nkey ctrl+z', state=st)
    assert 'zombie |Alpha1 x5 heavy=1' in r.end, r.end
def t_old_zombies_dir():
    def prep(ws):
        os.makedirs(ws + '/zombies'); open(ws + '/zombies/Hilbert', 'wb').write(NOP); open(ws + '/zombies/Hilbert.asm', 'wb').write(ASM)
    st = 'zombie\tHilbert\t3\t0\t1\t255\n'
    r = Run('', prep, st); r.same(); assert 'zombie |Hilbert x3 heavy=0 on=1 old=1' in r.end, r.end
    s = f'click 1||hilbert|1\nkey ctrl+x\nclick {EMPTY}\nkey ctrl+v'
    r = Run(s, prep, st); r.has(*zfiles('Empty/Hilbert')); r.hasnt('zombies/Hilbert'); assert 'zombie Empty|Hilbert x3' in r.end, r.end
    r = Run(s + '\nkey ctrl+z', prep, st); r.same(); assert 'old=1' in r.end, r.end
def t_rename_undo():
    s = f'click {A}\nkey f2\nkey ctrl+a\ntype Omega\nkey enter\nwait 5'
    r = Run(s); r.has(*files('Omega')); r.hasnt(*files('Alpha'))
    r = Run(s + '\nkey ctrl+z'); r.same()
    r = Run(s + '\nkey ctrl+z\nkey ctrl+shift+z'); r.has(*files('Omega')); r.hasnt(*files('Alpha'))
def t_rename_folder_undo():
    s = f'click {BOTS}\nkey f2\nkey ctrl+a\ntype Tank\nkey enter\nwait 5'
    r = Run(s); r.has(*files('Tank/Old/Gamma'), *zfiles('Tank/zomBh')); assert 'zombie Tank|zomBh' in r.end, r.end
    r = Run(s + '\nkey ctrl+z'); r.same()
def t_new_group_undo():
    s = 'blank\nkey ctrl+n\nwait 5\nkey enter\nwait 5'
    r = Run(s); r.has(*files('Group A'))
    r = Run(s + '\nkey ctrl+z'); r.same()
def t_chain():
    # move, rename, delete, then all the way back and all the way forward
    s = (f'click {A}\nkey ctrl+x\nclick {EMPTY}\nkey ctrl+v\nclick 0|empty|alpha|-1\nkey f2\nkey ctrl+a\ntype Omega\nkey enter\nwait 5\n'
         f'click {ZA}\nkey del')
    r = Run(s + '\nkey ctrl+z\nkey ctrl+z\nkey ctrl+z'); r.same(); assert 'undo 0 redo 3' in r.end, r.end
    r = Run(s + '\nkey ctrl+z\nkey ctrl+z\nkey ctrl+z\nkey ctrl+y\nkey ctrl+y\nkey ctrl+y')
    r.has(*files('Empty/Omega')); r.hasnt(*files('Alpha'), *files('Empty/Alpha'), *zfiles('zomA')); assert 'undo 3 redo 0' in r.end, r.end
def t_typed_then_deleted():
    # what was typed and not saved yet comes back too, even if it does not assemble
    r = Run(f'click {A}\ncode mov ax, nonsense\nclick {A}\nkey del\nkey ctrl+z')
    assert b'nonsense' in r.after['assembly/Alpha1.asm'], r.after['assembly/Alpha1.asm']
    r.has('survivors/Alpha1')
def t_typed_then_copied():
    r = Run(f'click {A}\ncode mov ax, 1234\nclick {A}\nkey ctrl+c\nkey ctrl+v')
    assert b'1234' in r.after['assembly/Alpha copy1.asm'], r.after
def t_swap_kind():
    r = Run(f'swapkind {A}'); r.same()
    assert 'zombie |Alpha1' in r.end and 'zombie |Alpha2' in r.end and 'group |Alpha' not in r.end, r.end
    r = Run(f'swapkind {A}\nkey ctrl+z'); r.same(); assert 'group |Alpha 11' in r.end and 'zombie |Alpha1' not in r.end, r.end
    r = Run(f'swapkind {ZA}'); r.same(); assert 'group |zomA' in r.end and 'zombie |zomA' not in r.end, r.end
    r = Run(f'swapkind {ZA}\nkey ctrl+z'); r.same(); assert 'zombie |zomA' in r.end, r.end
def t_drop_from_outside():
    src = tempfile.mkdtemp(prefix='cwdrop')
    for n in ('Rex1', 'Rex2', 'zombieK', 'Alpha1'): open(f'{src}/{n}', 'wb').write(NOP)
    s = f'drop {src} => Empty'; leaf = 'Empty/' + os.path.basename(src)
    r = Run(s); r.has(f'survivors/{leaf}/Rex1', f'assembly/{leaf}/zombieK.asm'); assert f'zombie {leaf}|zombieK' in r.end, r.end
    r = Run(s + '\nkey ctrl+z'); r.same()
    r = Run(f'drop {src}/Alpha1 => \nwait 5'); r.has('survivors/Alpha copy1')
def t_same_zombie_name_in_two_folders():
    r = Run(f'click {ZA}\nkey ctrl+c\nclick {EMPTY}\nkey ctrl+v'); r.has(*zfiles('Empty/zomA'), *zfiles('zomA'))
def t_undo_with_nothing_done():
    r = Run('blank\nkey ctrl+z\nkey ctrl+y'); r.same(); assert 'Nothing to redo' in r.end, r.end
def t_undo_blocked():
    # something else took the deleted file's name: say so, and carry on with the step before
    r = Run(f'click {ZA}\nkey del\nclick {A}\nkey del\ndrop {ROOT}/tests/data/nightly-2014/survivors/AAA_survivor1 => ')
    assert 'undo 3' in r.end, r.end
def t_undo_in_editor_is_the_editors():
    r = Run(f'click {ZA}\nkey del\nclick {A}\nwait 3')          # one step waiting
    assert 'undo 1' in r.end, r.end

fails = 0
for name, fn in list(globals().items()):
    if not name.startswith('t_') or (ONLY and name[2:] not in ONLY): continue
    try: fn(); print('ok   ', name[2:], flush=True)
    except Exception as e: fails += 1; print('FAIL ', name[2:], '\n', type(e).__name__, str(e)[:1500], flush=True)
print(f'\n{fails} failure(s)')
sys.exit(1 if fails else 0)
