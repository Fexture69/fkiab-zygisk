#ifndef GUMJS_MAPS_HIDE_H
#define GUMJS_MAPS_HIDE_H

// Overwrite all /proc/self/maps entries containing `needle` with spaces.
// Must be called after the module SO is loaded (postAppSpecialize).
void hide_from_maps(const char *needle);

// Remove our SO from the link_map so dl_iterate_phdr skips it.
void hide_from_link_map();

// Call both: hide from maps and link_map.
void hide_module(const char *needle);

#endif
