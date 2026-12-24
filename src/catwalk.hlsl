// The floor and cage are in the opaque queue, ahead of some of the shaft.
// An ordinary translucent wire gets overwritten when the wall draws later.
// Quantize coverage over a fixed 8x8 pattern in the film image. Each sample
// either keeps the wire and its depth, or lets the scene through unchanged.
sampler2D panel : register(s0);

float rank2(float2 bit)
{
    return dot(bit, float2(2,3)) - 4 * bit.x * bit.y;
}

float4 main(float2 uv : TEXCOORD0, float4 light : COLOR0, float2 pos : VPOS) : COLOR0
{
    float4 sample = tex2D(panel, uv);
    float2 p = floor(pos);
    float2 halfP = floor(p * .5);
    float2 quarterP = floor(p * .25);
    float rank = 16 * rank2(p - 2 * halfP)
               +  4 * rank2(halfP - 2 * quarterP)
               +      rank2(quarterP - 2 * floor(p * .125));
    clip(sample.a - (rank + .5) / 64);
    // Keep the original texture and vertex lighting on the surviving wires.
    return float4(sample.rgb * saturate(2 * light.rgb), 1);
}
