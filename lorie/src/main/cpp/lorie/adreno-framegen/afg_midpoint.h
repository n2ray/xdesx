// Inputs are the two real frames bracketing the missing display instant.
// The second QCOM field describes the same interval in the opposite direction.
// cell is the screen size of one vector texel (block size times the luma
// downscale); vectors are measured in luma pixels, so they are scaled back up.
static const char afg_midpoint[] =
    "#version 300 es\nprecision highp float;precision highp int;"
    "uniform highp sampler2D frame,previousColor,flow,reverseFlow;"
    "uniform vec2 cell;uniform float scale;out vec4 color;"
    "vec2 field(highp sampler2D f,vec2 p){return texture(f,p/(vec2(textureSize(f,0))*cell)).rg*scale;}"
    // Ease the subpixel weight toward the closest texel without overshooting either neighbor.
    "vec2 warpUV(vec2 p,vec2 inv){vec2 t=p-.5,u=fract(t);return (floor(t)+.5+u*u*(3.-2.*u))*inv;}"
    "const vec3 weights=vec3(.30,.55,.15);"
    "void main(){vec2 p=gl_FragCoord.xy,inv=1./vec2(textureSize(frame,0));"
    // Unchanged pixels (HUD, still background) keep the real frame instead of a
    // neighbouring block's motion dragging them along.
    "vec3 still=texelFetch(frame,ivec2(p),0).rgb;"
    "if(all(lessThan(abs(still-texelFetch(previousColor,ivec2(p),0).rgb),vec3(.5/255.)))){color=vec4(still,1.);return;}"
    "vec2 f=field(flow,p),r=field(reverseFlow,p);"
    "vec2 vf=field(flow,p-.5*f),vr=-field(reverseFlow,p-.5*r);"
    "vec3 af=texture(previousColor,warpUV(p-.5*vf,inv)).rgb,bf=texture(frame,warpUV(p+.5*vf,inv)).rgb;"
    "float e=dot(abs(af-bf),weights);vec3 mid=(af+bf)*.5,late=bf;"
    "if(any(notEqual(vf,vr))){"
    "vec3 ar=texture(previousColor,warpUV(p-.5*vr,inv)).rgb,br=texture(frame,warpUV(p+.5*vr,inv)).rgb;"
    "float er=dot(abs(ar-br),weights),w=clamp(.5+(e-er)*8.,0.,1.);"
    "mid=mix(mid,(ar+br)*.5,w);late=mix(bf,br,w);e=mix(e,er,w);}"
    // A coarse cell can straddle a moving silhouette and its background.
    // Test the strongest nearby motion only where the two warps disagree.
    "if(scale>1. && e>.01){vec2 ext=vec2(0);"
    "for(int i=0;i<4;i++){vec2 axis=i<2?vec2(1,0):vec2(0,1);"
    "vec2 q=p+axis*cell*(i%2==0?.5:-.5);vec2 v=field(flow,q);"
    "if(dot(v,v)>dot(ext,ext))ext=v;v=-field(reverseFlow,q);"
    "if(dot(v,v)>dot(ext,ext))ext=v;}"
    "vec3 ae=texture(previousColor,warpUV(p-.5*ext,inv)).rgb;"
    "vec3 be=texture(frame,warpUV(p+.5*ext,inv)).rgb;"
    "float err=dot(abs(ae-be),weights),take=clamp((e-err)*12.,0.,1.);"
    "mid=mix(mid,.5*(ae+be),take);late=mix(late,be,take);e=mix(e,err,take);}"
    // Where the two warped samples still disagree (occlusion, scene cut) a blend
    // shows both as a ghost; show the current frame's sample instead.
    "color=vec4(mix(mid,late,smoothstep(.22,.55,e)),1.);}";
