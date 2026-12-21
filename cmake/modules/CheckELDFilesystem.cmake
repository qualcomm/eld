include(CheckCXXSourceCompiles)

function(eld_check_filesystem)
  # Check the standard library rather than the compiler version: Clang can use
  # libstdc++, and older libstdc++ and libc++ need a separate filesystem library.
  set(CMAKE_TRY_COMPILE_TARGET_TYPE EXECUTABLE)
  set(CMAKE_REQUIRED_LIBRARIES "")
  set(filesystem_source [=[
    #include <filesystem>
    int main() { return std::filesystem::current_path().empty(); }
  ]=])

  check_cxx_source_compiles("${filesystem_source}" ELD_HAS_STD_FILESYSTEM)
  if(ELD_HAS_STD_FILESYSTEM)
    set(ELD_FILESYSTEM_LIBRARIES "" PARENT_SCOPE)
    return()
  endif()

  foreach(library IN ITEMS stdc++fs c++fs)
    string(REPLACE "++" "xx" library_id "${library}")
    string(TOUPPER "${library_id}" library_id)
    set(CMAKE_REQUIRED_LIBRARIES "${library}")
    check_cxx_source_compiles("${filesystem_source}"
                             ELD_HAS_FILESYSTEM_${library_id})
    if(ELD_HAS_FILESYSTEM_${library_id})
      set(ELD_FILESYSTEM_LIBRARIES "${library}" PARENT_SCOPE)
      return()
    endif()
  endforeach()

  message(FATAL_ERROR "ELD requires a working C++17 filesystem library")
endfunction()

eld_check_filesystem()
