// Copyright 2022 Varjo Technologies Oy. All rights reserved.

#pragma once

#include <assert.h>
#include <algorithm>
#include <utility>
#include <fstream>
#include <codecvt>
#include <future>

#include <Varjo_types_d3d11.h>
#include <Varjo_d3d11.h>
#include <Varjo_layers.h>
#include <Varjo_math.h>

#include "MRCameraStream.hpp"
#include "FPSCalculator.hpp"

#include "d3dcompiler.h"
#include <d3d11_1.h>
#include <d3d12.h>
#pragma comment(lib, "d3d12.lib")
#include <directml.h>
#pragma comment(lib, "DirectML.lib")
#include <DirectXMath.h>
#include <DirectXPackedVector.h>

#include "onnxruntime_cxx_api.h"
#include "Varjo_types_datastream.h"
#include "dml_provider_factory.h"

//#include "RelightORT.hpp"
#include "MirrorWindow.hpp"

#define ALIGN_UP(x, align) (((x) + ((align) - 1)) & ~((align) - 1))

struct Options {
    varjo_ChannelFlag channels;
    varjo_StreamType streamType;
    bool useStereo{ true };
    bool showMirrorWindow{ false };
};

// Application that displays eye camera stream in a window.
// Update rate is limited by display VSYNC.
class StreamingApplication
{
public:
    StreamingApplication(varjo_Session* session, const Options& options, std::string model_path, std::string env_path);
    //StreamingApplication(varjo_Session*, const Options& options, const std::string modelPath);

    std::vector<char> loadFile(const std::string& filename);
    void run();
    void terminate();

private:
    bool hasChannel(size_t channelIndex) const;

    //! Returns frame number, if that is same for all channels.
    //! This is used to avoid partial left/right channel updates to output.
    std::optional<int64_t> getCommonFrameNumber() const;

    bool onFrameCallback();
    void onKeyCallback(unsigned int key);

    void updateTexture();

    void resetRenderResource();

    // 数据流处理/重光照 相关
    void createInterResource();
    void createConstantBuffer();
    void createYUVResource();
    void createOutputResource();
    void createComputeShader();
    void createSamplerState();
    void updateYUVSubresource();
    void updateConstantBuffer();

    // 渲染到varjo相关
    void initDeviceContext();
    void initViewports();
    void initSwapChains();
    void createColorUavSrv();

    // 基础通用
    varjo_Session* m_session{ nullptr };
    ID3D11DeviceContext* m_deviceContext{ nullptr };
    ID3D11Device* m_device{ nullptr };
    const varjo_ChannelFlag m_channels{};
    const size_t m_channelCount = 0;
    MRCameraStream m_stream;
    varjo_StreamConfig m_streamConfig{};
    std::array<DataStreamer::Frame, 2> m_frame;
    std::array<bool, 2> m_validFrame{};
    int64_t m_frameNumber = 0;
    FPSCalculator m_fpsCalculator;
    bool m_terminated{ false };
    bool m_enableRelight{ false };
    
    // 数据流处理/重光照 相关
    std::string m_modelPath;
    class RelightORT {
    public:
        RelightORT() = delete;
        RelightORT(const std::string modelPath, std::string env_path, const StreamingApplication* pStreamingApplication);
        ~RelightORT();

        void inference();

        /*
        * 从本地文件中读取内容，后续可以参考改成读ue来的环境光文件的函数
        */
        std::vector<std::string> loadNames(const std::string path);
        const float* GetOutputPtr();
        int getInputHeight() { return m_inputNodeShape[0][2]; };
        int getInputWidth() { return m_inputNodeShape[0][3]; };
        int getOutputHeight() { return m_outputNodeShape[0][2]; };
        int getOutputWidth() { return m_outputNodeShape[0][3]; };
        bool useFloat16Model() { return m_useFloat16Model; };

    public:
        Microsoft::WRL::ComPtr<ID3D11UnorderedAccessView> m_d3d11InputBufferUnorderedAccessView;
        Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> m_d3d11OutputBufferResourceView;
        Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> m_d3d11EnvShBufferResourceView;
    private:
        const StreamingApplication* m_pStreamingApplication = nullptr;
        std::wstring charToWstring(const char* str);
        bool m_initialized{ false };

        // ort session
        Ort::Env m_env; // Ort::Env 类表示 ONNX Runtime 的运行环境，包括线程池、内存分配器等
        Ort::SessionOptions m_sessionOptions; //Ort::SessionOptions 类是一个包含用于配置如何运行 ONNX model 的选项的类
        Ort::Session m_session{ nullptr }; //Ort::Session 类表示一个运行 ONNX Model 的会话对象
        const OrtDmlApi* m_dmlApi;
        ONNXTensorElementDataType m_type;
        bool m_useFloat16Model{ false };

        // 输入输出节点信息
        std::vector<Ort::AllocatedStringPtr> m_inputNamePtr;
        std::vector<const char*> m_inputNodeName;
        std::vector<Ort::AllocatedStringPtr> m_outputNamePtr;
        std::vector<const char*> m_outputNodeName;
        std::vector<std::vector<int64_t>> m_inputNodeShape;
        std::vector<std::vector<int64_t>> m_outputNodeShape;
        int64_t m_inputSize{ -1 };
        int64_t m_outputSize{ -1 };
        int64_t m_envShSize{ -1 };
        std::vector<Ort::Value> m_outputTensors;
        size_t m_inputDataByteCount;
        size_t m_outputDataByteCount;
        size_t m_envShByteCount;

