#ifndef LATTICE_PLUGIN_API_H
#define LATTICE_PLUGIN_API_H

#include <stddef.h>
#include <stdint.h>

#define LATTICE_PLUGIN_ABI_VERSION 1u

typedef struct lattice_plugin_host_v1 lattice_plugin_host_v1;

typedef struct lattice_plugin_view_v1 {
  uint32_t struct_size;
  const char* id;
  uint32_t capabilities;
} lattice_plugin_view_v1;

typedef struct lattice_plugin_descriptor_v1 {
  uint32_t abi_version;
  uint32_t struct_size;
  const char* id;
  const char* name;
  uint32_t view_count;
  const lattice_plugin_view_v1* views;
  void* (*create)(const lattice_plugin_host_v1* host);
  void (*destroy)(void* instance);
} lattice_plugin_descriptor_v1;

typedef const lattice_plugin_descriptor_v1* (*lattice_plugin_query_v1_fn)(void);

#endif
