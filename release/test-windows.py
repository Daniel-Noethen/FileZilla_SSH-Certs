"""Exercise the packaged Windows GUI against a local certificate-authenticated SFTP server."""
import asyncio
import os
from pathlib import Path
import subprocess
import sys
import time
import xml.etree.ElementTree as ET

import asyncssh
from pywinauto import Application

binary = Path(sys.argv[1]).resolve()
logs = Path('windows-test-logs').resolve()
logs.mkdir(exist_ok=True)
# The packaged executable must resolve its DLLs without the MSYS2 toolchain on PATH.
env = os.environ | {'PATH': str(Path(os.environ['WINDIR']) / 'System32')}
defaults = binary.parent / 'fzdefaults.xml'
ca = asyncssh.generate_private_key('ssh-ed25519')
host = asyncssh.generate_private_key('ssh-ed25519')
plain = asyncssh.generate_private_key('ssh-ed25519')


class Server(asyncssh.SSHServer):
    def begin_auth(self, username):
        return True

    def public_key_auth_supported(self):
        return True

    def validate_ca_key(self, username, key):
        return username == 'certificate-test' and key == ca.convert_to_public()

    def validate_public_key(self, username, key):
        return username == 'certificate-test' and key == plain.convert_to_public()


def xml_file(path, root):
    ET.ElementTree(root).write(path, encoding='utf-8', xml_declaration=True)


def run_case(port, name, key, certificate=True, explicit=False, encrypted=False, expired=False, mismatch=False):
    directory = logs / name
    directory.mkdir(exist_ok=True)
    keyfile = directory / 'private key'
    key.write_private_key(keyfile, passphrase='test-passphrase' if encrypted else None)
    if certificate:
        public_key = plain if mismatch else key
        cert = ca.generate_user_certificate(public_key, name, principals=['certificate-test'],
                                           valid_before=int(time.time()) - 60 if expired else int(time.time()) + 3600)
        certfile = directory / 'custom certificate.pub' if explicit else Path(str(keyfile) + '-cert.pub')
        cert.write_certificate(certfile)
    config = directory / 'settings'
    config.mkdir(exist_ok=True)
    root = ET.Element('FileZilla3')
    settings = ET.SubElement(root, 'Settings')
    ET.SubElement(settings, 'Setting', name='Config Location').text = str(config)
    xml_file(defaults, root)
    root = ET.Element('FileZilla3')
    settings = ET.SubElement(root, 'Settings')
    logfile = directory / 'client.log'
    for name_, value in {'Logging file': str(logfile), 'SFTP use agent': '0', 'Greeting version': '3.72.1'}.items():
        ET.SubElement(settings, 'Setting', name=name_).text = value
    xml_file(config / 'filezilla.xml', root)
    root = ET.Element('FileZilla3')
    entry = ET.SubElement(root, 'Server', Host='127.0.0.1', Port=str(port))
    ET.SubElement(entry, 'Hostkey').text = host.export_public_key().decode().split()[1]
    xml_file(config / 'hostkeys.xml', root)
    root = ET.Element('FileZilla3')
    entry = ET.SubElement(ET.SubElement(root, 'Servers'), 'Server')
    for field, value in {'Host': '127.0.0.1', 'Port': str(port), 'Protocol': '1', 'Type': '0',
                         'Name': 'Test', 'Logontype': '5', 'User': 'certificate-test', 'Keyfile': str(keyfile)}.items():
        ET.SubElement(entry, field).text = value
    if explicit:
        ET.SubElement(entry, 'Parameter', Name='ssh_certificate_file').text = str(certfile)
    xml_file(config / 'sitemanager.xml', root)
    with (directory / 'console.log').open('w') as console:
        process = subprocess.Popen([binary, '-c', '0/Test'], env=env, stdout=console, stderr=console)
        try:
            if encrypted:
                app = Application(backend='win32').connect(process=process.pid, timeout=30)
                dialog = app.window(title='Enter SSH keyfile password')
                dialog.wait('visible', timeout=30)
                dialog.child_window(class_name='Edit').set_edit_text('test-passphrase')
                dialog.child_window(title='&OK', class_name='Button').click()
            expected = 'Could not connect to server' if expired or mismatch else 'Directory listing of'
            deadline = time.monotonic() + 30
            while time.monotonic() < deadline:
                output = logfile.read_text(encoding='utf-8', errors='replace') if logfile.exists() else ''
                if expected in output:
                    if certificate and not mismatch:
                        assert 'Authenticating with SSH certificate' in output
                    print(f'PASS {name}', flush=True)
                    return
                if process.poll() is not None:
                    break
                time.sleep(0.1)
            raise AssertionError(f'{name} failed\n{output}')
        finally:
            if process.poll() is None:
                process.terminate()
            process.wait(timeout=10)
            defaults.unlink(missing_ok=True)


async def main():
    server = await asyncssh.create_server(Server, '127.0.0.1', 0, server_host_keys=[host],
                                         sftp_factory=lambda channel: asyncssh.SFTPServer(channel, chroot=str(logs)))
    try:
        port = server.get_port()
        for algorithm in ('ssh-ed25519', 'ssh-rsa', 'ecdsa-sha2-nistp256'):
            key = asyncssh.generate_private_key(algorithm)
            await asyncio.to_thread(run_case, port, algorithm, key)
        key = asyncssh.generate_private_key('ssh-ed25519')
        await asyncio.to_thread(run_case, port, 'explicit-encrypted', key, explicit=True, encrypted=True)
        await asyncio.to_thread(run_case, port, 'plain-key', plain, certificate=False)
        await asyncio.to_thread(run_case, port, 'expired', key, expired=True)
        await asyncio.to_thread(run_case, port, 'mismatched', key, mismatch=True)
    finally:
        server.close()
        await server.wait_closed()


asyncio.run(main())
