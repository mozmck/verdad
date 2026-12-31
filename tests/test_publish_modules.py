#!/usr/bin/env python3
"""Publish pretend modules in a repository in another folder on this computer."""

import contextlib
import functools
import http.server
import io
import json
import os
import shlex
import shutil
import sys
import tarfile
import tempfile
import threading
import unittest
import zipfile
from pathlib import Path
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parent.parent / "tools"))
import publish_modules  # noqa: E402


class QuietHandler(http.server.SimpleHTTPRequestHandler):
    def log_message(self, *arguments) -> None:
        pass


@unittest.skipUnless(shutil.which("rsync"), "needs rsync")
class PublishModulesTest(unittest.TestCase):
    def setUp(self) -> None:
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.root = Path(folder.name)
        self.source = self.root / "source"
        self.server = self.root / "site" / "sword"  # made by the first upload
        self.server.parent.mkdir()
        handler = functools.partial(QuietHandler, directory=str(self.server.parent))
        web = http.server.ThreadingHTTPServer(("127.0.0.1", 0), handler)
        threading.Thread(target=web.serve_forever, daemon=True).start()
        self.addCleanup(web.server_close)
        self.addCleanup(web.shutdown)
        self.work = self.root / "work"
        self.work.mkdir()
        self.host = f"127.0.0.1:{web.server_port}"
        (self.work / "settings.ini").write_text(
            f"[repository]\nname = Prueba 100%\ndescription = Módulos\n"
            f"address = http://{self.host}/sword/\nupload = {self.server}\n", encoding="utf-8")

    def module(self, name: str, version: str = "1.0", text: str = "text", extra: str = "",
               path: str = "", license_line: str = "DistributionLicense=Public Domain\n") -> None:
        """Writes a module. The path of a dictionary ends with the names of its files."""
        path = path or f"modules/texts/ztext/{name.lower()}/"
        files = self.source / path
        if path.endswith("/"):
            files = files / "nt"
        files.parent.mkdir(parents=True, exist_ok=True)
        files.with_suffix(".bzz").write_text(text)
        files.with_suffix(".bzs").write_text("")
        conf = self.source / "mods.d" / f"{name.lower()}.conf"
        conf.parent.mkdir(exist_ok=True)
        conf.write_text(f"[{name}]\nDataPath=./{path}\nModDrv=zText\nDescription=Módulo {name}\n"
                        f"{license_line}Version={version}\n{extra}", encoding="utf-8")

    def publish(self, *arguments: str, works: bool = True) -> str:
        said = io.StringIO()
        with contextlib.redirect_stdout(said), contextlib.redirect_stderr(said):
            result = publish_modules.main([*arguments, "--work", str(self.work)])
        self.assertEqual(result, 0 if works else 1, said.getvalue())
        return said.getvalue()

    def upload(self, works: bool = True) -> str:
        return self.publish(str(self.source), "--upload", works=works)

    def published(self) -> dict:
        return {path.relative_to(self.server).as_posix(): path.read_bytes()
                for path in self.server.rglob("*") if path.is_file()}

    def refused(self, *words: str) -> None:
        before = self.published()
        said = self.upload(works=False)
        for word in words:
            self.assertIn(word, said)
        self.assertEqual(self.published(), before)

    def test_layout(self) -> None:
        self.module("One", extra="InstallSourceCaption=Somewhere\n")
        self.module("Words", path="modules/lexdict/zld/words/dict")
        self.assertIn("Nothing was uploaded", self.publish(str(self.source)))
        self.assertFalse(self.server.exists())

        self.assertIn("One: 1.0, new (Public Domain)", self.upload())
        files = self.published()
        self.assertEqual(set(files), {
            "manifest.json", "mods.d.tar.gz", "mods.d/one.conf", "mods.d/words.conf",
            "modules/texts/ztext/one/nt.bzz", "modules/texts/ztext/one/nt.bzs",
            "modules/lexdict/zld/words/dict.bzz", "modules/lexdict/zld/words/dict.bzs",
            "packages/One.zip", "packages/Words.zip"})
        self.assertNotIn(b"InstallSource", files["mods.d/one.conf"])
        with tarfile.open(fileobj=io.BytesIO(files["mods.d.tar.gz"])) as archive:
            self.assertEqual(archive.getnames(), ["mods.d/one.conf", "mods.d/words.conf"])
            self.assertEqual(archive.extractfile("mods.d/one.conf").read(),
                             files["mods.d/one.conf"])
        with zipfile.ZipFile(io.BytesIO(files["packages/Words.zip"])) as package:
            self.assertEqual({name: package.read(name) for name in package.namelist()},
                             {name: data for name, data in files.items()
                              if "words" in name.lower() and not name.startswith("packages")})
        self.assertEqual(json.loads(files["manifest.json"].decode("utf-8")), {
            "name": "Prueba 100%", "description": "Módulos", "type": "sword-https",
            "manifestUrl": f"http://{self.host}/sword/manifest.json", "host": self.host,
            "catalogDirectory": "/sword", "packageDirectory": "/sword/packages"})

        self.assertIn("One: 1.0, published already", self.upload())
        self.assertEqual(self.published(), files)

    def test_new_version(self) -> None:
        self.module("One", text="old")
        self.module("Two")
        self.upload()
        self.module("One", text="new")
        self.refused("One: it isn't the same", "Raise its version")
        self.module("One", version="0.9", text="new")
        self.refused("Raise its version")

        # Another computer, with only this module and other names of files.
        shutil.rmtree(self.source)
        shutil.rmtree(self.work / "web")
        self.module("One", version="1.10", text="new")
        folder = self.source / "modules/texts/ztext/one"
        (folder / "nt.bzz").rename(folder / "nt.czz")
        self.assertIn("One: 1.0 -> 1.10", self.upload())
        files = self.published()
        self.assertNotIn("modules/texts/ztext/one/nt.bzz", files)
        self.assertEqual(files["modules/texts/ztext/one/nt.czz"], b"new")
        self.assertIn("packages/Two.zip", files)
        self.assertEqual(sorted(publish_modules.modules_in(self.server)), ["One", "Two"])

    def test_remove(self) -> None:
        self.module("One")
        self.module("Two")
        self.upload()
        self.publish("--remove", "One", "--upload")
        self.assertEqual([name for name in self.published() if "one" in name.lower()], [])
        self.assertEqual(sorted(publish_modules.modules_in(self.server)), ["Two"])
        self.assertIn("isn't in the repository",
                      self.publish("--remove", "One", "--upload", works=False))

    def test_unusable_modules(self) -> None:
        self.module("Good")
        self.upload()
        cases = [
            (dict(license_line=""), "DistributionLicense is missing"),
            (dict(extra="CipherKey=abc\n"), "unlocks"),
            (dict(version="new"), "isn't a number"),
            (dict(text=""), "no text"),
            (dict(path="modules/texts/ztext/good/"), "same folder"),
            (dict(path="modules/texts/"), "folder of its own"),
            (dict(path="modules/texts/ztext/../../../bad/"), "folder of its own"),
        ]
        for values, words in cases:
            with self.subTest(words):
                self.module("Bad", **values)
                self.refused("Bad: ", words)
                (self.source / "mods.d" / "bad.conf").unlink()
        self.module("Locked", extra="CipherKey=\n")
        self.upload()

    def test_other_folder_on_the_server(self) -> None:
        self.server.mkdir()
        (self.server / "index.html").write_text("My website")
        self.module("One")
        self.refused("isn't a module repository", "index.html")

    def test_settings(self) -> None:
        self.module("One")
        (self.work / "settings.ini").unlink()
        self.assertIn("[repository]", self.upload(works=False))

    def test_without_chmod_in_rsync(self) -> None:
        """Apple's openrsync refuses --chmod=D755,F644."""
        real = shutil.which("rsync")
        wrapper = self.root / "bin"
        wrapper.mkdir()
        fake = wrapper / "rsync"
        fake.write_text(
            "#!/bin/sh\n"
            "for argument in \"$@\"; do\n"
            "    if [ \"$argument\" = \"--chmod=D755,F644\" ]; then\n"
            "        echo \"rsync: --chmod=D755,F644: invalid argument\" >&2\n"
            "        exit 1\n"
            "    fi\n"
            "done\n"
            f"exec {shlex.quote(real)} \"$@\"\n")
        fake.chmod(0o755)
        self.module("One")
        path = f"{wrapper}{os.pathsep}{os.environ['PATH']}"
        with mock.patch.dict(os.environ, {"PATH": path}):
            self.assertIn("One: 1.0, new (Public Domain)", self.upload())
        self.assertEqual(self.published()["modules/texts/ztext/one/nt.bzz"], b"text")


if __name__ == "__main__":
    unittest.main()
