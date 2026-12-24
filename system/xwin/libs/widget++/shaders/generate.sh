#!/bin/sh
set -eu
cd "$(dirname "$0")"
out=${OUT:-/tmp/qcom8gen3-builtin-shaders}
make -C ../../../../../hardwares/qcom/8gen3/system/libs/adreno -f shaders/Makefile.host OUT="$out" compiler
"$out/generate" raster style.comp style_blob.h
sed -e '1c\
/* Generated from style.comp by shaders/generate.sh. */
' -e 's/qcom8gen3_raster_blob/widget_style_blob/g;s/QCOM8GEN3_RASTER_BLOB/WIDGET_STYLE_BLOB/g' style_blob.h > style_blob.tmp
mv style_blob.tmp style_blob.h
