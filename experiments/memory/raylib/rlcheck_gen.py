#!/usr/bin/env python3
"""One table of what raylib asks of its caller, two programs out of it.

  rlcheck_gen.py RAYLIB_H runtime OUT.c   wrappers for a real raylib (ld --wrap): a run that breaks a rule says so
  rlcheck_gen.py RAYLIB_H stub OUT.h      a raylib with no body but its rules, for ESBMC
  rlcheck_gen.py RAYLIB_H wrap OUT.txt    the linker's list
  rlcheck_gen.py RAYLIB_H table           what each function was given
"""
import re, sys

header, mode, out = sys.argv[1], sys.argv[2], (sys.argv[3] if len(sys.argv) > 3 else None)
text = open(header, encoding='utf-8').read()
FN = re.compile(r'^RLAPI\s+(.*?)\s*(\*{0,2})([A-Za-z0-9_]+)\((.*?)\);', re.M)

# A resource: how one is told from another, and what "none" looks like.
KINDS = {
    'Texture2D': ('texture', '{0}.id'), 'Texture': ('texture', '{0}.id'), 'TextureCubemap': ('texture', '{0}.id'),
    'RenderTexture2D': ('render texture', '{0}.id'), 'RenderTexture': ('render texture', '{0}.id'),
    'Shader': ('shader', '{0}.id'),
    'Image': ('image', '(unsigned long)(size_t){0}.data'), 'Wave': ('wave', '(unsigned long)(size_t){0}.data'),
    'Font': ('font', '(unsigned long)(size_t){0}.glyphs'),
    'Sound': ('sound', '(unsigned long)(size_t){0}.stream.buffer'),
    'Music': ('music', '(unsigned long)(size_t){0}.stream.buffer'),
    'AudioStream': ('audio stream', '(unsigned long)(size_t){0}.buffer'),
    'Model': ('model', '(unsigned long)(size_t){0}.meshes'),
}
# In a running program the sanitizers see what is in memory, and an address comes back: only what lives on the GPU or in
# the mixer is followed there. The stub, whose resources have numbers of their own, follows them all.
if mode in ('runtime', 'wrap'):
    for cpu in ('Image', 'Wave', 'Font', 'Model'): KINDS.pop(cpu)
KIND_NAMES = sorted({k for k, _ in KINDS.values()})
PAIRS = {'Drawing': 'BeginDrawing', 'Mode2D': 'BeginMode2D', 'Mode3D': 'BeginMode3D', 'TextureMode': 'BeginTextureMode',
         'ShaderMode': 'BeginShaderMode', 'BlendMode': 'BeginBlendMode', 'ScissorMode': 'BeginScissorMode',
         'VrStereoMode': 'BeginVrStereoMode'}
CPU_ONLY = re.compile(r'^(Image|GenImage|LoadImage|UnloadImage|ExportImage|LoadWave|UnloadWave|ExportWave|Wave|Color|Check|Text|GetGlyph|GetCodepoint|'
                      r'LoadCodepoints|UnloadCodepoints|LoadUTF8|UnloadUTF8|LoadFileData|UnloadFileData|LoadFileText|UnloadFileText|LoadDirectory|UnloadDirectory|'
                      r'LoadRandom|UnloadRandom|LoadFontData|UnloadFontData|LoadTextLines|UnloadTextLines|LoadAutomation|UnloadAutomation|LoadDropped|UnloadDropped)')


def contract(ret, name, params):
    """(needs a window, needs a drawing, needs the audio device, opens, closes, makes, frees, [(argument, kind)])"""
    kinds = [(p, KINDS[t]) for t, p in params if t in KINDS]
    opens = next((k for k, b in PAIRS.items() if name == b), None)
    closes = next((k for k, b in PAIRS.items() if name == b.replace('Begin', 'End')), None)
    makes = KINDS.get(ret) if name.startswith(('Load', 'Gen', 'Image')) or name in ('GetClipboardImage',) else None
    frees = name.startswith('Unload') and kinds and name not in ('UnloadFontData', 'UnloadImageColors', 'UnloadImagePalette', 'UnloadWaveSamples')
    audio = bool(re.match(r'^(Play|Stop|Pause|Resume|IsSound|IsMusic|IsAudioStream|SetSound|SetMusic|SetAudioStream|UpdateMusic|UpdateSound|UpdateAudioStream|'
                          r'LoadSound|LoadMusic|LoadAudioStream|UnloadSound|UnloadMusic|UnloadAudioStream|SeekMusic|GetMusic)', name)) and not name.endswith('Valid')
    draws = name.startswith('Draw') or name == 'ClearBackground' or (opens and opens not in ('Drawing', 'TextureMode'))
    gpu = draws or opens or closes or (not CPU_ONLY.match(name) and any(k in ('texture', 'render texture', 'shader', 'font', 'model') for _, (k, _) in kinds)) \
        or (makes and makes[0] in ('texture', 'render texture', 'shader', 'font', 'model'))
    if name.endswith('Valid') or name.startswith('Is'): gpu = False; kinds = []
    return dict(window=bool(gpu), drawing=bool(draws), audio=audio, opens=opens, closes=closes, makes=makes, frees=bool(frees), uses=kinds)


