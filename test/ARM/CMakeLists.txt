# Build plugins only for ARM
if("${ELD_TARGETS_TO_BUILD}" MATCHES "ARM")
  add_subdirectory(Plugin)
endif()
