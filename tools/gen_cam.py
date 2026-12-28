#!/usr/bin/env python3
"""LinOS Cam teması: pencere süsleri (sol üstte üç yuvarlak düğme), genel tema paketleri ve duvar kâğıtları.
Kullanım: gen_cam.py <linos-nt kaynak dizini>. Dock, menü ve denetimler Earzu stilinden gelir (GPL-2.0-or-later)."""
import json, os, sys
import numpy as np
from PIL import Image, ImageFilter
R = sys.argv[1]; K = R + '/media/themes/KDE/'

def w(p, s):
    os.makedirs(os.path.dirname(p), exist_ok=True); open(p, 'w', encoding='utf-8').write(s)

def nine(prefix, x, y, r, fill, edge, alpha):
    """r yarıçaplı 9 parça çerçeve"""
    a, b, c, d = x + r, x + r + 4, y + r, y + r + 4
    X, Y = b + r, d + r
    f = f'fill="{fill}"'; e = f'fill="{edge}" fill-opacity="{alpha}"' if edge else None
    g = lambda i, body: f'<g id="{prefix}{i}">{body}</g>\n'
    ring = lambda p: f'<path d="{p}" {e}/>' if e and r > 1 else ''
    bar = lambda *q: f'<rect x="{q[0]}" y="{q[1]}" width="{q[2]}" height="{q[3]}" {e}/>' if e else ''
    i = r - 1
    return (g('topleft', f'<path d="M{a},{c} L{x},{c} A{r},{r} 0 0 1 {a},{y} Z" {f}/>' + ring(f'M{x},{c} A{r},{r} 0 0 1 {a},{y} L{a},{y+1} A{i},{i} 0 0 0 {x+1},{c} Z')) +
            g('topright', f'<path d="M{b},{c} L{X},{c} A{r},{r} 0 0 0 {b},{y} Z" {f}/>' + ring(f'M{b},{y} A{r},{r} 0 0 1 {X},{c} L{X-1},{c} A{i},{i} 0 0 0 {b},{y+1} Z')) +
            g('bottomleft', f'<path d="M{a},{d} L{x},{d} A{r},{r} 0 0 0 {a},{Y} Z" {f}/>') +
            g('bottomright', f'<path d="M{b},{d} L{X},{d} A{r},{r} 0 0 1 {b},{Y} Z" {f}/>') +
            g('top', f'<rect x="{a}" y="{y}" width="4" height="{r}" {f}/>' + bar(a, y, 4, 1)) +
            g('bottom', f'<rect x="{a}" y="{d}" width="4" height="{r}" {f}/>') +
            g('left', f'<rect x="{x}" y="{c}" width="{r}" height="4" {f}/>') +
            g('right', f'<rect x="{b}" y="{c}" width="{r}" height="4" {f}/>') +
            g('center', f'<rect x="{a}" y="{c}" width="4" height="4" {f}/>'))

def decoration(fill, edge, alpha, r):
    s = '<svg xmlns="http://www.w3.org/2000/svg" width="400" height="260" viewBox="0 0 400 260">\n'
    s += nine('decoration-', 10, 0, r, fill, edge, alpha)
    for i, n in enumerate(('top', 'bottom')):
        s += f'<rect id="decoration-hint-{n}-margin" x="300" y="{i*30}" width="1" height="{r}" fill="none"/>\n'
    for i, n in enumerate(('left', 'right')):
        s += f'<rect id="decoration-hint-{n}-margin" x="320" y="{i*10}" width="{r}" height="1" fill="none"/>\n'
    s += nine('decoration-maximized-', 10, 80, 1, fill, None, 0)
    s += nine('mask-', 10, 100, r, '#000000', None, 0)
    return s + '</svg>\n'

W, H = 20, 28
COLORS = {'close': ('#ff5f57', '#e0443e', '#6b0d09'), 'minimize': ('#febc2e', '#dea123', '#7a4b00'), 'maximize': ('#28c840', '#1aab29', '#0b5712')}
def glyph(kind, cx, cy, ink):
    q = f'stroke="{ink}" stroke-width="1.35" stroke-linecap="round" fill="none"'
    if kind == 'close': return f'<path d="M{cx-2.3},{cy-2.3} L{cx+2.3},{cy+2.3} M{cx+2.3},{cy-2.3} L{cx-2.3},{cy+2.3}" {q}/>'
    if kind == 'minimize': return f'<path d="M{cx-3},{cy} L{cx+3},{cy}" {q}/>'
    if kind == 'restore': return f'<path d="M{cx-3},{cy+.6} L{cx-.6},{cy+.6} L{cx-.6},{cy+3} Z M{cx+3},{cy-.6} L{cx+.6},{cy-.6} L{cx+.6},{cy-3} Z" fill="{ink}"/>'
    return f'<path d="M{cx-2.8},{cy-.6} L{cx-2.8},{cy+2.8} L{cx+.6},{cy+2.8} Z M{cx+2.8},{cy+.6} L{cx+2.8},{cy-2.8} L{cx-.6},{cy-2.8} Z" fill="{ink}"/>'

