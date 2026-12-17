#version 450
// late_pipelines_test.cpp: a rectangle whose place, depth and colour come from a number the pipeline is made with.
layout(constant_id = 0) const int kObject = 0;

#ifdef VERTEX
void main() {
    vec2 corner = vec2(gl_VertexIndex == 1 || gl_VertexIndex == 2 || gl_VertexIndex == 4,
                       gl_VertexIndex == 2 || gl_VertexIndex == 4 || gl_VertexIndex == 5);
    vec2 at = fract(vec2(kObject) * vec2(0.618034, 0.754878)) * 1.5 - 1.0;
    float size = 0.25 + 0.5 * fract(float(kObject) * 0.569840);
    gl_Position = vec4(at + corner * size, fract(float(kObject) * 0.381966) * 0.9 + 0.05, 1.0);
}
#else
layout(location = 0) out vec4 color;
void main() {
    color = vec4(fract(vec3(kObject + 1) * vec3(0.618034, 0.754878, 0.569840)), 1.0);
}
#endif
