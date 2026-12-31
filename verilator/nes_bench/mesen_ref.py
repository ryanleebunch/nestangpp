#!/usr/bin/env python3
"""Runs ROMs in the emulator Mesen2 without a window, to see how the picture should look. Mesen2 has exact timing, FCEUX has not.

  mesen_ref.py --out DIR --frames 900 [--press 120:start] game.nes ...

Writes NAME.png and prints the last frame in which the picture changed. Uses its own settings folder in DIR, so your settings and
saves are left alone. Needs Pillow, and Mesen2 with Lua (--mesen).
"""
import argparse, os, shutil, struct, subprocess
from PIL import Image
ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
ap.add_argument('roms', nargs='+'); ap.add_argument('--out', required=True); ap.add_argument('--frames', type=int, default=900)
ap.add_argument('--press', action='append', default=[], help='FRAME:BUTTON, held for 10 frames')
ap.add_argument('--mesen', default=os.environ.get('MESEN', 'Mesen'), help='the program, if it is not in the PATH. Or set MESEN')
opt = ap.parse_args(); out = os.path.abspath(opt.out); home = out + '/mesen_home'
if not os.path.exists(home):
    old = os.path.expanduser('~/.config/Mesen2/settings.json'); os.makedirs(home + '/.config/Mesen2')
    if os.path.exists(old): shutil.copy(old, home + '/.config/Mesen2')      # without it Mesen shows its first start window
press = ','.join('{%d,"%s"}' % (int(a), b) for a, b in (p.split(':') for p in opt.press))
for rom in opt.roms:
    name = os.path.basename(rom)[:-4]; o = f'{out}/{name}'
    with open(o + '.lua', 'w') as f: f.write(f'local OUT,N,PRESS=[[{o}]],{opt.frames},{{{press}}}\n' + '''
local n,last,prev=0,0,nil
local function on(k) for _,p in ipairs(PRESS) do if n>=p[1] and n<p[1]+10 and p[2]==k then return true end end return false end
emu.addEventCallback(function() local t={}; for _,k in ipairs{"a","b","start","select","up","down","left","right"} do t[k]=on(k) end emu.setInput(t,0) end, emu.eventType.inputPolled)
emu.addEventCallback(function() n=n+1
  if n%5==0 then local b,t=emu.getScreenBuffer(),{}; for i=1,#b,3 do t[#t+1]=b[i]&0xffffff end
    local s=table.concat(t,","); if s~=prev then last=n; prev=s end end
  if n>=N then local h,b=io.open(OUT..".pix","wb"),emu.getScreenBuffer(); h:write(string.pack("<I4",last)); for i=1,#b do h:write(string.pack("<I4",b[i]&0xffffff)) end; h:close(); emu.stop(0) end
end, emu.eventType.endFrame)
''')
    env = dict(os.environ, HOME=home, XDG_CONFIG_HOME=home + '/.config')
    if os.path.exists(o + '.pix'): os.remove(o + '.pix')
    p = subprocess.run([os.path.expanduser(opt.mesen), '--testRunner', '--timeout=50', '--doNotSaveSettings',
                        '--debug.scriptWindow.allowIoOsAccess=true', o + '.lua', os.path.abspath(rom)], env=env, capture_output=True, text=True, timeout=70)
    os.remove(o + '.lua')
    if not os.path.exists(o + '.pix'): print(f'{name}: failed (code {p.returncode})', (p.stdout + p.stderr)[-300:]); continue
    d = open(o + '.pix', 'rb').read(); os.remove(o + '.pix')
    im = Image.new('RGB', (256, 240)); im.putdata([(c >> 16, c >> 8 & 255, c & 255) for c in struct.unpack_from(f'<{256 * 240}I', d, 4)]); im.save(o + '.png')
    print(f'{name}: last change in frame {struct.unpack_from("<I", d)[0]}')
