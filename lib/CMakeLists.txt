# HAS_WERROR_GLOBAL_CTORS and LLVM_HAS_NOGLOBAL_CTOR_MUTEX are cached by
# llvm/lib/Support/CMakeLists.txt. They are unset in an external LLVM build,
# which skips the check. Keep the flag in this directory so tools, plugins,
# and tests are not checked.
if(HAS_WERROR_GLOBAL_CTORS AND LLVM_HAS_NOGLOBAL_CTOR_MUTEX)
  set(ELD_LIB_WERROR_GLOBAL_CTORS ON)
  string(APPEND CMAKE_CXX_FLAGS " -Werror=global-constructors")
endif()

add_subdirectory(BranchIsland)
add_subdirectory(Config)
add_subdirectory(Core)
add_subdirectory(Diagnostics)
add_subdirectory(Fragment)
add_subdirectory(GarbageCollection)
add_subdirectory(Input)
add_subdirectory(LayoutMap)
add_subdirectory(LinkerWrapper)
add_subdirectory(ScriptParser)
add_subdirectory(Object)
add_subdirectory(Plugin)
add_subdirectory(Readers)
add_subdirectory(Script)
add_subdirectory(Support)
add_subdirectory(SymbolResolver)
add_subdirectory(Target)
add_subdirectory(Writers)

# Files that still have static initializers or destructors. Remove a file once
# it has none, so that it cannot regain them.
if(ELD_LIB_WERROR_GLOBAL_CTORS)
  set(_eld_global_ctor_target_directories
      ELDDiagnostics ELDFragment ELDInput ELDLayout ELDReaders ELDSupport
      ELDSymbolResolver)
  foreach(t ${ELD_TARGETS_TO_BUILD})
    list(APPEND _eld_global_ctor_target_directories ELD${t}LDBackend
                ELD${t}TargetInfo)
  endforeach()

  set_source_files_properties(
    Diagnostics/DiagnosticEngine.cpp
    Diagnostics/DiagnosticInfos.cpp
    Fragment/FragmentRef.cpp
    Input/Input.cpp
    Input/SearchDirs.cpp
    LayoutMap/LayoutInfo.cpp
    Readers/EhFrameSection.cpp
    Readers/Relocation.cpp
    Support/Memory.cpp
    Support/TargetRegistry.cpp
    SymbolResolver/LDSymbol.cpp
    SymbolResolver/ResolveInfo.cpp
    SymbolResolver/StaticResolver.cpp
    Target/AArch64/AArch64Relocator.cpp
    Target/AArch64/TargetInfo/AArch64TargetInfo.cpp
    Target/ARM/ARMRelocator.cpp
    Target/ARM/TargetInfo/ARMTargetInfo.cpp
    Target/Hexagon/TargetInfo/HexagonTargetInfo.cpp
    Target/RISCV/RISCVRelocationInfo.cpp
    Target/RISCV/RISCVRelocator.cpp
    Target/RISCV/TargetInfo/RISCVTargetInfo.cpp
    Target/Template/TargetInfo/TemplateTargetInfo.cpp
    Target/X86/TargetInfo/X86TargetInfo.cpp
    Target/X86/X86_32Relocator.cpp
    TARGET_DIRECTORY ${_eld_global_ctor_target_directories}
    PROPERTIES COMPILE_OPTIONS -Wno-global-constructors)
endif()
