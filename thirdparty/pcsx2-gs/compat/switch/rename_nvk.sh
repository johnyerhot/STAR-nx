#!/bin/sh
# rename_nvk.sh <nm> <objcopy> <libvulkan.a> <out.a>: a copy of Mesa NVK's archive with every vk* function it defines
# renamed nvk_vk* (thirdparty/pcsx2-gs/CMakeLists.txt says why).
set -e
nm="$1"; objcopy="$2"; in="$3"; out="$4"
map="$out.syms"
"$nm" -g --defined-only "$in" 2>/dev/null | awk '$3 ~ /^vk[A-Z]/ {print $3 " nvk_" $3}' | sort -u > "$map"
"$objcopy" --redefine-syms="$map" "$in" "$out.tmp"
mv "$out.tmp" "$out"
