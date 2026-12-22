#!/usr/bin/env bash
# Cài công cụ build vào .tools/ (Ubuntu 24.04 x86_64, dùng cho GitHub Actions
# và chạy tay). Các nguồn đều được ghim phiên bản.
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
T="${TOOLS_DIR:-$ROOT/.tools}"; mkdir -p "$T"

# Bộ công cụ Android dựng sẵn (extract.erofs, mkfs.erofs, lpmake, lpunpack,
# simg2img, img2simg) từ toraidl/hyperos_port, ghim theo commit.
TORAIDL_SHA=523b0f6378e77e9e93ba6e15a064f45b26274eab
tmp="$(mktemp -d)"
git -C "$tmp" init -q
git -C "$tmp" remote add origin https://github.com/toraidl/hyperos_port
git -C "$tmp" sparse-checkout set bin/Linux/x86_64
git -C "$tmp" fetch -q --depth 1 origin "$TORAIDL_SHA"
git -C "$tmp" checkout -q FETCH_HEAD
cp -a "$tmp"/bin/Linux/x86_64/. "$T"/
rm -rf "$tmp"

# payload-dumper-go (ssut), ghim phiên bản
PDG_VER=1.3.0
curl -fsSL "https://github.com/ssut/payload-dumper-go/releases/download/${PDG_VER}/payload-dumper-go_${PDG_VER}_linux_amd64.tar.gz" \
  | tar -xz -C "$T" payload-dumper-go

# secilc (SELinuxProject): bản của Ubuntu quá cũ cho luật của Android 17
SELINUX_SHA=1a242016414838d56dc7a865e7a563a51ddcc9d3
if ! "$T/secilc" --help >/dev/null 2>&1; then
  tmp="$(mktemp -d)"
  git -C "$tmp" init -q
  git -C "$tmp" fetch -q --depth 1 https://github.com/SELinuxProject/selinux "$SELINUX_SHA"
  git -C "$tmp" checkout -q FETCH_HEAD
  make -C "$tmp/libsepol/src" -j"$(nproc)" libsepol.a >/dev/null
  gcc -O2 -I"$tmp/libsepol/include" -I"$tmp/libsepol/cil/include" "$tmp/secilc/secilc.c" \
    "$tmp/libsepol/src/libsepol.a" -o "$T/secilc"
  rm -rf "$tmp"
fi

chmod +x "$T"/* 2>/dev/null || true
for t in secilc payload-dumper-go extract.erofs mkfs.erofs lpmake lpunpack simg2img img2simg; do
  if [ -x "$T/$t" ] || command -v "$t" >/dev/null; then echo "  ok  $t"; else echo "  THIEU $t"; missing=1; fi
done
[ -z "${missing:-}" ] || { echo "Thiếu công cụ, xem log ở trên."; exit 1; }
