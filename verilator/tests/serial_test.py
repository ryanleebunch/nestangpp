#!/usr/bin/env python3
"""Tests of the typed commands and Y-modem (firmware/terminal.c) with the programs sb and rb of the package lrzsz.

  serial_test.py                  the C code as a program on the PC (serial_host/), a minute
  serial_test.py --port /dev/...  the real board. Uses only the folder /ytest on the card, and deletes it afterwards. Close PuTTY first
  serial_test.py --port NAME --slow 100      the simulator, started with --serial NAME. The menu has to be open

--lrzsz DIR if sb and rb are not installed but unpacked somewhere. Needs mtools and g++ without --port.
"""
from concurrent.futures import ThreadPoolExecutor
import argparse, os, random, re, select, shutil, signal, subprocess, sys, tempfile, termios, time
HERE = os.path.dirname(os.path.abspath(__file__)); ROOT = os.path.dirname(os.path.dirname(HERE))


class Terminal:
    def __init__(self, port, slow):
        self.port, self.slow = port, slow
        self.fd = os.open(port, os.O_RDWR | os.O_NOCTTY)
        a = termios.tcgetattr(self.fd)
        a[0] = a[1] = a[3] = 0; a[2] = termios.CS8 | termios.CREAD | termios.CLOCAL; a[4] = a[5] = termios.B115200
        a[6][termios.VMIN] = 1; a[6][termios.VTIME] = 0
        termios.tcsetattr(self.fd, termios.TCSANOW, a)

    def write(self, text): os.write(self.fd, text if isinstance(text, bytes) else text.encode())

    def read(self, until, seconds=5):
        out, end = b'', time.time() + seconds * self.slow
        while time.time() < end and not re.search(until, out.decode('latin1')):
            if select.select([self.fd], [], [], 0.05)[0]: out += os.read(self.fd, 4096)
        return out.decode('latin1').replace('\r', '')

    def open(self):                     # Enter until the prompt comes. More than one, because the line may hold other characters
        for _ in range(10):
            self.write('\r')
            if self.read('> $', 1).endswith('> '): return
        raise RuntimeError('no prompt')

    def cmd(self, line, until='\n> $', seconds=5):
        self.write(line + '\r')
        return self.read(until, seconds)

    def answer(self, key):              # to (y/n), without Enter
        self.write(key)
        return self.read('\n> $')

    def transfer(self, line, program, files, cwd):
        for _ in range(20):             # the command itself can be damaged by --noise
            if 'Now ' in self.cmd(line, r'Now .*\n|\n> $'): break
        else: raise RuntimeError('the command does not start')
        r = subprocess.run([opt.lrzsz + program, *(['-t', '600'] if self.slow > 1 else []), *files], cwd=cwd, stdin=self.fd, stdout=self.fd, stderr=subprocess.PIPE, timeout=300 * self.slow ** 0.5)
        return r.returncode, self.read('\n> $', 8)


last = time.time()


def check(name, ok, info=''):
    global failed, last
    failed += not ok; sec, last = time.time() - last, time.time()
    print(('ok      ' if ok else 'FAILED  ') + name + f' ({sec:.0f} s)' + (f'   {info!r}' if not ok else ''), flush=True)


def on_card(image, name):           # [ is a wildcard for mtools
    return subprocess.run(['mtype', '-i', image, '::ytest/' + name.replace('[', '?').replace(']', '?')], capture_output=True).stdout


def files(d, small=False):
    r = random.Random(5); out = {}
    for name, size in (('empty.nes', 0), ('one.nes', 1), ('Block 128.nes', 128), ('b129.nes', 129), ('b1023.nes', 1023), ('b1024.nes', 1024), ('b1025.nes', 1025),
                       ('control.bin', 3000), ('Long name, with (brackets) [!] ' + 'x' * 70 + '.nes', 2048), ('game.nes', 40976)):
        if small and size > 1025: continue
        out[name] = bytes([4, 24, 24, 24, 26, 1, 2, 16, 17, 19, 3, 21] * 250) if name == 'control.bin' else r.randbytes(size)
        with open(f'{d}/{name}', 'wb') as f: f.write(out[name])
        os.utime(f'{d}/{name}', (1709210096, 1709210096))           # 2024-02-29 12:34:56
    return out


