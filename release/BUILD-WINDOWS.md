# Windows x64 build

The Windows build uses the UCRT64 environment in MSYS2 and targets 64-bit Windows 10 and Windows 11.

Run the **Windows build** workflow from the repository's Actions page. It builds FileZilla, gathers the DLLs imported by the executable, includes their license notices, and uploads a ZIP artifact with checksums. Before uploading, it tests Ed25519, RSA, and ECDSA certificates, an encrypted private key with an explicit certificate path, ordinary private keys, and rejection of expired and mismatched certificates on the Windows runner.

To build locally, install the packages listed in `.github/workflows/windows.yml` in an MSYS2 UCRT64 terminal and run `bash release/build-windows.sh` from the source directory, followed by `python release/package-windows.py windows-install "$MINGW_PREFIX" dist`. Run `python release/test-windows.py dist/FileZilla-3.72.1-ssh-certs-win64/filezilla.exe` using native Windows Python with AsyncSSH, bcrypt, and pywinauto installed to repeat the integration tests.

Extract the complete ZIP to a directory and launch `filezilla.exe`. The ZIP contains the required runtime DLLs and uses the user's normal FileZilla configuration directory. The binary is unsigned.

`DEPENDENCIES.txt` lists the exact MSYS2 runtime package versions. The MSYS2 package browser at https://packages.msys2.org/ provides the upstream source and packaging recipes for those packages. FileZilla's source and its SSH certificate implementation are in this repository. The prominent fzssh attribution is included in the ZIP and the application's About dialog.

The release includes the matching MSYS2 dependency source archives in the Windows dependency source ZIP. SOURCES.json records each package version, download URL, and SHA-256 checksum. The published Windows binary passed its native certificate tests in [GitHub Actions](https://github.com/Daniel-Noethen/FileZilla_SSH-Certs/actions/runs/48817652984).
