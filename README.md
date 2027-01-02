<p align="center"><img src="media/graphics/branding/linos-banner.png" width="480" alt="LinOS NT Genesis"></p>

# LinOS NT Genesis

**Türkçe** | [English](#english)

Windows programlarını ve sürücülerini çalıştırmayı hedefleyen, özgür bir NT işletim sistemi. Türkçe gelir.

![LinOS NT masaüstü](media/graphics/screenshots/masaustu.png)

**İndir:** [son sürüm](../../releases/latest) · [linos.basgelsin.net/nt](https://linos.basgelsin.net/nt/)

> Geliştirme sürüyor. Önce sanal makinede ya da içinde önemli dosya olmayan bir bilgisayarda deneyin.

- Kurulu gelen programlar: LinSurf (web tarayıcısı), LinIRC, LinSSH, LinDisk
- LinOS Update: yalnızca değişen kısımları indirir, açılmayan güncellemeyi geri alır
- Eksik sürücüleri internetten bulup kurar
- Yapılan değişikliklerin listesi ve derleme adımları: [LINOS.md](LINOS.md)

ISO dosyasını [Rufus](https://rufus.ie) gibi bir araçla USB belleğe yazıp bilgisayarı ondan başlatın. Secure Boot kapalı olmalı.

## English

A free NT operating system that aims to run Windows programs and drivers. It comes in Turkish by default.

**Download:** [latest release](../../releases/latest) · [linos.basgelsin.net/nt](https://linos.basgelsin.net/nt/)

It is under development: try it in a virtual machine or on a computer without important files first. Secure Boot must be off.
The changes and the build steps are in [LINOS.md](LINOS.md).

## Kaynak ve lisans / Origin and licence

LinOS NT is based on the [LiberNT](https://github.com/LiberNT/LiberNT) sources (commit `46cf250fc68e123432039aded3e1a34436010bc2`, with most later changes up to `7cdfb3c56`),
which began as a fork of [ReactOS](https://reactos.org). It is not LiberNT and is not endorsed by the LiberNT or ReactOS
projects or by Microsoft. This repository is a snapshot; the earlier history and its authors are in those repositories.

The code is under the [GNU GPL 3.0](COPYING); some parts carry their own licences, given in the files. Much of the LinOS work is
written with the help of an AI assistant (Claude).
