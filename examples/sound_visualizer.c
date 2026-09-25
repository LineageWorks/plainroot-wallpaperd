#include "../src/plugins/plugin_api.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

struct visualizer_state {
  char output_name[128];
  uint32_t bar_count;
  float gap;
  float corner_radius;
  float color[4];
  float x;
  float y;
  float width;
  float height;
  int centered;
};

struct visualizer_view {
  const lattice_plugin_host_v1* host;
  void* surface_handle;
  uint32_t output_global;
  uint32_t output_width;
  uint32_t output_height;
};

static double display_level(double value) {
  const double clamped = fmax(0.0, fmin(1.0, value));
  // Cava's useful low-energy bins can be several orders of magnitude below
  // the dominant frequency. Compress that range for visual display while
  // retaining the original analyzer values in the plugin frame.
  return pow(clamped, 0.25);
}

static float number_setting(const char* value, float fallback) {
  if (value == NULL || value[0] == '\0') return fallback;
  char* end = NULL;
  const float result = strtof(value, &end);
  return end != value && *end == '\0' && isfinite(result) ? result : fallback;
}

static void* create_instance(const lattice_plugin_host_v1* host) {
  (void)host;
  struct visualizer_state* state = calloc(1, sizeof(*state));
  if (state == NULL) return NULL;
  state->bar_count = 24;
  state->gap = 4.0F;
  state->corner_radius = 6.0F;
  state->color[0] = 0.25F;
  state->color[1] = 0.8F;
  state->color[2] = 1.0F;
  state->color[3] = 1.0F;
  state->x = -1.0F;
  state->y = -1.0F;
  state->width = 860.0F;
  state->height = 200.0F;
  state->centered = 1;
  return state;
}

static void destroy_instance(void* instance) { free(instance); }

static int configure_instance(void* instance,
                              const lattice_plugin_setting_v1* settings,
                              uint32_t count) {
  struct visualizer_state* state = instance;
  if (state == NULL) return 0;
  for (uint32_t i = 0; i < count; ++i) {
    const char* key = settings[i].key;
    const char* value = settings[i].value;
    if (key == NULL || value == NULL) return 0;
    if (strcmp(key, "output") == 0) {
      if (strlen(value) >= sizeof(state->output_name)) return 0;
      strcpy(state->output_name, value);
    } else if (strcmp(key, "bar_count") == 0) {
      const float number = number_setting(value, 0.0F);
      if (number < 1.0F || number > 512.0F) return 0;
      state->bar_count = (uint32_t)number;
    } else if (strcmp(key, "gap") == 0) {
      state->gap = number_setting(value, -1.0F);
      if (state->gap < 0.0F || state->gap > 256.0F) return 0;
    } else if (strcmp(key, "corner_radius") == 0) {
      state->corner_radius = number_setting(value, -1.0F);
      if (state->corner_radius < 0.0F || state->corner_radius > 256.0F) return 0;
    } else if (strcmp(key, "color_r") == 0) {
      state->color[0] = number_setting(value, -1.0F);
    } else if (strcmp(key, "color_g") == 0) {
      state->color[1] = number_setting(value, -1.0F);
    } else if (strcmp(key, "color_b") == 0) {
      state->color[2] = number_setting(value, -1.0F);
    } else if (strcmp(key, "color_a") == 0) {
      state->color[3] = number_setting(value, -1.0F);
    } else if (strcmp(key, "x") == 0) {
      state->x = number_setting(value, -1.0F);
      state->centered = 0;
    } else if (strcmp(key, "y") == 0) {
      state->y = number_setting(value, -1.0F);
      state->centered = 0;
    } else if (strcmp(key, "width") == 0) {
      state->width = number_setting(value, -1.0F);
    } else if (strcmp(key, "height") == 0) {
      state->height = number_setting(value, -1.0F);
    } else if (strcmp(key, "center") == 0) {
      state->centered = strcmp(value, "true") == 0 || strcmp(value, "1") == 0;
    }
  }
  for (size_t i = 0; i < 4; ++i)
    if (!isfinite(state->color[i]) || state->color[i] < 0.0F || state->color[i] > 1.0F)
      return 0;
  if (!isfinite(state->width) || state->width <= 0.0F ||
      !isfinite(state->height) || state->height <= 0.0F ||
      (state->centered == 0 &&
       (!isfinite(state->x) || !isfinite(state->y) || state->x < 0.0F ||
        state->y < 0.0F)))
    return 0;
  return 1;
}

static void* create_view(void* plugin_instance,
                         const lattice_plugin_view_context_v1* context) {
  struct visualizer_state* state = plugin_instance;
  if (state == NULL || context == NULL || context->host == NULL ||
      context->host->output_count == NULL || context->host->get_output == NULL ||
      context->host->create_surface == NULL)
    return NULL;
  struct visualizer_view* view = calloc(1, sizeof(*view));
  if (view == NULL) return NULL;
  view->host = context->host;
  lattice_plugin_output_v1 output = {sizeof(output), 0, NULL, 0, 0, 0};
  int found = 0;
  for (uint32_t i = 0; i < context->host->output_count(context->host); ++i) {
    if (!context->host->get_output(context->host, i, &output)) {
      free(view);
      return NULL;
    }
    if (state->output_name[0] == '\0' ||
        (output.name != NULL && strcmp(output.name, state->output_name) == 0)) {
      found = 1;
      break;
    }
  }
  if (!found) {
    free(view);
    return NULL;
  }
  lattice_plugin_surface_v1 surface = {sizeof(surface), NULL};
  if (!context->host->create_surface(context->host, context->plugin_id,
                                     context->view_id, output.global_name,
                                     context->surface_options, &surface)) {
    free(view);
    return NULL;
  }
  view->output_global = output.global_name;
  view->output_width = output.width;
  view->output_height = output.height;
  view->surface_handle = surface.handle;
  return view;
}

