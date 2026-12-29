# Sunport

Builds each package on illumos, reads the failure, applies a known fix and
starts again from clean sources, until the package builds or no fix matches.

    sunport.py --recipes DIR --out DIR [--ours DIR] [--store DIR] [--tests] [--cache] PACKAGE...

| File | Does |
| --- | --- |
| `sunport.py` | The loop, dependencies, reports |
| `run-recipe.sh` | Runs a `PKGBUILD` on illumos, in place of `makepkg` |
| `rules.py` | The known fixes, each with its reason. `test_rules.py` checks them |
| `test_build.sh` | Checks what a change rebuilds, with toy packages |
| `pkgmap.tsv` | Arch package names to pkgsrc names, or "part of illumos", "Linux only" |
| `coverage.py` | How many of the packages we use exist for illumos already |
| `run-ci.sh`, `setup-vm.sh`, `after.sh` | The CI run: set up the VM, build, start the desktop and photograph it |

Recipes are the unchanged 1.x ones from `abdonmorales/voltos`. Sunport only
moves `/usr` to `/opt/opensun`. A `PKGBUILD` in `--ours`/NAME replaces the 1.x one. Dependencies we do not build ourselves yet come
from [pkgsrc's illumos binaries](https://pkgsrc.smartos.org/).

## Results

- **untouched**: built as it was
- **auto**: built after rules from `rules.py`
- **patched**: needed a source patch from `packages/NAME/patches/`
- **blocked**: waits for another of our packages
- **failed**: needs work by hand

`results/changes/NAME.diff` holds every change made to a package, with the
reason. A build that works is not proof that a fix is right, so read these.
Packages marked for review handle passwords, power, network or disks and need a
person's review whatever the result.

## What gets rebuilt

With `--cache`, a package is taken from the store when nothing that went into it
changed: its recipe, our patches, the way we build, the rules it needed, and our
own packages it depends on. Changing one package rebuilds everything that needs
it. A stored package is also rebuilt when a library it uses has gone from pkgsrc.

## Finished packages

The store (`cache/`, the workflow's `packages` artifact) holds:

| File | Holds |
| --- | --- |
| `index.json` | This run's packages in build order, without those whose own dependencies failed |
| `NAME-KEY.tgz` | The installed files, rooted at `/` |
| `NAME-KEY.json` | Version, licence and so on (`meta`), result (`status`), run-time dependencies (`runtime`), rules and patches used, tests, and `review` |
| `NAME-KEY.diff` | Every change made to the package, if any |

`runtime` splits dependencies into `ours`, `pkgsrc` (name and the version it was
built with), `base` (part of illumos) and `missing`. KEY changes when the package
has to be published again. When `review` is set, a person must read the changes
before it is published.
