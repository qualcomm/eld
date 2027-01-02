# Getting Started

## Building ELD and running tests

ELD supports building and running tests on Linux, Windows, and macOS (Darwin)
utilizing LLVM. macOS is supported as a **host** (Apple Silicon and Intel);
ELD still produces ELF images and does not link Mach-O. On macOS the linker
binary is built natively for the host architecture (`arm64` or `x86_64`);
universal binaries are not required.

> [!IMPORTANT]
> ELD supports little-endian build hosts only. CMake rejects configuration on a big-endian host.

ELD depends on LLVM. You can build ELD either:
- Integrated into an `llvm-project` build, or
- Against an external, prebuilt LLVM installation, such as an LLVM release or
  the LLVM packages of a Linux distribution (faster iteration if you already
  have an LLVM installation).

You will need a recent C++ compiler for building LLVM and ELD.

```
git clone https://github.com/llvm/llvm-project.git
cd llvm-project/
git clone https://github.com/qualcomm/eld.git
cd ../
cmake -G Ninja \
  -DCMAKE_BUILD_TYPE=Debug \
  -DCMAKE_INSTALL_PREFIX=../inst \
  -DLLVM_ENABLE_ASSERTIONS:BOOL=ON \
  -DLLVM_ENABLE_PROJECTS='llvm;clang' \
  -DLLVM_EXTERNAL_PROJECTS=eld \
  -DLLVM_EXTERNAL_ELD_SOURCE_DIR=${PWD}/llvm-project/eld \
  -DLLVM_TARGETS_TO_BUILD='ARM;AArch64;RISCV;Hexagon;X86' \
  -DCMAKE_CXX_FLAGS='-stdlib=libc++' \
  -B ./obj \
  -S ./llvm-project/llvm
cmake --build obj # Build the linker
cmake --build obj -- check-eld # Build test artifacts and run the tests
```

To build the linker, LLVM test tools, unit-test binaries, and test plugins
without running tests or building unrelated default targets, use:

```bash
cmake --build obj --target eld-test-deps
```

Then run `cmake --build obj --target check-eld` when ready to execute the tests.

## Building ELD with an external LLVM installation

If you already have an installed LLVM/Clang "release" directory (with `bin/clang`, `bin/clang++`, `bin/llvm-tblgen`, and `lib/cmake/llvm`), you can configure ELD directly against it:

```bash
./configure_external_llvm.sh <LLVM_RELEASE_DIR> <ELD_BUILD_DIR>
cd <ELD_BUILD_DIR>
ninja
```

You can also configure ELD directly with CMake, for instance against the LLVM
packages of a Linux distribution:

```bash
cmake -G Ninja \
  -DCMAKE_BUILD_TYPE=Release \
  -DELD_USE_EXTERNAL_LLVM=ON \
  -DLLVM_DIR=/usr/lib/llvm-24/lib/cmake/llvm \
  -B <ELD_BUILD_DIR> \
  -S <ELD_SOURCE_DIR>
ninja -C <ELD_BUILD_DIR>
```

LLVM installations with static component libraries and LLVM installations
built as a single shared library (`LLVM_LINK_LLVM_DYLIB`, as in the Debian,
Ubuntu, Fedora and Arch packages) are both supported.