def button(kind, idle, idle_edge):
    fill, edge, ink = COLORS['maximize' if kind == 'restore' else kind]
    states = [('active', fill, edge, None), ('hover', fill, edge, ink), ('pressed', edge, edge, ink), ('inactive', idle, idle_edge, None),
              ('hover-inactive', fill, edge, ink), ('pressed-inactive', edge, edge, ink), ('deactivated', idle, idle_edge, None),
              ('deactivated-inactive', idle, idle_edge, None)]
    s = f'<svg xmlns="http://www.w3.org/2000/svg" width="60" height="{len(states)*32+8}">\n'
    for i, (n, f, e, g) in enumerate(states):
        y = 2 + i * 32; cx, cy = 10 + W / 2, y + H / 2
        s += (f'<g id="{n}-center"><rect x="10" y="{y}" width="{W}" height="{H}" fill="none"/>'
              f'<circle cx="{cx}" cy="{cy}" r="6.5" fill="{e}"/><circle cx="{cx}" cy="{cy}" r="6" fill="{f}"/>' + (glyph(kind, cx, cy, g) if g else '') + '</g>\n')
    return s + '</svg>\n'

def theme(name, title, dark, fill, edge, alpha, text, dim, tint, opacity, idle, idle_edge, sat):
    D = f'{K}aurorae/themes/{name}/'
    w(D + 'decoration.svg', decoration(fill, edge, alpha, 16))
    for k in ('close', 'minimize', 'maximize', 'restore'): w(D + k + '.svg', button(k, idle, idle_edge))
    w(D + name + 'rc', f'''[General]
ActiveTextColor={text}
InactiveTextColor={dim}
TitleAlignment=Center
TitleVerticalAlignment=Center
Animation=0

[Layout]
BorderLeft=0
BorderRight=0
BorderBottom=0
BorderTop=0
TitleEdgeTop=5
TitleEdgeBottom=5
TitleEdgeLeft=12
TitleEdgeRight=12
TitleBorderLeft=10
TitleBorderRight=10
TitleHeight=28
ButtonWidth={W}
ButtonWidthMenu=16
ButtonHeight={H}
ButtonSpacing=0
ButtonMarginTop=0
PaddingLeft=0
PaddingTop=0
PaddingRight=0
PaddingBottom=0

[LinOS:Buttons]
Side=left

[LiberNT:Glass]
blur=90
saturation={sat}
tint={tint}
opacity={opacity}
''')
    w(D + 'metadata.json', json.dumps({'KPlugin': {'Authors': [{'Name': 'LinOS'}], 'Description': title + ' pencere süsü', 'Id': name, 'License': 'GPL-2.0-or-later', 'Name': title, 'Version': '1.0'}}, indent=4, ensure_ascii=False) + '\n')

theme('linos-cam', 'LinOS Cam', False, '#f6f6f8', '#ffffff', 0.5, '38,38,40', '150,150,154', '246,246,248', 0.82, '#d3d3d6', '#bdbdc1', 1.7)
theme('linos-cam-dark', 'LinOS Cam Koyu', True, '#262629', '#ffffff', 0.18, '240,240,242', '140,140,145', '38,38,41', 0.80, '#5a5a5e', '#6c6c71', 1.5)
theme('linos-isilti', 'LinOS Işıltı', True, '#17132f', '#a48bff', 0.75, '244,241,255', '150,143,184', '23,19,47', 0.70, '#4b4570', '#665f92', 1.7)

