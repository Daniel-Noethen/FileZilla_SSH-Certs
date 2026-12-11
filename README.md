# FileZilla with SSH user certificates

This fork of FileZilla Client 3.72.1 adds OpenSSH user certificate authentication for SFTP. It supports Ed25519, ECDSA, and RSA certificates, including passphrase-protected private keys.

## Download

The [releases page](https://github.com/Daniel-Noethen/FileZilla_SSH-Certs/releases) has an Ubuntu 22.04 x86-64 package and a portable archive. Install the `.deb` with `sudo apt install ./filezilla-ssh-certs_3.72.1-1_amd64.deb` and start it with `filezilla-ssh-certs`. For the archive, extract it and run `./filezilla-ssh-certs` from the extracted directory.

## AppImage

For Ubuntu 24.04 and 26.04 x86-64, download the AppImage from the releases page.

```sh
chmod +x FileZilla-3.72.1-ssh-certs-x86_64.AppImage
./FileZilla-3.72.1-ssh-certs-x86_64.AppImage
```

If FUSE is unavailable, launch with `--appimage-extract-and-run`. The AppImage bundles the image codecs needed for compatibility with newer Ubuntu releases.

## Windows

Download the Windows x64 ZIP from the releases page, extract the complete archive, and run `filezilla.exe`. The ZIP includes the runtime DLLs and targets Windows 10 and Windows 11. The executable is unsigned.

[Windows build instructions](release/BUILD-WINDOWS.md) describe the native MSYS2 build and certificate integration tests.

## Connect with a certificate

1. Open **Site Manager** and choose **SFTP** and **Key file**.
2. Enter the SSH server hostname and username, then select your private key.
3. For a key named `id_ed25519`, FileZilla looks for `id_ed25519-cert.pub` alongside it. Use **SSH certificate** to select a certificate at a different path.

[Build instructions](release/BUILD-LINUX.md) describe how to rebuild and package the Linux release. See the [upstream README](README) and [FileZilla license](COPYING) for credits and license terms.

This software incorporates components from fzssh, copyright (c) 2025-2026 Tim Kosse and Business Follows Srl.
