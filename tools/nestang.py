#!/usr/bin/env python3
"""Move files between the PC and the SD card in the Tang Nano 20K, and control the board, over the USB cable.

  nestang.py info                       is the board there, and which firmware does it run?
  nestang.py ls [/games]                list a folder on the card
  nestang.py put Game.nes [...]         copy to the card: .nes to /games, .btn to /playback, .srm, .ss0-9 and .fc0-9 to /saves
  nestang.py put Game.nes --to /other   copy to another folder, which is created if needed
  nestang.py get "/saves/Zelda.srm"     copy from the card to this folder
  nestang.py rm "/games/Old.nes"        delete files or empty folders on the card, after a question
  nestang.py mv "/games/A.nes" /old     move to another folder, or rename. Never replaces a file
  nestang.py backup [folder]            copy everything in /saves to a new folder with date and time
  nestang.py log                        show the log messages, instead of PuTTY

  nestang.py shot game.png              picture of the running game
  nestang.py text                       text of the menu, as it is on the screen
  nestang.py menu down down a           press buttons in the menu. select+right opens and closes it
  nestang.py start /games/Zelda.nes     start a game
  nestang.py start --test /games/Zelda.nes
                                        the same for a test: without your save, and nothing is written to /saves
  nestang.py play 120 start:5 60 right+a:30 shot:game.png
                                        run the game for exactly 120 frames, then 5 with Start, and so on. More steps:
                                        state:F.ss1 save state, ram:F 2 KB work RAM, crc:F checksum of the work RAM for each
                                        frame that follows, @F steps from a file. With --hold the game stands still after it
  nestang.py resume                     let it run again
  nestang.py playback /games/Zelda.nes /playback/Demo.btn [--repeat]
                                        start a game and play recorded button presses at full speed, see tools/playback.py
  nestang.py reset                      reset the board, like Select + Down and B

Buttons: a b select start up down left right, for controller 1. a and b are the NES names.
The board must be on, with an SD card, in a menu or in a game. A running game stands still during the transfer.
Close PuTTY first: only one program can use the port. Needs only Python on Linux. The other side is firmware/serial.c.
"""
import argparse, fcntl, glob, os, random, re, struct, sys, termios, time, zlib

WAKE, BLOCK = b'\x10', 1024
FATFS = {1: 'SD card error', 2: 'file system error', 3: 'no SD card, or it cannot be read', 4: 'no such file', 5: 'no such folder',
         6: 'this name is not allowed', 7: 'access denied, or the card is full', 8: 'exists already', 10: 'the card is write protected', 13: 'no FAT file system on the card'}
OTHER = {100: 'the firmware did not understand the request', 101: 'the file on the card is not what was sent. The card may be failing',
         102: 'this is the save file of the running game. Load another game first', 103: 'exists already', 104: 'the card is full',
         105: 'no game is running', 106: 'the game has crashed: the 6502 does not run any more',
         107: 'this needs a newer FPGA build', 108: 'no save states for the mapper of this game'}
DENIED = {7: 'the folder is not empty, or the file is read-only', 100: 'not possible, or the board needs firmware build 10 or later'}
BUTTONS = {n: 1 << i for i, n in enumerate('a b select start up down left right'.split())}
PALETTE = bytes.fromhex('''
545454 001e74 081090 300088 440064 5c0030 540400 3c1800 202a00 083a00 004000 003c00 00323c 000000 000000 000000
989698 084cc4 3032ec 5c1ee4 8814b0 a01464 982220 783c00 545a00 287200 087c00 007628 006678 000000 000000 000000
eceeec 4c9aec 787cec b062ec e454ec ec58b4 ec6a64 d48820 a0aa00 74c400 4cd020 38cc6c 38b4cc 3c3c3c 000000 000000
eceeec a8ccec bcbcec d4b2ec ecaeec ecaed4 ecb4b0 e4c490 ccd278 b4de78 a8e290 98e2b4 a0d6e4 a0a2a0 000000 000000''')                # the same as in src/nes2hdmi.sv


class Error(Exception): pass


