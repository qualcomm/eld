# Building the man page

`ld.eld.1` is generated in the build directory, not checked in. The `eld-man`
CMake target uses Python 3 and `llvm-tblgen`; it does not require Sphinx.
The resulting man page is standalone and needs no additional roff files.

Edit `ld.eld.1.in` for the handwritten sections and the linker options TableGen
files for option descriptions. The generator replaces the template's
`@OPTIONS@` placeholder with common options followed by target-specific groups.
RST supplements are only used by the Sphinx renderer.

From the configured build directory:

```sh
ninja eld-man
man ./tools/eld/docs/man/ld.eld.1
```

For a standalone ELD build using external LLVM, the output is
`docs/man/ld.eld.1` instead of `tools/eld/docs/man/ld.eld.1`.

With `ELD_INSTALL_MAN_PAGES=ON` (the default), building `ld.eld` also generates
the page. Installation places it in `${CMAKE_INSTALL_MANDIR}/man1` as part of
the `ld.eld` component. Set `ELD_INSTALL_MAN_PAGES=OFF` to skip installation;
the explicit `eld-man` target remains available.

The x86-64 table currently adds no options, so it does not produce a heading.
Validate the generator from the ELD source directory with:

```sh
python3 docs/userguide/GenerateOptionsDocsFromTblGenTest.py
```
