#include "sample-string.h"

// Clones a 0-terminated C string, allocating memory using new.
const char *MyString::CloneCString(const char *ACString) {
  if (ACString == nullptr)
    return nullptr;

  const size_t len = strlen(ACString);
  auto const clone = new char[len + 1];
  memcpy(clone, ACString, len + 1);

  return clone;
}

// Sets the 0-terminated C string this MyString object
// represents.
void MyString::Set(const char *ACString) {
  // Makes sure this works when c_string == c_string_
  const char *const temp = MyString::CloneCString(ACString);
  delete[] CString;
  CString = temp;
}