class Status(Error):
    def __init__(self, code, what, names={}):
        self.code = code
        super().__init__(f'{what}: {names.get(code) or FATFS.get(code) or OTHER.get(code) or "error " + str(code)}')


def find_port():
    ports = sorted(glob.glob('/dev/serial/by-id/usb-SIPEED_*-if01-port0'))
    if not ports: raise Error('No Tang board found. Is the USB cable connected? Or name the port with --port')
    if len(ports) > 1: raise Error('More than one board. Choose one with --port: ' + ', '.join(ports))
    return ports[0]


def other_users(port):
    """Programs that have the port open. They would steal bytes"""
    real, found = os.path.realpath(port), []
    for fd in glob.glob('/proc/[0-9]*/fd/*'):
        try:
            if os.path.realpath(fd) == real and fd.split('/')[2] != str(os.getpid()):
                found.append(open(f'/proc/{fd.split("/")[2]}/comm').read().strip())
        except OSError: pass
    return sorted(set(found))


class Board:
    def __init__(self, port, slow=1, check=True):
        self.slow, self.seq, self.repeats, self.connected, self.end = slow, random.randrange(256), 0, False, b''
        users = other_users(port) if check else []
        if users: raise Error(f'{port} is in use by {", ".join(users)}. Close it first')
        try:
            self.fd = os.open(port, os.O_RDWR | os.O_NOCTTY | os.O_NONBLOCK)
            if check: fcntl.ioctl(self.fd, termios.TIOCEXCL)
        except OSError as e: raise Error(f'Cannot open {port}: {e.strerror}')
        a = termios.tcgetattr(self.fd)
        a[0] = a[1] = a[3] = 0                                              # raw
        a[2] = termios.CS8 | termios.CREAD | termios.CLOCAL
        a[4] = a[5] = termios.B115200
        a[6][termios.VMIN] = a[6][termios.VTIME] = 0
        termios.tcsetattr(self.fd, termios.TCSANOW, a)
        termios.tcflush(self.fd, termios.TCIOFLUSH)

    def read(self, n, deadline):
        out = b''
        while len(out) < n:
            try: d = os.read(self.fd, n - len(out))
            except BlockingIOError: d = b''
            if d: out += d
            elif time.monotonic() > deadline: return None
            else: time.sleep(0.0005)
        return out

    def write(self, d):
        while d:
            try: d = d[os.write(self.fd, d):]
            except BlockingIOError: time.sleep(0.001)

    def frame(self, seconds):
        """The next undamaged frame as (type, seq, data), or None. Gives up early if the board stops in a damaged one"""
        deadline = time.monotonic() + seconds * self.slow
        buf, started = b'', False
        while True:
            i = buf.find(b'\xa5')
            buf = buf[i:] if i >= 0 else b''
            need = 9
            if len(buf) >= 5:
                n = struct.unpack_from('<H', buf, 3)[0]
                if n > BLOCK + 8:
                    buf = buf[1:]
                    continue
                need = n + 9
            if len(buf) >= need:
                if zlib.crc32(buf[1:need - 4]) == struct.unpack_from('<I', buf, need - 4)[0]:
                    return chr(buf[1]), buf[2], buf[5:need - 4]
                buf = buf[1:]                                               # not a frame, or damaged
                continue
            d = self.read(1, min(deadline, time.monotonic() + 0.3 * self.slow) if started else deadline)
            if d is None: return None
            buf += d
            started = True

    def connect(self):
        for _ in range(50):
            self.write(WAKE)
            f = self.frame(0.2)
            if f and f[0] == 'H':
                if f[2][0] != 1: raise Error(f'The firmware uses version {f[2][0]} of the transfer, this program version 1')
                time.sleep(0.02 * self.slow)
                termios.tcflush(self.fd, termios.TCIFLUSH)
                self.connected = True
                return
        raise Error('No answer from the board. Is it on, in a menu or game, and does it have firmware build 6 or later?')

    def request(self, kind, data=b'', what='', seconds=2, tries=8):
        """Send a request until it is answered. The firmware does not carry out the same one twice"""
        self.seq = (self.seq + 1) & 255
        body = kind.encode() + struct.pack('<BH', self.seq, len(data)) + data
        packet = b'\xa5' + body + struct.pack('<I', zlib.crc32(body))
        for k in range(tries):
            if k:
                self.repeats += 1
                if self.repeats == 1: print('\n(damaged data, sending again)', file=sys.stderr)
            self.write(packet)
            end = time.monotonic() + seconds * self.slow
            while (left := (end - time.monotonic()) / self.slow) > 0:
                f = self.frame(left)
                if not f or f[0] == 'N': break
                if f[0] == 'R' and f[1] == self.seq and f[2]:
                    if f[2][0]: raise Status(f[2][0], what)
                    return f[2][1:]
        raise Error(f'{what}: the board does not answer any more')

    def close(self):
        if self.connected:
            self.connected = False
            try: self.request('X', self.end, seconds=1, tries=2)
            except (Error, OSError): pass                                   # it stops by itself after 3 seconds

    # ---- files

    def name(self, path):
        try: b = path.encode('cp437')
        except UnicodeEncodeError: raise Error(f'{path}: the firmware does not support some of these characters')
        if len(b) > 240: raise Error(path + ': the name is too long')
        return b

    def ls(self, path):
        d, out = self.request('L', self.name(path), path, 5), []
        while d:
            while d:
                attr, size, tm = struct.unpack_from('<BII', d)
                n, d = d[9:].split(b'\0', 1)
                out.append((n.decode('cp437'), bool(attr & 16), size, tm))
            d = self.request('l', what=path, seconds=5)
        return sorted(out, key=lambda e: (not e[1], e[0].lower()))

    def get(self, path, target):
        size, tm = struct.unpack('<II', self.request('G', self.name(path), path, 5))
        tmp, pos, bar = target + '.part', 0, Progress(path, size)
        try:
            with open(tmp, 'wb') as f:
                while pos < size:
                    d = self.request('g', struct.pack('<I', pos), path)
                    if not d: raise Error(path + ': the file ended early')
                    f.write(d)
                    pos += len(d)
                    bar.show(pos)
            os.replace(tmp, target)
        finally:
            if os.path.exists(tmp): os.remove(tmp)
        if tm: os.utime(target, (from_fat(tm),) * 2)
        bar.done()

    def put(self, source, path, overwrite):
        with open(source, 'rb') as f: data = f.read()
        self.request('P', struct.pack('<IB', len(data), overwrite) + self.name(path), path, 5)
        bar = Progress(path, len(data))
        for pos in range(0, len(data), BLOCK):
            self.request('p', struct.pack('<I', pos) + data[pos:pos + BLOCK], path, 4)
            bar.show(pos + BLOCK)
        # the firmware reads the whole file from the card again
        self.request('C', struct.pack('<IIB', zlib.crc32(data), to_fat(os.path.getmtime(source)), overwrite), path, 5 + len(data) / 20000, 3)
        bar.done('checked')

    def mkdir(self, path):
        try: self.request('M', self.name(path), path, 5)
        except Status as e:
            if e.code != 8: raise

    def change(self, kind, data, what):
        try: self.request(kind, data, what, 10)
        except Status as e: raise Status(e.code, what, DENIED) from None
        print(what)

    def is_folder(self, path):
        try: self.request('L', self.name(path), path, 5)
        except Status as e:
            if e.code in (4, 5): return False
            raise
        return True

    def rm(self, path): self.change('U', self.name(path), 'delete ' + path)

    def mv(self, path, target): self.change('V', self.name(path) + b'\0' + self.name(target), f'move {path} to {target}')

    # ---- control

    def picture(self):
        out = bytearray()
        while len(out) < 256 * 240:
            d, i = self.request('F', struct.pack('<I', len(out)), 'picture'), 0
            while i < len(d):
                if d[i] & 0x40: out += bytes([d[i] & 63]) * (d[i + 1] + 3); i += 2
                else: out.append(d[i]); i += 1
        return bytes(out)

    def shot(self, path):
        p = self.picture()
        chunk = lambda t, d: struct.pack('>I', len(d)) + t + d + struct.pack('>I', zlib.crc32(t + d))
        write_file(path, b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', struct.pack('>IIBBBBB', 256, 240, 8, 3, 0, 0, 0)) + chunk(b'PLTE', PALETTE) +
                   chunk(b'IDAT', zlib.compress(b''.join(b'\0' + p[y:y + 256] for y in range(0, len(p), 256)), 9)) + chunk(b'IEND', b''))

    def memory(self, address, size):
        return b''.join(self.request('m', struct.pack('<IH', address + i, min(BLOCK, size - i)), 'memory') for i in range(0, size, BLOCK))

    def state(self, path):
        a, n, a2, n2 = struct.unpack('<4I', self.request('D', what='save state', seconds=5))
        write_file(path, self.memory(a, n) + self.memory(a2, n2))

    def text(self):
        d = self.request('T', what='text')
        return bool(d[0]), [d[1 + y * 32:33 + y * 32].decode('cp437').replace('\0', ' ').rstrip() for y in range(28)]

    def play(self, steps):
        crc, frame = None, 0
        for kind, value, n in steps:
            if kind == 'shot': self.shot(value)
            elif kind == 'state': self.state(value)
            elif kind == 'ram': write_file(value, self.memory(0x580000, 2048))
            elif kind == 'crc': crc = open(value, 'w')
            while kind == 'run' and n > 0:
                k = min(n, 200)
                d = self.request('K', struct.pack('<HHHB', value, 0, k, crc is not None), f'frame {frame}', 3 + k / 30)
                if crc:
                    for i, c in enumerate(struct.unpack(f'<{k}I', d)): print(frame + i + 1, f'{c:08x}', file=crc)
                n -= k; frame += k
        if crc: crc.close()
        print(f'{frame} frames')


