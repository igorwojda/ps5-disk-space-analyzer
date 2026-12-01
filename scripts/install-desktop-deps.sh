#!/usr/bin/env bash
# Install the libraries the desktop build links (libcurl, zlib), if missing.
# Called by `make desktop-deps`. Ubuntu/Debian only; macOS has them.
#
#   scripts/install-desktop-deps.sh <dir>
#
# The .deb files are kept in <dir> (inside .toolchain), so a cached <dir>
# installs again without apt-get update or a download. The packages must match
# the system's runtime libraries, so CI keys that cache on the runner image.
set -euo pipefail

dir=$1
packages=(libcurl4-openssl-dev zlib1g-dev)

if ! command -v dpkg > /dev/null; then
  echo "Not Debian or Ubuntu: install the libcurl and zlib development files yourself"
  exit 0
fi

missing=()
for pkg in "${packages[@]}"; do
  dpkg -s "$pkg" > /dev/null 2>&1 || missing+=("$pkg")
done
if [ ${#missing[@]} -eq 0 ]; then
  echo "Desktop libraries already installed"
  exit 0
fi

if ls "$dir"/*.deb > /dev/null 2>&1 && sudo dpkg -i "$dir"/*.deb > /dev/null; then
  echo "Desktop libraries installed from $dir"
  exit 0
fi

echo "Downloading ${missing[*]}"
rm -rf "$dir"
mkdir -p "$dir/partial"
sudo apt-get update -qq
sudo apt-get install -y -qq --no-install-recommends --download-only -o Dir::Cache::archives="$dir" "${missing[@]}"
sudo rm -rf "$dir/partial" "$dir/lock"
sudo chown -R "$(id -u):$(id -g)" "$dir"
sudo apt-get install -y -qq --no-install-recommends "$dir"/*.deb
echo "Desktop libraries installed, .deb files kept in $dir"
