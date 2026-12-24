#!/usr/bin/env python3
# ===----------------------------------------------------------------------===
# Part of the eld Project, under the BSD License
# See https://github.com/qualcomm/eld/LICENSE.txt for license information.
# SPDX-License-Identifier: BSD-3-Clause
# ===----------------------------------------------------------------------===
import argparse
from contextlib import ExitStack
import fcntl
import hashlib
import os
from pathlib import Path
import re
import shlex
import shutil
import signal
import stat
import subprocess
import sys
import tempfile


SDK_GNU_TARGETS = {
    "qemu_riscv32": "riscv64-zephyr-elf",
    "qemu_riscv32_xip": "riscv64-zephyr-elf",
    "qemu_riscv64": "riscv64-zephyr-elf",
    "qemu_cortex_m3": "arm-zephyr-eabi",
    "qemu_cortex_a53": "aarch64-zephyr-elf",
    "qemu_x86_64": "x86_64-zephyr-elf",
}
CPULLVM_VERSION = "23.1.0"
CPULLVM_ARCHIVE = f"cpullvm-{CPULLVM_VERSION}-Linux-x86_64-Ubuntu24.tar.xz"
EXCLUDED_PROJECTS = set("""
manifest hal_adi hal_afbr hal_ambiq hal_atmel hal_bouffalolab hal_espressif
hal_ethos_u hal_gigadevice hal_infineon hal_intel hal_microchip hal_nordic
hal_nuvoton hal_nxp hal_openisa hal_quicklogic hal_realtek hal_renesas
hal_rpi_pico hal_sifli hal_silabs hal_st hal_stm32 hal_tdk hal_telink hal_ti
hal_wch hal_wurthelektronik hal_xtensa nrf_hw_models
""".split())


