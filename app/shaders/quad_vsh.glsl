#version 460
// Every primitive is a quad in 1280x720 logical pixels. Shape data rides along per vertex.
layout (location = 0) in vec2 inPos;
layout (location = 1) in vec2 inLocal; // shape-local position, or texture coordinate
layout (location = 2) in vec4 inShape; // half width, half height, corner radius, stroke
layout (location = 3) in vec4 inColor;
layout (location = 4) in float inMode; // 0 shape, 1 coverage texture, 2 color texture, 3 rounded color texture

layout (location = 0) out vec2 vLocal;
layout (location = 1) flat out vec4 vShape;
layout (location = 2) out vec4 vColor;
layout (location = 3) flat out float vMode;

void main()
{
    gl_Position = vec4(inPos.x / 640.0 - 1.0, 1.0 - inPos.y / 360.0, 0.0, 1.0); // +y is up in clip space
    vLocal = inLocal;
    vShape = inShape;
    vColor = inColor;
    vMode = inMode;
}
