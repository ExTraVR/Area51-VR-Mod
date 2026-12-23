// The game's own hazmat glove texture (HUMAN_HAND_DIFF_001), unchanged: the game draws
// the gloves with the texture alone (stage-0 SELECTARG1), so this matches it (BlackGloves=0).
sampler2D glove : register(s0);
float4 main(float2 uv : TEXCOORD0) : COLOR0
{
    return float4(tex2D(glove, uv).rgb, 1);
}
