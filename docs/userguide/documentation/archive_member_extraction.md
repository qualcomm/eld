# Archive Member Extraction

```{contents}
:local: true
```

A static archive, such as `libfoo.a`, contains object files called archive
members. The linker includes individual members when their symbols are needed
by the link. This process is called archive member extraction.

The rules below describe automatic extraction of ELF object members.

## Extracting a member for an undefined symbol

An undefined symbol is a symbol for which an input object supplies a reference
but no definition. A non-weak undefined reference causes extraction of an
archive member that supplies a definition of that symbol. A member whose
symbols are not needed stays in the archive.

For example, `main.o` references `foo`, and `libfoo.a` contains two members:
`foo.o`, which defines `foo`, and `bar.o`, which defines `bar`.

```c
/* main.c */
extern int foo(void);
void _start(void) {
  (void)foo();
}

/* foo.c */
int foo(void) {
  return 1;
}

/* bar.c */
int bar(void) {
  return 2;
}
```

```bash
clang -target x86_64-linux-gnu -c main.c -o main.o
clang -target x86_64-linux-gnu -c foo.c -o foo.o
clang -target x86_64-linux-gnu -c bar.c -o bar.o
llvm-ar crs libfoo.a foo.o bar.o
ld.eld -static main.o libfoo.a -Map=main.map -o main.out
```

The map file `main.map` records the extracted member, the input file that
required it, and the symbol that caused extraction:

```text
Archive member included because of file (symbol)
libfoo.a(foo.o)
                main.o (foo)

Count for Loaded archive member/Total archive members
libfoo.a 1/2
```

The entry shows that `foo.o` was extracted to satisfy the undefined reference
to `foo` in `main.o`. The count confirms that only one of the two members was
loaded. `bar.o` was not extracted, because nothing in the link requires `bar`.

## Extraction includes the whole member

Extraction includes an object file as a whole. All its definitions participate
in symbol resolution, including definitions that did not cause extraction.
Its undefined references can also cause other archive members to be extracted.
Processing continues until no further members are needed from the archive.

For example, add a variable to `foo.c` in the previous example:

```c
/* foo.c */
int extra = 7;
int foo(void) {
  return 1;
}
```

Extracting `foo.o` for `foo` also brings the definition of `extra` into the link,
even though `main.o` does not reference it. `bar.o` remains unextracted. The
map entry still records `foo` as the extraction trigger; `extra` arrives as part
of the same member. The decision to include a member is separate from deciding
which of its definitions are kept during symbol resolution.

## Weak references and weak definitions

A weak undefined reference alone does not cause archive member extraction. If
no definition is otherwise included, the reference can remain unresolved
without causing an undefined-symbol error.

For example, replace `main.c` with a weak reference to `foo`:

```c
/* main.c */
extern int foo(void) __attribute__((weak));
void _start(void) {
  if (foo)
    (void)foo();
}
```

No member is extracted for this reference, even though the archive contains a
definition of `foo`. After recompiling `main.c` and linking with the same
commands, the map has no archive member entries and reports:

```text
Count for Loaded archive member/Total archive members
libfoo.a 0/2
```

In this static link, the unresolved weak symbol has value zero, so the guarded
call is not taken. If another non-weak undefined reference to `foo` is also
present, it can cause extraction.

The definition in the member does not have to be non-weak to satisfy a non-weak
undefined reference. Restore the original non-weak reference in `main.c` and
make the definition in `foo.c` weak:

```c
/* foo.c */
__attribute__((weak))
int foo(void) {
  return 1;
}
```

After recompiling and linking, the map again records `foo.o` as extracted for
the non-weak reference to `foo`:

```text
Archive member included because of file (symbol)
libfoo.a(foo.o)
                main.o (foo)
```

The reference requiring a definition is non-weak, even though the definition
that satisfies it is weak. A non-weak undefined reference can be satisfied by a
regular function or data definition, a weak definition, or a common symbol.

Once a symbol has a regular definition in the link, including a weak
definition, that symbol does not cause another member to be extracted merely
to supply a different definition. A stronger definition in an unextracted
member does not replace an existing weak definition by itself. Common symbols
have an additional extraction rule.

## Extracting a member for a common symbol

A common symbol describes storage that the linker can allocate for a variable.
In C, compiling a file-scope tentative definition such as `int foo;` with
`-fcommon` produces a common symbol. The object records the symbol's size and
alignment using the ELF section index `SHN_COMMON`.

For example, compile this `main.c` with `-fcommon`:

```c
/* main.c */
int foo;
void _start(void) {}
```

On x86-64, this object supplies a common data symbol `foo` of size 4 bytes. If
it remains common, zero-initialized storage is allocated for it during the
link. Unlike an undefined symbol, it already describes a possible definition.
No reference to `foo` from code is needed for the common-symbol extraction
rule to apply.

With `-fno-common`, the same tentative definition produces a regular data
definition, typically in `.bss`. An uninitialized variable is therefore not
necessarily common. This distinction determines whether an archive definition
of the same name can cause extraction.

