#!/bin/bash
# LinSurf Windows / LinOS NT derlemesi (root olarak, docker ile)
set -e
W=/home/basgel/linsurf-rs; B=/home/basgel/linssh-build
r() { docker run --rm --cpus 3 -u "$(id -u basgel):$(id -g basgel)" -e HOME=/tmp -e CEF_DIR=/w/cef -v $W:/w -v $B/cargo-cache:/cargo/registry -v $B/cargo-git:/cargo/git \
 -v /chroot/home/basgel/.local/opt/rosbe/llvm-mingw:/llvm-mingw:ro -w /w -e CARGO_TARGET_X86_64_PC_WINDOWS_GNULLVM_LINKER=x86_64-w64-mingw32-clang \
 -e CARGO_TARGET_X86_64_PC_WINDOWS_GNULLVM_RUSTFLAGS="-C target-feature=+crt-static" -e CC_x86_64_pc_windows_gnullvm=x86_64-w64-mingw32-clang \
 -e AR_x86_64_pc_windows_gnullvm=x86_64-w64-mingw32-ar linirc-win-builder sh -c "PATH=\$PATH:/llvm-mingw/bin; $1"; }
r 'cargo build --release -q --target x86_64-pc-windows-gnullvm' 2>&1 | grep -E '^error' -A8 || true
D=$W/target/x86_64-pc-windows-gnullvm/release/linsurf.dll
ls -la $D
# libunwind.dll pakette yok: ona bağlıysa program açılmaz
if objdump -p $D | grep -qi 'DLL Name: libunwind'; then echo "HATA: libunwind.dll bağımlılığı var"; exit 1; fi
echo tamam
