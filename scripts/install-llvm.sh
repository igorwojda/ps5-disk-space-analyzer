#!/usr/bin/env bash
# Install clang, lld and the llvm-* tools of one LLVM major version, if missing.
# Called by `make toolchain`.
#
#   scripts/install-llvm.sh <version> <dir>
#
# macOS: Homebrew's llvm@<version> and lld (<dir> is unused).
# Ubuntu: the apt.llvm.org packages are downloaded and unpacked into <dir>
# (inside .toolchain), not installed, so no sudo is needed and a restored
# .toolchain needs no install step at all. The Makefile points LLVM_CONFIG and
# LD_LIBRARY_PATH at <dir>.
set -euo pipefail

version=$1
dir=$2

if [ "$(uname -s)" = Darwin ]; then
  if brew --prefix --installed "llvm@$version" > /dev/null 2>&1; then
    echo "LLVM $version already installed"
  else
    brew install "llvm@$version" lld
  fi
  exit 0
fi

if [ -x "$dir/usr/lib/llvm-$version/bin/llvm-config" ]; then
  echo "LLVM $version already in $dir"
  exit 0
fi

# What the PS5 SDK runs: clang, ld.lld, llvm-ar/nm/objcopy/ranlib/strip and
# llvm-config, plus the libraries and clang's built-in headers they need.
packages="clang-$version lld-$version llvm-$version libllvm$version libclang-cpp$version libclang-common-$version-dev"

codename=$(. /etc/os-release && echo "$VERSION_CODENAME")
arch=$(dpkg --print-architecture)
base="https://apt.llvm.org/$codename"
# Next to <dir>, so the final move is a rename.
mkdir -p "$(dirname "$dir")"
tmp=$(mktemp -d "$(dirname "$dir")/.llvm-download.XXXXXX")
trap 'rm -rf "$tmp"' EXIT

echo "Downloading LLVM $version for $codename/$arch from apt.llvm.org"
curl -fsSL --retry 3 "$base/dists/llvm-toolchain-$codename-$version/main/binary-$arch/Packages.gz" | gunzip > "$tmp/Packages"
mkdir -p "$tmp/root"
for pkg in $packages; do
  read -r file sha < <(awk -v p="$pkg" '
    /^Package: / { n = $2 }
    n == p && /^Filename: / { f = $2 }
    n == p && /^SHA256: / { s = $2 }
    END { if (f) print f, s }' "$tmp/Packages") || true
  if [ -z "${file:-}" ]; then
    echo "error: $pkg not found on apt.llvm.org for $codename" >&2
    exit 1
  fi
  curl -fsSL --retry 3 "$base/$file" -o "$tmp/$pkg.deb"
  echo "$sha  $tmp/$pkg.deb" | sha256sum --check --quiet
  dpkg-deb -x "$tmp/$pkg.deb" "$tmp/root"
  echo "  $pkg"
  unset file sha
done

# Other LLVM versions would only make the cache bigger.
rm -rf "$(dirname "$dir")"/llvm-*
mv "$tmp/root" "$dir"
full=$(LD_LIBRARY_PATH="$(echo "$dir"/usr/lib/*-linux-gnu)" "$dir/usr/lib/llvm-$version/bin/llvm-config" --version)
echo "LLVM $full unpacked in $dir"
