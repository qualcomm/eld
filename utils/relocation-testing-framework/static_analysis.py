#"===------------------------------------------------------------------------===
# Part of the eld Project, under the BSD License
# See https://github.com/qualcomm/eld/LICENSE.txt for license information.
# SPDX-License-Identifier: BSD-3-Clause
#"===------------------------------------------------------------------------===

"""Static relocation testing."""

from pathlib import Path
import re
import sys

import run_analysis


def run(arch_name, arch_info, output_dir):
    success = True

    # Existing ABS32 value validation.
    if arch_name == "arm":
        reloc = next(
            (reloc for reloc in arch_info["relocs"]
             if reloc.get("name") == "R_ARM_ABS32"),
            None,
        )

        if reloc is None:
            print("R_ARM_ABS32 is not configured for ARM",
                  file=sys.stderr)
            return False

        try:
            success = validate_arm_abs32(
                arch_name, arch_info, reloc, output_dir
            )
        except Exception as exc:
            print(f"R_ARM_ABS32 static analysis: FAIL: {exc}",
                  file=sys.stderr)
            success = False

    # Generic disassembly validation.
    for reloc in arch_info["relocs"]:
        for case in reloc.get("cases", []):
            if case.get("disassembly") is None:
                continue

            try:
                passed = validate_static_disassembly(
                    arch_name, arch_info, reloc, case, output_dir
                )
                success = passed and success
            except Exception as exc:
                print(f"{reloc['name']} ({case['name']}): "
                      f"FAIL: {exc}", file=sys.stderr)
                success = False

    return success


def validate_arm_abs32(arch_name, arch_info, reloc, output_dir):
    """Validate the happy-path R_ARM_ABS32 relocation result."""

    config = arch_info["config"]
    reloc_dir = Path(output_dir) / "static" / reloc["name"]
    reloc_dir.mkdir(parents=True, exist_ok=True)

    source_path = reloc_dir / "main.s"
    case = next(case for case in reloc["cases"]
                if case["name"] == "default")
    usage = run_analysis.render(
        case["static_usage"],
        {"var": "v"},
    )
    source = run_analysis.render(
        run_analysis.load_template(arch_name, "address-static.s.in"),
        {"usage": usage},
    )
    source_path.write_text(source)

    primary_obj = source_path.with_suffix(".o")

    result = run_analysis.run_command(
        config["compiler"] + [
            "-c",
            str(source_path),
            "-o",
            str(primary_obj),
        ],
        reloc_dir,
    )
    run_analysis.append_log(reloc_dir / "assemble.log", result)

    if result.returncode != 0:
        print(f"{reloc['name']}: ASM FAIL", file=sys.stderr)
        return False

    reloc_offset = find_relocation_offset(
        primary_obj, reloc["name"], config, reloc_dir
    )

    _, input_text_offset = find_section_info(
        primary_obj, ".text", config, reloc_dir
    )

    # R_ARM_ABS32 uses the word at the relocation location as the implicit
    # addend A.
    addend = read_word(
        primary_obj,
        input_text_offset + reloc_offset,
        arch_info["bits"],
        arch_info["endianness"],
    )

    executable = reloc_dir / "a.out"

    result = run_analysis.run_command(
        config["linker"] + [
            str(primary_obj),
            "-o",
            str(executable),
        ],
        reloc_dir,
    )
    run_analysis.append_log(reloc_dir / "link.log", result)

    if result.returncode != 0:
        print(f"{reloc['name']}: LINK FAIL", file=sys.stderr)
        return False

    symbol_value = find_symbol_value(
        executable, "v", config, reloc_dir
    )

    reloc_site = find_symbol_value(
        executable, "reloc_site", config, reloc_dir
    )

    output_text_addr, output_text_offset = find_section_info(
        executable, ".text", config, reloc_dir
    )

    relocated_file_offset = (
        output_text_offset + (reloc_site - output_text_addr)
    )

    actual = read_word(
        executable,
        relocated_file_offset,
        arch_info["bits"],
        arch_info["endianness"],
    )

    mask = (1 << arch_info["bits"]) - 1
    expected = (symbol_value + addend) & mask

    passed = actual == expected

    report = "\n".join([
        f"# {reloc['name']} static analysis",
        "",
        f"- Relocation offset: `0x{reloc_offset:x}`",
        f"- Relocation site: `0x{reloc_site:08x}`",
        f"- Symbol S: `0x{symbol_value:08x}`",
        f"- Addend A: `0x{addend:08x}`",
        f"- Expected S + A: `0x{expected:08x}`",
        f"- Actual relocated value: `0x{actual:08x}`",
        f"- Result: {'PASS' if passed else 'FAIL'}",
        "",
    ])

    (reloc_dir / "report.md").write_text(report)
    print(report)

    return passed


def run_readelf(config, args, path, log_dir):
    result = run_analysis.run_command(
        config["readelf"] + args + [str(path)],
        log_dir,
    )
    run_analysis.append_log(log_dir / "readelf.log", result)

    if result.returncode != 0:
        raise RuntimeError(f"llvm-readelf failed for {path}")

    return result.stdout


