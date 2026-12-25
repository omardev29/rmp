// ===========================================================================
// What the framework uses of rres, compiled once: rres.h, which keeps the pack's
// password and adds up its checksum, and the two ciphers of a pack, tiny-AES and
// monocypher -- the last for the saves and for the key a password makes, too.
//
// Not rres-raylib.h. It is the half that reads a pack with raylib, and pack.cpp is
// ours. Nothing called it, and it asks raylib for its QOI reader and its sounds,
// which a game may well not have.
//
// The ciphers are C, and compile clean as C++ (both clang and gcc, checked): as C++, because
// tiny-AES's header does not say extern "C", and pack.cpp reads it as C++.
// ===========================================================================

#define RRES_IMPLEMENTATION
#include "rres.h"

#include "external/aes.c"
#include "external/monocypher.c"
