#version 300 es
#define P_SHADOW1
#define P_NODISCARD
#define P_NOSHADOW
#define P_NOHEAD
#define P_NOLAMPS
precision highp float;
precision highp sampler2DShadow;
in vec3 vWorld;
in vec3 vNor;
in vec4 vCol;
in vec2 vAux;
in vec4 vShadow;
in vec4 vStatic;
in float vFade;
uniform vec2 uFade;
uniform vec2 uFade2;
uniform vec3 uSunDir;
uniform vec3 uSunColor;
uniform vec3 uAmbSky;
uniform vec3 uAmbGround;
uniform vec3 uFogColor;
uniform float uFogDensity;
uniform vec3 uCamPos;
uniform float uNight;
uniform float uTime;
uniform float uShadowTexel;
uniform float uShadowStrength;   // fades the sun's shadows out as it sets (none from the moon)
uniform vec4 uLightPos[16];   // street lamps at night: xyz + radius
uniform vec3 uLightCol[16];
uniform int uLightCount;
uniform vec4 uLightReach;   // xyz + radius: no chosen lamp lights anything outside this sphere
uniform sampler2DShadow uShadowMap;     // moving casters (traffic, people, props), drawn every frame
uniform sampler2DShadow uStaticShadow;  // the city's chunks and terrain, kept between frames
uniform vec3 uHeadPos[2];
uniform vec3 uHeadDir;
uniform float uHeadOn;
uniform float uAlphaPass;
out vec4 fragColor;
float hash(vec2 p){ return fract(sin(dot(p, vec2(127.1,311.7)))*43758.5453); }
void main(){
#ifndef P_NODISCARD
  if (vFade > 0.5) {
    float dd = length(vWorld - uCamPos);
    vec2 fr = vFade > 1.5 ? uFade2 : uFade;
    float f = 1.0 - smoothstep(fr.x, fr.y, dd);
    float h = fract(sin(dot(floor(gl_FragCoord.xy), vec2(12.9898, 78.233))) * 43758.5453);
    if (h > f) discard;
  }
#endif
  vec3 n = normalize(vNor);
  vec3 albedo = vCol.rgb;
  vec3 emissive = vec3(0.0);
  float mode = vAux.x;
#ifdef P_NOFACADE
  if (mode == 1.0) {} else
#endif
  if (mode == 1.0) {
    bool xface = abs(n.x) > 0.5;
    bool zface = abs(n.z) > 0.5;
    if (xface || zface) {
      float u = xface ? vWorld.z : vWorld.x;
      float v = vWorld.y - 4.15;
      float seed = vAux.y;
      if (v > 0.0) {
        vec2 cuv = vec2(u / 2.5, v / 3.0);
        vec2 cell = floor(cuv);
        vec2 f = fract(cuv);
        float win;
        float style = mod(seed, 3.0);
        if (style == 0.0) win = step(0.12, f.y) * step(f.y, 0.78);
        else if (style == 1.0) win = step(0.2, f.x) * step(f.x, 0.8) * step(0.25, f.y) * step(f.y, 0.85);
        else win = step(0.3, f.x) * step(f.x, 0.7) * step(0.2, f.y) * step(f.y, 0.9);
        vec3 glass = mix(vec3(0.30,0.48,0.68), albedo*0.45, 0.35);
        float h = hash(cell + seed*0.37 + (xface ? 13.0 : 0.0));
        float lit = step(0.5, h) * uNight;
        albedo = mix(albedo, glass, win);
        emissive += win * lit * vec3(1.0, 0.85, 0.5) * 0.9;
      }
    }
  } else if (mode == 7.0) {
    float lit = step(0.45, hash(floor(vWorld.xz * 0.6) + floor(vWorld.y * 0.45) * 7.0)) * uNight;
    albedo = mix(albedo, vec3(0.98, 0.85, 0.55), lit * 0.8);
    emissive += lit * vec3(1.0, 0.85, 0.5) * 0.8;
  } else if (mode == 3.0) {
    emissive = albedo * (0.25 + uNight * 1.3) * (vAux.y / 255.0);
  } else if (mode == 2.0) {
    float s = sin(vWorld.x*0.5 + uTime*2.0) * sin(vWorld.z*0.4 + uTime*1.3);
    albedo += vec3(0.06) * s;
  }
  float shadow = 1.0;
  float bias = 0.0012;
#ifndef P_NOSHADOW
  vec3 ss = vStatic.xyz / vStatic.w * 0.5 + 0.5;
  if (ss.x > 0.0 && ss.x < 1.0 && ss.y > 0.0 && ss.y < 1.0 && ss.z < 1.0) {
    // the city: four taps half a texel off the centre, each a 2x2 compare the hardware filters: the soft edge
    // nine taps gave, for less than half the cost (from low-poly-race)
#ifdef P_SHADOW1
    float st = texture(uStaticShadow, vec3(ss.xy, ss.z - bias));   // one 2x2 hardware-filtered tap (Wii U)
#else
    float st = 0.0;
    for (int i = 0; i < 4; i++)
      st += texture(uStaticShadow, vec3(ss.xy + (vec2(float(i & 1), float(i >> 1)) - 0.5) * uShadowTexel, ss.z - bias));
    st *= 0.25;
#endif
    vec2 e = abs(ss.xy - 0.5) * 2.0;   // soften the shadow map border
    shadow = mix(st, 1.0, smoothstep(0.85, 1.0, max(e.x, e.y)));
  }
  vec3 sc = vShadow.xyz / vShadow.w * 0.5 + 0.5;
  if (sc.x > 0.0 && sc.x < 1.0 && sc.y > 0.0 && sc.y < 1.0 && sc.z < 1.0) {
    // the moving casters take one hardware-filtered tap (2x2): cheaper on the tablet's fragment-bound GPU
    vec2 e = abs(sc.xy - 0.5) * 2.0;
    shadow = min(shadow, mix(texture(uShadowMap, vec3(sc.xy, sc.z - bias)), 1.0, smoothstep(0.85, 1.0, max(e.x, e.y))));
  }
  shadow = mix(1.0, shadow, uShadowStrength);
#endif
  float ndl = max(dot(n, uSunDir), 0.0);
  if (mode == 8.0) { ndl = 0.55 + 0.45 * ndl; shadow = 1.0; n.y = max(n.y, 0.4); }   // clouds stay bright underneath
  vec3 amb = mix(uAmbGround, uAmbSky, n.y * 0.5 + 0.5);
  vec3 col = albedo * (amb + uSunColor * ndl * shadow);
#ifndef P_NOHEAD
  if (uHeadOn > 0.0) {
    for (int i = 0; i < 2; i++) {
      vec3 d = vWorld - uHeadPos[i];
      float dist = length(d);
      d /= dist;
      float spot = smoothstep(0.78, 0.97, dot(d, uHeadDir));
      float att = 1.0 / (1.0 + dist * dist * 0.06);
      col += albedo * vec3(1.0, 0.95, 0.8) * spot * att * 1.6 * uHeadOn * max(dot(n, -d), 0.15);
    }
  }
#endif
  // pools of lamp light: the nearest street lamps ahead of the camera, none by day (from low-poly-race)
#ifndef P_NOLAMPS
  vec3 lr = vWorld - uLightReach.xyz;
  int lightN = dot(lr, lr) < uLightReach.w * uLightReach.w ? uLightCount : 0;
  for (int i = 0; i < 16; i++) {
    if (i >= lightN) break;
    vec3 d = uLightPos[i].xyz - vWorld;
    float dl = length(d), r = uLightPos[i].w;
    if (dl < r) { float att = 1.0 - dl / r; col += albedo * uLightCol[i] * att * att * max(dot(n, d / dl), 0.0); }
  }
#endif
  col += emissive;
  float dist = length(vWorld - uCamPos);
#ifndef P_NOFOG
  float fog = 1.0 - exp(-dist * dist * uFogDensity * uFogDensity);
  col = mix(col, uFogColor, fog);
#endif
  fragColor = vec4(col, uAlphaPass > 0.5 ? vCol.a : 1.0);
}