def find_relocation_offset(obj, reloc_name, config, log_dir):
    output = run_readelf(config, ["-rW"], obj, log_dir)

    for line in output.splitlines():
        if reloc_name not in line:
            continue

        fields = line.split()
        if fields:
            return int(fields[0], 16)

    raise RuntimeError(
        f"{reloc_name} relocation not found in {obj}"
    )


def find_section_info(path, section_name, config, log_dir):
    output = run_readelf(config, ["-SW"], path, log_dir)

    pattern = re.compile(
        r"^\s*\[\s*\d+\]\s+"
        + re.escape(section_name)
        + r"\s+\S+\s+([0-9A-Fa-f]+)\s+([0-9A-Fa-f]+)\s+"
    )

    for line in output.splitlines():
        match = pattern.match(line)
        if match:
            return int(match.group(1), 16), int(match.group(2), 16)

    raise RuntimeError(
        f"section {section_name} not found in {path}"
    )


def find_symbol_value(path, symbol_name, config, log_dir):
    output = run_readelf(config, ["-sW"], path, log_dir)

    for line in output.splitlines():
        fields = line.split()

        if len(fields) < 8:
            continue

        if fields[-1] != symbol_name:
            continue

        if not fields[0].endswith(":"):
            continue

        return int(fields[1], 16)

    raise RuntimeError(
        f"symbol {symbol_name} not found in {path}"
    )


def read_word(path, file_offset, bits, endianness):
    size = bits // 8

    with Path(path).open("rb") as file:
        file.seek(file_offset)
        data = file.read(size)

    if len(data) != size:
        raise RuntimeError(
            f"could not read {size} bytes at file offset 0x{file_offset:x} "
            f"from {path}"
        )

    return int.from_bytes(data, byteorder=endianness)


def validate_disassembly(executable, reloc_site, pattern, config, log_dir):
    """Validate the disassembly at a relocation site."""
    if pattern is None:
        return True

    result = run_analysis.run_command(
        config["objdump"] + [
            "-d",
            "--no-show-raw-insn",
            str(executable),
        ],
        log_dir,
    )

    run_analysis.append_log(
        log_dir / "objdump.log", result
    )

    if result.returncode != 0:
        raise RuntimeError(
            f"llvm-objdump failed for {executable}"
        )

    for line in result.stdout.splitlines():
        match = re.match(
            r"^\s*([0-9a-fA-F]+):\s*(.+)$", line
        )

        if not match:
            continue

        if int(match.group(1), 16) != reloc_site:
            continue

        instruction = match.group(2).strip()
        passed = re.match(pattern, instruction) is not None

        report = "\n".join([
            "# Static disassembly validation",
            "",
            f"- Relocation site: `0x{reloc_site:x}`",
            f"- Expected disassembly: `{pattern}`",
            f"- Actual disassembly: `{instruction}`",
            f"- Result: {'PASS' if passed else 'FAIL'}",
            "",
        ])

        (log_dir / "report.md").write_text(report)
        print(report)

        return passed

    raise RuntimeError(
        f"No instruction found at relocation site "
        f"0x{reloc_site:x}"
    )


def validate_static_disassembly(
        arch_name, arch_info, reloc, case, output_dir):
    """Build and validate a configured disassembly case."""
    config = arch_info["config"]

    reloc_dir = (
        Path(output_dir) / "static" /
        reloc["name"] / case["name"]
    )
    reloc_dir.mkdir(parents=True, exist_ok=True)

    source_path = reloc_dir / "main.s"
    usage = run_analysis.render(
        case["static_usage"],
        {"func": "target_func", "var": "v"},
    )

    source = run_analysis.render(
        run_analysis.load_template(
            arch_name, case["static_template"]
        ),
        {"usage": usage},
    )
    source_path.write_text(source)

    primary_obj = source_path.with_suffix(".o")

    result = run_analysis.run_command(
        config["compiler"] + [
            "-c", str(source_path),
            "-o", str(primary_obj),
        ],
        reloc_dir,
    )
    run_analysis.append_log(
        reloc_dir / "assemble.log", result
    )

    if result.returncode != 0:
        raise RuntimeError("assembly failed")

    reloc_offset = find_relocation_offset(
        primary_obj, reloc["name"], config, reloc_dir
    )

    input_site = find_symbol_value(
        primary_obj, "reloc_site", config, reloc_dir
    )

    if reloc_offset != input_site:
        raise RuntimeError(
            "relocation does not match reloc_site"
        )

    executable = reloc_dir / "a.out"

    result = run_analysis.run_command(
        config["linker"] + [
            str(primary_obj),
            "-o", str(executable),
        ],
        reloc_dir,
    )
    run_analysis.append_log(
        reloc_dir / "link.log", result
    )

    if result.returncode != 0:
        raise RuntimeError("linking failed")

    reloc_site = find_symbol_value(
        executable, "reloc_site", config, reloc_dir
    )

    print(f"\n# {reloc['name']} ({case['name']}) "
          "static disassembly")

    return validate_disassembly(
        executable,
        reloc_site,
        case["disassembly"],
        config,
        reloc_dir,
    )
