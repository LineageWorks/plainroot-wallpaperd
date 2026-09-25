#version 450

layout(push_constant) uniform Solid {
  vec4 rectangle;
  vec4 color;
} solid;

void main() {
  const vec2 positions[6] = vec2[](
      vec2(0.0, 0.0), vec2(1.0, 0.0), vec2(1.0, 1.0),
      vec2(0.0, 0.0), vec2(1.0, 1.0), vec2(0.0, 1.0));
  vec2 position = solid.rectangle.xy + positions[gl_VertexIndex] *
                  solid.rectangle.zw;
  gl_Position = vec4(position, 0.0, 1.0);
}