def parse_args():
    parser = argparse.ArgumentParser(
        description="Reproduce a Zephyr CI board or scenario natively on x86_64 Linux. "
        "Defaults to ld.eld from PATH unless you supply a CI toolset or select GNU ld.",
        epilog="Copy ZEPHYR_SHA from 'Record Zephyr commit' in CI. Use the ELD "
        "checkout from that job for the same quarantine list. Source repro-env.sh "
        "from the printed workspace when debugging the retained builds.",
        allow_abbrev=False,
    )
    parser.add_argument("--board", choices=tuple(SDK_GNU_TARGETS),
                        help="CI board to reproduce (required except for the toolchains phase)")
    parser.add_argument("--zephyr-sha", dest="sha", metavar="SHA", required=True,
                        help="full 40-character Zephyr commit SHA")
    parser.add_argument("--pr", action="store_true", help="use PR test scope (tests/kernel)")
    parser.add_argument("--nightly-toolset", metavar="FILE", type=Path,
                        help="use the nightly CI .tar.xz payload instead of ld.eld on PATH")
    parser.add_argument("--pr-toolset", metavar="FILE", type=Path,
                        help="use the CI PR .tar.xz and PR scope (overlays a nightly toolset if supplied)")
    parser.add_argument("--cpullvm", metavar="PATH", type=Path,
                        help="use a local CPULLVM directory or release .tar.xz instead of downloading it")
    parser.add_argument("--toolchain", choices=("cpullvm", "sdk-clang", "sdk-gcc"),
                        help="compiler to use (default: cpullvm, or sdk-gcc on qemu_x86_64)")
    parser.add_argument("--linker", choices=("eld", "gnu"), default="eld",
                        help="linker to use (default: eld)")
    parser.add_argument("--linker-path", metavar="FILE", type=Path,
                        help="use this linker executable; required for GNU ld with Clang")
    parser.add_argument("--scope", metavar="PATH", help="override the Zephyr-relative test root")
    parser.add_argument("--setup-dir", metavar="DIR", type=Path,
                        default=Path(f"/tmp/zephyr-repro-{os.getuid()}"),
                        help="store SHA-keyed setups under DIR (default: %(default)s)")
    parser.add_argument("--keep-only-current-setup", action="store_true",
                        help="lock the setup cache during the run and remove setups for other SHAs")
    parser.add_argument("--run-root", metavar="DIR", type=Path,
                        help="create the run workspace under DIR instead of the cached setup")
    parser.add_argument("--sdk-dir", metavar="DIR", type=Path,
                        help="share versioned Zephyr SDK installs across SHAs")
    parser.add_argument("--qemu-dir", metavar="DIR", type=Path,
                        help="directory containing qemu-system-* binaries (overrides QEMU_BIN_PATH)")
    cache = parser.add_mutually_exclusive_group()
    cache.add_argument("--toolchain-cache", metavar="DIR", type=Path,
                       help="reuse and populate versioned SDK and CPULLVM downloads under DIR")
    cache.add_argument("--read-only-toolchain-cache", metavar="DIR", type=Path,
                       help="use tools from a read-only mount when available; otherwise use private setup")
    parser.add_argument("--scenario", metavar="NAME", action="append", default=[],
                        help="run only this Twister scenario (repeatable)")
    parser.add_argument("--quarantine-list", metavar="FILE", type=Path,
                        default=Path(__file__).resolve().parents[2] / "zephyr-quarantine.yml",
                        help="use FILE instead of the repo's .github/zephyr-quarantine.yml")
    parser.add_argument("--phase", choices=("all", "hello", "twister", "quarantine", "setup", "toolchains"),
                        help="choose a phase (default: twister with --scenario, otherwise all)")
    if len(sys.argv) == 1:
        parser.print_help()
        parser.exit()
    args = parser.parse_args()
    if not re.fullmatch(r"[0-9a-f]{40}", args.sha):
        parser.error("--zephyr-sha must be the full 40-character CI commit SHA")
    if not args.board and args.phase != "toolchains":
        parser.error("--board is required unless --phase toolchains is selected")
    args.board = args.board or "qemu_x86_64"
    if args.phase == "toolchains" and not args.toolchain_cache:
        parser.error("--phase toolchains requires --toolchain-cache")
    args.toolchain = args.toolchain or ("sdk-gcc" if args.board == "qemu_x86_64" else "cpullvm")
    if (args.nightly_toolset or args.pr_toolset) and (args.linker != "eld" or args.linker_path):
        parser.error("CI toolset archives select ELD and cannot be combined with a linker override")
    if args.linker == "gnu" and not args.linker_path and args.toolchain != "sdk-gcc":
        parser.error("--linker gnu requires --linker-path with Clang")
    if args.cpullvm and args.toolchain != "cpullvm":
        parser.error("--cpullvm can only be used with --toolchain cpullvm")
    if args.toolchain == "cpullvm" and args.board == "qemu_x86_64":
        parser.error("qemu_x86_64 requires an SDK toolchain")
    if args.scenario and args.phase in ("hello", "setup", "toolchains"):
        parser.error(f"--scenario cannot be used with --phase {args.phase}")
    args.pr = args.pr or bool(args.pr_toolset)
    args.scope = args.scope or ("tests/kernel" if args.pr else "tests")
    args.phase = args.phase or ("twister" if args.scenario else "all")
    return args


def validate_cpullvm(path):
    if (not os.access(path / "bin/clang", os.X_OK) or (path / "bin").is_symlink()
            or not (path / "lib").is_dir() or (path / "lib").is_symlink()):
        raise ValueError(f"expected a CPULLVM release with bin/clang and lib/: {path}")


def sdk_has_hosttools(path):
    qemu = Path("sysroots/x86_64-pokysdk-linux/usr/bin/qemu-system-riscv32")
    return os.access(path / "hosttools" / qemu, os.X_OK) or os.access(path / qemu, os.X_OK)


def sdk_has_gcc(path, target):
    compiler = Path(target) / "bin" / f"{target}-gcc"
    return os.access(path / "gnu" / compiler, os.X_OK) or os.access(path / compiler, os.X_OK)


def replace_symlink(path, target):
    path.unlink(missing_ok=True)
    path.symlink_to(target)