def write_file(path, data):
    with open(path, 'wb') as f: f.write(data)
    print(f'{path}  {len(data):,} bytes')


def buttons(text):
    v = 0
    for b in text.lower().split('+'):
        if b not in BUTTONS: raise Error(f'{text}: the buttons are {" ".join(BUTTONS)}')
        v |= BUTTONS[b]
    return v


def parse_steps(words):
    out = []
    for w in words:
        a, _, b = w.partition(':')
        if w[0] == '@':
            with open(w[1:]) as f: out += parse_steps(x for line in f for x in line.split('#')[0].split())
        elif a in ('shot', 'state', 'ram', 'crc') and b: out.append((a, b, 0))
        elif w.isdigit(): out.append(('run', 0, int(w)))
        elif b.isdigit(): out.append(('run', buttons(a), int(b)))
        else: raise Error(f'{w}: not a step. Examples: 120 right+a:30 shot:game.png')
    return out


class Progress:
    def __init__(self, name, size): self.name, self.size, self.t0, self.tty = name, size, time.monotonic(), sys.stdout.isatty()
    def show(self, pos):
        if self.tty: print(f'\r{self.name}  {min(100, pos * 100 // max(1, self.size))}%', end='', flush=True)
    def done(self, extra=''):
        t = time.monotonic() - self.t0
        print(('\r' if self.tty else '') + f'{self.name}  {self.size:,} bytes, {t:.1f} s' + (', ' + extra if extra else ''), flush=True)


