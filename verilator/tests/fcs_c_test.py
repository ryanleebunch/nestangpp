#!/usr/bin/env python3
"""Does the converter of the firmware (firmware/fcs.c) make the same as tools/fcs.py? It runs on the PC, compiled with gcc.

  ./fcs_c_test.py [DIR ...]         # random values in all registers of all mappers, there and back, and damaged files.
                                    # DIR: also all .ss1 and .fc0 files there, with the games of test_roms
  ./fcs_c_test.py --board DIR/slot1 # the files that the firmware wrote on the board, after "tools/board_tests.py states DIR"
"""
import concurrent.futures, contextlib, ctypes as C, glob, io, os, random, struct, subprocess, sys, tempfile, zlib

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
sys.path.insert(0, ROOT + '/tools')
import fcs, fcs_mappers as M

P = C.POINTER(C.c_uint8)
PRG = C.CFUNCTYPE(C.c_uint8, C.c_uint32)
class State(C.Structure):
    _fields_ = [('header', P), ('mapper', C.c_int), ('region_size', C.c_int), ('chain', P), ('chain2', P), ('oam', P), ('palette', P), ('ram', P),
                ('vram', P), ('chr', P), ('cartram', P), ('region', P), ('prg', PRG)]
lib = None


def load_lib(path):
    global lib
    lib = C.CDLL(path)
    for n in 'fcs_export', 'fcs_import', 'fcs_unpack': getattr(lib, n).restype = C.c_char_p


def state(rom, st=None):
    """The structure for the C code. Returns it and its memories"""
    m = fcs.mapper_of(rom); size = M.region(m, rom[6] & 8)
    mem = {n: C.create_string_buffer(k) for n, k in [('header', 16), ('chain', 128), ('chain2', 128), ('region', size or 1)] + fcs.MEM}
    mem['header'].raw = rom[:16]; skip = 16 + (512 if rom[6] & 4 else 0); n = (rom[4] or 0) * 16384
    if st:
        chain = struct.pack('<64I', *fcs.encode(fcs.fields_of(rom), st['r'])); mem['chain'].raw = chain[:128]; mem['chain2'].raw = chain[128:]
        for k, _ in fcs.MEM: mem[k].raw = st[k]
        if size: mem['region'].raw = st['region']
    elif rom[5]: mem['chr'].raw = rom[skip + n:][:8192].ljust(8192, b'\0')     # is there already when the game runs
    s = State(mapper=m, region_size=size, prg=PRG(lambda a: rom[skip + a] if skip + a < len(rom) else 0),
              **{k: C.cast(v, P) for k, v in mem.items()})
    return s, mem


def c_export(rom, st, mark=0):
    s, mem = state(rom, st); out = C.create_string_buffer(200000); used = C.c_int()
    e = lib.fcs_export(C.byref(s), mark, out, 200000, C.byref(used))
    return e.decode() if e else out.raw[:used.value]


def c_import(rom, data):
    s, mem = state(rom); buf = C.create_string_buffer(200000)
    e = lib.fcs_import(C.byref(s), C.create_string_buffer(data, len(data)), len(data), buf, 200000)
    if e: return e.decode()
    bits = lib.fcs_chain_bits(C.byref(s)); return mem['chain'].raw + mem['chain2'].raw, {k: mem[k].raw for k, _ in fcs.MEM}, mem['region'].raw[:s.region_size], bits


def quiet(f, *a):
    try:
        with contextlib.redirect_stdout(io.StringIO()): return f(*a)
    except SystemExit as e: return str(e)


def py_export(rom, st):
    chunks = quiet(fcs.to_fcs, st, rom); d = b''
    for kind, values in chunks:
        c = b''.join(n.encode().ljust(4, b'\0') + struct.pack('<I', len(v)) + v for n, v in values); d += struct.pack('<BI', kind, len(c)) + c
    return b'FCSX' + struct.pack('<III', len(d), 20604, 0xffffffff) + d


def py_import(rom, data):
    with tempfile.NamedTemporaryFile() as f:
        f.write(data); f.flush(); st = quiet(lambda: fcs.to_ss1(fcs.read_fcs(f.name), rom))
    if isinstance(st, str): return st
    fields = fcs.fields_of(rom)
    return struct.pack('<64I', *fcs.encode(fields, st['r'])), {k: st[k] for k, _ in fcs.MEM}, st['region'], sum(w for _, w in fields)