def tests(t, tmp, small, image=None):
    src, dst = tmp + '/src', tmp + '/dst'
    os.makedirs(src); os.makedirs(dst); data = files(src, small)
    t.open()
    if opt.port: t.cmd('mkdir /ytest')
    else: check('mkdir', 'Done' in t.cmd('mkdir /ytest'))
    code, text = t.transfer('receive /ytest', 'sb', ['-k', *data], src)
    total = f'{sum(map(len, data.values())):,}'
    check(f'{len(data)} files to the board', code == 0 and f'{len(data)} files, {total} bytes' in text, text)
    text = t.cmd('ls ytest', '\n> $', 10)
    check('ls', all(re.search(f'{len(d):,}  ' + re.escape(n), text) for n, d in data.items()) and f'{len(data)} files, 0 folders' in text, text)
    if image:
        good = [n for n, d in data.items() if on_card(image, n) == d]
        check('the card has the same files', len(good) == len(data), good)
        text = subprocess.run(['mdir', '-i', image, '::ytest/one.nes'], capture_output=True, text=True).stdout
        check('date and time', '2024-02-29  12:34' in text, text)
    code, text = t.transfer('send /ytest', 'rb', [], dst)
    good = [n for n, d in data.items() if os.path.exists(f'{dst}/{n}') and open(f'{dst}/{n}', 'rb').read() == d]
    check(f'{len(data)} files back to the PC', code == 0 and len(good) == len(data), (good, text))
    code, text = t.transfer('receive /ytest', 'sb', ['one.nes'], src)
    check('an existing file is refused', code != 0 and 'exists already' in text, text)
    with open(src + '/one.nes', 'wb') as f: f.write(b'changed')
    code, text = t.transfer('receive -f /ytest', 'sb', ['one.nes'], src)
    check('receive -f replaces it', code == 0 and '1 file, 7 bytes' in text, text)
    os.remove(dst + '/one.nes'); code, text = t.transfer('send /ytest/one.nes', 'rb', [], dst)
    check('one file back', code == 0 and open(dst + '/one.nes', 'rb').read() == b'changed', text)
    check('rename', 'Done' in t.cmd('rename "/ytest/Block 128.nes" "/ytest/new name.nes"') and 'new name.nes' in t.cmd('ls /ytest', '\n> $', 10))
    long = 'y' * 180 + '.nes'          # sb cannot send such a name, but the board can
    t.cmd(f'rename /ytest/b1025.nes /ytest/{long}'); code, text = t.transfer('send /ytest/' + long, 'rb', [], dst)
    check('a very long name', code == 0 and os.path.exists(f'{dst}/{long}') and open(f'{dst}/{long}', 'rb').read() == data['b1025.nes'], text); t.cmd(f'rename /ytest/{long} /ytest/b1025.nes')
    check('rename needs two names', 'missing' in t.cmd('rename /ytest/a'))
    check('backspace and cursor keys', 'Done' in t.cmd('mkdux\x7f\x7fir \x1b[A/ytest/sub'))
    check('receive into a missing folder', 'no such folder' in t.cmd('receive /nothere'))
    check('send a missing file', 'no such file' in t.cmd('send /ytest/nothere'))
    t.cmd('receive /ytest', 'Now .*\n'); check('Ctrl-C stops the waiting', 'cancelled' in t.cmd('\x03'))
    check('delete asks, and n keeps it', '(y/n)' in t.cmd('delete /ytest/one.nes', r'\(y/n\) $') and 'n\n' in t.answer('n') and 'one.nes' in t.cmd('ls /ytest', '\n> $', 10))
    check('unknown command', 'Unknown' in t.cmd('format'))
    if image:
        check('the save of the running game is safe', 'running game' in t.cmd('delete /saves/InUse.srm', r'\(y/n\) $') + t.answer('y'))
        text = t.cmd('help'); check('help', 'receive -f' in text and 'exit' in text, text)
    for f in ['sub', *('new name.nes' if n == 'Block 128.nes' else n for n in data)]:
        t.cmd(f'delete /ytest/{f}', r'\(y/n\) $'); t.answer('y')
    t.cmd('delete /ytest', r'\(y/n\) $'); check('delete everything again', 'Deleted' in t.answer('y'))
    t.write('exit\r'); check('exit', 'goes on' in t.read('again'))


def old_protocol(t, tmp, image):
    """tools/nestang.py must still work, also when it starts while somebody types"""
    run = lambda *a: subprocess.run([sys.executable, '-B', ROOT + '/tools/nestang.py', '--port', t.port, '--port-shared', *a], cwd=tmp, capture_output=True, text=True)
    with open(tmp + '/tool.nes', 'wb') as f: f.write(random.Random(9).randbytes(5000))
    a = run('put', 'tool.nes', '--to', '/tool'); b = run('put', 'tool.nes', '--to', '/tool'); os.rename(tmp + '/tool.nes', tmp + '/before.nes')
    c = run('get', '/tool/tool.nes'); same = os.path.exists(tmp + '/tool.nes') and open(tmp + '/tool.nes', 'rb').read() == open(tmp + '/before.nes', 'rb').read()
    check('tools/nestang.py: put and get', not a.returncode and not c.returncode and same, a.stderr + c.stderr)
    check('tools/nestang.py: an existing file is refused', b.returncode != 0 and 'exists' in b.stderr + b.stdout, b.stderr)
    m = run('mv', '/tool/tool.nes', '/tool/x.nes'); k = run('rm', '--yes', '/tool/x.nes'); n = run('rm', '--yes', '/tool'); l = run('ls', '/')
    check('tools/nestang.py: mv, rm, ls', not (m.returncode or k.returncode or n.returncode or l.returncode) and 'tool' not in l.stdout, m.stderr + k.stderr + n.stderr + l.stdout)
    t.open(); i = run('info'); check('tools/nestang.py starts while the commands are open', '24 test' in i.stdout, i.stderr + i.stdout)
    t.write('AT\r'); check('a line with other text does not start anything', t.read('.', 0.5) == '')