functions = []
for m in FN.finditer(text):
    ret, name, args = (m[1] + ' ' + m[2]).strip(), m[3], m[4].strip()
    params = []
    if args not in ('void', ''):
        for i, a in enumerate(args.split(',')):
            a = a.strip()
            if a == '...': params.append(('...', '...')); continue
            q = re.match(r'(.*?[\s\*]+)([A-Za-z0-9_]+)(\[\d*\])?$', a)
            params.append(((q[1].strip() if q else a), (q[2] if q else f'a{i}')))
    functions.append((ret, name, args, params, contract(ret, name, params)))
rows = [f for f in functions if '...' not in f[2]]

if mode == 'table':
    n = dict(window=0, drawing=0, audio=0, opens=0, makes=0, frees=0, uses=0, none=0)
    for f in functions:
        c = f[4]; hit = False
        for k in n:
            if k != 'none' and c[k]: n[k] += 1; hit = True
        n['none'] += not hit
    print(len(functions), 'functions:', n); sys.exit()

checked = [f for f in rows if any(f[4][k] for k in ('window', 'drawing', 'audio', 'opens', 'closes', 'makes', 'frees', 'uses')) or f[1] in ('InitWindow', 'CloseWindow', 'InitAudioDevice', 'CloseAudioDevice')]
if mode == 'wrap':
    open(out, 'w').write('\n'.join(f'-Wl,--wrap={f[1]}' for f in checked)); print(len(checked), 'wrapped'); sys.exit()

L = [f'// Generated from raylib.h by rlcheck_gen.py: {len(checked)} functions of {len(functions)}.', '#include "raylib.h"']
E = L.append
modes = list(PAIRS)
E('enum { ' + ', '.join(f'M_{m.upper()}' for m in modes) + ' };')
E('enum { ' + ', '.join(f'K_{k.upper().replace(" ", "_")}' for k in KIND_NAMES) + ', KIND_COUNT };')
if mode in ('runtime', 'wrap'):
    E(open(sys.argv[0].replace('rlcheck_gen.py', 'rlcheck_core.h')).read())
else:
    E(open(sys.argv[0].replace('rlcheck_gen.py', 'rlstub_core.h')).read())
for ret, name, args, params, c in checked:
    call = ', '.join(p for _, p in params)
    B = []
    if name == 'InitWindow': B.append('rl_window_opening();')
    elif name == 'InitAudioDevice': pass
    elif name in ('CloseWindow', 'CloseAudioDevice'): pass
    elif c['drawing']: B.append(f'rl_need_drawing("{name}");')
    elif c['window']: B.append(f'rl_need_window("{name}");')
    if c['audio']: B.append(f'rl_need_audio("{name}");')
    for p, (k, how) in c['uses']:
        ident = how.format(p); kk = 'K_' + k.upper().replace(' ', '_')
        B.append(f'rl_{"free" if c["frees"] else "use"}("{name}", {kk}, {ident});')
    if c['opens']: B.append(f'rl_open("{name}", M_{c["opens"].upper()});')
    if c['closes']: B.append(f'rl_close("{name}", M_{c["closes"].upper()});')
    sig = f'{ret} {{}}({args or "void"})'
    if mode == 'runtime':
        E(f'{sig.format("__real_" + name)};')
        E(f'{sig.format("__wrap_" + name)} {{')
        E('    ' + ' '.join(B))
        if ret == 'void':
            E(f'    __real_{name}({call});')
            if name == 'InitWindow': E('    rl_window_opened();')
            if name == 'CloseWindow': E('    rl_window_closed();')
            if name == 'InitAudioDevice': E('    rl_audio(1);')
            if name == 'CloseAudioDevice': E('    rl_audio(0);')
        else:
            E(f'    {ret} made = __real_{name}({call});')
            if c['makes']: E(f'    rl_make("{name}", K_{c["makes"][0].upper().replace(" ", "_")}, {c["makes"][1].format("made")});')
            E('    return made;')
        E('}')
    else:
        E(f'{sig.format(name)} {{')
        E('    ' + ' '.join(B))
        if name == 'InitWindow': E('    rl_window_opened();')
        if name == 'CloseWindow': E('    rl_window_closed();')
        if name == 'InitAudioDevice': E('    rl_audio(1);')
        if name == 'CloseAudioDevice': E('    rl_audio(0);')
        if ret != 'void':
            E(f'    {ret} made; rl_any(&made, sizeof made);')
            if c['makes']:
                k, how = c['makes']; field = how.format('made').replace('(unsigned long)(size_t)', '')
                E(f'    {field} = (__typeof__({field}))(size_t)rl_new(K_{k.upper().replace(" ", "_")});')
            E('    return made;')
        E('}')
open(out, 'w').write('\n'.join(L) + '\n')
print(f'{out}: {len(checked)} functions')
