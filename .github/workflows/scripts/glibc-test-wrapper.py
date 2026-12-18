#!/usr/bin/python3
"""Run glibc tests under qemu-user without loading their DSOs into the
emulator's own process, so the test's dynamic linker (built against the
target glibc, not the host's) resolves its own libraries.

Generalized from glibc's contrib/arm-test-wrapper.py / aarch64-test-wrapper.py
pattern so the same script works for every QEMU user-mode target. Target
specifics come from environment variables, set by the matrix entry in
glibc-tests.yml:
  QEMU_BIN:     absolute path, or a name resolved via PATH, of the
                qemu-<arch> user-mode binary (e.g. "qemu-arm").
  QEMU_SYSROOT: path to the target sysroot passed to QEMU via "-L".
  ELF_EMACHINE: 4 lowercase hex digits for the target's little-endian
                Elf32_Half e_machine value (e.g. "2800" for EM_ARM, "b700"
                for EM_AARCH64, "f300" for EM_RISCV, "3e00" for EM_X86_64).
                Used to tell target binaries (run through QEMU) apart from
                host build-time helper binaries (run natively).
"""
import os
import shutil
import sys


def command(args, environ):
    environ = dict(environ)
    qemu = environ.pop("QEMU_BIN")
    sysroot = environ.pop("QEMU_SYSROOT")
    emachine = bytes.fromhex(environ.pop("ELF_EMACHINE"))
    if args and args[0] == "env":
        args = args[1:]
        if args and args[0] == "-i":
            environ = {}
            args = args[1:]
    while args and "=" in args[0] and not args[0].startswith("/"):
        name, value = args[0].split("=", 1)
        environ[name] = value
        args = args[1:]
    argv = [qemu, "-L", sysroot]
    for name in list(environ):
        if name.startswith("LD_"):
            value = environ.pop(name)
            if name == "LD_DEBUG":
                value = value.replace(",", ":")
            if "," in value:
                raise ValueError(f"QEMU cannot represent commas in {name}")
            argv.extend(["-E", f"{name}={value}"])
    program = shutil.which(args[0], path=environ.get("PATH", os.defpath))
    if program:
        with open(program, "rb") as executable:
            header = executable.read(20)
        if header[:4] != b"\x7fELF" or header[18:20] != emachine:
            return [program] + args[1:], environ
    return argv + args, environ


if __name__ == "__main__":
    if sys.argv[1:] == ["--self-test"]:
        base_env = {
            "QEMU_BIN": "/usr/bin/qemu-arm",
            "QEMU_SYSROOT": "/sysroot",
            "ELF_EMACHINE": "2800",
        }
        argv, env = command(
            ["env", "LD_AUDIT=t.so", "X=last", "/test", "a=b"],
            {**base_env, "X": "first"},
        )
        assert argv[-4:] == ["-E", "LD_AUDIT=t.so", "/test", "a=b"]
        assert env == {"X": "last"}
        argv, env = command(
            ["env", "-i", "LD_DEBUG=libs,files", "/test"],
            {**base_env, "X": "first"},
        )
        assert env == {} and argv[-3:] == ["-E", "LD_DEBUG=libs:files", "/test"]
        argv, env = command(["env", "LD_PRELOAD=t.so", "cp", "a", "b"], dict(base_env))
        assert argv[0].endswith("/cp") and argv[1:] == ["a", "b"]
        assert "LD_PRELOAD" not in env

        # QEMU_BIN is set from a bare command name in the real workflow
        # (e.g. "qemu-arm", not "/usr/bin/qemu-arm"). command() alone
        # can't catch an execve-vs-execvpe regression here, since it never
        # calls exec; only a real subprocess run through __main__ does.
        import subprocess

        bare_name_env = dict(os.environ)
        bare_name_env.update(
            QEMU_BIN="true",  # bare name: must be resolved via $PATH
            QEMU_SYSROOT="/sysroot",
            ELF_EMACHINE="2800",
        )
        result = subprocess.run(
            [sys.executable, __file__, "/nonexistent-elf-binary"],
            env=bare_name_env,
        )
        assert result.returncode == 0, (
            "exec with a bare QEMU_BIN name failed (returncode="
            f"{result.returncode}); did execve replace execvpe?"
        )
        print("glibc test wrapper self-test: PASS")
    else:
        argv, env = command(sys.argv[1:], os.environ)
        # execvpe (not execve): QEMU_BIN is a bare command name (e.g.
        # "qemu-arm"), not an absolute path, and execve never searches
        # $PATH. execvpe only searches $PATH when argv[0] has no "/", so
        # this is still correct for the already-absolute-path branch above.
        os.execvpe(argv[0], argv, env)
