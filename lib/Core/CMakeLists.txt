llvm_add_library(ELDCore STATIC ICF.cpp Linker.cpp LinkerScript.cpp Module.cpp)

target_link_libraries(ELDCore PRIVATE ELDInput ELDPluginOp ELDObject ELDScript)

# The static ELD libraries depend on each other in a cycle. CMake repeats the
# libraries of a cycle LINK_INTERFACE_MULTIPLICITY times on link lines, 2 by
# default, which isn't always enough for single-pass linkers such as GNU ld to
# resolve all symbols, for instance for the unit tests on ppc64el.
set_property(TARGET ELDCore PROPERTY LINK_INTERFACE_MULTIPLICITY 3)
