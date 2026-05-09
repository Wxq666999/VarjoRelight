RWTexture2D<float4> interTexture : register(u0);
#if USE_FLOAT16
    Buffer<half> floatBuffer : register(t4);
#else
    Buffer<float> floatBuffer : register(t4);
#endif

struct Float12 {
    float principalPointX; // 4
    float principalPointY; // 4
    float focalLengthX; // 4
    float focalLengthY; // 4
    float e0; // distortionCoefficients
    float e1;
    float e2;
    float e3;
    float e4;
    float e5;
    float padding0;
    float padding1;
};
cbuffer ConstantBuffer : register(b0)
{
    float4x4 inverseProjectionLeft; // 逆投影矩阵 64
    float4x4 inverseProjectionRight; // 64
    float4x4 extrinsicsLeft; // 外参 64
    float4x4 extrinsicsRight; // 64
    Float12 intrinsicsLeft; // 内参 48
    Float12 intrinsicsRight; // 64
    uint2 rawDataSize; // 8
    uint2 interShape; // 8
};

float3 ToneMap(float3 color)
{
    // 1. Apply ReLU (Rectified Linear Unit), ensuring color components are not negative.
    // torch.relu(img) -> max(0, color)
    color = max(float3(0.0, 0.0, 0.0), color);

    // 2. Define the constants for the tone mapping curve.
    static const float a = 2.51;
    static const float b = 0.03;
    static const float c = 2.43;
    static const float d = 0.59;
    static const float e = 0.14;

    // 3. Apply the tone mapping formula.
    // In HLSL, arithmetic operations on vectors (like float3) are performed
    // component-wise, which matches the behavior of PyTorch on tensors.
    float3 ldr = (color * (a * color + b)) / (color * (c * color + d) + e);

    return ldr;
}

[numthreads(16, 16, 1)]
void main(uint3 DTid : SV_DispatchThreadID)
{

    uint2 pixelCoord = DTid.xy;
    uint planeStride =  interShape.x *  interShape.y;
    uint pixelIndex = pixelCoord.y * interShape.x + pixelCoord.x;

    float r = floatBuffer[pixelIndex];                 // R 平面
    float g = floatBuffer[pixelIndex + planeStride];   // G 平面 (跳过 R)
    float b = floatBuffer[pixelIndex + planeStride * 2]; // B 平面 (跳过 R+G)
    interTexture[pixelCoord] = float4(r, g, b, 1.0f);

    // 要不要tonemap
    // interTexture[pixelCoord] = float4(ToneMap(float3(r, g, b)), 1.0f);
}
