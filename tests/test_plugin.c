#include "../src/plugins/plugin_api.h"

#include <stdlib.h>

static void* test_surface_handle = NULL;
static const lattice_plugin_host_v1* test_host = NULL;

static void* create_instance(const lattice_plugin_host_v1* host) {
  (void)host;
  return malloc(1);
}

static void destroy_instance(void* instance) {
  free(instance);
}

static int configure_instance(void* instance,
                              const lattice_plugin_setting_v1* settings,
                              uint32_t setting_count) {
  (void)instance;
  for (uint32_t index = 0; index < setting_count; ++index) {
    if (settings[index].key == NULL || settings[index].value == NULL)
      return 0;
  }
  return 1;
}

static void* create_view(void* plugin_instance,
                         const lattice_plugin_view_context_v1* context) {
  (void)plugin_instance;
  test_host = context != NULL ? context->host : NULL;
  if (context == NULL || context->host == NULL ||
      context->host->output_count == NULL ||
      context->host->output_count(context->host) == 0)
    return NULL;
  if (context->host->create_surface != NULL) {
    lattice_plugin_output_v1 output = {sizeof(lattice_plugin_output_v1), 0, NULL,
                                       0, 0, 0};
    if (context->host->get_output == NULL ||
        !context->host->get_output(context->host, 0, &output))
      return NULL;
    lattice_plugin_surface_v1 surface = {sizeof(lattice_plugin_surface_v1), NULL};
    if (!context->host->create_surface(
            context->host, context->plugin_id, context->view_id,
            output.global_name,
            context->surface_options, &surface))
      return NULL;
    test_surface_handle = surface.handle;
  }
  return malloc(1);
}

static void destroy_view(void* plugin_instance, void* view_instance) {
  (void)plugin_instance;
  if (test_surface_handle != NULL && test_host != NULL &&
      test_host->destroy_surface != NULL) {
    lattice_plugin_surface_v1 surface = {sizeof(lattice_plugin_surface_v1),
                                         test_surface_handle};
    test_host->destroy_surface(test_host, &surface);
    test_surface_handle = NULL;
  }
  test_host = NULL;
  free(view_instance);
}

static void update_view(void* plugin_instance, void* view_instance,
                        const lattice_plugin_frame_v1* frame) {
  (void)plugin_instance;
  (void)view_instance;
  (void)frame;
}

static int render_view(void* plugin_instance, void* view_instance,
                       const lattice_plugin_render_context_v1* context) {
  (void)plugin_instance;
  (void)view_instance;
  if (context == NULL || context->frame == NULL || context->emit == NULL)
    return 0;
  const lattice_plugin_render_command_v1 command = {
      sizeof(lattice_plugin_render_command_v1), LATTICE_PLUGIN_RENDER_CLEAR_COLOR,
      0, test_surface_handle,
      {0.1F, 0.2F, 0.3F, 1.0F}, 0.0F, 0.0F, 0.0F, 0.0F, NULL, 0.0F};
  if (!context->emit(context, &command)) return 0;
  const lattice_plugin_render_command_v1 rectangle = {
      sizeof(lattice_plugin_render_command_v1), LATTICE_PLUGIN_RENDER_RECTANGLE,
      0, test_surface_handle,
      {0.8F, 0.1F, 0.2F, 1.0F}, 40.0F, 10.0F, 200.0F, 60.0F, NULL, 0.0F};
  if (!context->emit(context, &rectangle)) return 0;
  const lattice_plugin_render_command_v1 text = {
      sizeof(lattice_plugin_render_command_v1), LATTICE_PLUGIN_RENDER_TEXT,
      0, test_surface_handle,
      {1.0F, 1.0F, 1.0F, 1.0F}, 18.0F, 18.0F, 0.0F, 0.0F, "Lattice", 24.0F};
  return context->emit(context, &text);
}

static const lattice_plugin_surface_options_v1 view_options = {
    sizeof(lattice_plugin_surface_options_v1), LATTICE_PLUGIN_LAYER_TOP,
    LATTICE_PLUGIN_ANCHOR_TOP | LATTICE_PLUGIN_ANCHOR_LEFT, 0, 0, 480, 80};

static const lattice_plugin_view_v1 views[] = {
    {sizeof(lattice_plugin_view_v1), "test-view", 0, view_options, create_view,
     destroy_view, update_view, render_view},
};

static const lattice_plugin_descriptor_v1 descriptor = {
    LATTICE_PLUGIN_ABI_VERSION,
    sizeof(lattice_plugin_descriptor_v1),
    "test-plugin",
    "Lattice test plugin",
    1,
    views,
    create_instance,
    configure_instance,
    destroy_instance,
};

const lattice_plugin_descriptor_v1* lattice_plugin_query_v1(void) {
  return &descriptor;
}
