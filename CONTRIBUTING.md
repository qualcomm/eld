## Contributing to ELD

Hi there!
We’re thrilled that you’d like to contribute to this project.
Your help is essential for keeping this project great and for making it better.

## Branching Strategy

In general, contributors should develop on branches based off of `main` and pull requests should be made against `main`.

## Submitting a pull request

1. Please read our [code of conduct](CODE-OF-CONDUCT.md) and [license](LICENSE.txt).
1. [Fork](https://github.com/qualcomm/eld/fork) and clone the repository.

    ```bash
    git clone https://github.com/<username>/eld.git
    ```

1. Create a new branch based on `main`:

    ```bash
    git checkout -b <my-branch-name> main
    ```

1. Create an upstream `remote` to make it easier to keep your branches up-to-date:

    ```bash
    git remote add upstream https://github.com/qualcomm/eld.git
    ```

1. Make your changes, add tests, and make sure the tests still pass.
1. Commit your changes using the [DCO](http://developercertificate.org/). You can attest to the DCO by commiting with the **-s** or **--signoff** options or manually adding the "Signed-off-by":

    ```bash
    git commit -s -m "Really useful commit message"`
    ```

1. After committing your changes on the topic branch, sync it with the upstream branch:

    ```bash
    git pull --rebase upstream main
    ```

1. Push to your fork.

    ```bash
    git push -u origin <my-branch-name>
    ```

    The `-u` is shorthand for `--set-upstream`. This will set up the tracking reference so subsequent runs of `git push` or `git pull` can omit the remote and branch.

1. [Submit a pull request](https://github.com/qualcomm/eld/pulls) from your branch to `main`.
1. Add the appropiate labels to include these changes in the release notes. Refer to `.github/release.yml` for the list of categories and their labels.
1. Pat yourself on the back and wait for your pull request to be reviewed.

## Requesting pull request checks

After opening a pull request, authorized project members can request the
following checks by commenting the command on the pull request:

| Comment | Check |
| --- | --- |
| `check-llvm-test-suite` | LLVM test suite |
| `check-relocation-testing` | Relocation testing framework |
| `check-linux-kernel` | Linux kernel boot with ELD |
| `check-busybox` | BusyBox with ELD |
| `check-picolibc` | Picolibc with ELD |
| `check-reviter` | Reverse iterator build and tests |
| `check-zephyr` | Zephyr with ELD |
| `new-zephyr-check` | Opt-in Zephyr check using the native reproducer |
| `check-tsan` | Thread sanitizer |
| `check-asan-ubsan` | Address and undefined behavior sanitizers |
| `check-msan` | Memory with origins sanitizer |
| `check-windows` | Windows CI |
| `check-macos` | macOS CI |
| `check-all-workflows` | All standard checks |

Requests are accepted from users with GitHub `COLLABORATOR`, `MEMBER`, or
`OWNER` association. The command must be the complete comment, with no
additional text. Multiple checks can be requested together by separating
commands with spaces, for example `check-busybox check-macos`. Use
`check-all-workflows` by itself to request every standard check, including
`check-zephyr`. Request `new-zephyr-check` explicitly while it is being tested.

By default, `new-zephyr-check` uses the weekly Zephyr RTOS revision. To test
an exact commit, comment `new-zephyr-check --zephyr-sha <40-character-sha>`
or set `zephyr_sha` when manually dispatching the PR comment router with
`new-zephyr-check`. This does not change the ELD PR SHA being tested.

`new-zephyr-check` uses the standard `self-hosted`, `Linux`, and `X64` labels;
no custom label or runner group is required. PR-built linkers execute on
these runners, so use isolated machines without sudo, access to internal
services, or shared writable caches. Preinstall the host dependencies;
on Ubuntu 24.04, install `build-essential`, `cmake`, `curl`,
`device-tree-compiler`, `git`, `gperf`, `jq`, `libglib2.0-0t64`,
`libpixman-1-0`, `ninja-build`, `python3-venv`, `wget`, and `xz-utils`.
The runner account also needs write access to `/local/mnt/workspace/zephyr-check`
for temporary job directories and system QEMU binaries in `/opt/qemu/bin`.
If the scratch base does not exist, the workflow creates it.

To test without a PR, run **Native Zephyr RTOS Tests with ELD** on `main`.
Its only manual input is the optional `zephyr_sha`. This uses the main nightly
ELD toolset and the same `tests/kernel` scope as the PR check.

Manual board jobs reuse the checkout, west modules, and Python environment
under `/local/mnt/workspace/zephyr-check/setups/<zephyr_sha>`. The first job
for a SHA on a runner creates the setup; later jobs with that exact SHA
reuse it. A job using a new SHA removes the old setup before creating the
new one. Manual jobs on the same runner take turns using the setup cache
so pruning cannot remove an active checkout. Build output still goes in
per-job scratch. PR jobs keep their setup in private scratch.

Manual tests automatically populate a missing toolchain cache on the runner
that picks up the board job, then reuse the versioned SDK and CPULLVM archive
under `/local/mnt/workspace/zephyr-check/toolchains`. Run **Refresh Zephyr SDK and
CPULLVM Cache** on `main` with a Zephyr SHA to preinstall the tools on the
runner that picks up the job. Refresh fills missing versions; it does not
evict older versions. If the path is local to each runner, each machine
warms its own cache. PR runs reuse a populated cache only when it is mounted
read-only at that path; otherwise they download into their private scratch
directory. Do not expose the writable cache or its backing storage to PR jobs.

The router uses the exact pull request head SHA when running a check. The
native check uses only the PR toolset for these runs. If a
matching ELD toolset artifact already exists, it is reused; otherwise the CI
workflow builds the toolset first. Push a new commit to the pull request and
request the check again to test the new SHA.

Maintainers can also run the **PR comment router** through GitHub Actions using
the manual dispatch inputs. Provide the pull request number, its current head
SHA, and one or more commands above separated by spaces. Use
`check-all-workflows` by itself.

### Reproducing a Zephyr failure locally

1. In the failing board job, copy the full SHA printed by **Record Zephyr commit**.
   Check out the ELD revision used by the job so the script uses the same quarantine list.
1. On an x86_64 Linux host with Zephyr's build prerequisites, put the `ld.eld`
   you want to test on `PATH`. To rerun the failing PR scenario listed in
   `twister.json`:

   ```bash
   .github/workflows/scripts/ReproduceZephyr.py --board qemu_riscv64 --zephyr-sha "$ZEPHYR_SHA" \
     --pr --scenario "$SCENARIO"
   ```

Run `.github/workflows/scripts/ReproduceZephyr.py --help` for all options.

Omit `--scenario` to run the whole board, or use `--phase hello` for a
`hello_world` build or boot failure. Omit `--pr` for the nightly test scope.
Use `--phase quarantine` to reproduce an advisory quarantine failure and
`--phase setup` to prepare the workspace without building or running tests.
Pass `--quarantine-list /path/to/quarantine.yml` to replace the repository's
list for both regular Twister runs and quarantine verification.
The script runs natively, so host tool versions can differ from CI.
Pass `--qemu-dir /opt/qemu/bin` to use an installed QEMU instead of Zephyr's
default discovery. This overrides `QEMU_BIN_PATH` and is saved in `repro-env.sh`.

Setup is reused by Zephyr SHA under `/tmp/zephyr-repro-$UID` by default. Pass
`--setup-dir /path/to/cache` to keep it on another filesystem. Each invocation
gets its own build and log directory without refetching the Zephyr checkout,
modules, or toolchain downloads already set up for that board's toolchain.

Pass `--sdk-dir /path/to/zephyr-sdks` to share the Zephyr SDK across checkouts.
The script uses each checkout's `SDK_VERSION` and installs into
`/path/to/zephyr-sdks/zephyr-sdk-<version>` on first use. Pass the same
`--sdk-dir` on later runs to reuse the SDK and install only missing components.
The script downloads the SDK archive directly from the official release and
verifies its SHA-256 checksum, without using the GitHub API or requiring a token.

Use `--cpullvm /path/to/cpullvm` (or pass the downloaded release `.tar.xz`)
to skip downloading CPULLVM. The script stages a run-local copy so installing
`ld.eld` won't change your original toolchain. To use only Zephyr SDK compiler
components, omit `--cpullvm` and choose `--toolchain sdk-clang` (SDK 1.0 or
newer) or `--toolchain sdk-gcc` (the default for `qemu_x86_64`). Both modes
reuse the SDK at `--sdk-dir`, install a compiler component if missing, and
link with ELD by default. SDK and CPULLVM runtimes can differ, so a test need
not fail the same way under both toolchains.

To compare linkers without changing compilers, use `--linker gnu --linker-path
/path/to/target-ld` or `--linker eld --linker-path /path/to/ld.eld`. With
`--toolchain sdk-gcc`, `--linker gnu` alone uses the SDK's bundled GNU linker.

To reproduce with the exact CI linker instead of the one on `PATH`, take the
`.tar.xz` payload from the artifact named in **Fetch nightly toolset** and pass
it with `--nightly-toolset`. For a PR run, pass the PR artifact's `.tar.xz`
with `--pr-toolset` instead. To reproduce the original hosted workflow's
overlay, pass both archives.

The printed workspace contains `repro.log`, `run_output.log` (boot output),
and `twister-out/` (Twister results and per-test logs), as applicable.
To debug a failing link, source `<workspace>/repro-env.sh`, run
`ninja -C <failing-build-dir> -v`, and add `-v` to the failing compiler-driver
command to see how it invokes `ld.eld`. Replay that linker invocation under
`gdb --args` from the same build directory.

## Pull request approvals

When requested PR comment-router checks complete successfully, the router
automatically submits one approval from `github-actions[bot]`. The approval is
created only when all requested checks in that run pass, their commit statuses
are reported successfully, and the PR is still open, ready for review, and at
that commit. Checks that were not requested are not required. If a requested
check fails, the router dismisses its active automated approval if one exists;
human approvals are left alone.

The router accepts check requests from users with GitHub author association
`COLLABORATOR`, `MEMBER`, or `OWNER`. There is no separate approval command. The
automated approval counts as one review; a separate human approval is still
required to meet the two-review rule. If the PR head changes while checks are
running, rerun the checks for the latest commit.

Configure branch protection to require two approvals and the normal CI checks
that must pass before merging. The router-based approval is based on the
PR comment-router checks; branch protection remains responsible for gating
other CI. Enable GitHub Actions reviews to count toward required approvals,
dismiss stale approvals when new commits are pushed, and require Code Owner
reviews. Keep the PR comment-router workflow protected by `CODEOWNERS`.
For protected branches, GitHub requires the workflow actor to be a repository
administrator or an allowed reviewer to dismiss reviews. If GitHub rejects the
dismissal, the router comments on the PR so the approval can be removed manually.

Here are a few things you can do that will increase the likelihood of your pull request to be accepted:

- Use GitHub issues to report bugs, propose features, suggest architecture adjustments, or make modifications to the core codebase.
- Provide documentation to support any changes that alter existing behavior.
- Follow [LLVM coding conventions](https://llvm.org/docs/CodingStandards.html) when contributing new code to the repository.
> **_NOTE:_** The current codebase incorporates a mix of coding styles, and we are in the process of transitioning to LLVM coding standards for consistency.
- Write unit tests.
- Keep your change as focused as possible.
  If you want to make multiple independent changes, please consider submitting them as separate pull requests.
- Write a [good commit message](http://tbaggery.com/2008/04/19/a-note-about-git-commit-messages.html).
- It's a good idea to arrange a discussion with other developers to ensure there is consensus on large features, architecture changes, and other core code changes. PR reviews will go much faster when there are no surprises.
