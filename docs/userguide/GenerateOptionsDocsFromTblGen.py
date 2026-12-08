#!/usr/bin/env python3

import argparse
import sys
import json
import re
import os
import io


def escape_roff(text):
    text = text.replace("\\", r"\e").replace("-", r"\-").replace('"', r"\(dq")
    return re.sub(r"^([.'])", r"\\&\1", text, flags=re.MULTILINE)


class Option:
    """Option represents a command-line option"""

    def __init__(self, raw_info):
        self.name = raw_info["Name"]
        # Prefixes can be single-dash(-), double dash(--), ...
        self.prefixes = raw_info["Prefixes"]
        self.group = raw_info["Group"]["def"] if raw_info["Group"] else None
        self.help_text = raw_info["HelpText"]
        # Meta var name is used to represent the option value.
        # For example: -Map <map-file>; here '<map-file>' is the meta var name.
        self.meta_var_name = (
            raw_info["MetaVarName"] if raw_info["MetaVarName"] else "<value>"
        )
        # Separate argument example: -Map <out-file>
        self.has_separate_argument = "Separate" in raw_info["!superclasses"]
        # Joined argument example: -Map=<out-file>
        self.has_joined_argument = "Joined" in raw_info["!superclasses"]
        self.has_joined_or_separate_argument = "JoinedOrSeparate" in raw_info["!superclasses"]
        self.alias = raw_info["Alias"]["def"] if raw_info["Alias"] else None

        # List of options that are aliased to this canonical option.
        #
        # Aliases are only inserted for canonical options.
        # If there are two options -non_shared and -static, and -non_shared
        # is aliased to -static, then we say that -static is the
        # canonical option because it is not aliased to any other option --
        # other options (such as -non_shared) are aliased to canonical
        # options (such as -static)
        self.aliases = []

    @classmethod
    def is_option(cls, raw_info):
        return (
            isinstance(raw_info, dict)
            and "!superclasses" in raw_info
            and "Option" in raw_info["!superclasses"]
        )

    def is_canonical(self):
        """
        Canonical options are the ones which not aliased to any other option.
        Please note that other options may be aliased to canonical options.
        """
        return not self.alias

    def get_all_option_forms(self, man=False):
        """
        Return all forms of the options. An option may have several forms.
        For example: -Map <file>, --Map <file>, -Map=<file>, --Map=<file>, ...
        """
        option_forms = []
        for prefix in self.prefixes:
            form = "{prefix}{name}".format(prefix=prefix, name=self.name)
            meta_var = self.meta_var_name
            if man:
                form = r"\fB" + escape_roff(form) + r"\fR"
                meta_var = r"\fI" + escape_roff(meta_var) + r"\fR"
                if self.has_joined_or_separate_argument:
                    option_forms.extend([form + " " + meta_var, form + meta_var])
                    continue
            if self.has_separate_argument:
                form += " {}".format(meta_var)
            elif self.has_joined_argument:
                form += "{}".format(meta_var)
            option_forms.append(form)

        for alias in self.aliases:
            alias_option_forms = alias.get_all_option_forms(man=man)
            option_forms.extend(alias_option_forms)

        return option_forms

    def generate_docs(self, out, supplement=None):
        option_forms = self.get_all_option_forms()
        if not option_forms:
            return
        out.write(".. option:: " + ", ".join(option_forms))
        out.write("\n")
        if self.help_text:
            out.write("\n")
            out.write(Option.fixHelpTextFormatting(self.help_text))
            out.write("\n")
        if supplement:
            out.write("\n")
            # Indent every line of the supplement by 3 spaces so it sits
            # inside the .. option:: directive body.
            indented = "\n".join(
                "   " + line if line.strip() else line
                for line in supplement.splitlines()
            )
            out.write(indented)
            out.write("\n")

    @classmethod
    def fixHelpTextFormatting(self, help_text):
        """
        Modifies help text formatting to be as per restructureText expectations.
        One of the complication transformations it performs is transforming
        documentation such as:

        --trace=linker-script
        --trace=files
        --trace=LTO

        to:

        * --trace=linker-script
        * --trace=files
        * --trace=LTO

        This transformation is required to improve formatting in the sphinx
        documentation output.
        """
        if re.search(r"^[ \t]+-", help_text, re.MULTILINE):
            help_text = help_text.replace("\n", "\n\n", 1)
        help_text = re.sub(r"^[ \t]+-", r"* \g<0>", help_text, 0, re.MULTILINE)
        help_text = help_text.replace("\t", "")
        help_text = " " * 3 + help_text.replace("\n", "\n" + " " * 3)
        return help_text