for id_, title, base, scheme, kv, deco in (('org.linos.cam', 'LinOS Cam', 'earzu', 'Earzu', 'Earzu', 'linos-cam'),
                                           ('org.linos.camkoyu', 'LinOS Cam Koyu', 'earzu-dark', 'EarzuDark', 'EarzuDark', 'linos-cam-dark'),
                                           ('org.linos.isilti', 'LinOS Işıltı', 'earzu-dark', 'EarzuDark', 'EarzuDark', 'linos-isilti')):
    P = f'{K}plasma/look-and-feel/{id_}/'
    lit = id_.endswith('isilti')
    w(P + 'metadata.json', json.dumps({'KPackageStructure': 'Plasma/LookAndFeel', 'KPlugin': {'Authors': [{'Name': 'LinOS'}], 'Category': '', 'Description': 'Açılış ekranının kuzey ışıkları masaüstünde: hareketli arka plan, ışıltılı pencereler' if lit else 'Üstte menü çubuğu, altta yüzen dock, solda yuvarlak pencere düğmeleri', 'Id': id_, 'License': 'GPL-2.0-or-later', 'Name': title, 'Version': '1.0', 'Website': 'https://linos.basgelsin.net/nt/'}, 'X-Plasma-APIVersion': '2'}, indent=4, ensure_ascii=False) + '\n')
    w(P + 'contents/defaults', f'''[kdeglobals][General]
AccentColor={'124,92,255' if lit else '0,113,224'}
ColorScheme={scheme}
font=Segoe UI Variable Text,10

[kdeglobals][KDE]
widgetStyle=kvantum

[Kvantum/kvantum.kvconfig][General]
theme={kv}

[plasmarc][Theme]
name={base}

[kwinrc][org.kde.kdecoration2]
library=org.kde.kwin.aurorae
theme=__aurorae__svg__{deco}

[LiberNT:Accent]
Dark={'168,144,255' if lit else '121,186,255'}

[LiberNT:Mode]
Light=org.linos.cam
Dark={id_ if lit else 'org.linos.camkoyu'}
{chr(10) + '[LinOS:Desktop]' + chr(10) + 'Lights=true' + chr(10) if lit else ''}''')
    w(P + 'contents/layouts/org.kde.plasma.desktop-layout.js', '''var dock = new Panel
dock.location = "bottom"
dock.alignment = "center"
dock.lengthMode = "fit"
dock.height = 68
dock.hiding = "none"
dock.addWidget("org.libernt.earzu.start")
dock.addWidget("org.kde.plasma.icontasks")

var bar = new Panel
bar.location = "top"
bar.alignment = "right"
bar.height = 30
bar.addWidget("org.kde.plasma.systemtray")
bar.addWidget("org.kde.plasma.digitalclock")
''')

def waves(path, stops, bands, seed):
    """Üst üste binen yumuşak dalgalar"""
    h, wd = 1440, 2560; rng = np.random.default_rng(seed)
    yy, xx = np.mgrid[0:h, 0:wd].astype(np.float32); u, v = xx / wd, yy / h
    col = lambda s: np.array([int(s[i:i+2], 16) for i in (1, 3, 5)], np.float32)
    t = np.clip(v * .85 + u * .15, 0, 1)[..., None]
    img = col(stops[0]) * (1 - t) + col(stops[1]) * t
    for n, (c1, c2) in enumerate(bands):
        p = rng.uniform(0, 6.28, 3); base = .30 + n * .72 / len(bands)
        edge = base + .13 * np.sin(u * 3.1 + p[0]) + .055 * np.sin(u * 6.7 + p[1]) - .16 * (u - .5) * (1 if n % 2 else -1)
        d = (v - edge) * h
        a = np.clip(d / 2.2 + .5, 0, 1)
        g = np.clip((v - edge) / .42, 0, 1)
        c = col(c1) * (1 - g[..., None]) + col(c2) * g[..., None]
        light = np.exp(-np.clip(d, 0, None) / 26) * 46 + np.exp(-np.clip(d, 0, None) / 160) * 20
        shadow = np.exp(-np.clip(-d, 0, None) / 70) * .22 * (d < 0)
        img = img * (1 - shadow[..., None])
        img = img * (1 - a[..., None]) + (c + light[..., None]) * a[..., None]
    img += rng.normal(0, 1.1, img.shape)
    Image.fromarray(np.clip(img, 0, 255).astype(np.uint8)).resize((1920, 1080), Image.LANCZOS).save(path, optimize=True)

waves(R + '/modules/wallpapers/LinOSKiyi.png', ('#bfe3ff', '#7db8ff'), [('#8fd0ff', '#4aa3ff'), ('#5b8cff', '#5a5cff'), ('#8a63ff', '#c45cff'), ('#ff7eb0', '#ff9d6c'), ('#ffc07a', '#ff8f7a')], 11)
waves(R + '/modules/wallpapers/LinOSKiyiKoyu.png', ('#0b1030', '#1a1f55'), [('#1b3a7a', '#12275f'), ('#2c3fa8', '#241f7d'), ('#5a35b0', '#3a1d78'), ('#a03a86', '#5a1f66'), ('#d0605e', '#7a2a5a')], 11)