        // 输入输出绑定d3d11buffer
        Microsoft::WRL::ComPtr<ID3D11Buffer> m_d3d11InputBuffer;
        Microsoft::WRL::ComPtr<ID3D11Buffer> m_d3d11OutputBuffer;
        Microsoft::WRL::ComPtr<ID3D11Buffer> m_d3d11EnvShBuffer;
        
        Microsoft::WRL::ComPtr<ID3D12Device> m_d3d12Device;
        Microsoft::WRL::ComPtr<IDMLDevice> m_dmlDevice;
        Microsoft::WRL::ComPtr<IDXGIResource> m_dxgiResource;
        Microsoft::WRL::ComPtr<ID3D12Resource> m_d3d12InputBuffer;
        Microsoft::WRL::ComPtr<ID3D12Resource> m_d3d12OutputBuffer;
        Microsoft::WRL::ComPtr<ID3D12Resource> m_d3d12EnvShBuffer;
        Microsoft::WRL::ComPtr<ID3D12CommandQueue> m_commandQueue;
        Microsoft::WRL::ComPtr<ID3D12Fence> m_fence;
        HANDLE m_fenceEventHandle;
        UINT64 m_currentFenceValue = 0;
        void* m_dmlInputAllocation = nullptr;
        void* m_dmlOutputAllocation = nullptr;
        void* m_dmlEnvShAllocation = nullptr;
        Ort::IoBinding m_ioBinding{ nullptr };
        Ort::Value m_inputTensor{ nullptr };
        Ort::Value m_outputTensor{ nullptr };
        Ort::Value m_envShTensor{ nullptr };
        

    };
    std::unique_ptr<RelightORT> m_relightOrt;
    struct RenderResource {
        struct ConstantBufferStruct {
            glm::mat4x4 inverseProjectionLeft; // 逆投影矩阵 64 不需要每轮更新
            glm::mat4x4 inverseProjectionRight; // 64
            glm::mat4x4 extrinsicsLeft; // 外参 64
            glm::mat4x4 extrinsicsRight; // 64
            float principalPointXLeft; // 8
            float principalPointYLeft; // 8
            float focalLengthXLeft; // 8
            float focalLengthYLeft; // 8
            float distortionCoefficientsLeft[8]; // 32
            float principalPointXRight; // 8
            float principalPointYRight; // 8
            float focalLengthXRight; // 8
            float focalLengthYRight; // 8
            float distortionCoefficientsRight[8]; // 32
            glm::ivec2 rawDataSize; // 8
            glm::ivec2 interShape; // 8
        };
        ComPtr<ID3D11Texture2D> texture;
        ComPtr<ID3D11Texture2D> stagingTexture;
        ComPtr<ID3D11Texture2D> yLeftTexture;
        ComPtr<ID3D11Texture2D> uvLeftTexture;
        ComPtr<ID3D11Texture2D> yRightTexture;
        ComPtr<ID3D11Texture2D> uvRightTexture;
        ComPtr<ID3D11ShaderResourceView> resourceView;
        ComPtr<ID3D11ShaderResourceView> yLeftResourceView;
        ComPtr<ID3D11ShaderResourceView> uvLeftResourceView;
        ComPtr<ID3D11ShaderResourceView> yRightResourceView;
        ComPtr<ID3D11ShaderResourceView> uvRightResourceView;
        ComPtr<ID3D11Texture2D> interTexture;
        ComPtr<ID3D11UnorderedAccessView> interUnorderedAccessView;
        ComPtr<ID3D11ShaderResourceView> interResourceView;
        ComPtr<ID3D11UnorderedAccessView> unorderedAccessView;
        ComPtr<ID3D11ComputeShader> rectifyComputeShader;
        ComPtr<ID3D11ComputeShader> formatConvertComputeShader;
        ComPtr<ID3D11Buffer> id3d11ConstantBuffer;
        ConstantBufferStruct constantBufferData;

        glm::ivec2 dimensions{ 0, 0 };
    };
    RenderResource m_renderResource;
    glm::ivec2 m_interShape{ 0, 0 }; // (width, height) 两眼
    
    Microsoft::WRL::ComPtr<ID3D11ComputeShader> m_postProcessComputeShader;


    // 渲染到varjo相关
    static constexpr double c_nearClipDistance = .1;
    static constexpr double c_farClipDistance = 1000.;

    bool m_useStereo{ true };
    bool m_showMirrorWindow{ false };
	int m_viewCount{ 2 };
    std::vector<varjo_Viewport> m_viewPorts; // 包含有宽度高度的信息
    varjo_SwapChain* m_colorSwapChain{ nullptr };
    glm::ivec2 m_colorTextureSize;
    int m_numberOfTexturesInColorSwapChain;
    std::vector<ID3D11Texture2D*> m_colorTextures; // 纹理vector
    std::vector<ID3D11UnorderedAccessView*> m_colorUAVs; // uav的vector
    //std::vector<ID3D11RenderTargetView*> m_colorRVTs; // rvt的vector
    std::unique_ptr<MirrorWindow> m_mirrorWindow; // 镜像交换链
    std::vector<varjo_LayerMultiProjView> m_layerMultiProjViews;
    varjo_FrameInfo* m_frameInfo;
    int m_swapChainTextureIndex;
    ComPtr<ID3D11SamplerState> m_samplerState;

    glm::mat4 m_inverseProjMatrixLeft;
    glm::mat4 m_inverseProjMatrixRight;

};
