#!/usr/bin/env python3
"""Pruebas de integración del servidor FTP usando el cliente ftplib de Python.

Arranca el binario en un puerto libre sobre un directorio temporal y ejecuta
una sesión real contra él. Uso:  make test
"""

import ftplib
import io
import os
import signal
import socket
import subprocess
import tempfile
import time
import unittest
from pathlib import Path

SERVER_BIN = Path(os.environ.get(
    "FTP_SERVER_BIN", Path(__file__).resolve().parent.parent / "ftp_server"))
USER = "alumno"
PASSWORD = "secreto"


def free_port() -> int:
    with socket.socket() as s:
        s.bind(("127.0.0.1", 0))
        return s.getsockname()[1]


class FTPServerTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.tmp = tempfile.TemporaryDirectory()
        cls.root = Path(cls.tmp.name) / "root"
        cls.root.mkdir()
        (cls.root / "hola.txt").write_text("hola mundo\n")
        # Un fichero fuera de la raíz que el cliente nunca debe poder leer.
        (Path(cls.tmp.name) / "secreto.txt").write_text("no deberías verme")

        cls.port = free_port()
        cls.log = open(Path(cls.tmp.name) / "server.log", "w")
        cls.proc = subprocess.Popen(
            [str(SERVER_BIN), "-p", str(cls.port), "-d", str(cls.root),
             "-u", USER, "-P", PASSWORD],
            stderr=cls.log)

        deadline = time.time() + 5
        while time.time() < deadline:
            try:
                socket.create_connection(("127.0.0.1", cls.port), timeout=1).close()
                return
            except OSError:
                time.sleep(0.05)
        cls.proc.kill()
        raise RuntimeError("El servidor no arrancó a tiempo")

    @classmethod
    def tearDownClass(cls):
        cls.proc.send_signal(signal.SIGINT)
        try:
            code = cls.proc.wait(timeout=5)
        finally:
            if cls.proc.poll() is None:
                cls.proc.kill()
            cls.log.close()
            cls.tmp.cleanup()
        if code != 0:
            raise AssertionError(f"El servidor terminó con código {code} tras SIGINT")

    def connect(self, passive=True, login=True) -> ftplib.FTP:
        ftp = ftplib.FTP()
        ftp.connect("127.0.0.1", self.port, timeout=5)
        if login:
            ftp.login(USER, PASSWORD)
        ftp.set_pasv(passive)
        self.addCleanup(ftp.close)
        return ftp

    # --- Autenticación -------------------------------------------------

    def test_welcome(self):
        ftp = self.connect(login=False)
        self.assertTrue(ftp.getwelcome().startswith("220"))

    def test_wrong_password(self):
        ftp = self.connect(login=False)
        with self.assertRaisesRegex(ftplib.error_perm, "^530"):
            ftp.login(USER, "incorrecta")

    def test_wrong_user(self):
        ftp = self.connect(login=False)
        with self.assertRaisesRegex(ftplib.error_perm, "^530"):
            ftp.login("otro", PASSWORD)

    def test_commands_require_login(self):
        ftp = self.connect(login=False)
        with self.assertRaisesRegex(ftplib.error_perm, "^530"):
            ftp.sendcmd("PWD")

    def test_unknown_command(self):
        ftp = self.connect()
        with self.assertRaisesRegex(ftplib.error_perm, "^502"):
            ftp.sendcmd("FOOBAR")

    # --- Directorios ---------------------------------------------------

    def test_directories(self):
        ftp = self.connect()
        self.assertEqual(ftp.pwd(), "/")
        self.assertEqual(ftp.mkd("carpeta"), "/carpeta")
        ftp.cwd("carpeta")
        self.assertEqual(ftp.pwd(), "/carpeta")
        ftp.sendcmd("CDUP")
        self.assertEqual(ftp.pwd(), "/")
        ftp.rmd("carpeta")
        self.assertFalse((self.root / "carpeta").exists())

    def test_cannot_escape_root(self):
        ftp = self.connect()
        for path in ("..", "../..", "/..", "/../.."):
            with self.assertRaisesRegex(ftplib.error_perm, "^550"):
                ftp.cwd(path)
        self.assertEqual(ftp.pwd(), "/")
        with self.assertRaisesRegex(ftplib.error_perm, "^550"):
            ftp.retrbinary("RETR ../secreto.txt", lambda _: None)

    # --- Transferencias ------------------------------------------------

    def roundtrip(self, passive: bool):
        ftp = self.connect(passive=passive)
        name = f"datos_{'pasv' if passive else 'port'}.bin"
        payload = os.urandom(300_000)

        ftp.storbinary(f"STOR {name}", io.BytesIO(payload))
        self.assertEqual((self.root / name).read_bytes(), payload)
        self.assertEqual(ftp.size(name), len(payload))

        received = bytearray()
        ftp.retrbinary(f"RETR {name}", received.extend)
        self.assertEqual(bytes(received), payload)

        ftp.delete(name)
        self.assertFalse((self.root / name).exists())

    def test_transfer_passive(self):
        self.roundtrip(passive=True)

    def test_transfer_active(self):
        self.roundtrip(passive=False)

    def test_retr_missing_file(self):
        ftp = self.connect()
        with self.assertRaisesRegex(ftplib.error_perm, "^550"):
            ftp.retrbinary("RETR no_existe.txt", lambda _: None)

    def test_listings(self):
        ftp = self.connect()
        self.assertIn("hola.txt", ftp.nlst())

        lines = []
        ftp.retrlines("LIST", lines.append)
        entry = next(line for line in lines if line.endswith(" hola.txt"))
        self.assertTrue(entry.startswith("-rw"))
        self.assertIn(" 11 ", entry)  # tamaño de "hola mundo\n"

    def test_rename(self):
        ftp = self.connect()
        (self.root / "viejo.txt").write_text("x")
        ftp.rename("viejo.txt", "nuevo.txt")
        self.assertTrue((self.root / "nuevo.txt").exists())
        self.assertFalse((self.root / "viejo.txt").exists())
        ftp.delete("nuevo.txt")

    def test_concurrent_clients(self):
        clients = [self.connect() for _ in range(5)]
        for ftp in clients:
            self.assertIn("hola.txt", ftp.nlst())

    def test_quit(self):
        ftp = self.connect()
        self.assertTrue(ftp.quit().startswith("221"))


if __name__ == "__main__":
    unittest.main()
