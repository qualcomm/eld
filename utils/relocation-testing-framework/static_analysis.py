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
    has_abs32 = False

    for reloc in arch_info["relocs"]:
        error = run_analysis.check_reloc_description(reloc)
        if error:
            print(f"{reloc.get('name', '<unnamed>')} static analysis: "
                  f"FAIL: {error}", file=sys.stderr)
            success = False
            continue

        for case in reloc["cases"]:
            check_abs32 = (
                arch_name == "arm"
                and reloc["name"] == "R_ARM_ABS32"
                and case["name"] == "default"
            )

            has_abs32 = has_abs32 or check_abs32

            check_disassembly = (
                case.get("disassembly") is not None
                or case.get("static_only", False)
            )

            if not check_abs32 and not check_disassembly:
                continue

            try:
                required = ["static_template", "static_usage"]
                if check_disassembly:
                    required.append("disassembly")

                for key in required:
                    value = case.get(key)
                    if not isinstance(value, str) or not value.strip():
                        raise ValueError(
                            f"static validation requires a non-empty {key!r}"
                        )

                reloc_dir = (
                    Path(output_dir) / "static" / reloc["name"]
                )
                if not check_abs32:
                    reloc_dir /= case["name"]

                primary_obj, executable, reloc_offset, reloc_site = (
                    build_static_case(
                        arch_name, arch_info, reloc, case, reloc_dir
                    )
                )

                if check_abs32:
                    passed = validate_arm_abs32(
                        arch_info, reloc, primary_obj, executable,
                        reloc_offset, reloc_site, reloc_dir
                    )
                    success = passed and success

                if check_disassembly:
                    report_name = (
                        "disassembly-report.md" if check_abs32
                        else "report.md"
                    )
                    print(f"\n# {reloc['name']} ({case['name']}) "
                          "static disassembly")

                    passed = validate_disassembly(
                        executable, reloc_site, case["disassembly"],
                        arch_info["config"], reloc_dir, report_name
                    )
                    success = passed and success

            except Exception as exc:
                print(f"{reloc['name']} ({case['name']}): "
                      f"FAIL: {exc}", file=sys.stderr)
                success = False

    if arch_name == "arm" and not has_abs32:
        print("R_ARM_ABS32 is not configured for ARM",
              file=sys.stderr)
        success = False

    return success


def validate_arm_abs32(
        arch_info, reloc, primary_obj, executable,
        reloc_offset, reloc_site, reloc_dir):
    """Validate ABS32 using an existing object and executable."""
    config = arch_info["config"]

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

    symbol_value = find_symbol_value(
        executable, "v", config, reloc_dir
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


def find_symbol_info(path, symbol_name, config, log_dir):
    output = run_readelf(config, ["-sW"], path, log_dir)

    for line in output.splitlines():
        fields = line.split()

        if len(fields) < 8:
            continue

        if fields[-1] != symbol_name:
            continue

        if not fields[0].endswith(":"):
            continue

        return int(fields[1], 16), fields[6]

    raise RuntimeError(
        f"symbol {symbol_name} not found in {path}"
    )


def find_symbol_value(path, symbol_name, config, log_dir):
    value, _ = find_symbol_info(path, symbol_name, config, log_dir)
    return value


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


def validate_disassembly(executable, reloc_site, pattern, config, log_dir,
                         report_name="report.md"):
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

        (log_dir / report_name).write_text(report)
        print(report)

        return passed

    raise RuntimeError(
        f"No instruction found at relocation site "
        f"0x{reloc_site:x}"
    )


def find_relocation_at_site(obj, reloc_name, symbol_name,
                            config, log_dir, relocation_field_offset=0):
    site_offset, section_index = find_symbol_info(
        obj, symbol_name, config, log_dir
    )

    if not section_index.isdigit():
        raise RuntimeError(
            f"{symbol_name} does not belong to an input section"
        )

    if (type(relocation_field_offset) is not int
            or relocation_field_offset < 0):
        raise ValueError(
            "relocation_field_offset must be a non-negative integer"
        )

    expected_offset = site_offset + relocation_field_offset

    sections = run_readelf(config, ["-SW"], obj, log_dir)
    relocation_sections = set()

    for line in sections.splitlines():
        match = re.match(r"^\s*\[\s*\d+\]\s+(.+)$", line)
        if not match:
            continue

        fields = match.group(1).split()
        if len(fields) < 9 or fields[1] not in ("REL", "RELA"):
            continue

        # sh_info identifies the section to which relocations apply.
        if fields[-2] == section_index:
            relocation_sections.add(
                (fields[0], int(fields[3], 16))
            )

    output = run_readelf(config, ["-rW"], obj, log_dir)
    matching_section = False

    for line in output.splitlines():
        match = re.match(
            r"^\s*Relocation section '([^']+)' "
            r"at offset (0x[0-9a-fA-F]+)", line
        )

        if match:
            matching_section = (
                match.group(1), int(match.group(2), 16)
            ) in relocation_sections
            continue

        if not matching_section:
            continue

        fields = line.split()
        if len(fields) >= 3 and fields[2] == reloc_name:
            if int(fields[0], 16) == expected_offset:
                return expected_offset

    raise RuntimeError(
        f"{reloc_name} not found at {symbol_name} "
        f"(section {section_index}, offset 0x{expected_offset:x})"
    )


def build_static_case(
        arch_name, arch_info, reloc, case, reloc_dir):
    """Generate, assemble and link a static test case once."""
    config = arch_info["config"]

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

    reloc_offset = find_relocation_at_site(
        primary_obj, reloc["name"], "reloc_site", config, reloc_dir,
        case.get("relocation_field_offset", 0),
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

    return primary_obj, executable, reloc_offset, reloc_site