def to_fat(t):
    y, mo, d, h, mi, s = time.localtime(t)[:6]
    return 0 if y < 1980 else (y - 1980) << 25 | mo << 21 | d << 16 | h << 11 | mi << 5 | s >> 1


def from_fat(v):
    return time.mktime((1980 + (v >> 25), v >> 21 & 15, v >> 16 & 31, v >> 11 & 31, v >> 5 & 63, (v & 31) * 2, 0, 0, -1))


def card_path(p): return '/' + '/'.join(x for x in p.split('/') if x)


def show_log(port, opt):
    b = Board(port, opt.slow, not opt.port_shared)
    print('Log messages of the board. Stop with Ctrl+C', file=sys.stderr)
    while True:
        try: d = os.read(b.fd, 4096)
        except BlockingIOError: d = b''
        if d:
            sys.stdout.write(d.decode('ascii', 'replace').replace('\r', ''))
            sys.stdout.flush()
        else: time.sleep(0.02)


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument('--port', help='serial port (default: the Tang board)')
    p.add_argument('--slow', type=float, default=1, help=argparse.SUPPRESS)             # the simulator is not real time
    p.add_argument('--port-shared', action='store_true', help=argparse.SUPPRESS)        # the simulator keeps its end open
    s = p.add_subparsers(dest='cmd', required=True)
    s.add_parser('info')
    c = s.add_parser('ls'); c.add_argument('path', nargs='?', default='/')
    c = s.add_parser('put'); c.add_argument('files', nargs='+'); c.add_argument('--to', metavar='FOLDER'); c.add_argument('--force', action='store_true', help='replace existing files')
    c = s.add_parser('get'); c.add_argument('files', nargs='+'); c.add_argument('--to', metavar='FOLDER', default='.'); c.add_argument('--force', action='store_true', help='replace existing files')
    c = s.add_parser('rm'); c.add_argument('paths', nargs='+'); c.add_argument('--yes', action='store_true', help='do not ask')
    c = s.add_parser('mv'); c.add_argument('paths', nargs='+', metavar='path'); c.add_argument('target')
    c = s.add_parser('backup'); c.add_argument('folder', nargs='?', default=os.environ.get('NESTANG_CLAUDE', os.path.dirname(os.path.dirname(os.path.abspath(__file__)))) + '/nestang_saves')
    s.add_parser('log')
    c = s.add_parser('shot'); c.add_argument('file')
    s.add_parser('text')
    c = s.add_parser('menu'); c.add_argument('buttons', nargs='+')
    c = s.add_parser('playback'); c.add_argument('game'); c.add_argument('file'); c.add_argument('--repeat', action='store_true', help='again and again, until a button is pressed')
    c = s.add_parser('start'); c.add_argument('game'); c.add_argument('--test', action='store_true', help='without your save, and nothing is written to /saves')
    c = s.add_parser('play'); c.add_argument('steps', nargs='+'); c.add_argument('--hold', action='store_true', help='the game stands still afterwards')
    s.add_parser('resume'); s.add_parser('reset')
    opt = p.parse_args()

    port = opt.port or find_port()
    if opt.cmd == 'log': return show_log(port, opt)

    # find mistakes before the game is stopped
    if opt.cmd == 'put':
        plan = []
        for f in opt.files:
            if not os.path.isfile(f): raise Error(f + ': no such file on the PC')
            folder = opt.to or ('/games' if f.lower().endswith('.nes') else '/playback' if f.lower().endswith('.btn') else '/saves' if re.search(r'\.(srm|ss\d|fc\d|ss\d\.bmp)$', f.lower()) else None)
            if not folder: raise Error(f + ': which folder? Use --to')
            plan.append((f, card_path(folder), card_path(folder + '/' + os.path.basename(f))))
    if opt.cmd == 'get':
        plan = [(card_path(f), os.path.join(opt.to, card_path(f).split('/')[-1])) for f in opt.files]
        if not os.path.isdir(opt.to): raise Error(opt.to + ': no such folder on the PC')
        for _, t in plan:
            if os.path.exists(t) and not opt.force: raise Error(t + ' exists already on the PC. Use --force to replace it')

    if opt.cmd in ('rm', 'mv'):
        paths = [card_path(f) for f in opt.paths]
        if '/' in paths: raise Error('/ is the whole card')
    if opt.cmd == 'rm' and not opt.yes:                     # before the game is stopped
        print('Delete from the card, for good?', *paths, sep='\n  ')
        if not sys.stdin.isatty(): raise Error('nothing deleted. Without a terminal use --yes')
        if input('y or n: ').strip().lower() not in ('y', 'yes'): raise Error('nothing deleted')

    if opt.cmd == 'play': steps = parse_steps(opt.steps)
    if opt.cmd == 'menu': presses = [buttons(x) for x in opt.buttons]

    b = Board(port, opt.slow, not opt.port_shared)
    failed = 0
    try:
        b.connect()
        if opt.cmd == 'info':
            d = b.request('I', what='info')
            tag, fpga = d[3:].split(b'\0', 1)
            print('Firmware build:', tag.decode())
            print('FPGA build:', fpga and int.from_bytes(fpga, 'little') or 'old')
            print('Core:', {1: 'NES', 2: 'SNES', 3: 'GBA', 4: 'MD'}.get(d[1], d[1]))
            print(['No game is running', 'A game is running', 'A game is running in test mode: nothing is saved'][d[2]])
        elif opt.cmd == 'ls':
            for n, folder, size, tm in b.ls(card_path(opt.path)):
                print(f'{"folder" if folder else format(size, ","):>12}  {n}{"/" if folder else ""}')
        elif opt.cmd == 'shot': b.shot(opt.file)
        elif opt.cmd == 'text':
            visible, lines = b.text()
            print('\n'.join(lines).strip('\n') if visible else '(no menu on the screen)')
        elif opt.cmd == 'menu':
            b.request('J', b''.join(struct.pack('<HHHH', x, 20, 0, 50) for x in presses), 'menu')
        elif opt.cmd == 'start':
            try: b.request('o' if opt.test else 'O', b.name(card_path(opt.game)), opt.game, 5)
            except Status as e: raise Status(e.code, opt.game, DENIED if opt.test else {}) from None
        elif opt.cmd == 'playback':
            try: b.request('B', bytes([opt.repeat]) + b.name(card_path(opt.file)) + b'\0' + b.name(card_path(opt.game)), opt.game, 5)
            except Status as e: raise Status(e.code, opt.game, {100: 'not possible, or the board needs firmware build 26', 101: 'the playback file is missing or damaged'}) from None
        elif opt.cmd == 'rm':
            for f in paths:
                try: b.rm(f)
                except Status as e: failed += 1; print(e, file=sys.stderr)
        elif opt.cmd == 'mv':
            target = card_path(opt.target)
            same = len(paths) == 1 and paths[0].lower() == target.lower()               # only upper and lower case
            into = not same and (target == '/' or b.is_folder(target))
            if not into and (len(paths) > 1 or opt.target.endswith('/')): raise Error(target + ': no such folder on the card')
            for f in paths:
                try: b.mv(f, card_path(target + '/' + f.split('/')[-1]) if into else target)
                except Status as e: failed += 1; print(e, file=sys.stderr)
        elif opt.cmd == 'play':
            b.end = b'\1' if opt.hold else b'\2'
            b.play(steps)
        elif opt.cmd == 'resume': b.end = b'\2'
        elif opt.cmd == 'reset': b.request('Z', what='reset')
        elif opt.cmd == 'put':
            for folder in sorted({x[1] for x in plan}):
                if folder != '/':
                    for k in range(2, folder.count('/') + 2): b.mkdir('/'.join(folder.split('/')[:k]))
            for f, _, path in plan:
                try: b.put(f, path, opt.force)
                except Status as e:
                    failed += 1
                    print(e, '- use --force to replace it' if e.code == 103 else '', file=sys.stderr)
        elif opt.cmd == 'get':
            for path, target in plan:
                try: b.get(path, target)
                except Status as e: failed += 1; print(e, file=sys.stderr)
        elif opt.cmd == 'backup':
            files = [e for e in b.ls('/saves') if not e[1]]
            folder = os.path.join(os.path.expanduser(opt.folder), time.strftime('%Y-%m-%d_%H%M%S'))
            os.makedirs(folder)
            for n, *_ in files: b.get('/saves/' + n, os.path.join(folder, n))
            print(f'{len(files)} files in {folder}')
    finally: b.close()
    if b.repeats: print(f'{b.repeats} blocks were sent again', file=sys.stderr)
    return 1 if failed else 0


if __name__ == '__main__':
    try: sys.exit(main())
    except Error as e: sys.exit(f'nestang: {e}')
    except OSError as e: sys.exit(f'nestang: {e.filename or "Connection to the board lost"}: {e.strerror}')
    except KeyboardInterrupt: sys.exit('\nStopped')
