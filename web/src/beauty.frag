#version 300 es
precision highp float;
uniform sampler2D source, mask, person;
uniform vec4 bounds;
uniform vec2 size;
uniform vec4 head, eyes, jaw, shape;
uniform vec4 trunk, torso, legs;
uniform vec4 limb[8];
uniform vec3 beauty;
uniform vec2 body;
uniform float radius;
uniform int edits;
uniform vec4 brushes[24];
uniform vec2 pushes[24];
in vec2 uv;
flat in float matchFrame;
out vec4 color;

float skin(vec3 c) {
  float y = dot(c, vec3(.2126, .7152, .0722));
  vec2 chroma = vec2((c.b-y)/1.8556, (c.r-y)/1.5748);
  vec2 d = (chroma - vec2(-.083,.108)) / vec2(.115,.125);
  return (1. - smoothstep(.4, 1., dot(d,d))) * smoothstep(.05,.21,y) * (1. - smoothstep(.79,.98,y));
}

float band(float lo, float hi, float x) { return 1. - smoothstep(lo,hi,x); }
vec2 faceOffset(vec2 p) {
  vec2 across = vec2(cos(head.w),sin(head.w));
  vec2 down = vec2(-across.y,across.x);
  vec2 d = p - head.xy;
  float u = dot(d,across)/head.z, v = dot(d,down)/head.z;
  if (abs(u) > 2.5 || abs(v) > 3.2) return vec2(0.);
  // Small head includes hair. Small face tapers at cheeks and chin.
  vec2 offset = (d + down*head.z*.28) * (.155 * shape.w *
    band(1.18,2.28,length(vec2(u,(v+.28)*.82))) * band(1.,1.8,v));
  offset += (d-down*.3*dot(d,down)) * (.15 * shape.z * band(.65,1.58,length(vec2(u,.855*v))) *
    band(.92,1.45,v) * smoothstep(.12,.79,abs(u)+.5*abs(v)));
  float span = distance(eyes.xy, eyes.zw);
  if (span > 0.) {
    vec2 eye = p - (u < 0. ? eyes.xy : eyes.zw);
    float eyeWeight = band(.05,.36,length(eye)/span);
    float cheek = distance(p,u < 0. ? jaw.xy : jaw.zw)/span;
    offset -= eye * (.36 * shape.y * eyeWeight);
    offset += across * (sign(u) * .1 * span * shape.x * band(.05,.58,cheek) * (1.-eyeWeight));
  }
  return offset;
}

// Pose coordinates follow the shoulder-to-pelvis axis, including a tilted torso.
// Blend overlapping leg capsules at the knee instead of narrowing it twice.
vec2 bodyOffset(vec2 p, out float support) {
  support = 0.;
  vec2 down = trunk.zw, lateral = vec2(down.y,-down.x);
  float width = torso.x, height = torso.y;
  float y = dot(p-trunk.xy,down), x = dot(p-trunk.xy,lateral);
  if (width == 0. || y < -.28 * width) return vec2(0.);
  vec2 shift = vec2(0.);
  if (height > 0.) {
    float t = y / height;
    float r = mix(.56*width,.68*torso.z,clamp(t,0.,1.));
    float u = abs(x)/max(r,.25*width);
    float waist = smoothstep(-.04,.43,t)*band(.83,1.26,t)*band(.89,1.91,u);
    shift = lateral * (.195 * legs.x * x * waist);
    support = smoothstep(-.18,.04,t)*band(.98,1.17,t)*band(.9,1.18,u);
  }
  float weight = 0.;
  vec2 narrow = vec2(0.);
  for (int i=0; i<8; i++) {
    vec2 a = limb[i].xy, line = limb[i].zw-a;
    float len2 = dot(line,line);
    if (len2 < 1.) continue;
    float at = dot(p-a,line)/len2;
    vec2 delta = p-a-line*clamp(at,0.,1.);
    float r = width * (i<4 ? (i%2==0 ? .17 : .135) : (i%2==0 ? .235 : .17));
    float dist = length(delta)/r;
    support = max(support,band(.82,1.22,dist));
    if (i >= 4) {
      float w = band(.72,2.2,dist);
      narrow += (p-a-line*at) * w;
      weight += w;
    }
  }
  if (y < .05*width && abs(x) < .42*width) support = 0.;
  shift += narrow * (.25 * legs.y / max(1.,weight));
  if (torso.w > 0.) {
    float z = (y-height)/torso.w;
    float stretch = smoothstep(-.26,.68,z)*band(.9,1.22,z)*min(1.,weight);
    shift -= down * (min(.032*size.y,.074*torso.w)*legs.z*stretch);
  }
  return shift;
}

