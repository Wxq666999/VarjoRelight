Texture2D<float4> interTexture : register(t4);
RWTexture2D<float4> outputTexture : register(u0);
SamplerState samplerState : register(s0); // °ó¶¨µ½ s0 ¼Ä´æÆ÷

float3 LinearToSRGB(float3 color)
{
    return saturate(color <= 0.0031308 ? color * 12.92 : pow(color, 1.0 / 2.4) * 1.055 - 0.055);
}

[numthreads(16, 16, 1)]
void main(uint3 DTid : SV_DispatchThreadID)
{
    uint w;
    uint h;
    outputTexture.GetDimensions(w, h);
    float2 uv = float2(DTid.xy) / float2(w, h);

    float4 color = interTexture.SampleLevel(samplerState, uv, 0);
    outputTexture[DTid.xy] = color;
    //float3 color = interTexture.SampleLevel(samplerState, uv, 0).rgb;
    //outputTexture[DTid.xy] = float4(LinearToSRGB(color), 1.0f);

}
