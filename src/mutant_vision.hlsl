// D3D9 ps_3_0. All taps belong to the current eye and display time.
sampler2D scene : register(s0);
sampler2D aux : register(s1);
sampler2D mask : register(s2);
float4 grade : register(c0); // strength, pulse, forward UV
float4 pixel : register(c1); // reciprocal scene size, valid mask, dash phase
float4 span : register(c2);  // tangent-space width and height of this eye

float4 silhouette() : COLOR0 { return 1; }

float luminance(float3 c) { return dot(c, float3(.2126,.7152,.0722)); }

// Four bilinear fetches cover a 4x4 footprint. Test the same four footprints
// in the full-resolution silhouette. Even one finger pixel in a tap would
// otherwise be copied along the entire outward blur path.
float4 reduce(float2 uv:TEXCOORD0) : COLOR0
{
    float2 a = pixel.xy, b = float2(a.x,-a.y);
    float4 covered = float4(tex2D(mask,uv-a).r,tex2D(mask,uv+a).r,
                            tex2D(mask,uv-b).r,tex2D(mask,uv+b).r);
    float4 w = .25*(1.-pixel.z*step(.001,covered));
    float3 rgb = tex2D(scene,uv-a).rgb*w.x + tex2D(scene,uv+a).rgb*w.y +
                 tex2D(scene,uv-b).rgb*w.z + tex2D(scene,uv+b).rgb*w.w;
    return float4(rgb,dot(w,1.));
}

// The console effect zooms the scene towards the view axis with opposing
// rotations. Integrate along both paths so highlights streak continuously.
float4 streaks(float2 uv:TEXCOORD0) : COLOR0
{
    float2 r = uv-grade.zw;
    float2 tangent = float2(-r.y,r.x);
    float2 radial = r*(.105+.095*grade.y);
    float2 turn = tangent*(.012+.023*grade.y);
    float4 sum = tex2D(aux,uv)*2;
    [unroll] for (int i=1;i<=12;++i)
    {
        float t = i/12.;
        sum += (tex2D(aux,uv-t*(radial+turn)) + tex2D(aux,uv-t*(radial-turn))) * (1.-.72*t);
    }
    // Soft local light spill, also visible near the centre of the image.
    float2 d = float2(.006,.006)*(1.+.55*grade.y);
    float2 e = float2(d.x,-d.y);
    sum += tex2D(aux,uv+d)+tex2D(aux,uv-d)+tex2D(aux,uv+e)+tex2D(aux,uv-e);
    sum += tex2D(aux,uv+float2(d.x,0))+tex2D(aux,uv-float2(d.x,0))+
           tex2D(aux,uv+float2(0,d.y))+tex2D(aux,uv-float2(0,d.y));
    return float4(sum.rgb/max(.001,sum.a), saturate(sum.a*.14));
}

// Anchor the streaks to rays, so asymmetric eye projections agree. Vary
// length and start radius per spoke, never the random seed between frames.
float speedLines(float2 ray,float t)
{
    float r=length(ray);
    float lane=atan2(ray.y,ray.x+1.e-6)*(80./6.28318530718)+40.;
    float i=floor(lane);
    float2 seed=frac((i+1.)*float2(.618034,.381966)+i*i*float2(.01271,.03413));
    float edge=abs(frac(lane)-(.22+.56*seed.x));
    float head=.54+.55*seed.y+t*(.65+.23*seed.x);
    float along=(head-r)/(.25+.38*seed.x);
    float core=1.-smoothstep(.009,.038+.065*saturate(1.-along),edge);
    float tail=smoothstep(0.,.12,along)*(1.-smoothstep(.12,1.,along));
    return core*tail*(.52+.46*seed.y)*smoothstep(.33,.58,r)*(1.-smoothstep(.42,1.,t));
}

float4 main(float2 uv:TEXCOORD0) : COLOR0
{
    float3 base = tex2D(scene,uv).rgb;
    float4 rays = tex2D(aux,uv);
    float claw = pixel.z * step(.5,tex2D(mask,uv).r);
    float radius = smoothstep(.035,.48,length(uv-grade.zw));
    float l = luminance(base);
    float light = smoothstep(.22,.69,luminance(rays.rgb))*rays.a;
    float blur = (.09+.33*radius)*(.78+.38*grade.y)*rays.a;
    float3 color = lerp(base,rays.rgb,blur);
    // Black equipment and orange enemies stay distinct against white floors.
    float neutral = 1.-smoothstep(.18,.52,max(base.r,max(base.g,base.b))-min(base.r,min(base.g,base.b)));
    float exposure = smoothstep(.08,.52,l)*(.60+.40*neutral);
    color = max(0.,(color-.09)*1.14+.055);
    color *= 1.+exposure*(.48+.78*grade.y);
    float3 warm = float3(1.,.975,.925);
    color += warm*light*(.18+.28*grade.y)*(.36+.64*neutral);
    color = lerp(color,warm,smoothstep(.80,1.6,luminance(color))*.78*neutral);
    [branch] if (pixel.w>0.)
        color=lerp(color,float3(.93,.98,1.),speedLines((uv-grade.zw)*span.xy,pixel.w));
    return float4(lerp(base,saturate(color),grade.x*(1.-claw)),1.);
}
