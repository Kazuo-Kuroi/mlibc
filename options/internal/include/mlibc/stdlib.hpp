#pragma once

namespace mlibc {

// The number of names mktemp() and its relatives try before giving up.
constexpr int temporaryNameTries = 1024;

// Writes six random letters and digits.
void randomizeName(char *name);

int mkostemps(char *pattern, int suffixlen, int flags, int *fd);

} // namespace mlibc
