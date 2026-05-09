// 纹理绑定
// 在 HLSL 着色器中，纹理中的每个像素值都会被转换为 [0, 1] 范围内的浮点值
Texture2D<float> yLeftTexture : register(t0);
Texture2D<float2> uvLeftTexture : register(t1);
Texture2D<float> yRightTexture : register(t2);
Texture2D<float2> uvRightTexture : register(t3);
RWTexture2D<float4> interTexture : register(u0);
SamplerState samplerState : register(s0);
#ifdef ENABLE_RELIGHT
#if USE_FLOAT16
    RWBuffer<half> floatBuffer : register(u1);
#else
    RWBuffer<float> floatBuffer : register(u1);
#endif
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

float2 getSampleCoordOmniDir(Float12 intrinsics, float4 dir, float srcAspect)
{
    // Extract omnidir specific parameters from distortionCoefficients.
    // Radial distortion parameters.
    float2 K = float2(intrinsics.e0, intrinsics.e1);
    float skew = intrinsics.e2;
    float xi = intrinsics.e3;
    // Tangential distortion parameters
    float2 P = float2(intrinsics.e4, intrinsics.e5);
    float2 F = float2(intrinsics.focalLengthX, intrinsics.focalLengthY);
    float2 C = float2(intrinsics.principalPointX, intrinsics.principalPointY);

    float2 V = dir.xy / (dir.z + xi);
    float r2 = dot(V, V);
    float r4 = r2 * r2;

    float radialDistortion = dot(K, float2(r2, r4));
    float2 Vxy2 = float2(2.0f * V.x * V.y, 2.0f * V.x * V.y);
    float2 tangentialDistortion = float2(
        P.y * (r2 + 2.0f * V.x * V.x) + P.x * Vxy2.x,
        P.x * (r2 + 2.0f * V.y * V.y) + P.y * Vxy2.y
    );

    // Apply radial and tangential distortion.
    float2 xyD = V * (1.0f + radialDistortion) + tangentialDistortion;

    float2 U = xyD * F + C;
    // Apply skew.
    U.x += skew * xyD.y;
    U.y = ((U.y - 0.5f) / srcAspect) + 0.5f;

    return U;
}

float3 YUVToRGB(float Y, float U, float V)
{
    // Convert YUV to RGB
    float C = (Y * 255.0f) - 16.0f; // Y ??? [0,1] -> [16,235]
    float D = (U * 255.0f) - 128.0f; // U ??? [0,1] -> [-128,127]
    float E = (V * 255.0f) - 128.0f; // V ??? [0,1] -> [-128,127]

    float R = clamp((298.0f * C + 409.0f * E + 128.0f) / 256.0f, 0.0f, 255.0f) / 255.0f;
    float G = clamp((298.0f * C - 100.0f * D - 208.0f * E + 128.0f) / 256.0f, 0.0f, 255.0f) / 255.0f;
    float B = clamp((298.0f * C + 516.0f * D + 128.0f) / 256.0f, 0.0f, 255.0f) / 255.0f;

    return float3(R, G, B); // ??? [0,1] ??
}

float2 pixelToNDC(uint2 pixel, uint2 viewportSize)
{
    return (float2(pixel) + 0.5f) / float2(viewportSize) * float2(2.0f, -2.0f) + float2(-1.0f, 1.0f);
}

float4 getViewDir(float2 ndcCoord, float4x4 inverseProjection)
{
   
    float4 dispCoordStart = float4(ndcCoord, -0.5f, 1.0f);
    float4 dispCoordEnd = float4(ndcCoord, 0.5f, 1.0f);

    float4 viewPosStart = mul(inverseProjection, dispCoordStart);
    float4 viewPosEnd = mul(inverseProjection, dispCoordEnd);

    return float4(normalize(viewPosEnd.xyz / viewPosEnd.w - viewPosStart.xyz / viewPosStart.w), 0.0f);
}

[numthreads(16, 16, 1)]
void main(uint3 DTid : SV_DispatchThreadID)
{
    uint2 coords = DTid.xy; // 当前线程的纹理坐标
    
    matrix flipYZ = (matrix(
        1.0f, 0.0f, 0.0f, 0.0f,
        0.0f, -1.0f, 0.0f, 0.0f,
        0.0f, 0.0f, -1.0f, 0.0f,
        0.0f, 0.0f, 0.0f, 1.0f));
 
    float Y = 0.298f;
    float2 UV = float2(0.3545f, 0.99f);
    
    uint midline = interShape.x >> 1;
    if (coords.x < midline) // 从左眼YUV采样
    {
        float2 ndcCoord = pixelToNDC(coords, interShape >> uint2(1, 0));
        float4 viewRayDir = getViewDir(ndcCoord, inverseProjectionLeft);
        float4 cameraRayDir = mul(extrinsicsLeft, mul(flipYZ, viewRayDir));
        float2 sampleCoord = getSampleCoordOmniDir(intrinsicsLeft, cameraRayDir, float(rawDataSize.x) / float(rawDataSize.y));
        Y = yLeftTexture.SampleLevel(samplerState, sampleCoord, 0);
        UV = uvLeftTexture.SampleLevel(samplerState, sampleCoord, 0);     
    } 
    else // 从右眼YUV采样
    {
        coords = coords - uint2(midline, 0);
        float2 ndcCoord = pixelToNDC(coords, interShape >> uint2(1, 0));
        float4 viewRayDir = getViewDir(ndcCoord, inverseProjectionRight);
        float4 cameraRayDir = mul(extrinsicsRight, mul(flipYZ, viewRayDir));
        float2 sampleCoord = getSampleCoordOmniDir(intrinsicsRight, cameraRayDir, float(rawDataSize.x) / float(rawDataSize.y));
        Y = yRightTexture.SampleLevel(samplerState, sampleCoord, 0);
        UV = uvRightTexture.SampleLevel(samplerState, sampleCoord, 0);
    }
    
    float3 rgb = YUVToRGB(Y, UV.x, UV.y);

    interTexture[DTid.xy] = float4(rgb, 1.0f);
#ifdef ENABLE_RELIGHT
    // buffer输出的逻辑 chw布局
    uint2 pixelCoord = DTid.xy;
    uint width = interShape.x;         // 图像宽度
    uint height = interShape.y;   // 图像总高度
    uint pixelSpatialIdx = pixelCoord.y * width + pixelCoord.x;
    uint planeStride = width * height; // 计算“平面跨度” (Plane Stride), 也就是一个通道包含多少个 float
    floatBuffer[pixelSpatialIdx] = rgb.x; 
    floatBuffer[pixelSpatialIdx + planeStride] = rgb.y; 
    floatBuffer[pixelSpatialIdx + planeStride * 2] = rgb.z;
#endif
    // hwc布局
    // uint pixelIndex = pixelCoord.y * interShape.x + pixelCoord.x;
    // uint baseIdx = pixelIndex * 3; // 每个像素占用 3 个连续的 float
    // floatBuffer[baseIdx + 0] = rgb.x; // R
    // floatBuffer[baseIdx + 1] = rgb.y; // G
    // floatBuffer[baseIdx + 2] = rgb.z; // B
}
