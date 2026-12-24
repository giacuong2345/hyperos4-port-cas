#version 450
layout(location=0) out vec2 u; layout(push_constant) uniform P{vec4 k;}p;
void main(){vec2 q=vec2(gl_VertexIndex&1,gl_VertexIndex>>1);u=q;gl_Position=vec4(q*2.-1.+p.k.xy*.01,0,1);}
