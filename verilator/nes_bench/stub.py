# stub.py SRC OUT : empty versions of the mapper chips that the test ROMs do not use (called by build.sh)
import re,sys,glob,os
src,out=sys.argv[1:]; t=''
for f in ['FDS','JYCompany','Namco','Sachen','Sunsoft','VRC','MMC5']:
    s=open(f'{src}/mappers/{f}.sv').read(); s=re.sub(r'//[^\n]*','',s); s=re.sub(r'/\*.*?\*/','',s,flags=re.S)
    for m in re.finditer(r'\bmodule\s+(\w+)\s*(#\s*\(.*?\)\s*)?\((.*?)\)\s*;',s,flags=re.S): t+=f'module {m[1]} {m[2] or ""}({m[3]});\nendmodule\n'
open(out,'w').write(t)
