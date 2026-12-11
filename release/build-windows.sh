#!/usr/bin/env bash
set -euo pipefail
source_dir=$(pwd -P)
mkdir -p src/fzshellext/32 src/fzshellext/64
autoreconf -fiv
mkdir -p windows-build dist
cd windows-build
"$source_dir/configure" --prefix="$source_dir/windows-install" \
    --build="$MINGW_CHOST" --host="$MINGW_CHOST" --target="$MINGW_CHOST" \
    --disable-shellext --disable-locales --disable-autoupdatecheck --disable-manualupdatecheck \
    --with-pugixml=builtin --with-wx-config="$MINGW_PREFIX/bin/wx-config-3.2" \
    CXXFLAGS='-O2' CFLAGS='-O2'
make -j"$(nproc)" MAYBE_FZSHELLEXT=
make install MAYBE_FZSHELLEXT=
cd "$source_dir"
python release/package-windows.py windows-install "$MINGW_PREFIX" dist
