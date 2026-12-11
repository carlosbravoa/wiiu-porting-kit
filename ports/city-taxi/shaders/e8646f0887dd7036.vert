#version 300 es
precision highp float;
layout(location=0) in vec3 aPos;
layout(location=1) in vec4 aNor;
layout(location=2) in vec4 aCol;
layout(location=3) in vec2 aAux;
layout(location=4) in vec4 iM0;
layout(location=5) in vec4 iM1;
layout(location=6) in vec4 iM2;
layout(location=7) in vec4 iM3;
layout(location=8) in vec4 iTint;
layout(location=9) in vec4 iParam;
uniform mat4 uVP;
uniform mat4 uShadowVP;
uniform mat4 uStaticVP;   // the projection the kept city shadow was drawn with (it lags a few frames)
uniform float uTime;
out vec3 vWorld;
out vec3 vNor;
out vec4 vCol;
out vec2 vAux;
out vec4 vShadow;
out vec4 vStatic;
out float vFade;
void main(){
  vFade = iParam.w;
  mat4 M = mat4(iM0,iM1,iM2,iM3);
  vec3 p = aPos;
  vec3 n = aNor.xyz;
  float mode = aAux.x;
  if (mode == 4.0) {
    float part = aAux.y;
    float pivot = part <= 2.0 ? 0.78 : 1.32;
    float sgn = (part == 1.0 || part == 4.0) ? 1.0 : -1.0;
    float ang = sin(iParam.x) * 0.7 * sgn * iParam.y;
    if (part == 3.0 && iParam.z > 0.5) ang = -2.6 + sin(iParam.x * 0.5) * 0.15;
    float c = cos(ang), s = sin(ang);
    float y = p.y - pivot; float z = p.z;
    p.y = pivot + y*c - z*s; p.z = y*s + z*c;
    n = vec3(n.x, n.y*c - n.z*s, n.y*s + n.z*c);
  }
  vec4 w = M * vec4(p, 1.0);
  // sea swell; ponds, fountains and pools (aux[1] = 1) stay flat or they dip under their rims
  if (mode == 2.0 && aAux.y < 0.5) { w.y += sin(w.x*0.12 + uTime*1.4)*0.18 + sin(w.z*0.09 + uTime*1.1 + 1.7)*0.18; }
  if (mode == 6.0) { w.xz += vec2(sin(uTime*1.3 + w.x*0.1), cos(uTime*1.1 + w.z*0.1)) * 0.06 * max(aNor.w * 25.4 - 1.0, 0.0); }
  vWorld = w.xyz;
  vNor = normalize(mat3(M) * n);
  vCol = aCol * ((aAux.y == 255.0) ? vec4(1.0) : iTint);
  vAux = aAux;
  vShadow = uShadowVP * w;
  vStatic = uStaticVP * w;
  gl_Position = uVP * w;
}
