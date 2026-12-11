#!/usr/bin/env bash
# Package the Linux payload with wxWidgets built using its bundled image codecs.
set -euo pipefail

if [[ $# != 6 ]]; then
    echo "Usage: $0 PORTABLE_ARCHIVE WX_PREFIX APPIMAGETOOL RUNTIME WX_SOURCE OUTPUT" >&2
    exit 2
fi
release_dir=$(cd -- "$(dirname -- "$0")" && pwd)
archive=$(realpath -- "$1")
wx=$(realpath -- "$2")
appimagetool=$(realpath -- "$3")
runtime=$(realpath -- "$4")
wx_source=$(realpath -- "$5")
output=$(realpath -m -- "$6")
stage=$(mktemp -d)
trap 'rm -rf -- "$stage"' EXIT

tar -xf "$archive" -C "$stage"
appdir="$stage/FileZilla.AppDir"
mv "$stage/FileZilla-3.72.1-ssh-certs-linux-x86_64" "$appdir"
for library in "$appdir/lib"/libwx*.so*; do
    name=$(basename -- "$library")
    install -m 644 "$wx/lib/$name" "$library"
    strip --strip-unneeded "$library"
    patchelf --set-rpath '$ORIGIN' "$library"
done
cp "$release_dir/../README.md" "$appdir/README.md"
install -m 644 "$wx_source/src/png/LICENSE" "$appdir/licenses/libpng.txt"
install -m 644 "$wx_source/src/jpeg/README" "$appdir/licenses/libjpeg.txt"
install -m 644 "$wx_source/src/tiff/COPYRIGHT" "$appdir/licenses/libtiff.txt"
install -m 644 "$wx_source/3rdparty/pcre/LICENCE" "$appdir/licenses/PCRE.txt"

cp "$release_dir/appimage-licenses/"*.txt "$appdir/licenses/"
install -m 755 "$release_dir/filezilla-ssh-certs" "$appdir/AppRun"
install -m 644 "$release_dir/../src/interface/resources/32x32/filezilla.png" "$appdir/filezilla.png"
cat > "$appdir/filezilla-ssh-certs.desktop" <<DESKTOP
[Desktop Entry]
Type=Application
Name=FileZilla SSH Certificates
Exec=AppRun
Icon=filezilla
Categories=Network;FileTransfer;
Terminal=false
DESKTOP

# The codecs are supplied by wxWidgets. These obsolete system ABIs would break newer Ubuntu releases.
if readelf -d "$appdir/lib/libwx_gtk3u_core-3.2.so.0" | grep -Eq 'lib(tiff|jpeg|png)[^]]*\.so'; then
    echo "wxWidgets must be built with --with-libtiff=builtin --with-libjpeg=builtin --with-libpng=builtin" >&2
    exit 1
fi
if env -u LD_LIBRARY_PATH ldd "$appdir/bin/filezilla" | grep -q 'not found'; then
    echo "The application has unresolved shared libraries" >&2
    exit 1
fi
ARCH=x86_64 "$appimagetool" --runtime-file "$runtime" --no-appstream "$appdir" "$output"
