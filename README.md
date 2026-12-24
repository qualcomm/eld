# ELD: Embedded LD

ELD is an ELF linker designed to meet the needs of embedded software projects.
It aims to be a drop-in replacement for the GNU linker, with a smaller memory
footprint, faster link times and a customizable link behavior.

ELD supports targets Hexagon, ARM, AArch64 and RISCV
and is designed for easy addition of more backends.

ELD supports little-endian build hosts only. CMake configuration fails on a
big-endian host.

## Supported features
- Static linking
- Dynamic linking
- Partial linking
- LTO
- Same command-line options as GNU LD.
- Linker scripts. Linker script syntax is same as of GNU LD.
- Highly detailed linker map-files.

  Highly detailed map-files are essential to debug complex image layouts.
- Linker plugins

  Linker plugins allow a user to programmatically customize link
  behavior for advanced use-cases and complex image layouts.
- Reproduce functionality

  The reproduce functionality creates a tarball that can be used to reproduce the
  link without any other dependency.

## Getting Started and Building ELD

See [Getting Started](docs/DeveloperDocs/GettingStarted.md) for build instructions,
testing, and development tooling.

## ELD Build Status

Live status of testing workflows building with ELD

[![Getting latest build status...](https://raw.githubusercontent.com/qualcomm/eld/documentation/dash/dashboard.png)](https://qualcomm.github.io/eld/dash/dash.html)


## License

Licensed under [BSD 3-Clause License](LICENSE)
