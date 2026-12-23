// Graphite and black gloves (user, Dec 10; GloveStyle=2; olive drab at first), from the game's own hazmat glove texture
// (HUMAN_HAND_DIFF_001). Its brightness range (about 12-50%) is stretched to 0..1 so its painted
// detail is kept: the dark finger and palm pads, the deep folds and the cuff become black, the
// rest olive drab shaded by the texture. The back-of-hand patch is black.
sampler2D glove : register(s0);
float4 accent : register(c2);   // x = 1 on the back-of-hand patch

float4 main(float2 uv : TEXCOORD0) : COLOR0
{
    float luminance = dot(tex2D(glove, uv).rgb, float3(0.2126, 0.7152, 0.0722));
    float detail = saturate((luminance-.16)*3.3);
    float3 black = (.022 + .03*detail).xxx;
    // The glove: the patch's black, 25% lighter, neutral grey (user, Dec 10; graphite before).
    float3 olive = black * 1.25;
    float amount = smoothstep(.10, .22, detail) * (1.0-accent.x);
    return float4(lerp(black, olive, amount), 1);
}