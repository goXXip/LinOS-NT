#!/usr/bin/python3
# LinOS NT Genesis brand assets generator.
# Draws the LinOS mark (gradient rounded tile, white "L" and dot, as on linos.basgelsin.net)
# and writes every branded bitmap of the LiberNT tree in its original size and format.
import os, struct, sys, math
from PIL import Image, ImageDraw, ImageFont, ImageFilter

ROOT = sys.argv[1] if len(sys.argv) > 1 else '/home/basgel/linos-nt'
FONT_B = '/usr/share/fonts/dejavu-sans-fonts/DejaVuSans-Bold.ttf'
FONT_R = '/usr/share/fonts/dejavu-sans-fonts/DejaVuSans.ttf'
C1, C2 = (0x7d, 0x5c, 0xff), (0x4a, 0xc4, 0xff)        # tile gradient
INK, BG = (0xf7, 0xf7, 0xff), (0x09, 0x0c, 0x20)
TXT_G = [(0x5b, 0xd5, 0xff), (0xa2, 0x7d, 0xff), (0xff, 0x75, 0xbb)]

def P(*a): return os.path.join(ROOT, *a)

def lerp(a, b, t): return tuple(int(a[i] + (b[i] - a[i]) * t + .5) for i in range(len(a)))

def grad(size, cols, angle=135):
    w, h = size
    g = Image.new('RGB', (256, 1))
    n = len(cols) - 1
    for x in range(256):
        t = x / 255 * n; i = min(int(t), n - 1)
        g.putpixel((x, 0), lerp(cols[i], cols[i + 1], t - i))
    d = int(math.hypot(w, h)) + 2
    g = g.resize((d, d)).rotate(-(angle - 90), resample=Image.BICUBIC)
    return g.crop(((d - w) // 2, (d - h) // 2, (d - w) // 2 + w, (d - h) // 2 + h))

def mark(px, shade=1.0, tile=True, ss=4):
    """LinOS mark, px square, RGBA."""
    S = px * ss
    img = Image.new('RGBA', (S, S), (0, 0, 0, 0))
    if tile:
        g = grad((S, S), [C1, C2], 135)
        if shade != 1.0:
            g = Image.eval(g, lambda v: max(0, min(255, int(v * shade))))
        m = Image.new('L', (S, S), 0)
        ImageDraw.Draw(m).rounded_rectangle((0, 0, S - 1, S - 1), radius=int(S * .27), fill=255)
        img.paste(g, (0, 0), m)
        fg = Image.new('RGBA', (S, S), INK + (255,))
    else:
        fg = grad((S, S), [C1, C2], 135)
        if shade != 1.0:
            fg = Image.eval(fg, lambda v: max(0, min(255, int(v * shade))))
        fg = fg.convert('RGBA')
    fm = Image.new('L', (S, S), 0)
    d = ImageDraw.Draw(fm)
    r = int(S * .035)
    d.rounded_rectangle((S * .28, S * .21, S * .43, S * .79), radius=r, fill=255)
    d.rounded_rectangle((S * .28, S * .64, S * .74, S * .79), radius=r, fill=255)
    d.ellipse((S * .635, S * .215, S * .785, S * .365), fill=255)
    img.paste(fg, (0, 0), fm)
    return img.resize((px, px), Image.LANCZOS)

def text_img(txt, size, colour=INK, grad_tail=0):
    """Wordmark text, optional gradient over the last grad_tail characters."""
    f = ImageFont.truetype(FONT_B, size)
    l, t, r, b = f.getbbox(txt)
    im = Image.new('RGBA', (r - l + 4, b - t + 4), (0, 0, 0, 0))
    ImageDraw.Draw(im).text((2 - l, 2 - t), txt, font=f, fill=colour + (255,))
    if grad_tail:
        head = txt[:-grad_tail]
        x0 = int(f.getlength(head)) if head else 0
        m = Image.new('L', im.size, 0)
        ImageDraw.Draw(m).text((2 - l, 2 - t), txt, font=f, fill=255)
        m.paste(0, (0, 0, x0 + 2 - l, im.size[1]))
        g = grad(im.size, TXT_G, 100).convert('RGBA')
        im.paste(g, (0, 0), m)
    return im

def wordmark(height, dark_bg=True, mark_px=None):
    """Mark + 'LinOS' side by side, RGBA, given total height."""
    mp = mark_px or height
    t = text_img('LinOS', int(height * .62), INK if dark_bg else (0x1d, 0x21, 0x3b), grad_tail=2)
    gap = int(height * .22)
    im = Image.new('RGBA', (mp + gap + t.size[0], max(mp, height)), (0, 0, 0, 0))
    m = mark(mp)
    im.paste(m, (0, (im.size[1] - mp) // 2), m)
    im.paste(t, (mp + gap, (im.size[1] - t.size[1]) // 2 + int(height * .02)), t)
    return im

def over(bg, fg, xy):
    bg.paste(fg, xy, fg)

def save_bmp24(img, path, dpm=3780):
    img.convert('RGB').save(path, 'BMP', dpi=(dpm * 0.0254, dpm * 0.0254))

def save_bmp32(img, path):
    """32bpp BI_RGB BMP with straight alpha, bottom-up (as the original 143.bmp)."""
    img = img.convert('RGBA'); w, h = img.size
    px = img.load(); rows = []
    for y in range(h - 1, -1, -1):
        rows.append(b''.join(struct.pack('BBBB', px[x, y][2], px[x, y][1], px[x, y][0], px[x, y][3]) for x in range(w)))
    bits = b''.join(rows)
    hdr = struct.pack('<IiiHHIIiiII', 40, w, h, 1, 32, 0, len(bits), 3780, 3780, 0, 0)
    open(path, 'wb').write(b'BM' + struct.pack('<IHHI', 14 + 40 + len(bits), 0, 0, 54) + hdr + bits)

def save_bmp32_v5(img, path):
    """Keep the original header of reactos_logo.bmp (V4/V5 + bitfields), replace pixels."""
    d = bytearray(open(path, 'rb').read())
    off = struct.unpack('<I', d[10:14])[0]
    w, h = struct.unpack('<ii', d[18:26])
    img = img.convert('RGBA').resize((w, abs(h)))
    px = img.load(); out = bytearray()
    ys = range(abs(h) - 1, -1, -1) if h > 0 else range(abs(h))
    for y in ys:
        for x in range(w):
            r, g, b, a = px[x, y]
            out += bytes((b, g, r, a))
    d[off:off + len(out)] = out
    open(path, 'wb').write(bytes(d))

def save_rle4(img, path):
    """4bpp BI_RLE4 bitmap with its own 16 colour palette (format of ntos/inbv/resources/logo.bmp)."""
    q = img.convert('RGB').quantize(16, method=Image.MEDIANCUT, dither=Image.NONE)
    pal = q.getpalette()[:48]; pal += [0] * (48 - len(pal))
    w, h = q.size; px = q.load(); data = bytearray()
    for y in range(h - 1, -1, -1):
        row = [px[x, y] for x in range(w)]; x = 0
        while x < w:
            c = row[x]; n = 1
            while x + n < w and row[x + n] == c and n < 255: n += 1
            data += bytes((n, (c << 4) | c)); x += n
        data += b'\x00\x00'
    data += b'\x00\x01'
    palb = b''.join(bytes((pal[i * 3 + 2], pal[i * 3 + 1], pal[i * 3], 0)) for i in range(16))
    hdr = struct.pack('<IiiHHIIiiII', 40, w, h, 1, 4, 2, len(data), 2835, 2835, 16, 0)
    off = 14 + 40 + 64
    open(path, 'wb').write(b'BM' + struct.pack('<IHHI', off + len(data), 0, 0, off) + hdr + palb + bytes(data))

def save_ico(path, shade=1.0, sizes=(16, 20, 24, 32, 40, 48, 64, 96, 128, 256)):
    big = mark(256, shade)
    big.save(path, 'ICO', sizes=[(s, s) for s in sizes])

def banner(w, h, credit=None):
    """About/syssetup banner: light glass strip with the wordmark centred."""
    g = grad((w, h), [(0xee, 0xec, 0xff), (0xe2, 0xf4, 0xff)], 90).convert('RGBA')
    wm = wordmark(int(h * .62), dark_bg=False)
    yo = -int(h * .06) if credit else 0
    over(g, wm, ((w - wm.size[0]) // 2, (h - wm.size[1]) // 2 + yo))
    if credit:
        f = ImageFont.truetype(FONT_R, 8)
        ImageDraw.Draw(g).text((6, h - 12), credit, font=f, fill=(0x4a, 0x50, 0x70))
    return g

def wallpaper(w, h):
    """LinOS Genesis wallpaper: deep navy with soft aurora glows and the mark."""
    base = Image.new('RGB', (w, h), BG)
    glow = Image.new('RGB', (w, h), (0, 0, 0))
    d = ImageDraw.Draw(glow)
    for (cx, cy, r, c) in [(.22, .28, .42, (0x6a, 0x45, 0xff)), (.80, .72, .46, (0x1f, 0x9b, 0xff)),
                           (.62, .18, .26, (0xff, 0x4f, 0xa3)), (.35, .86, .30, (0x2b, 0xd8, 0xb4))]:
        d.ellipse(((cx - r) * w, (cy - r) * h * 1.6, (cx + r) * w, (cy + r) * h * 1.6), fill=c)
    glow = glow.filter(ImageFilter.GaussianBlur(w / 7))
    out = Image.blend(base, glow, .36)
    out = Image.eval(out, lambda v: min(255, v))
    m = mark(int(h * .16), tile=True)
    halo = Image.new('RGBA', out.size, (0, 0, 0, 0))
    hm = mark(int(h * .16))
    halo.paste((0x7d, 0x5c, 0xff, 150), ((w - hm.size[0]) // 2, int(h * .40)), hm)
    halo = halo.filter(ImageFilter.GaussianBlur(h * .03))
    out = out.convert('RGBA'); out.alpha_composite(halo)
    over(out, m, ((w - m.size[0]) // 2, int(h * .40)))
    t = text_img('LinOS NT Genesis', int(h * .035), (0xdd, 0xe2, 0xff))
    over(out, t, ((w - t.size[0]) // 2, int(h * .40) + m.size[0] + int(h * .03)))
    return out.convert('RGB')

def main():
    out = []
    def done(p): out.append(os.path.relpath(p, ROOT))

    # Brand folder: drop LiberNT marks, add LinOS ones
    bdir = P('media/graphics/branding')
    for f in ('libernt-banner.png', 'libernt-logo.png', 'libernt-mark.svg'):
        if os.path.exists(os.path.join(bdir, f)): os.remove(os.path.join(bdir, f))
    mark(512).save(os.path.join(bdir, 'linos-mark.png')); done(os.path.join(bdir, 'linos-mark.png'))
    wordmark(160).save(os.path.join(bdir, 'linos-logo.png')); done(os.path.join(bdir, 'linos-logo.png'))
    bn = Image.new('RGBA', (1200, 360), BG + (255,)); wm = wordmark(150)
    over(bn, wm, ((1200 - wm.size[0]) // 2, 90)); t = text_img('NT Genesis', 46, (0xa9, 0xb1, 0xd1))
    over(bn, t, ((1200 - t.size[0]) // 2, 262)); bn.save(os.path.join(bdir, 'linos-banner.png')); done(os.path.join(bdir, 'linos-banner.png'))

    # Start button (640x640, mark ~70%)
    for name, shade in (('default', 1.0), ('hover', 1.12), ('pressed', .85)):
        # glyph only (L + dot, gradient): the shell may draw it as a white silhouette
        c = Image.new('RGBA', (640, 640), (0, 0, 0, 0)); m = mark(560, shade, tile=False)
        over(c, m, (40, 40)); p = P('media/graphics/start-button', name + '.png'); c.save(p); done(p)
    c = Image.new('RGBA', (25, 20), (0, 0, 0, 0)); m = mark(18); over(c, m, (4, 1))
    save_bmp32(c, P('base/shell/explorer/res/bmp/143.bmp')); done(P('base/shell/explorer/res/bmp/143.bmp'))

    # Icons carrying the mark
    for p in ('subsystems/win/win32k/user/user32/resources/oic_reactos.ico', 'image/data/icon.ico',
              'base/shell/explorer/res/ico/258.ico', 'base/applications/osk/res/reactos.ico'):
        save_ico(P(p)); done(P(p))

    # Boot logo (190x224, RLE4) and GOP wordmark (652x120, 32bpp, white text)
    bl = Image.new('RGBA', (190, 224), (0, 0, 0, 255)); m = mark(92); over(bl, m, (49, 40))
    t = text_img('LinOS', 36, INK); over(bl, t, ((190 - t.size[0]) // 2, 142)); t = text_img('NT Genesis', 22, INK); over(bl, t, ((190 - t.size[0]) // 2, 186))
    save_rle4(bl, P('ntos/inbv/resources/logo.bmp')); done(P('ntos/inbv/resources/logo.bmp'))
    gw = Image.new('RGBA', (652, 120), (0, 0, 0, 0))   # yalnızca ad; amblem animasyonda
    t = text_img('LinOS NT Genesis', 62, INK); over(gw, t, ((652 - t.size[0]) // 2, (120 - t.size[1]) // 2 + 2))
    save_bmp32_v5(gw, P('ntos/inbv/resources/reactos_logo.bmp')); done(P('ntos/inbv/resources/reactos_logo.bmp'))

    # Setup wizard side panel (164x400) — mark on navy
    wmk = grad((164, 400), [(0x14, 0x12, 0x3a), BG], 160).convert('RGBA'); m = mark(104); over(wmk, m, (30, 118))
    save_bmp24(wmk, P('base/setup/libernt/res/watermark.bmp')); done(P('base/setup/libernt/res/watermark.bmp'))

    # Setup / userinit logo 320x159 + 8bpp mask
    lg = Image.new('RGBA', (320, 159), (0, 0, 0, 0)); wm = wordmark(92, dark_bg=False)
    over(lg, wm, ((320 - wm.size[0]) // 2, (159 - wm.size[1]) // 2))
    save_bmp24(Image.alpha_composite(Image.new('RGBA', lg.size, (0, 0, 0, 255)), lg),
               P('base/system/userinit/res/rosbitmap.bmp'), 2835)
    mk = lg.split()[3]                                    # mask: 255 = opaque (as original)
    mk.save(P('base/system/userinit/res/rosbitmap_mask.bmp'), 'BMP')
    done(P('base/system/userinit/res/rosbitmap.bmp')); done(P('base/system/userinit/res/rosbitmap_mask.bmp'))

    # Sistem Özellikleri logosu: koyu temada da okunsun diye açık renk, yuvarlak köşeli zemin üzerinde
    b = banner(304, 143).convert('RGBA'); pm = Image.new('L', (1216, 572), 0)
    ImageDraw.Draw(pm).rounded_rectangle((0, 0, 1215, 571), 72, fill=255); b.putalpha(pm.resize((304, 143), Image.LANCZOS))
    sl = Image.new('RGBA', (320, 159), (0, 0, 0, 0)); sl.paste(b, (8, 8))
    save_bmp24(sl.convert('RGB'), P('dll/cpl/sysdm/resources/rosbitmap.bmp'), 2835)
    sl.split()[3].save(P('dll/cpl/sysdm/resources/rosbitmap_mask.bmp'), 'BMP')
    done(P('dll/cpl/sysdm/resources/rosbitmap.bmp')); done(P('dll/cpl/sysdm/resources/rosbitmap_mask.bmp'))

    # About banners 413x72
    save_bmp24(banner(413, 72), P('dll/win32/shell32/res/bitmaps/aboutbanner.bmp')); done(P('dll/win32/shell32/res/bitmaps/aboutbanner.bmp'))
    save_bmp24(banner(413, 72, '\u00a9 2026 LinOS \u00b7 based on the LiberNT and ReactOS sources'),
               P('dll/win32/syssetup/resources/reactos.bmp'), 2835); done(P('dll/win32/syssetup/resources/reactos.bmp'))

    # Wallpaper
    wp = P('modules/wallpapers/LinOSGenesis.png'); wallpaper(1920, 1080).save(wp, optimize=True); done(wp)
    print('\n'.join(out))

if __name__ == '__main__':
    main()
