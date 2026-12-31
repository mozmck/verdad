# Publishing SWORD modules

Verdad has a module repository of its own, at
<https://www.mcknight-instruments.com/sword>. It is a folder of files on a web server;
nothing runs there. `tools/publish_modules.py` puts modules in it.

## Publish a module

The modules have to be in a SWORD folder, which has the folders `mods.d` and `modules`:

```bash
tools/publish_modules.py tools/data/greek-tr/sword
```

This checks all modules in the folder and tells what is new. Nothing is uploaded yet. Put
names after the folder for only some of them. With `--upload` they are published:

```bash
tools/publish_modules.py tools/data/greek-tr/sword --upload
```

At the end the script reads the repository at its public address, the way the programs do.
To take a module back:

```bash
tools/publish_modules.py --remove TR1894_es --upload
```

People who have installed it keep it.

## StrongsMorph: the Hebrew verb codes of the KJV

The King James Version from CrossWire marks Hebrew verbs with numbers such as `TH8799`.
`StrongsMorph` explains them ("Stem: Qal · Mood: Imperfect"), and Verdad shows that in the
preview when the module is installed. Build it with the SWORD utilities installed:

```bash
tools/build_hebrew_verb_codes.py
```

The result is in `tools/data/hebrew-verb-codes/sword`, which isn't in Git. The stem and mood
of each code are in `tools/hebrew_verb_codes.tsv`, and the explanations are in the script.
Raise `VERSION` there when either changes.

The numbers are the Bible Foundation's. The table was compared with the entries of CrossWire's
`ChitStrongsHebrew`, with studybible.info where those disagree with themselves (`TH8681`,
`TH8753` and `TH8786`), and with how often the KJV has each code.

## What the script checks

- **The version.** Programs offer an update only if `Version` in the `.conf` file went up.
  So a module that has changed needs a higher one.
- **The license.** `DistributionLicense` has to be there. Whether you may publish the module
  is for you to find out.
- **The key of a locked module.** A `.conf` file with a `CipherKey` that isn't empty is
  refused, because it would unlock the module for everybody.
- **The files.** A module needs a folder of its own below `modules`, with something in it.

If one module has a problem, nothing is published.

## Settings

They are in `tools/data/module-repository/settings.ini`, which isn't in Git:

```ini
[repository]
name = Verdad
description = Modules made with Verdad
address = https://www.example.com/sword
upload = user@example.com:example.com/sword
```

`upload` is the folder for `rsync`, which signs in with SSH. The script needs Python 3 and
`rsync`. It works from any computer with these settings, because each run begins with what is
on the server. The copy is in the folder `web` beside the settings. The folder on the server
must have nothing else in it; the script refuses one that does.

## What is on the server

| File or folder | Used by |
|---|---|
| `mods.d.tar.gz` | everybody: the `.conf` files of all modules |
| `packages/NAME.zip` | Verdad, AndBible: a module in one file |
| `modules/`, `mods.d/` | programs that copy a module file by file |
| `manifest.json` | AndBible: the name of the repository and where its files are |

The web server has to list the contents of the folders below `modules`, as Apache does if it
isn't turned off. The module list is uploaded last, so it never has a module whose files
aren't there yet.

## Use it

- **Verdad** has it as a standard source, *Verdad*, which is on. It is in
  `data/masterRepoList.conf`. Somebody who chose their sources before gets it with the next
  **Refresh** in the Module Manager, once: if they turn it off, it stays off. Older versions
  of Verdad need **Sources... > Add Online...** with the address above.
- **BibleTime and Xiphos:** add a source of the type HTTPS, with the server
  `www.mcknight-instruments.com` and the folder `/sword`.
- **AndBible:** **Download Documents > Custom repositories**, with the address above.

The modules `TR1894` and `TR1894_es` are listed under *Greek, Ancient*, so they aren't seen
while only English modules are shown.
