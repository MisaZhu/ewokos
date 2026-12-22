#!/bin/sh
# Host checks use fake device responses and the actual graph pixel/clip code.
set -eu
cd "$(dirname "$0")/.."
graph=${GRAPH_SRC:-../../../gui/libs/graph}
t=$(mktemp -d)
trap 'rm -rf "$t"' EXIT
mkdir "$t/ewoksys" "$t/g2dclient"
printf '#include <stdint.h>\nint g2d_get_version(uint32_t*);\n' > "$t/g2dclient/g2dclient.h"
printf '#include <stdint.h>\n#include <stdbool.h>\n' > "$t/ewoksys/ewokdef.h"
cat > "$t/ewoksys/mstr.h" <<'STUB'
typedef struct str str_t;
str_t* str_new(const char*);
void str_add(str_t*, const char*);
char* str_detach(str_t*);
STUB
{
    echo '#include <graph/graph.h>'
    sed -n '/^bool grect_insect(/,/^}/p' "$graph/src/blt.c"
    sed -n '/^inline uint32_t argb(/,/^}/p' "$graph/src/graph.c"
    sed -n '/^inline void graph_pixel_argb_raw(/,/^}/p' "$graph/src/pixel.c"
} > "$t/ref.c"
${CC:-cc} -I"$t" -I"$graph/include" -I. -O1 -fgnu89-inline -std=c11 \
    -fsanitize=address,undefined -Wall -Werror tests/test-xgpu.c "$t/ref.c" -o "$t/test"
"$t/test"
