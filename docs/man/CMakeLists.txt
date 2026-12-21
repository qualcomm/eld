find_package(Python3 QUIET COMPONENTS Interpreter)
if(NOT Python3_Interpreter_FOUND)
  set(Python3_EXECUTABLE python3)
endif()

set(TABLEGEN_OUTPUT)
foreach(target Gnu ARM Hexagon RISCV x86_64)
  set(LLVM_TARGET_DEFINITIONS
      "${ELD_SOURCE_DIR}/include/eld/Driver/${target}LinkerOptions.td")
  llvm_tablegen(${target}.json -dump-json
               EXTRA_INCLUDES "${ELD_SOURCE_DIR}/include/eld/Driver")
endforeach()

set(ELD_OPTIONS_DOCS_GENERATOR
    "${ELD_SOURCE_DIR}/docs/userguide/GenerateOptionsDocsFromTblGen.py")
add_custom_command(
  OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/ld.eld.1"
  COMMAND
    "${Python3_EXECUTABLE}" "${ELD_OPTIONS_DOCS_GENERATOR}"
    "${CMAKE_CURRENT_BINARY_DIR}/Gnu.json" --format man
    --template "${CMAKE_CURRENT_SOURCE_DIR}/ld.eld.1.in"
    --target-options ARM/AArch64 "${CMAKE_CURRENT_BINARY_DIR}/ARM.json"
    --target-options Hexagon "${CMAKE_CURRENT_BINARY_DIR}/Hexagon.json"
    --target-options RISC-V "${CMAKE_CURRENT_BINARY_DIR}/RISCV.json"
    --target-options x86-64 "${CMAKE_CURRENT_BINARY_DIR}/x86_64.json"
    -o "${CMAKE_CURRENT_BINARY_DIR}/ld.eld.1"
  DEPENDS ${TABLEGEN_OUTPUT} "${ELD_OPTIONS_DOCS_GENERATOR}"
          "${CMAKE_CURRENT_SOURCE_DIR}/ld.eld.1.in"
  COMMENT "Generating ld.eld man page"
  VERBATIM)

add_custom_target(eld-man DEPENDS "${CMAKE_CURRENT_BINARY_DIR}/ld.eld.1")
