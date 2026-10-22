#ifndef GUMJS_REMAPPER_H
#define GUMJS_REMAPPER_H

#include <string>

void remap_lib(std::string lib_path);
void remap_lib_full(std::string const &full_path);
void remap_self_by_addr(void *addr);

#endif  // GUMJS_REMAPPER_H