def build(d):
    fw = ROOT + '/firmware'
    os.makedirs(d + '/fatfs')
    for f in ('host.cpp', 'picorv32.h'): shutil.copy(f'{HERE}/serial_host/{f}', d)
    for f in ('serial.c', 'terminal.c', 'serial.h', 'firmware.h', 'playback.h'): shutil.copy(f'{fw}/{f}', d)
    for f in ('ff.c', 'ffunicode.c', 'ff.h', 'ffconf.h', 'diskio.h'): shutil.copy(f'{fw}/fatfs/{f}', d + '/fatfs')
    san = ['-g', '-O1', '-fsanitize=address,undefined', '-fno-sanitize-recover']
    for f in ('ff', 'ffunicode'): subprocess.run(['gcc', *san, '-c', f'fatfs/{f}.c', '-o', f'{f}.o'], cwd=d, check=True)
    subprocess.run(['g++', *san, '-fpermissive', '-w', '-Ifatfs', '-I.', '-x', 'c++', 'host.cpp', 'serial.c', 'terminal.c', '-x', 'none', 'ff.o', 'ffunicode.o', '-o', 'host'], cwd=d, check=True)


def host(tmp, exe, noise):
    image, link = f'{tmp}/card.img', f'{tmp}/port'
    with open(image, 'wb') as f: f.truncate(64 << 20)
    subprocess.run(['mformat', '-i', image, '-F', '::'], check=True)
    subprocess.run(['mmd', '-i', image, '::saves'], check=True)
    subprocess.run(['mcopy', '-i', image, '-', '::saves/InUse.srm'], input=b'save', check=True)
    p = subprocess.Popen([exe, image, link, str(noise)], stderr=open(f'{tmp}/err.txt', 'w'))
    while not os.path.islink(link): time.sleep(0.01)
    return p, image, link


def noisy(exe, tmp, noise):
    """Damage bytes in both directions. A transfer may give up, but a file that arrives must be right"""
    p, image, link = host(tmp, exe, noise); t = Terminal(link, 1)
    src, dst = tmp + '/src', tmp + '/dst'; os.makedirs(src); os.makedirs(dst); data = files(src); done = []
    t.open(); subprocess.run(['mmd', '-i', image, '::ytest'], check=True)
    for i, (name, d) in enumerate(list(data.items())[-3:] * 2):
        code, text = t.transfer('receive -f /ytest', 'sb', ['-k', name], src)
        there = on_card(image, name)
        if code == 0 and there != d: check('noise', False, f'{name} is damaged on the card'); break
        c2, _ = t.transfer(f'send /ytest/{name}', 'rb', ['-y'], dst) if code == 0 else (1, '')
        if c2 == 0 and open(f'{dst}/{name}', 'rb').read() != d: check('noise', False, f'{name} is damaged on the PC'); break
        done += [code == 0, c2 == 0]
    else: check(f'1 of {noise} bytes damaged: {sum(done)} of {len(done)} transfers complete, no damaged file', sum(done) >= len(done) * 0.7)
    p.terminate(); p.wait()


def main():
    global opt, failed
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument('--port'); p.add_argument('--slow', type=float, default=1); p.add_argument('--small', action='store_true', help='only small files')
    p.add_argument('--lrzsz', default=''); p.add_argument('--no-noise', action='store_true')
    opt = p.parse_args(); failed = 0
    if opt.lrzsz: opt.lrzsz = os.path.abspath(opt.lrzsz) + '/'
    if not shutil.which(opt.lrzsz + 'sb'): sys.exit('sb is missing (package lrzsz)')
    with tempfile.TemporaryDirectory() as tmp:
        if opt.port: tests(Terminal(opt.port, opt.slow), tmp, opt.small)
        else:
            build(tmp + '/build'); exe = tmp + '/build/host'; os.makedirs(tmp + '/a')
            p, image, link = host(tmp + '/a', exe, 0)
            tests(Terminal(link, 1), tmp + '/a', False, image)
            old_protocol(Terminal(link, 1), tmp + '/a', image)
            check('no program error', p.poll() is None, open(tmp + '/a/err.txt').read()[-1500:]); p.terminate(); p.wait()
            check('the card has no errors', subprocess.run(['fsck.vfat', '-n', image], capture_output=True).returncode == 0)
            def one(n):
                os.makedirs(f'{tmp}/n{n}'); noisy(exe, f'{tmp}/n{n}', n)
                err = open(f'{tmp}/n{n}/err.txt').read(); check(f'no program error with 1 of {n}', not err, err[-1500:])
            if not opt.no_noise:
                with ThreadPoolExecutor(3) as ex: list(ex.map(one, (20000, 8000, 4000)))
    print('All ok' if not failed else f'{failed} FAILED'); sys.exit(failed > 0)


if __name__ == '__main__': main()
