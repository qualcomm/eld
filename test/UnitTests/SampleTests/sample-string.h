#include <string.h>


// A simple string class.
class MyString {
 private:
   const char *CString;
   const MyString &operator=(const MyString &Rhs);

 public:
  // Clones a 0-terminated C string, allocating memory using new.
   static const char *CloneCString(const char *ACString);

   ////////////////////////////////////////////////////////////
   //
   // C'tors

   // The default c'tor constructs a NULL string.
   MyString() : CString(NULL) {}

   // Constructs a MyString by cloning a 0-terminated C string.
   explicit MyString(const char *ACString) : CString(NULL) { Set(ACString); }

   // Copy c'tor
   MyString(const MyString &String) : CString(NULL) { Set(String.CString); }

   ////////////////////////////////////////////////////////////
   //
   // D'tor.  MyString is intended to be a final class, so the d'tor
   // doesn't need to be virtual.
   ~MyString() { delete[] CString; }

   // Gets the 0-terminated C string this MyString object represents.
   const char *c_string() const { return CString; }

   size_t Length() const { return CString == NULL ? 0 : strlen(CString); }

   // Sets the 0-terminated C string this MyString object represents.
   void Set(const char *CString);
};
