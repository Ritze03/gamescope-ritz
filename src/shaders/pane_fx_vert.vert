#version 450
// The menu's own vertices (ImDrawVert) for pane_fx_frag.frag, as the ImGui backend draws them.
layout(location = 0) in vec2 aPos;
layout(location = 1) in vec2 aUV;
layout(location = 2) in vec4 aColor;
layout(push_constant) uniform uPushConstant { vec2 uScale; vec2 uTranslate; } pc;
layout(location = 0) out vec4 oColor;
layout(location = 1) out vec2 oUV;

void main()
{
    oColor = aColor;
    oUV = aUV;
    gl_Position = vec4(aPos * pc.uScale + pc.uTranslate, 0, 1);
}
