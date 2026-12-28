# Porter

Builds each package on illumos, reads the failure, applies a known fix and
starts again from clean sources, until the package builds or no fix matches.

    porter.py --recipes DIR --out DIR [--tests] [--cache] PACKAGE...

| File | Does |
| --- | --- |
| `porter.py` | The loop, dependencies, reports |
| `run-recipe.sh` | Runs a `PKGBUILD` on illumos, in place of `makepkg` |
| `rules.py` | The known fixes, each with its reason. `test_rules.py` checks them |
| `pkgmap.tsv` | Arch package names to pkgsrc names, or "part of illumos", "Linux only" |
| `coverage.py` | How many of the packages we use exist for illumos already |
| `run-ci.sh`, `setup-vm.sh`, `after.sh` | The CI run: set up the VM, build, start the desktop and photograph it |

Recipes are the unchanged 1.x ones from `abdonmorales/voltos`. The porter only
moves `/usr` to `/opt/opensun`. Dependencies we do not build ourselves yet come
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
