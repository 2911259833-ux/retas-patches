/* Compiled for the same MSVC x86 unwind ABI as rcwCmn.dll. Host exceptions
   propagate to Stylos' normal save/open error handlers after cleanup. */
typedef void(__thiscall* Destructor)(void*);
// Convert native C++ archive/allocation errors to a failed snapshot. Leave
// unrelated exceptions on the host's usual exception path.
int try_native(void (*body)(void*), void* context) {
  __try {
    body(context);
    return 1;
  } __except (_exception_code() == 0xe06d7363u ? 1 : 0) {
    return 0;
  }
}
void guarded_call(void (*body)(void*), void (*cleanup)(void*), void* context) {
  __try {
    body(context);
  } __finally {
    cleanup(context);
  }
}
void guarded_archive(void* archive, Destructor destroy, void (*body)(void*),
                     void* context) {
  __try {
    body(context);
  } __finally {
    destroy(archive);
  }
}
