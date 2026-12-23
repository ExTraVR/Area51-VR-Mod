// v0.1.66 (user, Dec 19: keep the game's own scanner arm and its animation, but
// in the colours of the mod's responder arms). The game's sleeve texture is
// read for its painted detail only: bright fabric becomes the suit's olive grey,
// the dark seams, pads and the elbow joint become the gloves' charcoal black.
// v0.1.67 (user: darker, to match the mod's arms): fabric about 40% darker.
// c5.x = 1 for the inside pass (back faces): a flat dark interior, so the
// hollow sleeve reads as solid instead of showing its inner texture.
sampler2D sleeve : register(s0);
float4 inside : register(c5);

float4 main(float2 uv : TEXCOORD0, float4 light : COLOR0) : COLOR0
{
    float4 texel = tex2D(sleeve, uv);
    float luminance = dot(texel.rgb, float3(0.2126, 0.7152, 0.0722));
    float detail = saturate((luminance - .12) * 2.2);
    // v0.1.73 (user: this arm changes colour a lot walking into different
    // light). The suit is lit by one fixed light with a small range (.13-.30,
    // hazmat.cpp Skin), never by the level's lights. The game's vertex light
    // (level lights, their colours) now only shapes the arm a little.
    float lit = saturate(dot(light.rgb, float3(.333, .333, .333)) * 2.0);
    float shade = .88 + .12 * lit;
    float3 fabric = float3(.97, 1.0, .83) * (.09 + .13 * detail) * shade;
    float3 joint = (.02 + .02 * detail).xxx;
    float amount = smoothstep(.12, .30, detail);
    float3 colour = lerp(joint, fabric, amount);
    colour = lerp(colour, float3(.018, .018, .016), inside.x);
    return float4(colour, texel.a);
}
