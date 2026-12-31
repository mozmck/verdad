#!/usr/bin/env python3
"""Publish SWORD modules in a repository on a web server.

    tools/publish_modules.py FOLDER [MODULE ...]            check, and show what would change
    tools/publish_modules.py FOLDER [MODULE ...] --upload   publish them
    tools/publish_modules.py --remove MODULE --upload       take one back

FOLDER is a SWORD folder with mods.d and modules in it. Without names, all its modules are
published. The repository on the server is the one that counts: every run begins with it, so
this works from any computer. See doc/module-repository.md for the settings and the layout.
"""

import argparse
import configparser
import gzip
import hashlib
import io
import json
import re
import shutil
import subprocess
import sys
import tarfile
import urllib.error
import urllib.parse
import urllib.request
import zipfile
from pathlib import Path, PurePosixPath
from typing import Dict, List, Optional, Sequence

ROOT = Path(__file__).resolve().parent.parent
DEFAULT_WORK = ROOT / "tools" / "data" / "module-repository"
SETTINGS = "settings.ini"
EXAMPLE = """[repository]
name = My Modules
description = Modules for SWORD programs
address = https://www.example.com/sword
upload = user@example.com:example.com/sword
"""
# Everything that a repository has. A folder with anything else isn't one.
LIST = "mods.d.tar.gz"
MANIFEST = "manifest.json"
FOLDERS = ("mods.d", "modules", "packages")
REQUIRED = ("DataPath", "ModDrv", "Description", "Version", "DistributionLicense")


class Problem(Exception):
    """Something that the user has to know. Nothing is published."""


class Module:
    """A module in a SWORD folder: its .conf file and the files with its text."""

    def __init__(self, folder: Path, conf: Path) -> None:
        self.conf = conf
        # Where the module was installed from is of no interest to others.
        self.conf_data = b"".join(line for line in conf.read_bytes().splitlines(keepends=True)
                                  if not line.startswith(b"InstallSource"))
        text = self.conf_data.decode("utf-8", "replace")
        name = re.search(r"^\[([^\]]+)\]", text, re.MULTILINE)
        self.name = name.group(1) if name else ""
        self.values = {key: value.strip() for key, value in
                       re.findall(r"^(\w+)[ \t]*=(.*)$", text, re.MULTILINE)}
        self.data = PurePosixPath(self.values.get("DataPath", ""))
        # In dictionaries and books the last part is the beginning of the file names.
        if not (folder / self.data).is_dir():
            self.data = self.data.parent
        self.files = {}  # type: Dict[str, Path]
        if self.has_own_folder():
            self.files = {path.relative_to(folder).as_posix(): path
                          for path in sorted((folder / self.data).rglob("*")) if path.is_file()}

    def has_own_folder(self) -> bool:
        parts = self.data.parts
        return len(parts) >= 3 and parts[0] == "modules" and ".." not in parts

    @property
    def version(self) -> str:
        return self.values.get("Version", "")

    def number(self) -> List[int]:
        found = [int(part) for part in self.version.split(".")]
        return found + [0] * (4 - len(found))

    def problems(self) -> List[str]:
        found = [f"{key} is missing in {self.conf.name}" for key in REQUIRED
                 if not self.values.get(key)]
        if not re.fullmatch(r"\w+", self.name, re.ASCII):
            found.append("the name may only have letters, digits and _")
        if self.version and not re.fullmatch(r"\d+(\.\d+){0,3}", self.version):
            found.append(f"the version {self.version} isn't a number such as 1.2")
        if self.values.get("CipherKey"):
            found.append(f"{self.conf.name} has the key that unlocks the module")
        if not self.has_own_folder():
            found.append(f"DataPath has to be a folder of its own below modules, not {self.data}")
        elif not any(path.stat().st_size for path in self.files.values()):
            found.append(f"there is no text in {self.data}")
        return found

    def digest(self) -> str:
        """Identifies the contents, wherever the module is."""
        found = hashlib.sha256(self.conf_data)
        for name, path in self.files.items():
            data = path.read_bytes()
            found.update(f"\n{name} {len(data)}\n".encode() + data)
        return found.hexdigest()


def modules_in(folder: Path) -> Dict[str, Module]:
    found = {}  # type: Dict[str, Module]
    for conf in sorted((folder / "mods.d").glob("*.conf")):
        module = Module(folder, conf)
        if not module.name or module.name == "Globals":
            continue
        if module.name in found:
            raise Problem(f"{module.name} is twice in {folder / 'mods.d'}.")
        found[module.name] = module
    return found


def rsync_supports_chmod() -> bool:
    """Tells if rsync takes --chmod=D755,F644. Apple's openrsync doesn't."""
    try:
        done = subprocess.run(["rsync", "--chmod=D755,F644", "--version"],
                               stdout=subprocess.PIPE, stderr=subprocess.PIPE)
    except OSError:
        return False
    return done.returncode == 0


