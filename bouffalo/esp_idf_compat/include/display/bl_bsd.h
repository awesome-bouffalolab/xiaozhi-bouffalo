#pragma once
#include <string.h>
// Picolibc strict C++ mode hides the BSD extension.
#ifndef bzero
#define bzero(dst, len) ((void)memset((dst), 0, (len)))
#endif