Notes:
- Tests are disabled by default for external builds; see
  [Running tests with an external LLVM](#running-tests-with-an-external-llvm)
  to enable them;
- To build just the linker: `ninja ld.eld`

### Running tests with an external LLVM

Configure with `-DELD_INCLUDE_TESTS=ON` to run tests against an external LLVM.
An LLVM build tree is used as is. With an LLVM installation, the tests
additionally need:

- `lit`, found next to the LLVM tools or in `PATH` (for instance from
  `pip install lit`), or given with `-DLLVM_EXTERNAL_LIT=/path/to/lit`;
- the LLVM test tools (`FileCheck`, `not`, `count`, `split-file`, `yaml2obj`,
  `obj2yaml`, ...) installed next to the other LLVM tools, e.g. from the
  `llvm-<version>-tools` package on Debian and Ubuntu. CMake warns about
  missing tools;
- GoogleTest for the unit tests, if LLVM does not provide it (LLVM
  installations usually don't). The unit tests are skipped if GoogleTest is
  not found.

Then run the tests as usual:

```bash
ninja -C <ELD_BUILD_DIR> check-eld
```

Tests that check the ELD or LLVM git revision in version information are
unsupported when that revision was not recorded, for instance when building
from source tarballs or with `-DELD_APPEND_VC_REV=OFF`.

### Packaging ELD

The following CMake options help distributions and other packagers integrate
ELD. Their defaults preserve the standard build and install layout.

- `-DCMAKE_INSTALL_RPATH_USE_LINK_PATH=OFF`

  By default, the directories of linked libraries, such as the library
  directory of an external LLVM, are recorded in the RUNPATH of `ld.eld` and
  `libLW`. Turn this off when LLVM is installed in the default library search
  path. The `$ORIGIN/../lib` RUNPATH is kept.

- `-DELD_APPEND_VC_REV=OFF`

  By default, the git revision of the ELD source tree is recorded in version
  information (the `.comment` section of linked outputs, `--repository-version`
  and map files). Turn this off when building from a source tarball or from a
  packaging repository, whose revision is not an ELD revision. Git is then not
  needed to build ELD.

- `-DELD_INSTALL_PLUGINS=OFF`

  Build the in-tree plugins, such as `HelloWorldPlugin`, without installing
  them.

- `-DELD_TEMPLATES_INSTALL_DIR=share/eld/templates`

  Install the linker script templates to this directory instead of
  `templates`. A relative path is relative to the install prefix.

- `-DLLVM_USE_SYMLINKS=OFF`

  The `<target>-link` drivers (`aarch64-link`, `arm-link`, ...) are symlinks
  to `ld.eld` by default on Unix hosts. Turn this off to install copies
  instead, or pass `-DELD_CREATE_SYMLINKS=OFF` to not create these drivers.

Some (optional) helpful CMake options:

- `-DLLVM_USE_SPLIT_DWARF=On`

  This option helps save on disk space with debug builds

- `-DLLVM_PARALLEL_LINK_JOBS`

  Linking LLVM toolchain can be very memory-intensive. To avoid OOM or swap performance repurcussion, it is recommended to restrict parallel link jobs, especially in systems with less than 32 GB of memory.

- `-DLLVM_USE_LINKER=lld`

  Using LLD instead of GNU LD can signficantly help in reducing link time and memory.

### Running a Single Test Case
To execute an individual ELD test without running the entire suite, follow the steps below from the build directory ('obj/' here).

#### 1. Locate the Test Configuration and Test File

- **Test configurations** are stored under:
`obj/tools/eld/test/`

- **Test files** reside in the source tree, for example:
`llvm-project/eld/test/<Subdirectory>/<TestName>.test`

#### 2. Invoke the Test Harness

Use the following command to run a specific test case:

```bash
<path_to_lit_config> <path_to_test_file>
```

- `<path_to_lit_config>` : Path to the LIT configuration script
- `<path_to_test_file>` : Path to the '.test' file you wish to execute

#### Example
```bash
obj/tools/eld/test/llvm-lit-arm-default  llvm-project/eld/test/Common/standalone/AliasSymbolExportDynamic/AliasSymbolExportDynamic.test
```

This command runs only the AliasSymbolExportDynamic test using the ARM default configuration. Results and diagnostics will be printed to the console.

#### Enabling Verbose Output

- -a: Always show detailed output.
- -v: Show detailed output only when a test fails ("on failure" mode).

### Run Tests (Executing Linked Binaries)

Some tests actually execute the linked binaries to verify runtime behavior. These tests require a cross-compilation toolchain and an emulator (e.g., QEMU) to be configured.


Configure the project with `-DELD_ENABLE_RUN_TESTS=On` and set the
following environment variables for each target architecture you want
to enable run tests on:

| Architecture | C Compiler | C++ Compiler | Sysroot | Emulator |
|--------------|------------|--------------|---------|----------|
| AArch64 | `ELD_AARCH64_C_COMPILER` | `ELD_AARCH64_CXX_COMPILER` | `ELD_AARCH64_SYSROOT` | `ELD_AARCH64_EMULATOR` |
| ARM | `ELD_ARM_C_COMPILER` | `ELD_ARM_CXX_COMPILER` | `ELD_ARM_SYSROOT` | `ELD_ARM_EMULATOR` |
| RISCV32 | `ELD_RISCV32_C_COMPILER` | `ELD_RISCV32_CXX_COMPILER` | `ELD_RISCV32_SYSROOT` | `ELD_RISCV32_EMULATOR` |
| RISCV64 | `ELD_RISCV64_C_COMPILER` | `ELD_RISCV64_CXX_COMPILER` | `ELD_RISCV64_SYSROOT` | `ELD_RISCV64_EMULATOR` |
| X86_64 | `ELD_X86_64_C_COMPILER` | `ELD_X86_64_CXX_COMPILER` | `ELD_X86_64_SYSROOT` | `ELD_X86_64_EMULATOR` |

The `run_test` lit feature is enabled when the C compiler, sysroot, and emulator are all configured for a target. The `run_cxx_test` feature additionally requires the C++ compiler.

For `<TARGET>_C_COMPILER`, `<TARGET>_CXX_COMPILER`, and `<TARGET>_EMULATOR`,
you can provide either a full path or just the tool name
(which will be resolved via `PATH`).

#### Example: Configuring for AArch64

```bash
# CMake must be configured via -DELD_ENABLE_RUN_TESTS=On
export ELD_AARCH64_C_COMPILER=/usr/bin/aarch64-linux-gnu-gcc
export ELD_AARCH64_CXX_COMPILER=/usr/bin/aarch64-linux-gnu-g++
export ELD_AARCH64_SYSROOT=/usr/aarch64-linux-gnu
export ELD_AARCH64_EMULATOR=qemu-aarch64
```

### Running Extended Tests

Extended tests are disabled by default. With `ELD_INCLUDE_TESTS` enabled,
configure with `-DELD_EXTENDED_TESTS:BOOL=ON` and run
`cmake --build obj --target check-eld-extended`. This runs `check-eld` plus
additional lit configurations for `--use-old-rule-matching` and `--progress-bar`.

### Summarizing Test Results Across Configurations

After running `check-eld`, you can print a consolidated result table across all
architecture/option configurations using the `check-eld-summary` target:

```bash
cmake --build obj -- check-eld-summary
# or with ninja:
ninja check-eld-summary
```

This reads the `results.json` file written by each lit sub-run and prints a
table.

If a configuration has not been run yet its row shows `(no results)`.
`check-eld-summary` is independent of `check-eld` — it only reads result files
and always exits successfully.

#### Detailed test listing

To list individual test names beneath each configuration row, set
`ELD_SUMMARY_DETAIL=1` (shows all non-PASS codes) or
`ELD_SUMMARY_DETAIL_CODES` (comma-separated list of codes to expand):

```bash
# Linux - PASS result codes
ELD_SUMMARY_DETAIL=1 ninja check-eld-summary

# Linux — expand only UNSUPPORTED and XFAIL
ELD_SUMMARY_DETAIL_CODES=UNSUPPORTED,XFAIL ninja check-eld-summary

# Windows (cmake --build)
ELD_SUMMARY_DETAIL=1 cmake --build obj --config Release --target check-eld-summary
```

### Testing Vim Integration

The Vim syntax-highlighting files in `etc/vim/` have a
[lit](https://llvm.org/docs/CommandGuide/lit.html)-based test suite that
verifies syntax-group assignments for every token class in `eld.vim`.

**Prerequisites**

- Vim 9.1 or later in `PATH` (tests drive Vim in batch mode; Neovim is not supported).
- Python 3 in `PATH`.
- `lit` installed (`pip install lit`).

**Running the tests**

Each test spawns one Vim process; run the suite serially to avoid resource contention:

```bash
cd etc/vim/test
lit -j1 .
```

Run a single test file:

```bash
lit -j1 comments.test
```

Run with verbose output to see per-check PASS/FAIL lines:

```bash
lit -j1 -v .
```

Use a specific Vim binary:

```bash
lit -j1 -D vim=/path/to/vim .
```

**CMake build target**

Enable the test suite at configure time with `-DELD_VIM_TESTS=ON`.
This adds a `check-eld-vim` target that runs the tests with a single worker
and a 120-second per-test timeout:

```bash
cmake -DELD_VIM_TESTS=ON <other options> <source-dir>
ninja check-eld-vim
```

### Building documentation

First install the prerequisites for building documentation:

- Doxygen (>=1.8.11)
- graphviz
- Sphinx and other python dependencies as specified in 'docs/userguide/requirements.txt'

On an ubuntu machine, the prerequisites can be installed as:

```
sudo apt install doxygen graphviz
pip3 install -r ${ELDRoot}/docs/userguide/requirements.txt
```

Finally, to build documentation:

- Configure CMake with the option `-DLLVM_ENABLE_SPHINX=On`
- Build documentation by building `eld-docs` target: `cmake --build . --target eld-docs`
- To also build `ELD_UserGuide.pdf`, configure with `-DELD_ENABLE_PDF_DOCS=ON`.
  PDF generation uses Typst, provided either by the `typst` executable or the
  Python package listed in `docs/userguide/requirements.txt`.

## Running DCO Checks Locally

To run DCO checks locally you will need to fiest install nodeJs and npm:

On an ubuntu machine, these can be installed as:

```
sudo apt install nodejs
sudo apt install npm
```
You can then install repolinter using:

```
npm install repolinter
```

To run the DCO checks locally use the following command:

```
repolinter lint </path/to/eld>
```

## C++ conventions

- Use `UpperCamelCase` for internal types and variables, including members,
  parameters, and locals. Use `lowerCamelCase` for functions.
- Name variables for their role, without `m_` for members, `P` for pointers,
  or `B` for booleans. Keep meaningful abbreviations such as `PAddr`
  (physical address).
- Use `getX` and `setX` for property access, and keep predicate names like `isX`
  and `hasX`. Keep normal container names such as `begin`, `end`, and `size`.
- Put invariant default values on the member declarations. Retain constructors
  that bind references, initialize bases with arguments, or do other work.
- Use references for required borrowed objects and pointers for inputs that
  can be null. Mark observers `const` when they do not modify the object.
- Preserve published plugin APIs, externally defined spellings, and the
  existing behavior of virtual methods and accessors.

## Clang-format

ELD uses LLVM clang-format style via the repository `.clang-format` file.

### Bash functions

Use the helper script at:
`etc/bash/eld_clang_format_helpers.sh`

To enable the functions in your shell, add this to your `~/.bashrc`
(or `~/.bash_aliases`) and reload:

```bash
source </path/to/eld>/etc/bash/eld_clang_format_helpers.sh
```

For usage, run:

```bash
eld_clang_format_check --help
```

### Check formatting locally

```bash
clang-format --version
eld_clang_format_check <base-branch>
```

`eld_clang_format_check` prints per-file colored status and returns non-zero on
failure.

### Format changed files locally

```bash
eld_clang_format_fix <base-branch>
```

### CI enforcement

Pull requests run `.github/workflows/clang-format-pr.yml`, which fails if any
changed C/C++ source file is not formatted with `clang-format --style=file`.

## Clang-tidy

ELD PRs run `clang-tidy` directly via:
`.github/workflows/cpp-linter-pr.yml`

- Runs automatically on pull requests.
- Reports diagnostics only on added lines.
- Uses external-LLVM build setup to generate `compile_commands.json`.
- Posts inline warnings and fails the `cpp-linter` job on lint findings.
- Uploads detailed diagnostics in the `cpp-linter-report` artifact.
- Skips plugin-facing headers and wrapper implementations in the convention pass.

To block merges, require the `cpp-linter` status check in the target branch's
GitHub ruleset or branch protection settings.

### Convention checks

#### Identifier naming

- Use `UpperCamelCase` for types, scoped enumerators, members, parameters, and
  local and global variables, including constants (`SymbolName`, `PAddr`).
- Use `lowerCamelCase` for functions and methods (`resolveSymbol`).
- Use `UPPER_CASE` for macros.
- Avoid legacy `m_` and `mp` member prefixes.
- Avoid legacy `p` and `P` pointer-parameter prefixes and `B` Boolean prefixes.
  Use descriptive names instead, and keep meaningful initials such as `PAddr`.
- Common STL-style names are allowed.
- For other intentional STL-compatible spellings, use a targeted
  `NOLINT(readability-identifier-naming)` suppression.

#### Accessors

- Name direct member getters `getX`.
- Name direct member setters `setX`.
- These checks skip computed accessors, predicates, and overrides.

#### Member initialization

- Move eligible shared defaults into the member declarations.
- Remove redundant member initializers.
- Initialize fields that would otherwise be left uninitialized.
- Move eligible assignments from constructor bodies to initializer lists.
- Keep constructor-specific values in initializer lists, not in class-wide defaults.

#### Special members and readability

- Use `= default` for eligible special member functions.
- Use `true` and `false` instead of numeric Boolean literals.
- Remove redundant access specifiers.
- Mark eligible read-only member functions `const`.
- Prefer a `const` reference for expensive parameters that are only read. Keep
  pass-by-value when the function takes ownership or deliberately copies.

#### Review-only conventions

- Check that names use nouns or verbs where appropriate.
- Check that abbreviations are familiar.
- Check whether discriminator enums need a `Kind`-like suffix.
- Check that unscoped enumerators use their enum's name or abbreviation as a prefix.
- Use references for required borrowed objects. Keep pointers where null,
  ownership, or reseating is part of the API contract; check all callers before
  changing an existing contract.

### Run convention checks locally

To run the convention checks locally from the ELD root, use an existing build
with `compile_commands.json`. The helper uses `clang-tidy` on `PATH` and
reports when the installed version only supports built-in checks. CI runs the
same helper with `--require-custom-checks`, using the `LLVM_VERSION` set in the
workflow.

```bash
source etc/bash/eld_cpp_linter_helpers.sh
eld_cpp_linter_check_conventions --build-directory ../../../llvm-build-release
```

The helper defaults to `origin/main...HEAD` (or uses `BASE_BRANCH` if set).
It does not fetch the base branch. Use `--diff-range` to choose another base
or pass `--diff-range HEAD` to check staged and unstaged changes to tracked files.
CI checks out the PR head and compares it with its merge base with the PR base
SHA. Convention findings are reported only when their primary location is on an
added or replaced line. Deletions and unchanged lines in renamed files do not
trigger findings. Compiler and tool failures still fail the check. Manual runs
compare the selected commit with its parent.

### Local helper functions

Use the helper script at:
`etc/bash/eld_cpp_linter_helpers.sh`

To enable the functions in your shell:

```bash
source </path/to/eld>/etc/bash/eld_cpp_linter_helpers.sh
```

For usage/help:

```bash
eld_cpp_linter_checks --help
eld_cpp_linter_check --help
eld_cpp_linter_check_conventions --help
```

Common usage:

```bash
# Run both checks on committed PR changes against origin/main (or origin/$BASE_BRANCH)
eld_cpp_linter_checks --build-directory <build-dir>

# Use system clang-tidy with the target triple of the build's compiler
eld_cpp_linter_checks --build-directory <build-dir> \
  --clang-tidy /usr/bin/clang-tidy --target x86_64-unknown-linux-gnu

# Run both checks on staged and unstaged changes to tracked files instead
eld_cpp_linter_checks --diff-range HEAD --build-directory <build-dir>

# Run only the general clang-tidy check
eld_cpp_linter_check --base-branch main --build-directory <build-dir>

# Apply clang-tidy fixes on changed files
eld_cpp_linter_fix --base-branch main --build-directory <build-dir>

# Check or fix a single file
eld_cpp_linter_check --build-directory <build-dir> --file path/to/file.cpp
eld_cpp_linter_fix   --build-directory <build-dir> --file path/to/file.cpp
```

### How to skip files from clang-tidy checks

1. Skip in PR workflow input list (temporary CI-level skip):

```bash
git diff --name-only --diff-filter=ACMRT "origin/${BASE_REF}...HEAD" \
  | grep -E '\.(c|cc|cpp|cxx|h|hh|hpp|hxx|inc|def)$' \
  | grep -Ev '^(path/to/file1\.cpp|path/to/legacy/.*)$' \
  > .cpp-linter-files.txt || true
```

2. Run helpers on a specific file only (local scope control):

```bash
eld_cpp_linter_check --build-directory <build-dir> --file path/to/file.cpp
```

3. Add source-level suppressions where justified:
- `// NOLINT(<check-name>)`
- `// NOLINTBEGIN(<check-name>)` / `// NOLINTEND(<check-name>)`

4. Use repo-level `.clang-tidy` policy filters, if maintained, for broad path/check tuning.

### Where to find clang-tidy check names

- Official clang-tidy checks list:
  `https://clang.llvm.org/extra/clang-tidy/checks/list.html`
- Checks supported by your installed clang-tidy version:

```bash
clang-tidy -list-checks -checks='*'
```
