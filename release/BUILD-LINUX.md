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
