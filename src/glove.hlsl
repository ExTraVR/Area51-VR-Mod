sampler2D glove : register(s0);
float4 accent : register(c2);
float4 leftPatch : register(c3);
float4 rightPatch : register(c4);

// 1 inside a rectangle (soft 1-2% edge), 0 outside.
float RectangleFill(float2 uv, float2 centre, float2 halfSize)
{
    float2 edge = abs(uv-centre)-halfSize;
    return 1.0-smoothstep(-.012,.004,max(edge.x,edge.y));
}


float4 main(float2 uv : TEXCOORD0) : COLOR0
{
    // The retail hand diffuse only spans about 12-50% brightness (dark finger and palm pads,
    // fold lines over the back, the patch rim). Its own range is stretched to 0..1 first, so
    // all of that detail survives (user, Dec 10: "getting all the detail intended").
    float luminance = dot(tex2D(glove, uv).rgb, float3(0.2126, 0.7152, 0.0722));
    float detail = saturate((luminance-.16)*3.3);
    // The black we landed on (Dec 10) with the texture's shading in it; the pads go a little
    // darker. The brighter painted detail (fold ridges, finger lines, the patch rim) becomes a
    // lighter grey accent that pops on it (user, Dec 10).
    float accents = smoothstep(.35, .65, detail);
    float graphite = .0192 + .0336*detail + .13*accents;   // black 20% lighter (user, Dec 10)

    // Back-of-hand patch (user, Dec 10): black, with the NPC gloves' two horizontal
    // rectangles in a subtle carbon grey that stays close to the black glove.
    float2 leftUv = (uv-leftPatch.xy)*leftPatch.zw;
    float2 rightUv = (uv-rightPatch.xy)*rightPatch.zw;
    float2 inLeft = step(abs(leftUv-.5),.501);
    float2 panelUv = lerp(rightUv,leftUv,inLeft.x*inLeft.y);
    // Both rectangles fill the patch (user, Dec 10), 5% margins and a 5% gap between them;
    // the top one (high v) stays thinner than the bottom one.
    // 10% smaller about their centres (user, Dec 10).
    float panels = max(RectangleFill(panelUv,float2(.5,.30),float2(.405,.225)),
                       RectangleFill(panelUv,float2(.5,.775),float2(.405,.1575)));

    // A faint diagonal twill so the carbon reads as material, not paint.
    float twill = frac((panelUv.x+panelUv.y)*38.0);
    float weave = .0027*step(.5,twill);
    float carbon = .0306 + weave;   // 10% darker (user, Dec 10)   // darker, as subtle as the graphite accents (user, Dec 10)
    float patch = lerp(.005 + .006*detail, carbon, panels*accent.y);

    float tone = lerp(graphite,patch,accent.x);
    return float4(tone*.97,tone,tone*1.035,1);
}
