# Build the Ubuntu 22.04 x86-64 release

Download the source for this release and `FileZilla-3.72.1-ssh-certs-dependency-sources.tar.xz` from the same GitHub release. The dependency archive includes the upstream source archives used for the published build.

Install the build tools and system development libraries on Ubuntu 22.04.

```sh
sudo apt install build-essential pkg-config python3 ninja-build gettext \
    libgtk-3-dev libdbus-1-dev libsqlite3-dev libgnutls28-dev libidn2-dev libgmp-dev \
    libargon2-dev libjpeg-dev libtiff-dev libpng-dev libpcre2-dev libexpat1-dev \
    zlib1g-dev libcppunit-dev patchelf
```

From the FileZilla source directory, set up separate directories for sources and build products.

```sh
source_dir=$(pwd -P)
build_dir=$(mktemp -d)
deps="$build_dir/deps"
app="$build_dir/app"
mkdir -p "$build_dir/sources" "$deps" "$app"
tar -xf /path/to/FileZilla-3.72.1-ssh-certs-dependency-sources.tar.xz -C "$build_dir/sources"
sources="$build_dir/sources"
for archive in "$sources"/*.tar.*; do tar -xf "$archive" -C "$sources"; done
export PKG_CONFIG_PATH="$deps/lib/pkgconfig${PKG_CONFIG_PATH:+:$PKG_CONFIG_PATH}"
export LD_LIBRARY_PATH="$deps/lib${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
jobs=$(nproc)
```

Build Nettle, libfilezilla, fzssh, and wxWidgets.

```sh
(
    cd "$sources/nettle-3.10.2"
    ./configure --prefix="$deps" --libdir="$deps/lib" --disable-static
    make -j"$jobs"
    make install
)
(
    cd "$sources/libfilezilla-0.59.0"
    ./configure --prefix="$deps" --libdir="$deps/lib" CXXFLAGS=-O1
    make -j"$jobs"
    make install
)
python3 "$sources/meson-1.6.1/meson.py" setup "$build_dir/fzssh" "$sources/fzssh-1.5.2" \
    --prefix="$deps" --libdir=lib --buildtype=debugoptimized
ninja -C "$build_dir/fzssh" -j"$jobs" install

mkdir -p "$build_dir/wx"
(
    cd "$build_dir/wx"
    "$sources/wxWidgets-3.2.9/configure" --prefix="$deps" --with-gtk=3 \
        --disable-mediactrl --disable-webview --disable-stc --disable-html \
        --disable-ribbon --disable-propgrid --disable-richtext
    make -j"$jobs"
    make install
)
```

Build and test FileZilla, then use the packaging script to generate both binary packages. The release build uses the English interface and disables upstream update checks.

```sh
mkdir -p "$build_dir/filezilla"
(
    cd "$build_dir/filezilla"
    CPPFLAGS="-I$sources/regex-boost-1.88.0/include" "$source_dir/configure" \
        --prefix="$app" --with-wx-config="$deps/bin/wx-config" --with-pugixml=builtin \
        --disable-locales --disable-autoupdatecheck --disable-manualupdatecheck CXXFLAGS=-O1
    make -j"$jobs"
    make check -j"$jobs"
    make install
)
"$source_dir/release/package-linux.sh" "$app" "$deps" "$sources" "$source_dir/dist"
```

## AppImage

Build an additional wxWidgets installation with its bundled image codecs, then run the AppImage packaging script. This avoids depending on release-specific system TIFF and JPEG library versions.

```sh
wx_appimage="$build_dir/wx-appimage-prefix"
mkdir -p "$build_dir/wx-appimage"
(
    cd "$build_dir/wx-appimage"
    "$sources/wxWidgets-3.2.9/configure" --prefix="$wx_appimage" --with-gtk=3 \
        --disable-mediactrl --disable-webview --disable-stc --disable-html \
        --disable-ribbon --disable-propgrid --disable-richtext \
        --with-libtiff=builtin --with-libjpeg=builtin --with-libpng=builtin --with-regex=builtin
    make -j"$jobs"
    make install
)
```

Download appimagetool 1.9.1 for x86-64 from AppImage/appimagetool and the x86-64 runtime from AppImage/type2-runtime. Extract appimagetool using `--appimage-extract` when FUSE is unavailable, then provide the extracted `squashfs-root/AppRun` as the tool path.

```sh
"$source_dir/release/package-appimage.sh" \
    "$source_dir/dist/FileZilla-3.72.1-ssh-certs-linux-x86_64.tar.xz" \
    "$wx_appimage" /path/to/appimagetool /path/to/runtime-x86_64 \
    "$sources/wxWidgets-3.2.9" \
    "$source_dir/dist/FileZilla-3.72.1-ssh-certs-x86_64.AppImage"
```

Make the AppImage executable and launch it. On systems with FUSE disabled, use `./FileZilla-3.72.1-ssh-certs-x86_64.AppImage --appimage-extract-and-run`.

The published AppImage passed SSH certificate integration tests in Ubuntu 24.04 and 26.04 containers using extraction mode. It also passed the GUI and certificate tests on Ubuntu 22.04.

The runtime source and libfuse source are provided in the separate AppImage runtime source archive. This build uses runtime commit fedfad5.

The packaging tools used for this release have the following SHA-256 checksums.

```text
ed4ce84f0d9caff66f50bcca6ff6f35aae54ce8135408b3fa33abfc3cb384eb0  appimagetool-x86_64.AppImage
617aa77314d57c8b8e4fae9c3f0b35af7b30d5529cb69e98f64f92510ed98a46  runtime-x86_64
```
