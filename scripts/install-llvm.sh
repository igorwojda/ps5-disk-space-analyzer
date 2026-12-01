#!/usr/bin/env bash
# Install clang, lld and the llvm-* tools of one LLVM major version, if missing.
# Called by `make toolchain`.
#
#   scripts/install-llvm.sh <version> <deb-dir>
#
# macOS: Homebrew's llvm@<version> and lld.
# Ubuntu: packages from apt.llvm.org (needs sudo). The .deb files are kept in
# <deb-dir> (inside .toolchain), so a restored .toolchain installs without
# downloading anything.
set -euo pipefail

version=$1
debs=$2

if [ "$(uname -s)" = Darwin ]; then
  if brew --prefix --installed "llvm@$version" > /dev/null 2>&1; then
    echo "LLVM $version already installed"
  else
    brew install "llvm@$version" lld
  fi
  exit 0
fi

if command -v "llvm-config-$version" > /dev/null; then
  echo "LLVM $version already installed"
  exit 0
fi

if ls "$debs"/*.deb > /dev/null 2>&1; then
  echo "LLVM $version packages found in $debs"
else
  codename=$(lsb_release -cs)
  curl -fsSL https://apt.llvm.org/llvm-snapshot.gpg.key | sudo tee /etc/apt/trusted.gpg.d/apt.llvm.org.asc > /dev/null
  echo "deb http://apt.llvm.org/$codename/ llvm-toolchain-$codename-$version main" | sudo tee /etc/apt/sources.list.d/llvm.list > /dev/null
  sudo apt-get update
  # Packages of other LLVM versions would only make the cache bigger.
  rm -rf "$(dirname "$debs")"/llvm-*-debs
  mkdir -p "$debs/partial"
  # Recommended packages (llvm-dev, clang-tools, cmake) aren't needed to compile.
  sudo apt-get install -y --no-install-recommends --download-only -o Dir::Cache::archives="$debs" \
    "clang-$version" "lld-$version" "llvm-$version"
  sudo rm -rf "$debs/partial" "$debs/lock"
  sudo chown -R "$(id -u):$(id -g)" "$debs"
fi

sudo apt-get install -y --no-install-recommends "$debs"/*.deb
