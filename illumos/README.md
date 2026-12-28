# illumos

The kernel, drivers, ZFS, C library, service management and core commands come
from [illumos-gate](https://github.com/illumos/illumos-gate).

This folder does not hold a copy of that source. It holds:

- the exact illumos-gate commit we build (not chosen yet; it is set with the
  first successful build)
- `patches/`: our changes to it, one patch per change, each saying why it is
  needed and whether it was sent upstream

Do not copy GPL code into these patches. illumos is mostly CDDL, and the two
licenses cannot be combined in one program.