static void destroy_view(void* plugin_instance, void* view_instance) {
  (void)plugin_instance;
  struct visualizer_view* view = view_instance;
  if (view != NULL && view->host != NULL && view->surface_handle != NULL &&
      view->host->destroy_surface != NULL) {
    lattice_plugin_surface_v1 surface = {sizeof(surface), view->surface_handle};
    view->host->destroy_surface(view->host, &surface);
  }
  free(view);
}

static void update_view(void* plugin_instance, void* view_instance,
                        const lattice_plugin_frame_v1* frame) {
  (void)plugin_instance;
  (void)view_instance;
  (void)frame;
}

static int render_view(void* plugin_instance, void* view_instance,
                       const lattice_plugin_render_context_v1* context) {
  struct visualizer_state* state = plugin_instance;
  struct visualizer_view* view = view_instance;
  if (state == NULL || view == NULL || context == NULL || context->frame == NULL ||
      context->emit == NULL)
    return 1;
  static double bars[512];
  const uint32_t channels = context->frame->spectrum_channels > 1 ?
                                context->frame->spectrum_channels : 1;
  const uint32_t source_bins = context->frame->spectrum_count / channels;
  double spectrum_peak = 0.0;
  for (uint32_t i = 0; i < state->bar_count; ++i) {
    double value = 0.0;
    if (source_bins != 0) {
      const uint32_t begin = (uint32_t)(((uint64_t)i * source_bins) /
                                        state->bar_count);
      const uint32_t end = (uint32_t)(((uint64_t)(i + 1) * source_bins) /
                                      state->bar_count);
      for (uint32_t source = begin; source < (end > begin ? end : begin + 1);
           ++source) {
        double band_value = 0.0;
        uint32_t samples = 0;
        for (uint32_t channel = 0; channel < channels; ++channel) {
          const uint32_t index = channel * source_bins + source;
          if (context->frame->spectrum != NULL &&
              index < context->frame->spectrum_count) {
            const double sample = context->frame->spectrum[index];
            if (isfinite(sample)) {
              band_value += fmax(0.0, fmin(1.0, sample));
              ++samples;
            }
          }
        }
        if (samples != 0)
          value = fmax(value, band_value / (double)samples);
      }
    }
    bars[i] = display_level(value);
    if (bars[i] > spectrum_peak) spectrum_peak = bars[i];
  }
  if (spectrum_peak <= 0.0001 && context->frame->audio_level > 0.0001) {
    for (uint32_t i = 0; i < state->bar_count; ++i)
      bars[i] = display_level(context->frame->audio_level);
  }
  lattice_plugin_render_command_v1 command = {0};
  command.struct_size = sizeof(command);
  command.type = LATTICE_PLUGIN_RENDER_SPECTRUM_BARS;
  command.output_global = view->output_global;
  command.surface_handle = view->surface_handle;
  memcpy(command.color, state->color, sizeof(state->color));
  command.x = state->centered && view->output_width > state->width
                  ? ((float)view->output_width - state->width) * 0.5F
                  : (state->centered ? 0.0F : state->x);
  command.y = state->centered && view->output_height > state->height
                  ? ((float)view->output_height - state->height) * 0.5F
                  : (state->centered ? 0.0F : state->y);
  command.width = state->width;
  command.height = state->height;
  command.bar_count = state->bar_count;
  command.bar_gap = state->gap;
  command.corner_radius = state->corner_radius;
  command.spectrum = bars;
  command.spectrum_count = state->bar_count;
  return context->emit(context, &command);
}

static const lattice_plugin_surface_options_v1 view_options = {
    sizeof(lattice_plugin_surface_options_v1), LATTICE_PLUGIN_LAYER_BACKGROUND,
    LATTICE_PLUGIN_ANCHOR_TOP | LATTICE_PLUGIN_ANCHOR_RIGHT |
        LATTICE_PLUGIN_ANCHOR_BOTTOM | LATTICE_PLUGIN_ANCHOR_LEFT,
    0, 0, 0, 0};

static const lattice_plugin_view_v1 views[] = {
    {sizeof(lattice_plugin_view_v1), "bars", 0, view_options, create_view,
     destroy_view, update_view, render_view},
};

static const lattice_plugin_descriptor_v1 descriptor = {
    LATTICE_PLUGIN_ABI_VERSION, sizeof(lattice_plugin_descriptor_v1),
    "sound-visualizer", "Lattice sound visualizer", 1, views, create_instance,
    configure_instance, destroy_instance};

const lattice_plugin_descriptor_v1* lattice_plugin_query_v1(void) {
  return &descriptor;
}
