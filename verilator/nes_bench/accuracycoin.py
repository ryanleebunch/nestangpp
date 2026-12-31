#!/usr/bin/env python3
"""Runs tests of AccuracyCoin in the fast test bench, several simulators at once, and prints the failures.

  accuracycoin.py obj/Vtop all            all 147 tests, about half an hour
  accuracycoin.py obj/Vtop 14 13.9 19.5-6 page 14, one test, two tests in one run

A few tests need what the one before them left behind: 19.6 fails alone and has to run as 19.5-6, 20.6 as 20.1-6, 19.4 as 19.1-4.
21.4 and 22.4 do not finish as 21.3-4 and 22.3-4, but with their whole page or alone.
Code 0 means that the test did not finish. The ROM: https://github.com/100thCoin/AccuracyCoin
It is expected as nes_test_roms/accuracycoin/AccuracyCoin.nes in the project folder, or in $NESTANG_CLAUDE if that is set. --rom gives another place.
"""
import sys,os,argparse,subprocess,concurrent.futures as cf
ROOT=os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
ap=argparse.ArgumentParser(description=__doc__,formatter_class=argparse.RawDescriptionHelpFormatter)
ap.add_argument('sim'); ap.add_argument('tests',nargs='+'); ap.add_argument('-j',type=int,default=8,help='simulators at once'); ap.add_argument('--frames',default='1800',help='limit for each')
ap.add_argument('--out',default='out_accuracycoin'); ap.add_argument('--rom',default=os.environ.get('NESTANG_CLAUDE', ROOT) + '/nes_test_roms/accuracycoin/AccuracyCoin.nes')
opt=ap.parse_args(); sim,out,j=os.path.abspath(opt.sim),opt.out,opt.j; os.makedirs(out,exist_ok=True)
R=open(os.path.expanduser(opt.rom),'rb').read(); H=16
w=lambda a:R[H+a-0x8000]|R[H+a-0x7fff]<<8
T={}
for p in range(22):
    a=w(0x8100+2*p)
    while R[H+a-0x8000]!=0xff: a+=1
    a+=1; i=1
    while R[H+a-0x8000]!=0xff:
        s=a
        while R[H+a-0x8000]!=0xff: a+=1
        n=''.join(chr(c+55) if 10<=c<36 else str(c) if c<10 else chr(c) if 32<=c<0xe0 else ' ' for c in R[H+s-0x8000:H+a-0x8000])
        T[f'{p+1}.{i}']=(n,w(a+1),a+2); a+=5; i+=1
want=opt.tests
if want==['all']:   # slowest first, 2 or 3 tests each (some need the state that the test before left)
    n=lambda p: sum(k.split('.')[0]==str(p) for k in T)
    want=['20.1-6','19.1-4','19.5-8','21','22','20.7']+[f'{p}.{i}-{min(i+1,n(p))}' for p in (14,13,15,17,18,12,1,10) for i in range(1,n(p)+1,2)]+[str(p) for p in (2,3,4,5,6,7,8,9,11)]
def sel(q,k):
    p,i=q.split('.'); P,_,r=k.partition('.')
    if p!=P: return False
    if not r: return True
    x,_,y=r.partition('-'); return int(x)<=int(i)<=int(y or x)
def run(k):
    ks=[q for q in T if T[q][1]>>8==4 and sel(q,k)]
    d=bytearray(R)
    for q,(n,r,h) in T.items():
        if q not in ks: d[H+h-0x8000]=3
    f=f'{out}/{k}'; open(f+'.nes','wb').write(d)
    subprocess.run([sim,f+'.nes',opt.frames,f,'--press','40:8:4','--ac'],capture_output=True)
    r=open(f+'.ram','rb').read(); os.remove(f+'.nes'); return [(q,r[T[q][1]&0x7ff]) for q in ks]
with cf.ThreadPoolExecutor(j) as e:
    bad=n=0
    for f in cf.as_completed([e.submit(run,k) for k in want]):
        for k,v in f.result():
            n+=1; bad+=not v&1
            if not v&1 or len(want)<15: print(k,T[k][0],'PASS' if v&1 else 'FAIL','code','0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ'[(v>>2)%36],hex(v),flush=True)
    print(n,'tests',bad,'bad')
