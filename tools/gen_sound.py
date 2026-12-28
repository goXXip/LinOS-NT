#!/usr/bin/python3
# LinOS NT açılış sesi: yükselen bir ışık süpürmesi, sıcak bir akor ve halkanın kapanışında çan parıltısı.
# Tamamı hesapla üretilir (örnek ses kullanılmaz).  gen_sound.py <çıktı.wav>
import sys, wave
import numpy as np
SR = 44100; N = int(SR * 4.6); t = np.arange(N) / SR
rng = np.random.default_rng(2026); L = np.zeros(N); R = np.zeros(N)
A = lambda n: 440.0 * 2 ** ((n - 69) / 12)          # MIDI -> Hz
def add(x, at, pan, g):
    i = int(at * SR); n = min(len(x), N - i)
    L[i:i + n] += x[:n] * g * np.cos(pan * np.pi / 2); R[i:i + n] += x[:n] * g * np.sin(pan * np.pi / 2)
def low(x, hz):                                      # sıfır fazlı yumuşak alçak geçiren
    f = np.fft.rfft(x); w = np.fft.rfftfreq(len(x), 1 / SR); return np.fft.irfft(f / (1 + (w / hz) ** 4), len(x))
def pad(n, start, length, g, pan):
    m = int(length * SR); s = np.arange(m) / SR; x = np.zeros(m)
    for d in (-.9, 0.0, .7):
        ph = rng.random() * 6.28
        for h, a in ((1, 1), (2, .42), (3, .2), (4, .1), (5, .05)):
            x += a * np.sin(2 * np.pi * (A(n) * h + d * h * .55) * s + ph * h)
    e = np.minimum(1, s / .55) ** 1.6 * np.clip((length - s) / (length * .62), 0, 1) ** 1.7
    add(x * e, start, pan, g)
def bell(n, start, g, pan, decay):
    m = int(min(decay * 7, 4.5) * SR); s = np.arange(m) / SR; f = A(n)
    x = sum(a * np.sin(2 * np.pi * f * h * s) * np.exp(-s * k / decay) for h, a, k in ((1, 1, 1), (2.0, .34, 1.9), (3.01, .16, 3.2), (5.4, .06, 6)))
    add(x * (1 - np.exp(-s / .003)), start, pan, g)
# 1) ışık yükseliyor: süzülmüş gürültü + kayan ton
m = int(1.15 * SR); s = np.arange(m) / SR; u = s / 1.15; noise = rng.standard_normal(m)
sweep = low(noise, 700) * (1 - u) + low(noise, 3800) * u
add(sweep * u ** 2.2 * np.clip((1.15 - s) / .16, 0, 1), 0, .5, .16)
glide = np.sin(2 * np.pi * np.cumsum(A(50) * 2 ** (u ** 1.5)) / SR); add(glide * u ** 1.5 * np.clip((1.15 - s) / .3, 0, 1), 0, .5, .13)
# 2) akor açılıyor: Re majör 9 (Re La Re Fa# La Mi)
for n, p in ((38, .5), (45, .42), (50, .6), (54, .3), (57, .7), (64, .5)): pad(n, .78, 3.5, .085 if n > 40 else .13, p)
# 3) halka kapanıyor: yükselen dört çan ve son parıltı
for n, at, g, p, d in ((74, 1.02, .20, .35, .5), (78, 1.20, .19, .62, .5), (81, 1.38, .19, .40, .55), (88, 1.60, .22, .56, .8), (93, 1.92, .09, .72, .6), (90, 2.06, .07, .28, .6)): bell(n, at, g, p, d)
# mekân: üstel sönen gürültüyle katlama
def room(x, seed):
    q = np.random.default_rng(seed); k = int(1.9 * SR); ir = low(q.standard_normal(k), 4200) * np.exp(-np.arange(k) / SR / .42); ir[:int(.012 * SR)] = 0
    ir /= np.sqrt(np.sum(ir ** 2)); z = N + k; return np.fft.irfft(np.fft.rfft(x, z) * np.fft.rfft(ir, z), z)[:N]
l = L + .30 * room(L * .8 + R * .2, 1); r = R + .30 * room(R * .8 + L * .2, 2)
fade = np.clip((N / SR - t) / .7, 0, 1) ** 1.5; x = np.stack([l, r], 1) * fade[:, None]
x = np.tanh(x / np.abs(x).max() * 1.25); x *= .62 / np.abs(x).max()
w = wave.open(sys.argv[1], 'wb'); w.setnchannels(2); w.setsampwidth(2); w.setframerate(SR)
w.writeframes((x * 32767 + rng.random(x.shape) - .5).astype('<i2').tobytes()); w.close()
