#version 450
precision highp float;
layout(constant_id=0) const int N=4;
layout(location=0) in vec2 u; layout(location=0) out vec4 o; layout(set=0,binding=0) uniform sampler2D t;
layout(push_constant) uniform P{vec4 k;}p;
float sd(vec2 q,vec2 b,float r){vec2 d=abs(q)-b+r;return length(max(d,0.))+min(max(d.x,d.y),0.)-r;}
void main(){vec2 c=u-.5;float d=sd(c,vec2(.4,.3),.1);vec2 n=normalize(vec2(sd(c+vec2(.002,0),vec2(.4,.3),.1),sd(c+vec2(0,.002),vec2(.4,.3),.1))-d+1e-6);
float e=smoothstep(-.08,0.,d);vec4 s=vec4(0);for(int i=-N;i<=N;i++)for(int j=-N;j<=N;j++){float w=exp(-float(i*i+j*j)/p.k.z);s+=vec4(textureLod(t,u-n*e*e*.05+vec2(i,j)*.003,1.).rgb,1)*w;}
vec3 a=s.rgb/s.a;float y=dot(a,vec3(.2126,.7152,.0722));a=mix(vec3(y),a,1.6);a+=pow(max(dot(n,normalize(vec2(-1,-1))),0.),8.)*e;o=vec4(a,1.-smoothstep(0.,.004,d));}
