# Symbol ordering plugin

`SymbolOrderingPlugin` registers the command-line option
`--symbol-ordering-file=<path>` and orders the input sections containing the
listed symbols before section merging. It uses only the public linker plugin
API; no built-in linker option is required.

## Usage

Build the `SymbolOrderingPlugin` target, then load its configuration:

```sh
ld.eld input.o -L/path/to/plugin/libraries \
  --plugin-config /path/to/SymbolOrderingPlugin.yaml \
  --symbol-ordering-file=order.txt -o output.elf
```

The plugin library is installed alongside ELD's other libraries, and its YAML
configuration is installed under `etc/ELD/Plugins`. It is not loaded
automatically. A deployment can put the configuration under
`etc/ELD/Plugins/Default` to load it by default instead of passing
`--plugin-config`. Without `--symbol-ordering-file`, the plugin leaves section
order unchanged.

The plugin option accepts the `=<path>` form, including quoted paths containing
spaces. When the option appears more than once, the last file is used. Files
are located through the plugin configuration search API, including mapping-file
support, and included in linker reproducers.

## Ordering file

List one exact symbol name per line, in the desired order:

```text
# Put frequently executed functions first.
hot_function
another_hot_function
hot_data
```

Blank lines, leading/trailing whitespace, and `#` comments are ignored.
Duplicate names use their first occurrence. Both global and local symbols are
supported; names are not demangled or interpreted as patterns. Unmatched names
are ignored and do not cause archive extraction or prevent garbage collection.

Ordering moves whole input sections, not individual symbols within a section.
Use `-ffunction-sections` and `-fdata-sections` to allow independent ordering.
When multiple listed symbols occupy the same section, its earliest listed
symbol determines the section's position. Sections containing unlisted symbols
retain their relative order after the listed sections.

Linker-script output-section placement and rule boundaries remain in effect:
the ordering file only changes input-section order within each matching rule.
Explicit script sorting such as `SORT_BY_NAME` can override that order.

With LTO, ordering applies to the sections and symbol names that survive code
generation. Enable separate code-generation sections with
`--flto-options=codegen=-function-sections` and
`--flto-options=codegen=-data-sections` when independent ordering is needed.

## Build and test

The plugin builds automatically as part of ELD. It also supports the standalone
plugin build described in `../README.md`; select
`-DELD_PLUGINS=SymbolOrderingPlugin` to build only this plugin. Enable
`BUILD_TESTING` and `ELD_ENABLE_LIT_TESTS` for its standalone lit tests.
