option(USE_LLVM_UTILS_FROM_INSTALL "Use LLVM tools from installation" OFF)

set(ELD_TEST_TOOLS
    clang
    llvm-config
    count
    FileCheck
    not
    obj2yaml
    yaml2obj
    split-file
    llvm-addr2line
    llvm-ar
    llvm-as
    llvm-dis
    llvm-dwarfdump
    llvm-mc
    llvm-nm
    llvm-objcopy
    llvm-objdump
    llvm-profdata
    llvm-readelf
    llvm-readobj
    llvm-remarkutil
    llvm-size
    llvm-strings
    llvm-strip
    opt)

set(ELD_TEST_DEPENDS
    ld.eld
    ${ELD_DEPENDS}
    ELDUnitTests
    ELDExpectedUsage
    LSParserVerifier
    PluginUnitTests)

if(NOT ELD_USE_EXTERNAL_LLVM AND NOT USE_LLVM_UTILS_FROM_INSTALL)
  list(APPEND ELD_TEST_DEPENDS ${ELD_TEST_TOOLS})
else()
  foreach(tool IN LISTS ELD_TEST_TOOLS)
    unset(ELD_TEST_TOOL CACHE)
    unset(ELD_TEST_TOOL)
    find_program(ELD_TEST_TOOL NAMES ${tool} HINTS "${LLVM_TOOLS_BINARY_DIR}")
    if(NOT ELD_TEST_TOOL)
      message(WARNING "${tool} not found in ${LLVM_TOOLS_BINARY_DIR} or PATH, tests using it will fail")
    endif()
  endforeach()
  unset(ELD_TEST_TOOL CACHE)
endif()

add_custom_target(eld-test-deps DEPENDS ${ELD_TEST_DEPENDS})
set_target_properties(eld-test-deps PROPERTIES FOLDER "Linker Tests")
