// A faint energy field: a thin tint, slow clouds and a few crawling arcs.
// place: metres from the middle of the doorway, and metres from the eye.
float4 params : register(c0);   // seconds, half size (m), overall strength

float hash(float2 p)
{
    float3 q = frac(p.xyx * 0.1031);
    q += dot(q, q.yzx + 33.33);
    return frac((q.x + q.y) * q.z);
}

float noise(float2 p)
{
    float2 i = floor(p), f = p - i;
    f = f * f * (3 - 2 * f);
    return lerp(lerp(hash(i), hash(i + float2(1, 0)), f.x),
                lerp(hash(i + float2(0, 1)), hash(i + 1), f.x), f.y);
}

// A bright thread where the noise crosses its middle value. It never gets thinner
// than about a pixel, so it doesn't shimmer from across the room.
float thread(float n, float width)
{
    float w = max(width, fwidth(n) * 1.2);
    return saturate(1 - abs(n - 0.5) / w) * saturate(width * 2.5 / w);
}

float4 main(float3 place : TEXCOORD0) : COLOR0
{
    float t = params.x;
    float2 p = place.xy;
    // Two slow layers bend the field, so nothing just slides past.
    float2 bend = float2(noise(p * 1.3 + float2(0, t * 0.35)), noise(p * 1.3 + float2(17 - t * 0.31, 5)));
    float2 q = p + (bend - 0.5) * 0.9;
    float cloud = noise(q * 1.1 + float2(3, -t * 0.22)) * 0.65 + noise(q * 2.7 + float2(t * 0.27, 9)) * 0.35;
    float wide = noise(q * 1.7 + float2(-t * 0.30, t * 0.18) + 31) * 0.72 + noise(q * 6.1 + float2(t * 0.9, 0)) * 0.28;
    float fine = noise(q * 3.1 + float2(t * 0.26, -t * 0.42) + 57) * 0.75 + noise(q * 9.0 - float2(0, t * 1.1)) * 0.25;
    // Each arc swells and fades along its length.
    float arcs = thread(wide, 0.022) * smoothstep(0.35, 0.75, noise(p * 0.9 + float2(t * 0.5, 71))) +
                 thread(fine, 0.026) * 0.55 * smoothstep(0.40, 0.80, noise(p * 1.4 - float2(t * 0.6, 13)));
    // It gathers a little where it meets the frame.
    float edge = params.y - max(abs(p.x), abs(p.y));
    float rim = exp(-max(edge, 0) * 7.0);

    float body = 0.055 + 0.075 * cloud + 0.10 * rim;
    float bright = saturate(arcs) * 0.26;
    float alpha = min(body + bright, 0.34) * params.z;
    float3 tint = lerp(float3(0.20, 0.62, 0.72), float3(0.72, 0.97, 1.0), saturate(bright * 4 + rim * 0.35));
    return float4(tint, alpha);
}