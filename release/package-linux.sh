#!/usr/bin/env bash
# Package the Ubuntu 22.04 x86-64 build from its two installation prefixes.
set -euo pipefail

if [[ $# != 4 ]]; then
    echo "Usage: $0 FILEZILLA_PREFIX DEPENDENCY_PREFIX DEPENDENCY_SOURCES OUTPUT_DIR" >&2
    exit 2
fi

release_dir=$(cd -- "$(dirname -- "$0")" && pwd)
app=$(realpath -- "$1")
deps=$(realpath -- "$2")
sources=$(realpath -- "$3")
mkdir -p -- "$4"
output=$(realpath -- "$4")
version=3.72.1
name=FileZilla-${version}-ssh-certs-linux-x86_64
stage=$(mktemp -d)
trap 'rm -rf -- "$stage"' EXIT

bundle="$stage/$name"
mkdir -p -- "$bundle/bin" "$bundle/lib" "$bundle/share" "$bundle/licenses"
install -m 755 "$app/bin/filezilla" "$bundle/bin/filezilla"
cp -a -- "$app/share/filezilla" "$bundle/share/"
install -m 755 "$release_dir/filezilla-ssh-certs" "$bundle/filezilla-ssh-certs"
install -m 644 "$release_dir/../README.md" "$bundle/"
install -m 644 "$release_dir/../COPYING" "$bundle/licenses/FileZilla-GPL.txt"
install -m 644 "$sources/fzssh-1.5.2/agpl3.txt" "$bundle/licenses/fzssh-AGPL.txt"
install -m 644 "$sources/fzssh-1.5.2/README" "$bundle/licenses/fzssh-README.txt"
install -m 644 "$sources/libfilezilla-0.59.0/COPYING" "$bundle/licenses/libfilezilla-GPL.txt"
install -m 644 "$sources/nettle-3.10.2/"COPYING* "$bundle/licenses/"
install -m 644 "$sources/wxWidgets-3.2.9/docs/licence.txt" "$bundle/licenses/wxWidgets.txt"
install -m 644 "$sources/wxWidgets-3.2.9/docs/gpl.txt" "$bundle/licenses/wxWidgets-GPL.txt"
install -m 644 "$sources/wxWidgets-3.2.9/docs/lgpl.txt" "$bundle/licenses/wxWidgets-LGPL.txt"
install -m 644 "$sources/LICENSE_1_0.txt" "$bundle/licenses/Boost-Software-License.txt"

# Bundle locally built shared libraries and use Ubuntu's system libraries for the rest.
dependencies=$(LD_LIBRARY_PATH="$deps/lib:$app/lib" ldd "$app/bin/filezilla")
if [[ "$dependencies" == *"not found"* ]]; then
    printf '%s\n' "$dependencies" >&2
    exit 1
fi
while read -r library path; do
    install -m 644 "$path" "$bundle/lib/$library"
done < <(awk -v a="$app/lib/" -v d="$deps/lib/" '$2 == "=>" && (index($3, a) == 1 || index($3, d) == 1) { print $1, $3 }' <<<"$dependencies")

# Relative RUNPATHs keep the build independent of its original install location.
strip --strip-unneeded "$bundle/bin/filezilla" "$bundle/lib/"*.so*
patchelf --set-rpath '$ORIGIN/../lib' "$bundle/bin/filezilla"
for library in "$bundle/lib/"*.so*; do
    patchelf --set-rpath '$ORIGIN' "$library"
done
dependencies=$(env -u LD_LIBRARY_PATH ldd "$bundle/bin/filezilla")
if [[ "$dependencies" == *"not found"* ]]; then
    printf '%s\n' "$dependencies" >&2
    exit 1
fi
tar -C "$stage" --owner=0 --group=0 -cJf "$output/$name.tar.xz" "$name"

package="$stage/deb"
mkdir -p -- "$package/DEBIAN" "$package/usr/bin" "$package/opt" "$package/usr/share/doc/filezilla-ssh-certs"
cp -a "$bundle" "$package/opt/filezilla-ssh-certs"
ln -s /opt/filezilla-ssh-certs/filezilla-ssh-certs "$package/usr/bin/filezilla-ssh-certs"
cp -a "$bundle/licenses/." "$package/usr/share/doc/filezilla-ssh-certs/"
cat > "$package/DEBIAN/control" <<CONTROL
Package: filezilla-ssh-certs
Version: $version-1
Section: net
Priority: optional
Architecture: amd64
Maintainer: Daniel Noethen <1893186+Daniel-Noethen@users.noreply.github.com>
Depends: libc6 (>= 2.34), libstdc++6 (>= 11), libgcc-s1, libgtk-3-0, libdbus-1-3, libsqlite3-0, libgnutls30, libgmp10, libargon2-1, libcrypt1, libjpeg-turbo8, libtiff5, libpng16-16, libpcre2-32-0, libexpat1, zlib1g, libx11-6, libsm6, libxkbcommon0, libxtst6
Description: FileZilla Client with OpenSSH user certificate support
 FileZilla FTP and SFTP client with OpenSSH user certificate authentication.
 Built for Ubuntu 22.04 x86-64.
CONTROL
dpkg-deb --root-owner-group --build "$package" "$output/filezilla-ssh-certs_${version}-1_amd64.deb"
