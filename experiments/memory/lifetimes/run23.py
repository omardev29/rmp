#!/usr/bin/env python3
"""run23.py TREE OUT WHAT -- FLAGS: clang 23 over WHAT (a path prefix, comma separated) of the tree's compile database, syntax only; unique warnings into OUT."""
import json,sys,re,shlex,subprocess,os,time,collections
from concurrent.futures import ThreadPoolExecutor
S=__import__('os').environ['STUDY']
i=sys.argv.index('--'); tree,out,what=sys.argv[1:i]; flags=sys.argv[i+1:]
cc=os.environ.get('CXX23',S+'/bin23/clang++-23s')
db=json.load(open(f'{S}/tree/build/lint/compile_commands.json')); seen={}
for e in db:
    f=os.path.relpath(e['file'],S+'/tree')
    if not f.endswith('.cpp') or '_impl' in f or not any(f.startswith(w) for w in what.split(',')): continue
    seen.setdefault(f,e)
def one(f):
    a=shlex.split(seen[f]['command'].replace(S+'/tree/',tree.rstrip('/')+'/'))[1:]
    b=[];skip=False
    for x in a:
        if skip: skip=False; continue
        if x=='-o': skip=True; continue
        if x in('-c','-g') or x.startswith('-W') or x.startswith('-fsanitize') : continue
        b.append(x)
    t=time.time(); r=subprocess.run([cc,*b,'-fsyntax-only','-ferror-limit=0',*flags],capture_output=True,text=True,cwd=tree)
    return f,r.returncode,time.time()-t,r.stderr
W=collections.OrderedDict(); fails=[]; T=0; text=[]
with ThreadPoolExecutor(4) as ex:
    for f,rc,t,err in ex.map(one,sorted(seen)):
        T+=t; text.append(err)
        if rc: fails.append(f)
        for m in re.finditer(r'^(\S+?):(\d+):(\d+): (warning|error): (.*?)(?: \[(-W[^\]]+)\])?$',err,re.M):
            p=os.path.relpath(m[1],tree) if m[1].startswith('/') else m[1]
            W.setdefault((p,int(m[2]),int(m[3]),m[5],m[6] or m[4]),0); W[(p,int(m[2]),int(m[3]),m[5],m[6] or m[4])]+=1
open(out,'w').write('\n'.join(f'{k[4]}\t{k[0]}:{k[1]}:{k[2]}\t{k[3]}' for k in sorted(W,key=lambda k:(k[4],k[0],k[1]))))
open(out+'.full','w').write('\n'.join(text))
print(f'{len(seen)} files, {T:.0f} s of compiler, {len(fails)} failed {fails[:4]}')
for k,n in collections.Counter(k[4] for k in W).most_common(): print(f'{n:5} {k}')
