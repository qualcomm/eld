option(ELD_INSTALL_PLUGINS "Install the plugins built as part of ELD" ON)
set(ELD_PLUGIN_LIBRARY_ARGS)
if(NOT ELD_INSTALL_PLUGINS)
  list(APPEND ELD_PLUGIN_LIBRARY_ARGS BUILDTREE_ONLY)
endif()

add_subdirectory(HelloWorldPlugin)