def make_directories_writable(directory):
    mode = directory.stat().st_mode
    if mode & stat.S_IRWXU != stat.S_IRWXU:
        directory.chmod(stat.S_IMODE(mode) | stat.S_IRWXU)
    with os.scandir(directory) as entries:
        for entry in entries:
            if entry.is_dir(follow_symlinks=False):
                make_directories_writable(Path(entry.path))


class Reproducer:
    def __init__(self, args, setup, workspace, log):
        self.args = args
        self.setup = setup
        self.workspace = workspace
        self.log = log
        self.zephyr = setup / "zephyr"
        self.venv = setup / ".venv"
        self.inst = workspace / "inst"
        self.eld = self.inst / "bin/ld.eld"
        self.cpullvm = workspace / "cpullvm"
        self.cpullvm_source = args.cpullvm
        self.sdk_gcc_target = SDK_GNU_TARGETS[args.board] if args.toolchain == "sdk-gcc" else None
        self.variant = "zephyr" if self.sdk_gcc_target else "host/llvm"
        self.env = dict(os.environ)
        self.env.pop("ZEPHYR_BASE", None)
        self.env.pop("GH_TOKEN", None)
        self.env.pop("GITHUB_TOKEN", None)
        self.west_env = dict(self.env, PATH=f"{self.venv / 'bin'}:{self.env.get('PATH', '')}")

    def emit(self, data):
        self.log.write(data)
        self.log.flush()
        sys.stdout.buffer.write(data)
        sys.stdout.buffer.flush()

    def note(self, message):
        self.emit((message + "\n").encode())

    def run(self, *argv, cwd=None, env=None, capture=False):
        command = [os.fspath(arg) for arg in argv]
        with subprocess.Popen(command, cwd=cwd, env=self.env if env is None else env, stdout=subprocess.PIPE,
                              stderr=subprocess.PIPE if capture else subprocess.STDOUT) as process:
            if capture:
                output, errors = process.communicate()
                if errors:
                    self.emit(errors)
            else:
                output = b""
                for chunk in iter(lambda: process.stdout.read1(65536), b""):
                    self.emit(chunk)
            if process.wait():
                if capture and output:
                    self.emit(output)
                raise subprocess.CalledProcessError(process.returncode, command)
        return output

    def west(self, *argv, capture=False, env=None):
        return self.run("west", *argv, cwd=self.zephyr,
                        env=self.west_env if env is None else env, capture=capture)

    def download_sdk(self, sdk, version):
        url = f"https://github.com/zephyrproject-rtos/sdk-ng/releases/download/v{version}"
        asset = f"zephyr-sdk-{version}_linux-x86_64_minimal.tar.xz"
        with tempfile.TemporaryDirectory(prefix=".sdk-download-", dir=sdk.parent) as directory:
            staging = Path(directory)
            for filename in ("sha256.sum", asset):
                self.run("wget", "--tries=3", "--timeout=60", "-O", staging / filename,
                         f"{url}/{filename}")
            entries = (staging / "sha256.sum").read_text().splitlines()
            expected = [fields[0].lower() for line in entries if len(fields := line.split()) == 2
                        and fields[1].lstrip("*") == asset]
            digest = hashlib.sha256()
            with (staging / asset).open("rb") as archive:
                for chunk in iter(lambda: archive.read(1024 * 1024), b""):
                    digest.update(chunk)
            if expected != [digest.hexdigest()]:
                raise ValueError(f"could not verify the official SHA-256 checksum for {asset}")
            self.unpack(staging / asset, staging, strip_components=0)
            extracted = staging / sdk.name
            if (extracted / "sdk_version").read_text().strip() != version:
                raise ValueError(f"SDK archive version does not match {version}")
            extracted.rename(sdk)

    def install_sdk_component(self, sdk, cwd, *args):
        try:
            self.run(sdk / "setup.sh", *args, cwd=cwd, env=self.west_env)
        finally:
            make_directories_writable(sdk)

    def install_sdk(self, version, cwd):
        if not re.fullmatch(r"[0-9]+\.[0-9]+\.[0-9]+[a-zA-Z0-9.+-]*", version):
            raise ValueError(f"invalid SDK version in {self.zephyr / 'SDK_VERSION'}: {version}")
        if self.args.toolchain == "sdk-clang" and version.startswith("0."):
            raise ValueError(f"--toolchain sdk-clang requires Zephyr SDK 1.0 or newer (checkout uses {version})")
        if self.args.read_only_toolchain_cache:
            cached = self.args.read_only_toolchain_cache / "sdk" / f"zephyr-sdk-{version}"
            version_file = cached / "sdk_version"
            if (version_file.is_file() and version_file.read_text().strip() == version
                    and sdk_has_hosttools(cached)
                    and (not self.sdk_gcc_target or sdk_has_gcc(cached, self.sdk_gcc_target))
                    and (self.args.toolchain != "sdk-clang" or os.access(cached / "llvm/bin/clang", os.X_OK))):
                self.note(f"Reusing read-only Zephyr SDK: {cached}")
                return cached
        base = self.args.sdk_dir or self.setup / "toolchains" / (
            "x86_64" if self.sdk_gcc_target == "x86_64-zephyr-elf" else "hosttools"
        )
        base.mkdir(parents=True, exist_ok=True)
        sdk = base / f"zephyr-sdk-{version}"
        version_file = sdk / "sdk_version"
        with sdk.with_name(sdk.name + ".lock").open("a") as lock:
            fcntl.flock(lock, fcntl.LOCK_EX)
            if version_file.is_file():
                if version_file.read_text().strip() != version:
                    raise ValueError(f"SDK version does not match its directory: {sdk}")
                self.note(f"Reusing Zephyr SDK: {sdk}")
            else:
                self.note(f"Installing Zephyr SDK from the official release: {sdk}")
                self.download_sdk(sdk, version)
            if not sdk_has_hosttools(sdk):
                self.install_sdk_component(sdk, cwd, "-h")
            if not sdk_has_hosttools(sdk):
                raise ValueError(f"Zephyr SDK host tools are missing from {sdk}")
            if self.sdk_gcc_target and not sdk_has_gcc(sdk, self.sdk_gcc_target):
                self.install_sdk_component(sdk, cwd, "-t", self.sdk_gcc_target)
                if not sdk_has_gcc(sdk, self.sdk_gcc_target):
                    raise ValueError(f"Zephyr SDK GCC toolchain {self.sdk_gcc_target} is missing from {sdk}")
            if self.args.toolchain == "sdk-clang" and not os.access(sdk / "llvm/bin/clang", os.X_OK):
                self.install_sdk_component(sdk, cwd, "-l")
                if not os.access(sdk / "llvm/bin/clang", os.X_OK):
                    raise ValueError(f"Zephyr SDK Clang is missing from {sdk / 'llvm/bin'}")
        return sdk

    def prepare_cpullvm(self):
        if self.cpullvm_source:
            return
        if self.args.read_only_toolchain_cache:
            archive = self.args.read_only_toolchain_cache / "cpullvm" / CPULLVM_ARCHIVE
            if archive.is_file():
                self.cpullvm_source = archive
                return
        base = self.args.toolchain_cache / "cpullvm" if self.args.toolchain_cache else self.setup
        base.mkdir(parents=True, exist_ok=True)
        archive = base / CPULLVM_ARCHIVE
        with archive.with_suffix(".xz.lock").open("a") as lock:
            fcntl.flock(lock, fcntl.LOCK_EX)
            if not archive.is_file():
                with tempfile.TemporaryDirectory(prefix=".cpullvm-download-", dir=base) as directory:
                    partial = Path(directory) / CPULLVM_ARCHIVE
                    self.run("wget", "--tries=3", "--retry-on-http-error=429,500,502,503,504",
                             "--waitretry=5", "-O", partial,
                             "https://github.com/qualcomm/cpullvm-toolchain/releases/download/"
                             f"cpullvm-{CPULLVM_VERSION}/{CPULLVM_ARCHIVE}")
                    partial.rename(archive)
        self.cpullvm_source = archive

    def prepare_toolchains_only(self):
        version_file = self.workspace / "SDK_VERSION"
        self.run("wget", "--tries=3", "--timeout=60", "-O", version_file,
                 f"https://raw.githubusercontent.com/zephyrproject-rtos/zephyr/{self.args.sha}/SDK_VERSION")
        self.install_sdk(version_file.read_text().strip(), self.workspace)
        self.prepare_cpullvm()

    def prepare_setup(self):
        with (self.setup / ".lock").open("a") as lock:
            fcntl.flock(lock, fcntl.LOCK_EX)
            marker = self.setup / ".west-ready"
            if marker.is_file():
                head = self.run("git", "rev-parse", "HEAD", cwd=self.zephyr,
                                env=self.env, capture=True).decode().strip()
                if head != self.args.sha or not os.access(self.venv / "bin/west", os.X_OK):
                    raise ValueError(f"cached setup is incomplete or does not match {self.args.sha}: "
                                     f"{self.setup}; try a different --setup-dir")
                self.note(f"Reusing Zephyr setup: {self.setup}")
            else:
                self.note(f"=== Set up Zephyr {self.args.sha} ===")
                self.run("git", "init", "-q", self.zephyr, env=self.env)
                self.run("git", "fetch", "--depth=1", "https://github.com/zephyrproject-rtos/zephyr.git",
                         self.args.sha, cwd=self.zephyr, env=self.env)
                self.run("git", "checkout", "--detach", "FETCH_HEAD", cwd=self.zephyr, env=self.env)
                self.run(sys.executable, "-m", "venv", self.venv, env=self.env)
                self.run(self.venv / "bin/python", "-m", "pip", "install", "--no-cache-dir",
                         "-r", "scripts/requirements.txt", cwd=self.zephyr, env=self.west_env)
                if not (self.setup / ".west/config").is_file():
                    self.west("init", "-l", ".")
                names = self.west("list", "--format", "{name}", capture=True).decode().splitlines()
                projects = [name for name in names if name and name not in EXCLUDED_PROJECTS]
                if not projects:
                    raise ValueError("west list returned no projects to update")
                self.west("update", "--narrow", "--fetch-opt=--depth=1", *projects)
                marker.touch()
            sdk = self.install_sdk((self.zephyr / "SDK_VERSION").read_text().strip(), self.zephyr)
            if self.args.toolchain == "cpullvm":
                self.prepare_cpullvm()
        return sdk

    def unpack(self, archive, directory, strip_components=1):
        try:
            self.run("tar", "-xf", archive, "-C", directory, f"--strip-components={strip_components}")
        finally:
            make_directories_writable(directory)

    def prepare_linker(self):
        (self.inst / "bin").mkdir(parents=True)
        if self.args.linker == "gnu":
            if self.args.linker_path is None:
                self.note("Using the SDK GCC toolchain's GNU linker")
                return
            linker = self.args.linker_path
        elif self.args.nightly_toolset or self.args.pr_toolset:
            self.note("=== Install ELD toolset ===")
            if self.args.nightly_toolset:
                self.unpack(self.args.nightly_toolset, self.inst)
            if self.args.pr_toolset:
                self.unpack(self.args.pr_toolset, self.inst)
            linker = self.eld
        else:
            linker = self.args.linker_path or self.args.eld_on_path
            replace_symlink(self.eld, linker)
            linker = self.eld
        self.note(f"Using {self.args.linker} linker: {linker.resolve()}")
        self.run(linker, "--version")
        if self.sdk_gcc_target:
            replace_symlink(self.inst / "bin/ld", linker)
            replace_symlink(self.inst / f"bin/{self.sdk_gcc_target}-ld", linker)

    def stage_cpullvm(self):
        source = self.cpullvm_source
        if source.is_dir():
            self.note(f"Using local CPULLVM directory: {source}")
            self.run("cp", "-a", "--reflink=auto", "--", source, self.cpullvm)
            make_directories_writable(self.cpullvm)
        else:
            self.note(f"Using CPULLVM archive: {source}")
            self.cpullvm.mkdir()
            self.unpack(source, self.cpullvm)
        validate_cpullvm(self.cpullvm)
        if self.args.linker != "eld":
            return
        linker = self.cpullvm / "bin/ld.eld"
        if not (self.args.nightly_toolset or self.args.pr_toolset):
            replace_symlink(linker, self.eld)
            return
        linker.unlink(missing_ok=True)
        shutil.copy2(self.inst / "bin/ld.eld", linker)
        lib_dir = self.cpullvm / "lib"
        libraries = self.inst / "lib"
        self.run("cp", "--remove-destination", libraries / "libLW.so.6", lib_dir)
        replace_symlink(lib_dir / "libLW.so", "libLW.so.6")
        for pattern in ("libc++.so.1*", "libc++abi.so.1*"):
            matches = sorted(libraries.glob(pattern))
            if not matches:
                raise ValueError(f"no {pattern} library found in {libraries}")
            self.run("cp", "-P", "--remove-destination", *matches, lib_dir)

    def write_environment(self, sdk):
        path = self.workspace / "repro-env.sh"
        quote = lambda value: shlex.quote(str(value))
        llvm_path = sdk / "llvm" if self.args.toolchain == "sdk-clang" else self.cpullvm
        llvm_env = ("unset LLVM_TOOLCHAIN_PATH\n" if self.sdk_gcc_target
                    else f"export LLVM_TOOLCHAIN_PATH={quote(llvm_path)}\n")
        qemu_env = f"export QEMU_BIN_PATH={quote(self.args.qemu_dir)}\n" if self.args.qemu_dir else ""
        path.write_text(
            f"export PATH={quote(self.inst / 'bin')}:$PATH\n"
            f"source {quote(self.venv / 'bin/activate')}\n"
            f"export ZEPHYR_SDK_INSTALL_DIR={quote(sdk)} ZEPHYR_TOOLCHAIN_VARIANT={quote(self.variant)}\n"
            f"{llvm_env}{qemu_env}"
            "export CCACHE_DISABLE=1\nunset ZEPHYR_BASE\n"
            f"source {quote(self.zephyr / 'zephyr-env.sh')}\n"
        )
        self.note(f"Debug environment: source {quote(path)}")
        return path

    def boot_hello(self, build_args):
        self.note("=== Build and boot hello_world ===")
        build = self.workspace / "build"
        self.west("build", "-d", build, "-p", "always", "-b", self.args.board,
                  "samples/hello_world", "--", *(f"-D{arg}" for arg in build_args),
                  env=dict(self.west_env, ZEPHYR_TOOLCHAIN_VARIANT=self.variant))
        with (self.workspace / "run_output.log").open("w+b") as boot_log:
            with subprocess.Popen(["west", "build", "-d", build, "-t", "run"], cwd=self.zephyr,
                                  env=self.west_env, stdout=boot_log, stderr=subprocess.STDOUT,
                                  start_new_session=True) as process:
                try:
                    process.wait(timeout=5)
                except subprocess.TimeoutExpired:
                    self.signal_boot(process.pid, signal.SIGTERM)
                    try:
                        process.wait(timeout=1)
                    except subprocess.TimeoutExpired:
                        pass
                finally:
                    self.signal_boot(process.pid, signal.SIGKILL)
            boot_log.seek(0)
            output = boot_log.read()
        self.emit(output)
        if b"Hello World" not in output:
            raise ValueError("hello_world did not produce expected output")

    @staticmethod
    def signal_boot(pid, sig):
        try:
            os.killpg(pid, sig)
        except ProcessLookupError:
            pass

    def reproduce(self):
        if self.args.phase == "toolchains":
            self.prepare_toolchains_only()
            return
        quarantine = self.workspace / "zephyr-quarantine.yml"
        shutil.copyfile(self.args.quarantine_list, quarantine)
        self.prepare_linker()
        sdk = self.prepare_setup()
        if self.sdk_gcc_target:
            build_args = []
            if self.args.linker == "eld" or self.args.linker_path:
                build_args = [f"EXTRA_LDFLAGS=-B{self.inst / 'bin'}/",
                              f"GNULD_LINKER={self.inst / 'bin/ld'}", "GNULD_LINKER_IS_BFD=OFF"]
            twister_args = build_args
        else:
            build_args = ["CONFIG_COMPILER_RT_RTLIB=y"]
            if self.args.linker == "gnu":
                build_args.extend(["CONFIG_LLVM_USE_LD=y", f"GNULD_LINKER={self.args.linker_path}",
                                   "GNULD_LINKER_IS_BFD=OFF",
                                   f"EXTRA_LDFLAGS=--ld-path={self.args.linker_path}"])
            else:
                build_args.append("CONFIG_LLVM_USE_ELD=y")
                if self.args.linker_path:
                    build_args.append(f"EXTRA_LDFLAGS=--ld-path={self.eld}")
            if self.args.toolchain == "cpullvm":
                self.stage_cpullvm()
                build_args.append("CONFIG_PICOLIBC_USE_TOOLCHAIN=y")
            twister_args = [*build_args, "MBEDTLS_FATAL_WARNINGS=OFF"]
        debug_env = self.write_environment(sdk)
        if self.args.phase == "setup":
            return
        environment = self.run("bash", "-c", 'source "$1" >&2 && env -0', "bash", debug_env,
                               cwd=self.zephyr, env=self.env, capture=True)
        self.west_env = dict(os.fsdecode(entry).split("=", 1)
                             for entry in environment.split(b"\0") if entry)
        self.west_env.pop("ZEPHYR_TOOLCHAIN_VARIANT", None)
        twister = ["twister", "-W", "-p", self.args.board, "-T", self.args.scope,
                   "--quarantine-list", quarantine, "-M", "pass", "--inline-logs", "--timestamps",
                   "-j", "3", "-v", "--retry-failed", "2", "--retry-interval", "10",
                   f"-x=ZEPHYR_TOOLCHAIN_VARIANT={self.variant}",
                   *(f"-x={arg}" for arg in twister_args)]
        for scenario in self.args.scenario:
            twister.extend(["-s", scenario])
        if self.args.scenario:
            twister.append("--report-filtered")
        verify = [*twister, "--quarantine-verify", "--outdir",
                  self.workspace / "twister-out-quarantine-verify"]
        if self.args.phase == "quarantine":
            self.west(*verify)
            return
        if self.args.phase == "all" and not self.args.pr and not self.args.scenario:
            self.note("=== Verify quarantine (informational) ===")
            try:
                self.west(*verify)
            except subprocess.CalledProcessError:
                self.note("Quarantine verification reported a failure; continuing.")
        if self.args.phase in ("all", "hello"):
            self.boot_hello(build_args)
        if self.args.phase in ("all", "twister"):
            self.note("=== Run Twister ===")
            self.west(*twister, "--outdir", self.workspace / "twister-out")


