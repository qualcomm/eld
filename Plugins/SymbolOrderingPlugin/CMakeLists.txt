set(SOURCES SymbolOrderingPlugin.cpp)

if(ELD_STANDALONE)
  eld_standalone_require_api(SymbolOrderingPlugin LinkerWrapper.h
    "sortInputSectionsForSectionMerging")
  eld_standalone_require_api(SymbolOrderingPlugin LinkerWrapper.h
    "registerCommandLineOption")
  eld_add_standalone_plugin(SymbolOrderingPlugin SOURCES ${SOURCES})
elseif(NOT CYGWIN AND LLVM_ENABLE_PIC)
  set(bsl ${BUILD_SHARED_LIBS})
  set(BUILD_SHARED_LIBS ON)
  add_llvm_library(SymbolOrderingPlugin ${ELD_PLUGIN_LIBRARY_ARGS}
    ${SOURCES} LINK_LIBS LW)
  set(BUILD_SHARED_LIBS ${bsl})
endif()

if(TARGET SymbolOrderingPlugin AND NOT ELD_STANDALONE AND ELD_INSTALL_PLUGINS)
  install(FILES SymbolOrderingPlugin.yaml DESTINATION etc/ELD/Plugins)
endif()

if(NOT ELD_STANDALONE)
  eld_register_plugin_tests(${CMAKE_CURRENT_SOURCE_DIR}/test SymbolOrderingPlugin)
elseif(BUILD_TESTING)
  eld_add_standalone_lit_test(
    NAME SymbolOrderingPlugin
    TARGET SymbolOrderingPlugin
    TEST_DIR "${CMAKE_CURRENT_SOURCE_DIR}/test")
endif()