class OptionGroup:
    def __init__(self, raw_info):
        if raw_info is None:
            self.name = ""
            self.help_text = ""
            self.options = []
            return
        self.name = raw_info["Name"]
        self.help_text = raw_info["HelpText"]
        self.options = []

    @classmethod
    def is_option_group(cls, raw_info) -> bool:
        return (
            isinstance(raw_info, dict)
            and "!superclasses" in raw_info
            and "OptionGroup" in raw_info["!superclasses"]
        )

    def generate_docs(self, out):
        group_line = self.help_text + "\n"
        out.write(group_line)
        out.write("^" * len(group_line) + "\n")


def create_groups(raw_options_info):
    """
    Read raw json-dump of documentation TableGen file and creates
    all the Group objects.
    """
    groups = {}
    groups[None] = OptionGroup(None)
    for key, raw_info in raw_options_info.items():
        if not OptionGroup.is_option_group(raw_info):
            continue
        groups[key] = OptionGroup(raw_info)
    return groups


def create_options(raw_options_info):
    """
    Read raw json-dump of documentation TableGen file and creates
    all the Option objects.
    """
    options = {}
    for key, raw_info in raw_options_info.items():
        if not Option.is_option(raw_info):
            continue
        options[key] = Option(raw_info)
    return options


def set_aliases(options):
    def find_canonical_option(option):
        if not option.alias:
            return option
        return find_canonical_option(options[option.alias])

    for key, option_info in options.items():
        if not option_info.alias:
            continue
        canonical_option = find_canonical_option(option_info)
        canonical_option.aliases.append(option_info)


def add_canonical_options_to_group(groups, options):
    """
    Adds all the canonical options to option groups.
    """
    for key, option_info in options.items():
        if not option_info.is_canonical():
            continue
        group_info = groups[option_info.group]
        group_info.options.append(option_info)


def get_refined_options_info(raw_options_info, skip_options=()):
    """
    Reads raw json dump of options and creates a refined easy-to-use
    Option and OptionGroup objects.
    """
    groups = create_groups(raw_options_info)
    options = create_options(raw_options_info)
    set_aliases(options)
    options = {key: option for key, option in options.items() if key not in skip_options}
    add_canonical_options_to_group(groups, options)
    return groups


def generate_docs(groups, out, supplements):
    """Generate command-line options documentation"""
    if supplements is None:
        supplements = {}
    # Generated option content is authored as reStructuredText directives.
    # Wrap it in an eval-rst block so MyST-parsed .md pages render it correctly.
    out.write("```{eval-rst}\n")
    for key, group_info in groups.items():
        if not group_info.options or key is None:
            continue
        group_info.generate_docs(out)
        for option_info in group_info.options:
            supplement = supplements.get(option_info.name)
            option_info.generate_docs(out, supplement)
            out.write("\n")
        out.write("\n\n")
    out.write("```\n")


def generate_man_docs(groups, out, target=None):
    """Generate roff option groups, optionally qualified by target."""
    for key, group in groups.items():
        if not group.options or key is None:
            continue
        heading = group.help_text
        if target:
            heading = target + ": " + heading
        out.write('.SS "' + escape_roff(heading) + '"\n')
        for option in group.options:
            forms = option.get_all_option_forms(man=True)
            if not forms:
                continue
            out.write(".TP\n" + ", ".join(forms) + "\n")
            if option.help_text:
                for index, line in enumerate(option.help_text.splitlines()):
                    if not line.strip():
                        out.write(".sp\n")
                        continue
                    if index:
                        out.write(".br\n")
                    out.write(escape_roff(line.strip()) + "\n")


