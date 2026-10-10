#ifndef LATTICE_PLUGIN_API_H
#define LATTICE_PLUGIN_API_H

#include <stddef.h>
#include <stdint.h>

#define LATTICE_PLUGIN_ABI_VERSION 1u

typedef struct lattice_plugin_host_v1 lattice_plugin_host_v1;
typedef struct lattice_plugin_view_context_v1 lattice_plugin_view_context_v1;

typedef struct lattice_plugin_setting_v1 {
  uint32_t struct_size;
  const char* key;
  const char* value;
} lattice_plugin_setting_v1;

typedef struct lattice_plugin_output_v1 {
  uint32_t struct_size;
  uint32_t global_name;
  const char* name;
  uint32_t width;
  uint32_t height;
  int32_t scale;
} lattice_plugin_output_v1;

typedef struct lattice_plugin_surface_v1 {
  uint32_t struct_size;
  void* handle;
} lattice_plugin_surface_v1;

enum {
  LATTICE_PLUGIN_LAYER_BACKGROUND = 0,
  LATTICE_PLUGIN_LAYER_BOTTOM = 1,
  LATTICE_PLUGIN_LAYER_TOP = 2,
  LATTICE_PLUGIN_LAYER_OVERLAY = 3,
};

enum {
  LATTICE_PLUGIN_ANCHOR_TOP = 1u << 0,
  LATTICE_PLUGIN_ANCHOR_RIGHT = 1u << 1,
  LATTICE_PLUGIN_ANCHOR_BOTTOM = 1u << 2,
  LATTICE_PLUGIN_ANCHOR_LEFT = 1u << 3,
};

typedef struct lattice_plugin_surface_options_v1 {
  uint32_t struct_size;
  uint32_t layer;
  uint32_t anchors;
  int32_t exclusive_zone;
  uint32_t keyboard_interactivity;
  uint32_t width;
  uint32_t height;
} lattice_plugin_surface_options_v1;

typedef struct lattice_plugin_frame_v1 {
  uint32_t struct_size;
  uint64_t timestamp_ns;
  double audio_level;
  const double* spectrum;
  uint32_t spectrum_count;
  uint32_t spectrum_channels;
  const float* waveform;
  uint32_t waveform_frames;
} lattice_plugin_frame_v1;

enum {
  LATTICE_PLUGIN_RENDER_CLEAR_COLOR = 1u,
  LATTICE_PLUGIN_RENDER_RECTANGLE = 2u,
  LATTICE_PLUGIN_RENDER_TEXT = 3u,
  LATTICE_PLUGIN_RENDER_SPECTRUM_BARS = 4u,
  LATTICE_PLUGIN_RENDER_ELLIPSE = 5u,
};

typedef struct lattice_plugin_render_command_v1 {
  uint32_t struct_size;
  uint32_t type;
  uint32_t output_global;
  void* surface_handle;
  float color[4];
  float x;
  /* Text uses output pixel coordinates with y on the glyph baseline. */
  float y;
  float width;
  float height;
  const char* text;
  float font_size;
  /* Optional pixel-space clip rectangle for rectangle and text commands. */
  uint32_t clip_enabled;
  float clip_x;
  float clip_y;
  float clip_width;
  float clip_height;
  uint32_t bar_count;
  uint32_t bar_channel;
  float bar_gap;
  float corner_radius;
  const double* spectrum;
  uint32_t spectrum_count;
} lattice_plugin_render_command_v1;

typedef struct lattice_plugin_render_context_v1 {
  uint32_t struct_size;
  const lattice_plugin_host_v1* host;
  const lattice_plugin_frame_v1* frame;
  void* surface_handle;
  uint32_t output_global;
  void* user_data;
  int (*emit)(const struct lattice_plugin_render_context_v1* context,
              const lattice_plugin_render_command_v1* command);
} lattice_plugin_render_context_v1;

typedef void (*lattice_plugin_log_fn)(const lattice_plugin_host_v1* host,
                                      uint32_t level, const char* message);
typedef int (*lattice_plugin_create_surface_fn)(
    const lattice_plugin_host_v1* host, const char* plugin_id,
    const char* view_id, uint32_t output_global,
    const lattice_plugin_surface_options_v1* options,
    lattice_plugin_surface_v1* surface);
typedef void (*lattice_plugin_destroy_surface_fn)(
    const lattice_plugin_host_v1* host, lattice_plugin_surface_v1* surface);

struct lattice_plugin_host_v1 {
  uint32_t abi_version;
  uint32_t struct_size;
  void* user_data;
  lattice_plugin_log_fn log;
  uint32_t (*output_count)(const lattice_plugin_host_v1* host);
  int (*get_output)(const lattice_plugin_host_v1* host, uint32_t index,
                    lattice_plugin_output_v1* output);
  lattice_plugin_create_surface_fn create_surface;
  lattice_plugin_destroy_surface_fn destroy_surface;
};

typedef void* (*lattice_plugin_view_create_fn)(void* plugin_instance,
                                               const struct lattice_plugin_view_context_v1* context);
typedef void (*lattice_plugin_view_destroy_fn)(void* plugin_instance,
                                               void* view_instance);
typedef void (*lattice_plugin_view_update_fn)(
    void* plugin_instance, void* view_instance,
    const lattice_plugin_frame_v1* frame);
typedef int (*lattice_plugin_view_render_fn)(
    void* plugin_instance, void* view_instance,
    const lattice_plugin_render_context_v1* context);
typedef int (*lattice_plugin_configure_fn)(
    void* plugin_instance, const lattice_plugin_setting_v1* settings,
    uint32_t setting_count);
struct lattice_plugin_view_context_v1 {
  uint32_t struct_size;
  const lattice_plugin_host_v1* host;
  const char* plugin_id;
  const char* view_id;
  const lattice_plugin_surface_options_v1* surface_options;
};

typedef struct lattice_plugin_view_v1 {
  uint32_t struct_size;
  const char* id;
  uint32_t capabilities;
  lattice_plugin_surface_options_v1 surface_options;
  lattice_plugin_view_create_fn create;
  lattice_plugin_view_destroy_fn destroy;
  lattice_plugin_view_update_fn update;
  lattice_plugin_view_render_fn render;
} lattice_plugin_view_v1;

typedef struct lattice_plugin_descriptor_v1 {
  uint32_t abi_version;
  uint32_t struct_size;
  const char* id;
  const char* name;
  uint32_t view_count;
  const lattice_plugin_view_v1* views;
  void* (*create)(const lattice_plugin_host_v1* host);
  lattice_plugin_configure_fn configure;
  void (*destroy)(void* instance);
} lattice_plugin_descriptor_v1;

typedef const lattice_plugin_descriptor_v1* (*lattice_plugin_query_v1_fn)(void);

#endif
