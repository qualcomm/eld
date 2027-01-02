set(SOURCES AdvancedLTO.cpp)

if(NOT ELD_STANDALONE AND NOT CYGWIN AND LLVM_ENABLE_PIC)
  set(SHARED_LIB_SOURCES ${SOURCES})

  set(bsl ${BUILD_SHARED_LIBS})
  set(BUILD_SHARED_LIBS ON)

  add_llvm_library(AdvancedLTO BUILDTREE_ONLY ${SHARED_LIB_SOURCES} LINK_LIBS LW
                   LINK_COMPONENTS Support)

  set(BUILD_SHARED_LIBS ${bsl})

  set(DEFAULT_PLUGIN_DIR "../etc/ELD/Plugins/Default")
  file(GENERATE
    OUTPUT "$<TARGET_FILE_DIR:ld.eld>/${DEFAULT_PLUGIN_DIR}/AdvancedLTO.yaml"
    INPUT "${CMAKE_CURRENT_SOURCE_DIR}/AdvancedLTO.yaml")

  if(ELD_INSTALL_PLUGINS)
    install(TARGETS AdvancedLTO
            COMPONENT ld.eld
            LIBRARY DESTINATION lib${LLVM_LIBDIR_SUFFIX}
            ARCHIVE DESTINATION lib${LLVM_LIBDIR_SUFFIX}
            RUNTIME DESTINATION "${ELD_TOOLS_INSTALL_DIR}")
    install(FILES AdvancedLTO.yaml
            COMPONENT ld.eld
            DESTINATION "${ELD_TOOLS_INSTALL_DIR}/${DEFAULT_PLUGIN_DIR}")
  endif()

  add_dependencies(ld.eld AdvancedLTO)

  eld_register_plugin_tests("${CMAKE_CURRENT_SOURCE_DIR}/test" AdvancedLTO)
endif()
