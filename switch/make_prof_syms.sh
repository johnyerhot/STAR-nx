#!/bin/sh
# prof_syms.txt for the Switch profiler (prof_switch.cpp): "<hex address> <function>" for every code symbol of the ELF,
# sorted by address. Args: nm, the ELF, the output file. (Run by the build after STAR links: src/CMakeLists.txt.)
"$1" -n -C --defined-only "$2" | awk '$2 ~ /^[tTwW]$/ { a = $1; $1 = ""; $2 = ""; sub(/^ +/, ""); print a, $0 }' > "$3"
