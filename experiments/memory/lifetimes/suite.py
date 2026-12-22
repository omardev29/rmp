"""suite.py TREE COMPILER FLAGS...: how many of the mistakes are pointed at, and how many right lines are"""
import re,subprocess,sys
S=__import__('os').environ['STUDY']; tree,cc,*flags=sys.argv[1:]
I=[f'-I{tree}/include',f'-I{tree}/tests']+sum([['-isystem',f'{tree}/thirdparty/{d}'] for d in('rres','cute_aseprite','cute_tiled','clay','cJSON','flecs','','raylib/src')],[])
def run(f):
    r=subprocess.run([*cc.split(),'-std=gnu++20','-fsyntax-only','-DRMP_PRODUCTION_BUILD=0','-DPLATFORM_DESKTOP','-ferror-limit=0' if 'clang' in cc else '-fmax-errors=0',*I,*flags,f'{S}/life/suite/{f}'],capture_output=True,text=True)
    hits={}
    for m in re.finditer(rf'^{re.escape(S)}/life/suite/{f}:(\d+):\d+: (warning|error): (.*)$',r.stderr,re.M): hits.setdefault(int(m[1]),[]).append(m[2][0]+':'+m[3])
    return hits,r
src=open(f'{S}/life/suite/bad.cpp').read().split('\n'); want={i+1:re.search(r'BAD (\d+)',l)[1] for i,l in enumerate(src) if re.search(r'// BAD \d+',l)}
h,r=run('bad.cpp'); err=[x for v in h.values() for x in v if x.startswith('e:')]
got=sorted(want[l] for l in h if l in want and any(x.startswith('w:') for x in h[l])); miss=sorted(set(want.values())-set(got))
g,r2=run('good.cpp'); err+=[x for v in g.values() for x in v if x.startswith('e:')]
print(f'mistakes seen {len(got)}/{len(want)}; false alarms {len(g)}'+(f'; ERRORS {err[:4]}' if err else '')); print('   missed:',' '.join(miss))
for l,v in g.items(): print('   false:',l,v[0][:150])
