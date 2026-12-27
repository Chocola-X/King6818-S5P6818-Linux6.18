#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-only
# Stage theme data only. Never execute scripts from the artwork repository.
set -euo pipefail
git clone --depth=1 --single-branch https://github.com/Chocola-X/plymouth-theme-nekopara-chocola.git theme-src
rev=$(git -C theme-src rev-parse HEAD)
echo "chocola=$rev" | tee -a base.version
src=theme-src/chocola.plymouth
grep -Fxq 'ModuleName=two-step' "$src"
grep -Fxq 'ImageDir=/usr/share/plymouth/themes/chocola/images' "$src"
test -s theme-src/images/animation-00.png
test -s theme-src/images/progress-00.png
for file in "$src" theme-src/images/*.png; do
    [[ -f "$file" && ! -L "$file" ]]
done
mkdir -p stage/chocola/images
install -m644 "$src" stage/chocola/
install -m644 theme-src/images/*.png stage/chocola/images/