A member is also extracted when it supplies a non-weak, non-common data
definition for an existing common data symbol. The member's symbol must have
the same name, be classified as data, and be defined in a regular section.
Matching concerns data versus function symbols; the C types and sizes need not
agree. A function definition does not satisfy this extraction condition.

For example, use the common `foo` from the preceding `main.c` and a regular
definition in `foo.c`:

```c
/* foo.c */
int foo = 1;
```

Build these two files in a separate directory:

```bash
clang -target x86_64-linux-gnu -fcommon -c main.c -o main.o
clang -target x86_64-linux-gnu -c foo.c -o foo.o
llvm-ar crs libfoo.a foo.o
ld.eld -static main.o libfoo.a -Map=main.map -o main.out
```

The map records `foo.o` as extracted because of the common `foo` in `main.o`:

```text
Archive member included because of file (symbol)
libfoo.a(foo.o)
                main.o (foo)

Count for Loaded archive member/Total archive members
libfoo.a 1/1
```

Its regular definition replaces the common `foo` and supplies the final storage
and size. Its size does not have to equal the common symbol's size: using
`char foo = 1;` in `foo.c` would select a 1-byte definition instead of retaining
the 4-byte common.

A regular data definition in `.bss` can also cause extraction. For example,
`int foo;` compiled in `foo.c` with `-fno-common` supplies a non-weak,
non-common definition even though it has no initializer.

### Definitions that do not cause extraction for a common

Another common definition, a weak definition, or a function definition does
not cause extraction for a common data symbol. In particular, a larger common
in an unextracted member does not enlarge the common already in the link.
The size of an unextracted common is not considered during symbol resolution.

For example, keep the 4-byte common `foo` in `main.o` and replace `foo.c` with
each of these alternatives as the only candidate in the archive. Compile the
common alternative with `-fcommon`.

```{list-table}
:header-rows: 1
:widths: 60 12 28
:class: archive-member-definitions

* - Definition in `foo.c`
  - Extracted?
  - Result
* - `long long foo;` compiled with `-fcommon`
  - No
  - The 4-byte common remains
* - `__attribute__((weak)) char foo = 1;`
  - No
  - The 4-byte common remains
* - `char foo(void) { return 1; }`
  - No
  - The 4-byte common remains
* - `__attribute__((weak)) char foo(void) { return 1; }`
  - No
  - The 4-byte common remains
* - `char foo = 1;`
  - Yes
  - The regular 1-byte data definition replaces the common
```

For each of the four alternatives that does not cause extraction, the map has
no archive member entries. Its member count and common allocation show that
the original common remains:

```text
Count for Loaded archive member/Total archive members
libfoo.a 0/1

Allocating common symbols
Common symbol   size    file

foo             0x4     main.o
```

These conditions apply when an archive has multiple members defining the same
name as well. Skipping a common, weak, or function candidate does not prevent
extraction of a member with an eligible regular data definition. For example,
let `short.o` contain a common `short foo`, `foo.o` contain a regular
`char foo = 1`, and `long.o` contain a common `long long foo`. For the common in
`main.o`, the map shows only the regular data member as extracted:

```text
Archive member included because of file (symbol)
libfoo.a(foo.o)
                main.o (foo)

Count for Loaded archive member/Total archive members
libfoo.a 1/3
```

Neither archive common contributes its size.

Similarly, an archive containing `function.o` with a function `foo` and `foo.o`
with a regular data definition of `foo` contributes the data member for a
common data `foo`. Its map records `foo.o` and a loaded-member count of `1/2`.
If the data definition is weak, neither member is extracted for that common;
the map has no archive member entries and reports `0/2`. When no eligible
member is extracted, the common retains its size and its storage is allocated
during the link.

## Symbol resolution after extraction

A member that would not be extracted for one symbol can still be extracted
for another. Once included, all its definitions participate in symbol
resolution. The common-symbol extraction conditions above determine whether
the common causes inclusion; they do not prevent the other definitions in an
included member from being considered.

For example, make `main.o` reference `anchor`, and put its definition in the
same member as a weak definition of `foo`:

```c
/* main.c: compile with -fcommon */
int foo;
extern void anchor(void);
void _start(void) {
  anchor();
}

/* foo.c */
__attribute__((weak)) int foo = 1;
void anchor(void) {}
```

Using the preceding compile and link commands, the map shows that `anchor`
causes extraction:

```text
Archive member included because of file (symbol)
libfoo.a(foo.o)
                main.o (anchor)
```

The weak definition of `foo` is now included, but the common `foo` wins symbol
resolution. This member's extraction does not imply that its `foo` definition
is selected.

Here, a strong definition means a definition that is neither weak nor common.
For definitions already included in the link, a strong definition replaces a
common, a common takes precedence over a weak regular definition, and two
common definitions contribute the larger size. A strong function definition
can therefore replace a common data symbol if its member
is included for another symbol, even though the common itself would not cause
that member's extraction.

Whole-member inclusion can also expose conflicting definitions. If a member
is extracted for `anchor` and contains a strong definition of another symbol
that already has a strong definition in the link, the linker reports a multiple
definition error. Leaving that member unextracted leaves its definitions out
of symbol resolution.
