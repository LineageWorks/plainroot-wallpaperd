#version 450

layout(push_constant) uniform Solid {
  vec4 rectangle;
  vec4 color;
} solid;

layout(location = 0) out vec4 color;

void main() {
  color = solid.color;
}