def prepare_paths(args, lifetime):
    if args.qemu_dir:
        args.qemu_dir = args.qemu_dir.expanduser().resolve()
        if not args.qemu_dir.is_dir():
            raise ValueError(f"QEMU directory does not exist or is not a directory: {args.qemu_dir}")
    args.quarantine_list = args.quarantine_list.expanduser().resolve()
    if not args.quarantine_list.is_file() or not os.access(args.quarantine_list, os.R_OK):
        raise ValueError(f"quarantine list not readable: {args.quarantine_list}")
    for name in ("nightly_toolset", "pr_toolset", "cpullvm"):
        path = getattr(args, name)
        if path is None:
            continue
        path = path.expanduser().resolve()
        if name == "cpullvm" and path.is_dir():
            validate_cpullvm(path)
        elif not path.is_file() or not os.access(path, os.R_OK):
            raise ValueError(f"archive for --{name.replace('_', '-')} not readable: {path}")
        setattr(args, name, path)
    if args.linker_path:
        args.linker_path = args.linker_path.expanduser().resolve()
        if not args.linker_path.is_file() or not os.access(args.linker_path, os.X_OK):
            raise ValueError(f"linker is not an executable file: {args.linker_path}")
    elif args.linker == "eld" and not (args.nightly_toolset or args.pr_toolset) and args.phase != "toolchains":
        linker = shutil.which("ld.eld")
        if not linker:
            raise ValueError("ld.eld not found on PATH (or use --nightly-toolset or --pr-toolset)")
        args.eld_on_path = Path(linker).resolve()
    tools = ["git", "cmake", "ninja", "tar"]
    if args.phase == "toolchains":
        tools = ["bash", "tar", "wget", "xz"]
    elif args.phase != "setup":
        tools.append("bash")
    if args.toolchain == "cpullvm":
        if args.cpullvm is None:
            tools.append("wget")
        if args.cpullvm is None or args.cpullvm.is_file():
            tools.append("xz")
    for tool in tools:
        if not shutil.which(tool):
            raise ValueError(f"{tool} is required")
    args.setup_dir = args.setup_dir.expanduser()
    if args.setup_dir.is_symlink():
        raise ValueError(f"setup directory must not be a symlink: {args.setup_dir}")
    args.setup_dir.mkdir(mode=0o700, parents=True, exist_ok=True)
    if args.setup_dir.stat().st_uid != os.getuid():
        raise ValueError(f"setup directory must be owned by you: {args.setup_dir}")
    if args.toolchain_cache:
        args.toolchain_cache = args.toolchain_cache.expanduser().resolve()
        if not args.sdk_dir:
            args.sdk_dir = args.toolchain_cache / "sdk"
    if args.read_only_toolchain_cache:
        cache = args.read_only_toolchain_cache.expanduser().resolve()
        if not cache.is_dir() or not os.statvfs(cache).f_flag & os.ST_RDONLY:
            print(f"Toolchain cache is not on a read-only mount; using private downloads: {cache}", flush=True)
            cache = None
        args.read_only_toolchain_cache = cache
    if args.sdk_dir:
        args.sdk_dir = args.sdk_dir.expanduser().resolve()
        args.sdk_dir.mkdir(parents=True, exist_ok=True)
    setup_root = args.setup_dir.resolve()
    setup = setup_root / args.sha
    if args.keep_only_current_setup:
        lock = lifetime.enter_context((setup_root / ".retention.lock").open("a"))
        fcntl.flock(lock, fcntl.LOCK_EX)
        if setup.is_symlink() or (setup.exists() and not setup.is_dir()):
            raise ValueError(f"expected a Zephyr setup directory: {setup}")
        for old_setup in setup_root.iterdir():
            if (old_setup != setup and re.fullmatch(r"[0-9a-f]{40}", old_setup.name)
                    and not old_setup.is_symlink() and old_setup.is_dir()):
                print(f"Removing old Zephyr setup: {old_setup}", flush=True)
                make_directories_writable(old_setup)
                shutil.rmtree(old_setup)
    setup.mkdir(parents=True, exist_ok=True)
    runs = args.run_root.expanduser().resolve() if args.run_root else setup / "runs"
    runs.mkdir(parents=True, exist_ok=True)
    return setup, Path(tempfile.mkdtemp(prefix=f"{args.board}.", dir=runs))


def main():
    args = parse_args()
    try:
        with ExitStack() as lifetime:
            setup, workspace = prepare_paths(args, lifetime)
            print(f"Workspace: {workspace} (console log: {workspace / 'repro.log'})", flush=True)
            with (workspace / "repro.log").open("wb") as log:
                reproducer = Reproducer(args, setup, workspace, log)
                try:
                    reproducer.reproduce()
                except subprocess.CalledProcessError as error:
                    code = error.returncode if error.returncode > 0 else 128 - error.returncode
                    reproducer.note(f"error: exit {code}: {shlex.join(error.cmd)}")
                    return code
                except (OSError, ValueError) as error:
                    reproducer.note(f"error: {error}")
                    return 1
    except (OSError, ValueError) as error:
        print(f"error: {error}", file=sys.stderr)
        return 2
    except KeyboardInterrupt:
        return 130
    return 0


if __name__ == "__main__":
    sys.exit(main())