def same(a, b): return isinstance(a, str) == isinstance(b, str) and (isinstance(a, str) or a == b)


def one_file(path):
    name = os.path.basename(path).rsplit('.', 1)[0]
    found = [f for d in ('1_with_save_states', '*') for f in glob.glob(f'{ROOT}/test_roms/{d}/{glob.escape(name)}.nes')]
    if not found: return path, None
    rom = open(found[0], 'rb').read()
    if path.endswith('.ss1'):
        st = quiet(fcs.read_ss1, path, rom)
        if isinstance(st, str): return path, None
        if not fcs.ready(st['r']): return path, isinstance(c_export(rom, st), str)
        return path, py_export(rom, st) == c_export(rom, st)
    data = open(path, 'rb').read(); return path, same(py_import(rom, data), c_import(rom, data))


def one_mapper(a):
    """Random registers to FCEUX, random values of FCEUX back"""
    m, rounds = a; rnd = random.Random(m); bad = {}; errors = 0; tried = 0
    for k in range(rounds):
        nes2 = rnd.random() < 0.5; sub = rnd.choice((0, 1, 3, 5)) if nes2 else 0
        rom = bytes([78, 69, 83, 26, rnd.choice((2, 8, 16, 32)), rnd.choice((0, 4)), (m & 15) << 4 | rnd.choice((0, 1, 8)), m & 0xf0 | (8 if nes2 else 0), sub << 4] + [0] * 7)
        rom += rnd.randbytes(16384) * rom[4] + rnd.randbytes(8192) * rom[5]
        fields = fcs.fields_of(rom); r = {n: rnd.getrandbits(w) for n, w in fields}
        r['line'] = 240; r['mcycle'] = 1; r['IR'] |= 1; r['cycle'] = rnd.randrange(341)
        if rnd.random() < 0.7: r['f_pos'] = rnd.choice(fcs.FRAME[:18700])
        st = {'r': r, 'mapper': m, 'region': rnd.randbytes(M.region(m, rom[6] & 8)), **{n: rnd.randbytes(s) for n, s in fcs.MEM}}
        py = py_export(rom, st); tried += 1
        if py != c_export(rom, st): bad['export'] = bad.get('export', 0) + 1; continue
        for change in 0, 1:             # the same back, and with random values
            d = bytearray(py); pos = 16
            while change and pos + 5 <= len(d):
                n = struct.unpack('<I', d[pos + 1:pos + 5])[0]; pos += 5; end = pos + n
                while pos < end:
                    name, size = bytes(d[pos:pos + 4]), struct.unpack('<I', d[pos + 4:pos + 8])[0]; pos += 8
                    if name == b'ICou': d[pos:pos + 4] = struct.pack('<i', rnd.randint(-6000, 48))
                    elif name[:3] == b'LEN' or name in (b'FHCN', b'5ACC', b'5SIZ', b'5ADD', b'IRQC', b'CYCC') and size == 4: d[pos:pos + 4] = struct.pack('<i', rnd.randint(0, 70000))
                    elif name == b'KOOK': d[pos] = rnd.getrandbits(1)
                    elif name != b'JAMM' and size < 300: d[pos:pos + size] = rnd.randbytes(size)
                    pos += size
            packed = zlib.compress(bytes(d[16:]), rnd.choice((0, 1, 6, 9)))
            f = b'FCSX' + struct.pack('<III', len(d) - 16, 20605, len(packed)) + packed
            a, b = py_import(rom, f), c_import(rom, f); errors += isinstance(a, str)
            if not same(a, b): n = f'import {change}' + (f' ({a if isinstance(a, str) else "ok"} / {b if isinstance(b, str) else "ok"})' if isinstance(a, str) or isinstance(b, str) else ''); bad[n] = bad.get(n, 0) + 1
    return m, tried, errors, bad