class Repository:
    """The copy of the repository on this computer, and the way to the server."""

    def __init__(self, work: Path) -> None:
        settings = work / SETTINGS
        parser = configparser.ConfigParser(interpolation=None)
        parser.read(settings, encoding="utf-8")
        try:
            self.name, self.description, self.address, self.upload_to = (
                parser["repository"][key].strip().rstrip("/")
                for key in ("name", "description", "address", "upload"))
        except KeyError:
            raise Problem(f"Write the settings of the repository in {settings}, such as:\n\n"
                          f"{EXAMPLE}") from None
        self.web = work / "web"

    def rsync(self, *arguments: str) -> str:
        done = subprocess.run(["rsync", *arguments], stdout=subprocess.PIPE,
                              stderr=subprocess.PIPE, universal_newlines=True)
        if done.returncode:
            raise Problem(f"rsync stopped with {done.returncode}:\n{done.stderr.strip()}")
        return done.stdout

    def fetch(self) -> None:
        """Makes the copy the same as the repository on the server."""
        self.web.mkdir(parents=True, exist_ok=True)
        try:
            listed = self.rsync("--list-only", self.upload_to + "/")
        except Problem as problem:
            if "No such file or directory" not in str(problem):
                raise
            listed = ""  # the first time
        names = {line.split(None, 4)[4] for line in listed.splitlines() if line.strip()}
        others = names - {".", LIST, MANIFEST, *FOLDERS}
        if others:
            raise Problem(f"{self.upload_to} isn't a module repository. It has other things "
                          f"in it, such as {sorted(others)[0]}.")
        if names:
            self.rsync("-rt", "--delete", "--exclude=.~tmp~", self.upload_to + "/",
                       f"{self.web}/")
        else:
            shutil.rmtree(self.web)
        for folder in FOLDERS:
            (self.web / folder).mkdir(parents=True, exist_ok=True)

    def remove(self, module: Module) -> None:
        shutil.rmtree(self.web / module.data)
        module.conf.unlink()
        (self.web / "packages" / f"{module.name}.zip").unlink()

    def add(self, module: Module) -> None:
        files = {f"mods.d/{module.conf.name}": module.conf_data}
        files.update((name, path.read_bytes()) for name, path in module.files.items())
        for name, data in files.items():
            path = self.web / name
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_bytes(data)
        with zipfile.ZipFile(self.web / "packages" / f"{module.name}.zip", "w") as package:
            for name, data in files.items():
                # With always the same time, the same module makes the same file.
                entry = zipfile.ZipInfo(name, (2000, 1, 1, 0, 0, 0))
                entry.external_attr = 0o100644 << 16
                entry.compress_type = zipfile.ZIP_DEFLATED
                package.writestr(entry, data)

    def write_lists(self) -> None:
        packed = io.BytesIO()
        with gzip.GzipFile(fileobj=packed, mode="wb", mtime=0) as zipped, \
                tarfile.open(fileobj=zipped, mode="w", format=tarfile.USTAR_FORMAT) as archive:
            for conf in sorted((self.web / "mods.d").glob("*.conf")):
                data = conf.read_bytes()
                entry = tarfile.TarInfo(f"mods.d/{conf.name}")
                entry.size = len(data)
                entry.mode = 0o644
                archive.addfile(entry, io.BytesIO(data))
        (self.web / LIST).write_bytes(packed.getvalue())
        # AndBible reads the name and the folders from this file.
        address = urllib.parse.urlsplit(self.address)
        (self.web / MANIFEST).write_text(json.dumps({
            "name": self.name,
            "description": self.description,
            "manifestUrl": f"{self.address}/{MANIFEST}",
            "type": "sword-https",
            "host": address.netloc,
            "catalogDirectory": address.path,
            "packageDirectory": f"{address.path}/packages",
        }, indent=2, ensure_ascii=False) + "\n", encoding="utf-8")

    def send(self, removing: bool) -> None:
        """Sends what has changed, so that the list never names a file that isn't there."""
        options = ["-rtc", "--delete-after", "--delay-updates"]
        if rsync_supports_chmod():
            options.append("--chmod=D755,F644")
        else:
            # Apple's openrsync refuses --chmod=D755,F644. Give the files the
            # modes here instead, so rsync sends them with those.
            for path in [self.web, *self.web.rglob("*")]:
                path.chmod(0o755 if path.is_dir() else 0o644)
        target = self.upload_to + "/"
        contents = [f"{self.web}/modules", f"{self.web}/packages"]
        lists = [f"{self.web}/{name}" for name in ("mods.d", LIST, MANIFEST)]
        for sources in (lists, contents) if removing else (contents, lists):
            self.rsync(*options, *sources, target)

    def open(self, path: str, method: str = "GET"):
        request = urllib.request.Request(f"{self.address}/{urllib.parse.quote(path)}",
                                         method=method, headers={"Cache-Control": "no-cache",
                                                                 "User-Agent": "module-check"})
        try:
            return urllib.request.urlopen(request, timeout=30)
        except (urllib.error.URLError, OSError) as error:
            raise Problem(f"It was uploaded, but {request.full_url} can't be read: "
                          f"{error}") from None

    def check(self, changed: Sequence[str]) -> None:
        """Looks at the repository the way the programs do."""
        for name in (LIST, MANIFEST):
            with self.open(name) as reply:
                if reply.read() != (self.web / name).read_bytes():
                    raise Problem(f"It was uploaded, but {self.address}/{name} is another file.")
        modules = modules_in(self.web)
        for module in (modules[name] for name in changed):
            package = f"packages/{module.name}.zip"
            with self.open(package, "HEAD") as reply:
                if int(reply.headers["Content-Length"]) != (self.web / package).stat().st_size:
                    raise Problem(f"It was uploaded, but {self.address}/{package} is another file.")
            # Programs that don't use packages need the web server to list the folder.
            with self.open(f"{module.data}/") as reply:
                listing = reply.read().decode("utf-8", "replace")
            for name in module.files:
                if f'href="{PurePosixPath(name).name}"' not in listing:
                    raise Problem(f"It was uploaded, but {self.address}/{module.data}/ doesn't "
                                  f"list the files.")


