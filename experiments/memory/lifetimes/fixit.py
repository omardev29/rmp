"""fixit.py TREE PREFIX: one round of clang 23's own suggestions, applied with our macro."""
import json,re,shlex,subprocess,os,sys
from concurrent.futures import ThreadPoolExecutor
S=__import__('os').environ['STUDY']; tree=sys.argv[1].rstrip('/'); what=sys.argv[2].split(',')
db=json.load(open(f'{S}/tree/build/lint/compile_commands.json')); seen={}
for e in db:
    f=os.path.relpath(e['file'],S+'/tree')
    if f.endswith('.cpp') and '_impl' not in f and any(f.startswith(w) for w in what): seen.setdefault(f,e)
def one(f):
    a=shlex.split(seen[f]['command'].replace(S+'/tree/',tree+'/'))[1:]; b=[];skip=False
    for x in a:
        if skip: skip=False; continue
        if x=='-o': skip=True; continue
        if x in('-c','-g') or x.startswith('-W') or x.startswith('-fsanitize'): continue
        b.append(x)
    return subprocess.run([S+'/bin23/clang++-23s',*b,'-fsyntax-only','-ferror-limit=0','-Wno-everything','-Wlifetime-safety-suggestions','-fdiagnostics-parseable-fixits','-Xclang','-lifetime-safety-lifetimebound-macro=RMP_LIFETIMEBOUND'],capture_output=True,text=True,cwd=tree)
fix=set(); bad=0
with ThreadPoolExecutor(4) as ex:
    for r in ex.map(one,sorted(seen)):
        bad+=r.returncode!=0
        for m in re.finditer(r'^fix-it:"(.*?)":\{(\d+):(\d+)-(\d+):(\d+)\}:"(.*)"$',r.stderr,re.M):
            p=os.path.relpath(os.path.join(tree,m[1]),tree)
            if p.startswith(('src/','include/','tests/','examples/')): fix.add((p,int(m[2]),int(m[3]),int(m[4]),int(m[5]),m[6]))
by={}
for p,l,c,l2,c2,t in fix: by.setdefault(p,[]).append((l,c,l2,c2,t))
for p,fs in by.items():
    L=open(f'{tree}/{p}',encoding='utf-8').read().split('\n')
    for l,c,l2,c2,t in sorted(fs,reverse=True):
        assert (l,c)==(l2,c2); s=L[l-1].encode(); L[l-1]=(s[:c-1]+t.encode()+s[c-1:]).decode()
    open(f'{tree}/{p}','w',encoding='utf-8').write('\n'.join(L))
print(f'{len(seen)} files, {bad} failed, {len(fix)} insertions in {len(by)} files: '+', '.join(f'{p} {len(f)}' for p,f in sorted(by.items(),key=lambda k:-len(k[1]))[:8]))