def damaged(rounds=1500):
    """Damaged files must give an error or a state, and never read or write outside of the memories (gcc -fsanitize)"""
    rnd = random.Random(5); rom = bytes([78, 69, 83, 26, 2, 0] + [0] * 10) + bytes(32768)
    st = {'r': {n: 0 for n, _ in fcs.fields_of(rom)}, 'mapper': 0, 'region': b'', **{n: rnd.randbytes(s // 8) * 8 for n, s in fcs.MEM}}; st['r'].update(line=240, mcycle=1, IR=1)
    raw = c_export(rom, st); z = zlib.compress(raw[16:]); z = raw[:12] + struct.pack('<I', len(z)) + z; n = 0
    for i in range(rounds):
        d = bytearray(rnd.choice((raw, z)))
        for _ in range(rnd.randint(1, 4)): d[rnd.randrange(rnd.choice((40, 3000, len(d))))] = rnd.getrandbits(8)
        if rnd.random() < 0.3: del d[rnd.randrange(16, len(d)):]
        n += isinstance(c_import(rom, bytes(d)), str)
    return n


def board(folder):
    """The .fc1 files that the board wrote with each .ss1. They have one more value, the mark of the firmware"""
    good = bad = 0
    for path in sorted(glob.glob(glob.escape(folder) + '/*.fc1')):
        name = os.path.basename(path)[:-4]; found = [f for d in (ROOT + '/test_roms/*', os.path.expanduser(os.environ.get('NESTANG_CLAUDE', ROOT) + '/nesroms')) for f in glob.glob(d + '/' + glob.escape(name) + '.nes')]
        rom, d = open(found[0], 'rb').read(), open(path, 'rb').read(); n = struct.unpack('<I', d[17:21])[0]
        st = quiet(fcs.read_ss1, path[:-3] + 'ss1', rom)
        ok = not isinstance(st, str) and d[21:25] == b'NEST' and d[:4] + struct.pack('<I', len(d) - 28) + d[8:17] + struct.pack('<I', n - 12) + d[33:] == py_export(rom, st)
        good += ok; bad += not ok
        if not ok: print('NOT THE SAME:', name, st if isinstance(st, str) else '')
    print(f'{good} files of the board as tools/fcs.py makes them, {bad} not'); return bad


def main():
    if sys.argv[1:2] == ['--board']: sys.exit(bool(board(sys.argv[2])))
    if sys.argv[1:2] == ['--damaged']: load_lib(sys.argv[2]); print(f'{damaged()} of 1500 damaged files refused, no access outside of the memories'); return
    with tempfile.TemporaryDirectory() as tmp:
        so = tmp + '/fcs.so'
        subprocess.run(['gcc', '-O1', '-Wall', '-fsanitize=undefined', '-fno-sanitize-recover', '-shared', '-fPIC', '-o', so, ROOT + '/firmware/fcs.c'], check=True)
        load_lib(so); good = bad = skipped = 0
        with concurrent.futures.ProcessPoolExecutor(12) as ex:
            files = [f for d in sys.argv[1:] for e in ('ss1', 'fc0') for f in sorted(glob.glob(glob.escape(d) + '/*.' + e))]
            jobs = [ex.submit(one_mapper, (m, 25)) for m in sorted(M.CHIPS)]; 
            asan = tmp + '/asan.so'     # every access is checked, also those to the memories that Python made
            subprocess.run(['gcc', '-g', '-O1', '-fsanitize=address,undefined', '-fno-sanitize-recover', '-shared', '-fPIC', '-o', asan, ROOT + '/firmware/fcs.c'], check=True)
            env = dict(os.environ, LD_PRELOAD=subprocess.check_output(['gcc', '-print-file-name=libasan.so'], text=True).strip(), PYTHONMALLOC='malloc', ASAN_OPTIONS='detect_leaks=0')
            d = subprocess.run([sys.executable, '-I', os.path.abspath(__file__), '--damaged', asan], env=env, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
            for path, ok in ex.map(one_file, files, chunksize=4):
                if ok is None: skipped += 1
                elif ok: good += 1
                else: bad += 1; print('NOT THE SAME:', path)
            if files: print(f'{good} files the same, {bad} not, {skipped} skipped (no game for it)')
            wrong = tried = 0
            for j in jobs:
                m, n, errors, b = j.result(); tried += n
                if b: wrong += 1; print(f'mapper {m}: NOT THE SAME {b}')
            print(f'{len(jobs) - wrong} mappers the same, {wrong} not ({tried} random states)'); print(d.stdout[-1500:].strip())
        sys.exit(bool(bad or wrong or d.returncode))


if __name__ == '__main__': main()
