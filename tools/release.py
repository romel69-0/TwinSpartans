# python -I tools/release.py [version]: packs the loader, the graphics and our own mods into release/<name>.zip.
# Only files named here go in (never "all but"): no game files, no textures, no settings of this computer.
import os, re, shutil, sys, zipfile, hashlib, subprocess
R = os.path.dirname(os.path.dirname(os.path.abspath(__file__))).replace('\\', '/') + '/'; V = sys.argv[1] if len(sys.argv) > 1 else '0.13.0'; NAME = 'TwinSpartans-' + V
LOADER = 'gowc_modhook.dll graphics.hlsl normals.hlsl rtx.hlsl shared.hlsl rtx_cs.cso rtx_ps.cso rtx_share.cso rtx_suns.cso rtx_vs.cso graphics.ini places.ini areas.ini'.split()
if re.search(r'(?im)^gow[12]?\.exe', subprocess.run('tasklist', capture_output=True, text=True).stdout): print('a game is running: its settings may change meanwhile')      # (packing only reads)
F = {'GoW-ModLoader.exe': 'GoW-ModLoader.exe', 'LICENSES.txt': 'LICENSES.txt', 'tools/psarc.py': 'tools/psarc.py',
     'GoW-ModLoader.ttf': 'src/loader/title.ttf', 'GoW1-ModLoader/gowc_coop.dll': 'GoW1-ModLoader/gowc_coop.dll'}
for g in '12':
    for f in LOADER: F['GoW%s-ModLoader/%s' % (g, f)] = 'GoW%s-ModLoader/%s' % (g, f)
for f in ('GoW1-ModEngine.exe', 'gowc_engine.dll', 'api.js', 'GUIDE.md', 'mods/damage.js', 'mods/health bars.js', 'mods/slow motion.js'): F['GoW1-ModEngine/' + f] = 'GoW1-ModEngine/' + f
D = {k: open(R + v, 'rb').read() for k, v in F.items()}
D['README.txt'] = open(R + 'docs/README.txt', encoding='utf-8').read().replace('@VERSION@', V).replace('\n', '\r\n').encode('ascii')
# the engine only reads the name and the kind of result: the port's own declarations and remarks stay out
D['GoW1-ModEngine/functions.txt'] = '\n'.join('|'.join(l.split('|')[:2]) for l in open(R + 'GoW1-ModEngine/functions.txt', encoding='utf-8').read().split('\n')).encode()
# the hour and the storm chosen on this computer are not everybody's: the story's own time, storm at the mod's default
for g in '12':
    k = 'GoW%s-ModLoader/graphics.ini' % g; D[k] = re.sub(rb'(?m)^storm=[^\r\n]*\r?\n?', b'', re.sub(rb'(?m)^(hour|day_minutes)=[^\r\n]*', rb'\1=0', D[k]))
EMPTY = ['GoW1-ModLoader/mods/', 'GoW2-ModLoader/mods/']
# --- checks
bad = []; user = os.environ.get('USERNAME', 'no name').lower()
for k, b in D.items():
    text = (b.decode('latin1') + b.decode('utf-16le', 'ignore') + b[1:].decode('utf-16le', 'ignore')).lower()
    if user in text or 'd:\\gowc' in text or 'd:/gowc' in text or re.search(r'[a-z]:[\\/]users[\\/]', text): bad.append(k + ': private path')
    if re.search(r'(sk-ant-|ghp_|fal_key\s*=|akia[0-9a-z]{16})', text): bad.append(k + ': a key')
    if re.search(r'\.(wad_ps3|psarc|dds|bmp|png|sav|iso)$', k): bad.append(k + ': kind of file that must not go out')
for f in LOADER[:10]:
    if D['GoW1-ModLoader/' + f] != D['GoW2-ModLoader/' + f]: bad.append(f + ': not the same in both games')
for g in '12':
    ini = D['GoW%s-ModLoader/graphics.ini' % g].decode()
    for want in ('on=1', 'debug=0', 'split=0', 'rtx=1', 'rain=0'):
        if want not in ini.split(): bad.append('GoW%s graphics.ini: %s missing' % (g, want))
if bad: sys.exit('NOT PACKED\n  ' + '\n  '.join(bad))
# --- write: a folder to try out, and the zip of it
out = R + 'release/' + NAME
if os.path.exists(out): shutil.rmtree(out)
for k in EMPTY: os.makedirs(out + '/' + k)
for k, b in D.items(): os.makedirs(os.path.dirname(out + '/' + k), exist_ok=True); open(out + '/' + k, 'wb').write(b)
with zipfile.ZipFile(out + '.zip', 'w', zipfile.ZIP_DEFLATED, compresslevel=9) as z:
    for k in EMPTY: z.writestr(NAME + '/' + k, '')
    for k in sorted(D): z.write(out + '/' + k, NAME + '/' + k)
b = open(out + '.zip', 'rb').read(); print('%s.zip: %d files, %d KB, sha256 %s' % (NAME, len(D), len(b) // 1024, hashlib.sha256(b).hexdigest()))
