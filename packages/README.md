# Packages

One folder per package, with its recipe and a `patches/` folder. Built packages
are not kept here; they go to a package repository named `opensun-os`.

Do not name the package publisher `opensun`. An unrelated illumos system
already uses that name.

`build-list.txt` lists the packages to build. The recipe format is set by the
package builder, [SunPort](https://github.com/moralesresearch/SunPort). Until a
package has its own recipe here, 1.x's is used.