const vec2 taps[8] = vec2[8](
  vec2(1.,0.), vec2(-1.,0.), vec2(0.,1.), vec2(0.,-1.),
  vec2(.71,.71), vec2(-.71,.71), vec2(-.71,-.71), vec2(.71,-.71)
);
float coverage(vec2 pos, bool face) {
  if (radius < 0.) return 1.;
  return face ? texture(mask,pos).a : smoothstep(.55,.91,texture(person,pos).r);
}

void main() {
  // The fast path copies the same video texture as the effect, including
  // when the identity guard rejects a stale result after a camera cut.
  if (matchFrame==0. || any(lessThan(uv,bounds.xy)) || any(greaterThan(uv,bounds.zw))) {
    color=vec4(texture(source,uv).rgb,1.);
    return;
  }
  vec2 p = uv*size;
  float support = 0.;
  vec2 shift = vec2(0.);
  if (torso.x > 0.) shift = bodyOffset(p,support);
  if (head.z > 0. && any(greaterThan(shape,vec4(0.)))) shift += faceOffset(p);
  for (int i=0; i<edits; i++) {
    vec4 brush = brushes[i];
    vec2 delta = p-brush.xy;
    shift += (pushes[i]+brush.w*delta) * band(0.,brush.z,length(delta));
  }
  vec2 edge = min(uv,1.-uv);
  vec2 pos = uv + matchFrame*clamp(shift/size,vec2(-.035),vec2(.035))*smoothstep(0.,.065,min(edge.x,edge.y));
  float maskAlpha = radius > 0. ? texture(mask,pos).a : 0.;
  bool face = radius < 0. || maskAlpha > 0.;
  vec3 base = texture(source,pos).rgb;
  color = vec4(base,1.);
  if (face || support > 0.) {
    bool preciseFace = maskAlpha > 0.;
    float amount = preciseFace ? maskAlpha * skin(base) : coverage(pos,face) * skin(base) * (face ? 1. : support);
    if (amount > .001) {
      float r = face ? abs(radius) : max(1.,torso.x*.025);
      float smoothing=face ? beauty.x : min(1.,body.x+.14*body.y);
      vec3 soft=base;
      if (smoothing>0.) {
        vec3 sum = base;
        float total = 1.;
        for (int i=0; i<8; i++) {
          // Two distances remove fine grain and larger blemishes without
          // increasing the tap count. The mask excludes eyes and lips.
          vec2 stepUV = taps[i]*r/size;
          vec2 offset = stepUV * (preciseFace ? (i<4 ? .43 : 1.) : .65);
          vec3 c = texture(source,pos+offset).rgb;
          float confidence = coverage(pos+offset,face);
          float w = confidence*exp(-dot(c-base,c-base)*(preciseFace ? 48. : 75.));
          sum += c*w;
          total += w;
        }
        if (preciseFace) smoothing *= 1.+.45*(1.-smoothing);
        soft = mix(base,sum/total,smoothing);
      }
      float lift = face ? (preciseFace ? .50 : .32)*beauty.y : .38*body.y;
      vec3 c = soft + lift*soft*(1.-soft);
      if (face) c += beauty.z*vec3(.06,.008,-.07);
      else c = mix(c,vec3(dot(c,vec3(.2126,.7152,.0722))),body.y*.13);
      color = vec4(mix(base,c,amount*matchFrame),1.);
    }
  }
}
