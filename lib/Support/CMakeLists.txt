llvm_add_library(
  ELDSupport
  STATIC
  DynamicLibrary.cpp
  FileSystem.cpp
  INIReader.cpp
  InputTarReader.cpp
  MappingFile.cpp
  MemoryArea.cpp
  Memory.cpp
  OutputTarWriter.cpp
  Path.cpp
  RegisterTimer.cpp
  ReproduceTarReader.cpp
  StringUtils.cpp
  StringRefUtils.cpp
  Target.cpp
  TargetRegistry.cpp
  Utils.cpp
  LINK_COMPONENTS
  Demangle
  Support)

include(CheckELDFilesystem)
target_link_libraries(ELDSupport PRIVATE ELDConfig ELDDiagnostics
                                       ${ELD_FILESYSTEM_LIBRARIES})
