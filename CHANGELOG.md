# Changelog

## Unreleased

This entry records the initial changelog baseline. [Source revision](https://github.com/LineageWorks/plainroot-wallpaperd/commit/fc30dc826d29cbd6cffd971bd7937da2577f2afc)

- Present Settingsd wallpaper assignments per output through Wayland layer shell and Vulkan.
- Show a black background for unassigned outputs and failed image loads. Use audio capture only for outputs with brightness reactivity enabled.
- Build Meson test binaries when tests are enabled.