def generate_man_page(groups, raw_options_info, args, skip_options_groups, parser):
    """Generate common and target options and apply the optional man-page template."""
    man_out = io.StringIO()
    groups = dict(
        sorted(groups.items(), key=lambda item: item[0] == "grp_compatorignoredopts")
    )
    generate_man_docs(groups, man_out)
    seen_options = set(raw_options_info)
    for target, filename in args.target_options:
        with open(filename) as target_file:
            raw_target_info = json.load(target_file)
        target_groups = get_refined_options_info(raw_target_info, seen_options)
        if skip_options_groups:
            remove_groups(target_groups, skip_options_groups)
        generate_man_docs(target_groups, man_out, target)
        seen_options.update(raw_target_info)
    man_content = man_out.getvalue()
    if args.template:
        with open(args.template) as template_file:
            template = template_file.read()
        if template.count("@OPTIONS@") != 1:
            parser.error("man-page template must contain exactly one @OPTIONS@")
        man_content = template.replace("@OPTIONS@", man_content.rstrip("\n"))
    return man_content


def create_argparser():
    parser = argparse.ArgumentParser(
        prog="GenerateOptionsDocsFromTblGen",
        description=(
            "Utility script for generating Sphinx or man-page "
            "documentation for command-line options from JSON-dump of "
            "command-line options TableGen file."
        ),
    )

    parser.add_argument(
        "options_json_dump",
        metavar="json-dump-file",
        help="JSON dump file of the command-line options TableGen file",
    )

    parser.add_argument("-o", "--output", help="output file")
    parser.add_argument(
        "--format", choices=("sphinx", "man"), default="sphinx",
        help="output format (default: sphinx)",
    )
    parser.add_argument(
        "--template", metavar="file",
        help="man-page template containing one @OPTIONS@ placeholder",
    )
    parser.add_argument(
        "--target-options", nargs=2, action="append", default=[],
        metavar=("target", "json-dump-file"),
        help="append target-specific man-page options, excluding previously documented records",
    )
    parser.add_argument(
        "-s",
        "--skip",
        help="Options present in the specified json dump file are skipped / not documented",
    )
    parser.add_argument(
        "-S",
        "--supplement",
        metavar="dir",
        help=(
            "Directory containing supplemental RST documentation for options. "
            "Each file must be named <option-name>.rst.in (without any prefix); "
            "its contents are appended after the auto-generated HelpText."
        ),
    )

    return parser

def remove_groups(groups, skip_options_groups):
    for key, group_info  in skip_options_groups.items():
        if key in groups:
            del groups[key]

if __name__ == "__main__":
    out = sys.stdout
    parser = create_argparser()
    args = parser.parse_args()
    if args.format != "man" and (args.template or args.target_options):
        parser.error("--template and --target-options require --format man")
    if args.format == "man" and args.supplement:
        parser.error("--supplement is only supported for Sphinx output")
    skip_options_groups = None
    if args.skip:
        with open(args.skip) as skip_options_json_dump_file:
            raw_skip_options_info = json.load(skip_options_json_dump_file)
            skip_options_groups = get_refined_options_info(raw_skip_options_info)

    supplements = {}
    if args.supplement:
        supplement_dir = args.supplement
        for filename in os.listdir(supplement_dir):
            if not filename.endswith(".rst.in"):
                continue
            option_name = filename[: -len(".rst.in")]
            filepath = os.path.join(supplement_dir, filename)
            with open(filepath) as f:
                supplements[option_name] = f.read()

    with open(args.options_json_dump) as options_json_dump_file:
        raw_options_info = json.load(options_json_dump_file)
        groups = get_refined_options_info(raw_options_info)
        if skip_options_groups:
            remove_groups(groups, skip_options_groups)
    man_content = None
    if args.format == "man":
        man_content = generate_man_page(
            groups, raw_options_info, args, skip_options_groups, parser
        )
    # If output option is not specified then write to the standard output
    # stream.
    out = sys.stdout
    if args.output:
        out = open(args.output, "w")
    if args.format == "man":
        out.write(man_content)
    else:
        generate_docs(groups, out, supplements)
    if args.output:
        out.close()
