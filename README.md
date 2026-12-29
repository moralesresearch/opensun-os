# OpenSun OS

OpenSun OS 2.0: the OpenSun desktop, based on GNOME 2.32, on a system built
from the [illumos](https://illumos.org) source. It is in early development and
there is nothing to install yet.

OpenSun OS 1.x is based on Arch Linux and lives in
[abdonmorales/voltos](https://github.com/abdonmorales/voltos).

## Plan for 2.0

- Built from illumos source, with every package built by this project
- x86_64 only (ARM stays on 1.x)
- Desktop, browser, installer and basics in 2.0, around November or
  December 2027; office, server and science tools in 2.x updates

## Layout

| Folder | Holds |
| --- | --- |
| [`illumos/`](illumos/) | The illumos version we build, and our patches to it |
| [`packages/`](packages/) | One folder per package: its recipe and patches |
| [`branding/`](branding/) | Names, logos, themes and the startup chime |
| [`image/`](image/) | The live ISO and the installer |
| [`docs/`](docs/) | Build and upgrade guides |

Packages are built by [SunPort](https://github.com/moralesresearch/SunPort) and
published from [packages](https://github.com/moralesresearch/packages).

## License

What this project writes is under the [CDDL 1.0](LICENSE), the license illumos
uses, unless a file says otherwise. A patch is under the license of the source
it changes: most of illumos is CDDL too, and most of the desktop is GPL or LGPL.
