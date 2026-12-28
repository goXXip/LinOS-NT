#!/usr/bin/env python3
"""LinSurf paketini hazırlar: paketle.py <cef klasörü> <linsurf.dll> <çıktı klasörü> <sürüm>
CEF başlatıcısının simgesini ve sürüm bilgisini LinSurf'ünkiyle değiştirir (lief ve pillow ister)."""
import shutil, struct, sys
from pathlib import Path
import lief
from PIL import Image
cef, dll, out, ver = Path(sys.argv[1]), Path(sys.argv[2]), Path(sys.argv[3]), sys.argv[4]
here = Path(__file__).parent
(out / 'locales').mkdir(parents=True, exist_ok=True)
for n in ['chrome_elf.dll', 'd3dcompiler_47.dll', 'libcef.dll', 'v8_context_snapshot.bin', 'vk_swiftshader.dll', 'vk_swiftshader_icd.json', 'vulkan-1.dll']:
    shutil.copy(cef / 'Release' / n, out / n)
for n in ['chrome_100_percent.pak', 'chrome_200_percent.pak', 'icudtl.dat', 'resources.pak']:
    shutil.copy(cef / 'Resources' / n, out / n)
for f in (cef / 'Resources/locales').glob('*'):
    if f.name.split('.')[0].split('_')[0] in ('tr', 'en-US'):
        shutil.copy(f, out / 'locales' / f.name)
for n in ['LICENSE.txt', 'CREDITS.html']:
    if (cef / n).exists(): shutil.copy(cef / n, out / ('Chromium-' + n))
shutil.copy(dll, out / 'linsurf.dll')

src = Image.open(here / 'linsurf-256.png').convert('RGBA'); frames = []
for n in (16, 24, 32, 48, 64):
    im = src.resize((n, n), Image.LANCZOS); px = im.tobytes('raw', 'BGRA')
    rows = b''.join(px[y*n*4:(y+1)*n*4] for y in range(n-1, -1, -1)); mask = b'\0' * (((n+31)//32)*4*n)
    frames.append((n, struct.pack('<IiiHHIIiiII', 40, n, 2*n, 1, 32, 0, len(rows)+len(mask), 0, 0, 0, 0) + rows + mask))
off = 6 + 16*len(frames); ico = struct.pack('<HHH', 0, 1, len(frames))
for n, d in frames: ico += struct.pack('<BBBBHHII', n, n, 0, 0, 1, 32, len(d), off); off += len(d)
(out / 'linsurf.ico').write_bytes(ico + b''.join(d for _, d in frames))

def ver_block(key, value=b'', kids=b'', text=False):
    """VS_VERSIONINFO düğümü"""
    k = (key + '\0').encode('utf-16le'); head = 6 + len(k); pad = -head % 4
    body = k + b'\0'*pad + value
    if kids: body += b'\0' * (-(6 + len(body)) % 4) + kids
    return struct.pack('<HHH', 6 + len(body), len(value)//2 if text else len(value), int(text)) + body
def join(blocks):
    r = b''
    for b in blocks: r += b'\0' * (-len(r) % 4) + b
    return r
v = [int(x) for x in (ver + '.0').split('.')]
fixed = struct.pack('<13I', 0xFEEF04BD, 0x10000, v[0] << 16 | v[1], v[2] << 16 | v[3], v[0] << 16 | v[1], v[2] << 16 | v[3], 0x3F, 0, 0x40004, 1, 0, 0, 0)
strings = {'FileDescription': 'LinSurf', 'ProductName': 'LinSurf', 'FileVersion': ver, 'ProductVersion': ver, 'OriginalFilename': 'linsurf.exe', 'LegalCopyright': 'LinSurf; Chromium Embedded Framework (BSD)'}
table = ver_block('041F04B0', kids=join(ver_block(k, (s + '\0').encode('utf-16le'), text=True) for k, s in strings.items()))
info = ver_block('VS_VERSION_INFO', fixed, join([ver_block('StringFileInfo', kids=table), ver_block('VarFileInfo', kids=ver_block('Translation', struct.pack('<HH', 0x41F, 0x4B0)))]))

pe = lief.PE.parse(str(cef / 'Release/bootstrap.exe')); T = lief.PE.ResourcesManager.TYPE
root = pe.resources
def tree(type_id, entries):
    d = lief.PE.ResourceDirectory(); d.id = type_id
    for i, data in entries:
        a = lief.PE.ResourceDirectory(); a.id = i; leaf = lief.PE.ResourceData(list(data)); leaf.id = 0x41F
        a.add_child(leaf); d.add_child(a)
    return d
for c in list(root.childs):
    if c.id in (int(T.ICON), int(T.GROUP_ICON), int(T.VERSION)): root.delete_child(c)
group = struct.pack('<HHH', 0, 1, len(frames)) + b''.join(struct.pack('<BBBBHHIH', n, n, 0, 0, 1, 32, len(d), i + 1) for i, (n, d) in enumerate(frames))
root.add_child(tree(int(T.ICON), [(i + 1, d) for i, (_, d) in enumerate(frames)]))
root.add_child(tree(int(T.GROUP_ICON), [(1, group)]))
root.add_child(tree(int(T.VERSION), [(1, info)]))
cfg = lief.PE.Builder.config_t(); cfg.resources = True
pe.write(str(out / 'linsurf.exe'), cfg)
print(sum(f.stat().st_size for f in out.rglob('*') if f.is_file()) >> 20, 'MB')