def choose(folder: Path, names: Sequence[str]) -> List[Module]:
    here = modules_in(folder)
    if not here:
        raise Problem(f"There are no modules in {folder}. It needs the folders mods.d and modules.")
    missing = [name for name in names if name not in here]
    if missing:
        raise Problem(f"{missing[0]} isn't in {folder}. It has {', '.join(here)}.")
    return [here[name] for name in names] if names else list(here.values())


def add_modules(repository: Repository, modules: Sequence[Module]) -> List[str]:
    """Puts them in the copy, if all of them are good. Gives the names of those that changed."""
    published = modules_in(repository.web)
    problems = []  # type: List[str]
    changed = []  # type: List[Module]
    for module in modules:
        found = module.problems()
        old = published.get(module.name)
        for other in [*published.values(), *modules]:
            if other.name == module.name:
                continue
            if other.conf.name.lower() == module.conf.name.lower():
                found.append(f"{other.name} has a file {other.conf.name} too")
            if other.data == module.data or module.data in other.data.parents or \
                    other.data in module.data.parents:
                found.append(f"{other.name} is in the same folder, {module.data}")
        note = f"{module.version}, new"
        if old and not found:
            if module.digest() == old.digest():
                note = f"{module.version}, published already"
            elif module.number() <= old.number():
                found.append(f"it isn't the same as the published one, which has version "
                             f"{old.version}. Raise its version, or nobody gets the new one")
            else:
                note = f"{old.version} -> {module.version}"
        if not found and not note.endswith("already"):
            changed.append(module)
        problems += [f"{module.name}: {problem}." for problem in found]
        if not found:
            print(f"{module.name}: {note} ({module.values['DistributionLicense']})")
    if problems:
        raise Problem("\n".join(problems))
    for module in changed:
        if module.name in published:
            repository.remove(published[module.name])
        repository.add(module)
    return [module.name for module in changed]


def main(arguments: Optional[Sequence[str]] = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__,
                                     formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("folder", type=Path, nargs="?", help="SWORD folder with the modules")
    parser.add_argument("modules", nargs="*", metavar="module", help="names of modules in it")
    parser.add_argument("--remove", metavar="MODULE", help="take a module out of the repository")
    parser.add_argument("--upload", action="store_true", help="change the server")
    parser.add_argument("--work", type=Path, default=DEFAULT_WORK,
                        help="folder with settings.ini and the copy (default: %(default)s)")
    options = parser.parse_args(arguments)
    if bool(options.folder) == bool(options.remove):
        parser.error("give a folder with modules, or --remove and a name")
    try:
        repository = Repository(options.work)
        modules = choose(options.folder, options.modules) if options.folder else []
        repository.fetch()
        changed = []  # type: List[str]
        if options.remove:
            published = modules_in(repository.web)
            if options.remove not in published:
                raise Problem(f"{options.remove} isn't in the repository.")
            repository.remove(published[options.remove])
            print(f"{options.remove}: removed")
        else:
            changed = add_modules(repository, modules)
        repository.write_lists()
        if not options.upload:
            print(f"Nothing was uploaded. The result is in {repository.web}. "
                  f"Use --upload to publish it.")
            return 0
        repository.send(bool(options.remove))
        repository.check(changed)
        print(f"{repository.address} is up to date.")
        return 0
    except Problem as problem:
        print(problem, file=sys.stderr)
        return 1


if __name__ == "__main__":
    sys.exit(main())
