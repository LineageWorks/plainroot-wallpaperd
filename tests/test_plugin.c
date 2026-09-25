#include "../src/plugins/plugin_api.h"

#include <string.h>
#include <stdlib.h>

static void* test_surface_handle = NULL;
static const lattice_plugin_host_v1* test_host = NULL;
static uint32_t test_output_global = 0;
static const char* test_output_name = "";
static const char* test_text = "Lattice";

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
    if (strcmp(settings[index].key, "text") == 0) {
      test_text = settings[index].value;
    } else if (strcmp(settings[index].key, "output") == 0) {
      test_output_name = settings[index].value;
    }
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
    lattice_plugin_output_v1 output = {sizeof(lattice_plugin_output_v1), 0,
                                       NULL, 0, 0, 0};
    int found = 0;
    for (uint32_t index = 0; index < context->host->output_count(context->host);
         ++index) {
      if (context->host->get_output == NULL ||
          !context->host->get_output(context->host, index, &output))
        return NULL;
      if (output.name != NULL && strcmp(output.name, test_output_name) == 0) {
        found = 1;
        break;
      }
    }
    if (!found) {
      if (context->host->get_output == NULL ||
          !context->host->get_output(context->host, 0, &output))
        return NULL;
    }
    test_output_global = output.global_name;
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
  lattice_plugin_render_command_v1 command = {0};
  command.struct_size = sizeof(command);
  command.type = LATTICE_PLUGIN_RENDER_CLEAR_COLOR;
  command.surface_handle = test_surface_handle;
  command.color[0] = 0.1F;
  command.color[1] = 0.2F;
  command.color[2] = 0.3F;
  command.color[3] = 1.0F;
  if (!context->emit(context, &command)) return 0;
  lattice_plugin_render_command_v1 rectangle = {0};
  rectangle.struct_size = sizeof(rectangle);
  rectangle.type = LATTICE_PLUGIN_RENDER_RECTANGLE;
  rectangle.surface_handle = test_surface_handle;
  rectangle.color[0] = 0.8F;
  rectangle.color[1] = 0.1F;
  rectangle.color[2] = 0.2F;
  rectangle.color[3] = 1.0F;
  rectangle.x = 40.0F;
  rectangle.y = 10.0F;
  rectangle.width = 200.0F;
  rectangle.height = 60.0F;
  rectangle.clip_enabled = 1;
  rectangle.clip_x = 20.0F;
  rectangle.clip_y = 5.0F;
  rectangle.clip_width = 240.0F;
  rectangle.clip_height = 70.0F;
  if (!context->emit(context, &rectangle)) return 0;
  lattice_plugin_render_command_v1 text = {0};
  text.struct_size = sizeof(text);
  text.type = LATTICE_PLUGIN_RENDER_TEXT;
  text.surface_handle = test_surface_handle;
  text.color[0] = 1.0F;
  text.color[1] = 1.0F;
  text.color[2] = 1.0F;
  text.color[3] = 1.0F;
  text.x = 18.0F;
  text.y = 18.0F;
  text.text = test_text;
  text.font_size = 24.0F;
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
