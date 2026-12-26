// Four triangle strips, upper and lower HUD for each eye. The coordinates
// come from the actual stereo projections. The panel is premultiplied.
cbuffer Strip : register(b0) { float4 clip[4]; float top; };
Texture2D panel : register(t0);
SamplerState linearClamp : register(s0);

float4 vertex(uint id : SV_VertexID, out float2 uv : TEXCOORD0) : SV_Position
{
    uv = float2(id & 1, top + 0.5 * (id >> 1));
    return clip[id];
}

float4 pixel(float4 position : SV_Position, float2 uv : TEXCOORD0) : SV_Target
{
    return panel.Sample(linearClamp, uv);
}
