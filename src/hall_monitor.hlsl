// The screen vertices carry the left eye's homogeneous image coordinates.
sampler2D leftEye : register(s0);

float4 main(float3 source : TEXCOORD0) : COLOR0
{
    return tex2D(leftEye, source.xy / source.z);
}
