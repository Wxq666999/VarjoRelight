// Copyright 2022 Varjo Technologies Oy. All rights reserved.

#include "StreamingApplication.hpp"
#include <glm/gtx/matrix_operation.hpp>
#include <iostream>
#include <Globals.hpp>

namespace {
    ComPtr<IDXGIAdapter> getAdapter(varjo_Luid luid)
    {
        ComPtr<IDXGIFactory> factory = nullptr;

        const HRESULT hr = CreateDXGIFactory1(IID_PPV_ARGS(&factory));
        if (SUCCEEDED(hr)) {
            UINT i = 0;
            while (true) {
                ComPtr<IDXGIAdapter> adapter = nullptr;
                if (factory->EnumAdapters(i++, &adapter) == DXGI_ERROR_NOT_FOUND) break;
                DXGI_ADAPTER_DESC desc;
                if (SUCCEEDED(adapter->GetDesc(&desc)) && desc.AdapterLuid.HighPart == luid.high && desc.AdapterLuid.LowPart == luid.low) {
                    return adapter;
                }
            }
        }
        return nullptr;
    }

    glm::mat4 doubleMatrixToGLMMatrix(const double* dMatrix)
    {
        glm::mat4 result{};
        float* dst = glm::value_ptr(result);

        for (int i = 0; i < 16; ++i) dst[i] = static_cast<float>(dMatrix[i]);
        
        return result;
    }
}


StreamingApplication::StreamingApplication(varjo_Session* session, const Options& options, std::string model_path, std::string env_path)
    : m_session(session)
    , m_channels(options.channels)
    , m_showMirrorWindow(options.showMirrorWindow)
    , m_useStereo(options.useStereo)
    , m_channelCount((hasChannel(0) ? 1 : 0) + (hasChannel(1) ? 1 : 0))
    , m_stream(session, options.channels, options.streamType)
    , m_fpsCalculator(std::chrono::seconds(3))  // Update FPS stats every 3s
    , m_enableRelight(!model_path.empty())
{

    initDeviceContext();
    initViewports();
    initSwapChains();
    createColorUavSrv();
    
    // 初始化relightOrt
    if (m_enableRelight)
    {

        m_relightOrt = std::make_unique<RelightORT>(model_path, env_path, this);
        m_interShape.x = m_relightOrt->getInputWidth();
        m_interShape.y = m_relightOrt->getInputHeight();
    }
    else {
		// 不使用重光照时， 中间纹理大小设为和输出纹理一样大
		m_interShape.x = m_colorTextureSize.x;
		m_interShape.y = m_colorTextureSize.y;
	}

    // 编译三个着色器
    createComputeShader();

    m_layerMultiProjViews.resize(m_viewCount); // 初始化varjo_LayerMultiProjView
	for (int i = 0; i < m_viewCount; ++i) { // 绑定layer中的视图
		const varjo_Viewport& viewport = m_viewPorts[i];
        m_layerMultiProjViews[i].viewport = varjo_SwapChainViewport{ m_colorSwapChain, viewport.x, viewport.y, viewport.width, viewport.height, 0 };
	}

    if (m_showMirrorWindow) {
    	m_mirrorWindow = std::make_unique<MirrorWindow>(m_session, m_deviceContext, m_device, m_useStereo);
    }

    m_frameInfo = varjo_CreateFrameInfo(m_session); // 帧信息，每一帧都会调用varjo_WaitSync(session, frameInfo)来填充

}


void StreamingApplication::run()
{
    // Get stream configuration
    const auto optStreamConfig = m_stream.getConfig();
    if (!optStreamConfig) {
        LOG_ERROR("Could not find eye camera stream");
        return;
    }

    m_streamConfig = *optStreamConfig;
    
    // Start streaming
    m_stream.startStream();

    // Deinit logger
    LOG_DEINIT();

    while (!m_terminated) {
        onFrameCallback();
        // std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }

    // stop
    resetRenderResource();
}

void StreamingApplication::terminate()
{
    m_stream.stopStream();
}

bool StreamingApplication::hasChannel(size_t channelIndex) const { return (m_channels & (1ull << channelIndex)) != 0; }

std::optional<int64_t> StreamingApplication::getCommonFrameNumber() const
{
    std::optional<int64_t> frameNumber;
    for (size_t channelIndex = 0; channelIndex < m_frame.size(); ++channelIndex) {
        if (hasChannel(channelIndex)) {
            if (!m_validFrame[channelIndex]) {
                return {};
            }

            if (frameNumber.has_value() && (frameNumber.value() != m_frame[channelIndex].metadata.streamFrame.frameNumber)) {
                return {};
            }

            frameNumber = m_frame[channelIndex].metadata.streamFrame.frameNumber;
        }
    }

    return frameNumber;
}

bool StreamingApplication::onFrameCallback()
{
	if (m_showMirrorWindow) {
		if (m_mirrorWindow->getWindow()) {
			if (!m_mirrorWindow->getWindow()->runEventLoop()) {
                m_terminated = true;
                //exit(0);
			}
        } 
	}

	// Waits for the best moment to start rendering next frame (can be executed in another thread)
	varjo_WaitSync(m_session, m_frameInfo); // TODO: 多线程?

    // Fetch mr camera frames
    std::optional<int64_t> frameNumber;
    for (size_t channelIndex = 0; channelIndex < m_frame.size(); ++channelIndex) {
        if (!hasChannel(channelIndex)) {
            continue;
        }
        constexpr bool keepLatestFrame = true;  // Don't discard latest frame
        m_validFrame[channelIndex] = m_stream.getLatestFrame(m_frame[channelIndex], channelIndex, keepLatestFrame);

		if (!m_validFrame[channelIndex]) {
            frameNumber = {};
            continue;
		}
		if (frameNumber.has_value() && (frameNumber.value() != m_frame[channelIndex].metadata.streamFrame.frameNumber)) {
            frameNumber = {};
            continue;
		}
		frameNumber = m_frame[channelIndex].metadata.streamFrame.frameNumber;            
    }

    // 满足条件再更新纹理并渲染到varjo
	if (frameNumber.has_value() && (frameNumber.value() != m_frameNumber)) {

		m_frameNumber = frameNumber.value();

		// Indicates to the compositor that application is about to
	    // start real rendering work for the frame (has to be executed in the render thread)
		varjo_BeginFrameWithLayers(m_session);

		// Locks swap chain image and gets the current texture index
		// within the swap chain the application should render to
		varjo_AcquireSwapChainImage(m_colorSwapChain, &m_swapChainTextureIndex);

		// 更新v矩阵p矩阵
		for (int i = 0; i < m_viewCount; i++) {
			varjo_FovTangents tangents = varjo_GetFovTangents(m_session, i);
			varjo_Matrix varjoProjectionMatrix = varjo_GetProjectionMatrix(&tangents);
			varjo_UpdateNearFarPlanes(varjoProjectionMatrix.value, varjo_ClipRangeZeroToOne, c_nearClipDistance, c_farClipDistance);
			const glm::mat4 projectionMatrix = doubleMatrixToGLMMatrix(varjoProjectionMatrix.value);
			if (i == 0) m_inverseProjMatrixLeft = glm::inverse(projectionMatrix);
			else m_inverseProjMatrixRight = glm::inverse(projectionMatrix);

			std::copy(varjoProjectionMatrix.value, varjoProjectionMatrix.value + 16, m_layerMultiProjViews[i].projection.value);
			std::copy(m_frameInfo->views[i].viewMatrix, m_frameInfo->views[i].viewMatrix + 16, m_layerMultiProjViews[i].view.value);
		}

		updateTexture();

        if (m_showMirrorWindow) {
            m_mirrorWindow->drawMirrorWindow();
        }

	    varjo_LayerMultiProj multiProjectionLayer{
	    {varjo_LayerMultiProjType, varjo_LayerFlagNone}, varjo_SpaceLocal, static_cast<int32_t>(m_viewCount), m_layerMultiProjViews.data() };
	    std::array<varjo_LayerHeader*, 1> layers = { &multiProjectionLayer.header };
	    varjo_SubmitInfoLayers submitInfoLayers{ m_frameInfo->frameNumber, 0, m_colorSwapChain != nullptr ? 1 : 0, layers.data() };

	    // Unlocks swapchain image
	    varjo_ReleaseSwapChainImage(m_colorSwapChain);
	    varjo_EndFrameWithLayers(m_session, &submitInfoLayers);

	}

    // Update FPS statistics, if new data is available
    const auto optStatsUpdate = m_fpsCalculator.getStatsUpdate();
    if (optStatsUpdate.has_value()) { // 统计帧率
        LOG_INFO("FPS: %s", std::to_string(lround(optStatsUpdate->fps)).c_str());
    }

	// lastFrameTime = frameInfo->displayTime;

	{
		varjo_Error err = varjo_GetError(m_session);
		if (err != varjo_NoError) {
			printf("error: %s\n", varjo_GetErrorDesc(err));
            std::abort();
		}
	}


    return true;
}

void StreamingApplication::onKeyCallback(unsigned int key)
{
    switch (key) {
    case VK_ESCAPE: terminate(); break;
    case VK_SPACE: m_stream.requestSnapshot(); break;
    }
}


void StreamingApplication::updateTexture()
{
    m_fpsCalculator.frameReceived(m_frameNumber);

    for (size_t channelIndex = 0; channelIndex < m_frame.size(); ++channelIndex) {
        if (hasChannel(channelIndex)) {
            assert(m_frame[channelIndex].metadata.bufferMetadata.format == varjo_TextureFormat_NV12);
            assert((m_frame[channelIndex].metadata.bufferMetadata.width == m_streamConfig.width) &&
                (m_frame[channelIndex].metadata.bufferMetadata.height == m_streamConfig.height));
        }
    }

    // We'll tile channels horizontally    
    if (m_renderResource.dimensions != m_interShape) // 用于初始化的
    {
        m_renderResource.dimensions = m_interShape;

        //resetRenderResource
        createInterResource(); // 接受校正图像、制作网络输入
        createConstantBuffer();
        createYUVResource();
        createSamplerState();

        // 绑定常量缓冲区
        m_deviceContext->CSSetConstantBuffers(0, 1, m_renderResource.id3d11ConstantBuffer.GetAddressOf()); // 常量缓冲区
        // 绑定 rsv
        ID3D11ShaderResourceView* srvs[] = {
            m_renderResource.yLeftResourceView.Get(),
            m_renderResource.uvLeftResourceView.Get(),
            m_renderResource.yRightResourceView.Get(),
            m_renderResource.uvRightResourceView.Get() };
        m_deviceContext->CSSetShaderResources(0, 4, srvs);
        // 绑定采样器
        m_deviceContext->CSSetSamplers(0, 1, m_samplerState.GetAddressOf());
    }
    else {
        // Update staging texture contents
        auto& bufferMeta0 = m_frame[0].metadata.bufferMetadata;
        auto& bufferMeta1 = m_frame[1].metadata.bufferMetadata;

        updateYUVSubresource();

        updateConstantBuffer();

        // convertDistortedYUVToRectifiedRGBA着色器，校正结果放中间纹理
        m_deviceContext->CSSetShader(m_renderResource.rectifyComputeShader.Get(), nullptr, 0);
        m_deviceContext->CSSetUnorderedAccessViews(0, 1, m_renderResource.interUnorderedAccessView.GetAddressOf(), nullptr);
        if (m_enableRelight) 
        {
            m_deviceContext->CSSetUnorderedAccessViews(1, 1, m_relightOrt->m_d3d11InputBufferUnorderedAccessView.GetAddressOf(), nullptr); // 绑定
        }
        m_deviceContext->Dispatch((m_interShape.x + 15) / 16, (m_interShape.y + 15) / 16, 1);

        // auto preprocess_start = std::chrono::high_resolution_clock::now();
        // 过网络
        if (m_enableRelight)
        {
            m_relightOrt->inference();
            // auto preprocess_end = std::chrono::high_resolution_clock::now();
            // auto preprocess_ms = std::chrono::duration_cast<std::chrono::milliseconds>(preprocess_end - preprocess_start).count();
            // std::cout << preprocess_ms << std::endl;
            // 后处理几算着色器
            m_deviceContext->CSSetShader(m_postProcessComputeShader.Get(), nullptr, 0);
            m_deviceContext->CSSetShaderResources(4, 1, m_relightOrt->m_d3d11OutputBufferResourceView.GetAddressOf());
            m_deviceContext->CSSetUnorderedAccessViews(0, 1, m_renderResource.interUnorderedAccessView.GetAddressOf(), nullptr);
            m_deviceContext->Dispatch((m_interShape.x + 15) / 16, (m_interShape.y + 15) / 16, 1);
        }
        // 绑定运行 最终纹理生成 着色器
        m_deviceContext->CSSetShader(m_renderResource.formatConvertComputeShader.Get(), nullptr, 0);
        // 为了写入 最终纹理， 得将中间纹理uav释放，绑定成rsv的4槽
        m_deviceContext->CSSetUnorderedAccessViews(0, 1, &m_colorUAVs[m_swapChainTextureIndex], nullptr);
        m_deviceContext->CSSetShaderResources(4, 1, m_renderResource.interResourceView.GetAddressOf());

        m_deviceContext->Dispatch((m_colorTextureSize.x + 15) / 16, (m_colorTextureSize.y + 15) / 16, 1);

        ID3D11UnorderedAccessView* nullUAV = nullptr;
        ID3D11ShaderResourceView* nullSRV = nullptr;
        m_deviceContext->CSSetShaderResources(4, 1, &nullSRV);
        m_deviceContext->CSSetUnorderedAccessViews(0, 1, &nullUAV, nullptr);

    }
}

std::vector<char> StreamingApplication::loadFile(const std::string& filename)
{
    std::vector<char> data;
    std::ifstream file(filename, std::ios::binary);
    if (file) {
        file.seekg(0, std::ios::end);
        size_t size = static_cast<size_t>(file.tellg());
        file.seekg(0, std::ios::beg);
        data.resize(size);
        if (!file.read(data.data(), size)) {
            LOG_ERROR("Loading file failed: %s", filename.c_str());
        }
    }
    else {
        LOG_ERROR("Opening file failed: %s", filename.c_str());
    }
    return data;
}

void StreamingApplication::resetRenderResource() {
    m_renderResource.texture.Reset();
    m_renderResource.stagingTexture.Reset();
    m_renderResource.yLeftTexture.Reset();
    m_renderResource.uvLeftTexture.Reset();
    m_renderResource.yRightTexture.Reset();
    m_renderResource.uvRightTexture.Reset();
    m_renderResource.resourceView.Reset();
    m_renderResource.unorderedAccessView.Reset();
    m_renderResource.yLeftResourceView.Reset();
    m_renderResource.uvLeftResourceView.Reset();
    m_renderResource.yRightResourceView.Reset();
    m_renderResource.uvRightResourceView.Reset();
    m_renderResource.interTexture.Reset();
    m_renderResource.interResourceView.Reset();
    m_renderResource.interUnorderedAccessView.Reset();
    m_renderResource.rectifyComputeShader.Reset();
    m_renderResource.formatConvertComputeShader.Reset();
    m_renderResource.id3d11ConstantBuffer.Reset();

    m_relightOrt.reset();
}

void StreamingApplication::createInterResource() {

    D3D11_TEXTURE2D_DESC interDesc;
    ZeroMemory(&interDesc, sizeof(interDesc));
    interDesc.Width = m_interShape.x;
    interDesc.Height = m_interShape.y;
    interDesc.MipLevels = 1;
    interDesc.ArraySize = 1;
    interDesc.Format = DXGI_FORMAT_R32G32B32A32_FLOAT;
    interDesc.SampleDesc.Count = 1;
    interDesc.Usage = D3D11_USAGE_DEFAULT;
    interDesc.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS;
    //interDesc.MiscFlags = D3D11_RESOURCE_MISC_SHARED_NTHANDLE; //  | D3D11_RESOURCE_MISC_SHARED_KEYEDMUTEX;// D3D11_RESOURCE_MISC_SHARED;
    interDesc.CPUAccessFlags = 0;
    CHECK_HRESULT(m_device->CreateTexture2D(&interDesc, nullptr, &m_renderResource.interTexture));
    CHECK_HRESULT(m_device->CreateUnorderedAccessView(m_renderResource.interTexture.Get(), nullptr, &m_renderResource.interUnorderedAccessView));
    CHECK_HRESULT(m_device->CreateShaderResourceView(m_renderResource.interTexture.Get(), nullptr, &m_renderResource.interResourceView));

    // 暂存纹理
    interDesc.BindFlags = 0;
    interDesc.Usage = D3D11_USAGE_STAGING;
    interDesc.CPUAccessFlags = D3D11_CPU_ACCESS_READ; // D3D11_CPU_ACCESS_WRITE | 
    CHECK_HRESULT(m_device->CreateTexture2D(&interDesc, nullptr, &m_renderResource.stagingTexture));
}

void StreamingApplication::createConstantBuffer() {
    D3D11_BUFFER_DESC bufferDesc = {};
    ZeroMemory(&bufferDesc, sizeof(bufferDesc));
    bufferDesc.Usage = D3D11_USAGE_DEFAULT;
    bufferDesc.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    bufferDesc.CPUAccessFlags = 0;
    bufferDesc.ByteWidth = sizeof(m_renderResource.constantBufferData);
    m_device->CreateBuffer(&bufferDesc, nullptr, &m_renderResource.id3d11ConstantBuffer);
}

void StreamingApplication::createYUVResource() {

    auto& bufferMetaLeft = m_frame[0].metadata.bufferMetadata;
    auto& bufferMetaRight = m_frame[1].metadata.bufferMetadata;

    D3D11_TEXTURE2D_DESC yDesc = {};
    ZeroMemory(&yDesc, sizeof(yDesc));
    yDesc.Width = m_streamConfig.width;
    yDesc.Height = m_streamConfig.height;
    yDesc.MipLevels = 1;
    yDesc.ArraySize = 1;
    yDesc.Format = DXGI_FORMAT_R8_UNORM;
    yDesc.SampleDesc.Count = 1; // 值为1表示没有多重采样
    yDesc.Usage = D3D11_USAGE_DEFAULT;
    yDesc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    yDesc.CPUAccessFlags = 0;
    // 左眼Y平面
    D3D11_SUBRESOURCE_DATA ySubResource = {};
    ySubResource.pSysMem = m_frame[0].data.data(); // 指向 Y 平面数据的指针
    ySubResource.SysMemPitch = m_frame[0].metadata.bufferMetadata.rowStride;
    CHECK_HRESULT(m_device->CreateTexture2D(&yDesc, &ySubResource, &m_renderResource.yLeftTexture));
    // 右眼Y平面
    ySubResource.pSysMem = m_frame[1].data.data(); // 指向 Y 平面数据的指针
    ySubResource.SysMemPitch = m_frame[1].metadata.bufferMetadata.rowStride;
    CHECK_HRESULT(m_device->CreateTexture2D(&yDesc, &ySubResource, &m_renderResource.yRightTexture));

    // UV 平面的纹理
    D3D11_TEXTURE2D_DESC uvDesc = yDesc;
    uvDesc.Width = m_streamConfig.width / 2;
    uvDesc.Height = m_streamConfig.height / 2;
    uvDesc.Format = DXGI_FORMAT_R8G8_UNORM;
    // 左眼
    D3D11_SUBRESOURCE_DATA uvSubResource = {};
    uvSubResource.pSysMem = m_frame[0].data.data() + bufferMetaLeft.rowStride * bufferMetaLeft.height; // 指向 UV 平面数据的指针
    uvSubResource.SysMemPitch = bufferMetaLeft.rowStride;
    CHECK_HRESULT(m_device->CreateTexture2D(&uvDesc, &uvSubResource, &m_renderResource.uvLeftTexture));
    // 右眼 
    uvSubResource.pSysMem = m_frame[1].data.data() + bufferMetaRight.rowStride * bufferMetaRight.height; // 指向 UV 平面数据的指针
    uvSubResource.SysMemPitch = bufferMetaRight.rowStride;
    CHECK_HRESULT(m_device->CreateTexture2D(&uvDesc, &uvSubResource, &m_renderResource.uvRightTexture));

    // 四个rsv
    CHECK_HRESULT(m_device->CreateShaderResourceView(m_renderResource.yLeftTexture.Get(), nullptr, &m_renderResource.yLeftResourceView));
    CHECK_HRESULT(m_device->CreateShaderResourceView(m_renderResource.uvLeftTexture.Get(), nullptr, &m_renderResource.uvLeftResourceView));
    CHECK_HRESULT(m_device->CreateShaderResourceView(m_renderResource.yRightTexture.Get(), nullptr, &m_renderResource.yRightResourceView));
    CHECK_HRESULT(m_device->CreateShaderResourceView(m_renderResource.uvRightTexture.Get(), nullptr, &m_renderResource.uvRightResourceView));
}

void StreamingApplication::createOutputResource() {
    D3D11_TEXTURE2D_DESC desc;
    ZeroMemory(&desc, sizeof(desc));
    desc.Width = m_renderResource.dimensions.x;
    desc.Height = m_renderResource.dimensions.y;
    desc.MipLevels = 1;
    desc.ArraySize = 1;
    desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    desc.SampleDesc.Count = 1;
    desc.Usage = D3D11_USAGE_DEFAULT;
    desc.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS;
    desc.CPUAccessFlags = 0;
    CHECK_HRESULT(m_device->CreateTexture2D(&desc, nullptr, &m_renderResource.texture));

    CHECK_HRESULT(m_device->CreateShaderResourceView(m_renderResource.texture.Get(), nullptr, &m_renderResource.resourceView));
    CHECK_HRESULT(m_device->CreateUnorderedAccessView(m_renderResource.texture.Get(), nullptr, &m_renderResource.unorderedAccessView));
}

void StreamingApplication::createComputeShader() {
    ID3DBlob* pShaderBlob = nullptr;
    ID3DBlob* pErrorBlob = nullptr;

    // 通过宏定义决定是float32还是float16
    std::vector<D3D_SHADER_MACRO> defines;

    if (m_relightOrt && m_relightOrt->useFloat16Model()) {
        defines.push_back({ "USE_FLOAT16", "1" });
    }
    else {
        defines.push_back({ "USE_FLOAT16", "0" });
    }
    if (m_enableRelight) {
		defines.push_back({ "ENABLE_RELIGHT", "1" });
	}
	else {
		defines.push_back({ "ENABLE_RELIGHT", "0" });
	}
    defines.push_back({ nullptr, nullptr }); // 结束标志
    // 校正着色器
    HRESULT hr = D3DCompileFromFile(L"convertDistortedYUVToRectifiedRGBA.hlsl", defines.data(), nullptr, "main", "cs_5_0", 0, 0, &pShaderBlob, &pErrorBlob);
    if (FAILED(hr)) {
        CRITICAL("Compile shader failed");
    }
    CHECK_HRESULT(m_device->CreateComputeShader(pShaderBlob->GetBufferPointer(), pShaderBlob->GetBufferSize(), nullptr, &m_renderResource.rectifyComputeShader));
    
    // 创建后处理着色器
    CHECK_HRESULT(D3DCompileFromFile(L"inferenceOutput2texture.hlsl", defines.data(), nullptr, "main", "cs_5_0", 0, 0, &pShaderBlob, &pErrorBlob));
    CHECK_HRESULT(m_device->CreateComputeShader(pShaderBlob->GetBufferPointer(), pShaderBlob->GetBufferSize(), nullptr, &m_postProcessComputeShader));

    // 格式转换着色器
    hr = D3DCompileFromFile(L"convertR32G32B32A32FloatToR8G8B8A8Unorm.hlsl", defines.data(), nullptr, "main", "cs_5_0", 0, 0, &pShaderBlob, &pErrorBlob);
    if (FAILED(hr)) {
        CRITICAL("Compile shader failed");
    }
    CHECK_HRESULT(m_device->CreateComputeShader(pShaderBlob->GetBufferPointer(), pShaderBlob->GetBufferSize(), nullptr, &m_renderResource.formatConvertComputeShader));
    pShaderBlob->Release();
}

void StreamingApplication::createSamplerState() {
	D3D11_SAMPLER_DESC samplerDesc = {};
	samplerDesc.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;    // 线性过滤
	samplerDesc.AddressU = D3D11_TEXTURE_ADDRESS_CLAMP;       // 纹理坐标U轴阶段(超出范围的截断)
	samplerDesc.AddressV = D3D11_TEXTURE_ADDRESS_CLAMP;       // 纹理坐标V轴环绕
	samplerDesc.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;       // 纹理坐标W轴环绕
	samplerDesc.ComparisonFunc = D3D11_COMPARISON_NEVER;
	samplerDesc.MinLOD = 0;
	samplerDesc.MaxLOD = D3D11_FLOAT32_MAX;

	// 创建采样器状态对象
	CHECK_HRESULT(m_device->CreateSamplerState(&samplerDesc, &m_samplerState));
}

void StreamingApplication::updateYUVSubresource() {
    auto& bufferMeta0 = m_frame[0].metadata.bufferMetadata;
    auto& bufferMeta1 = m_frame[1].metadata.bufferMetadata;
    m_deviceContext->UpdateSubresource(m_renderResource.yLeftTexture.Get(), 0, nullptr,
        m_frame[0].data.data(), bufferMeta0.rowStride, 0);
    m_deviceContext->UpdateSubresource(m_renderResource.yRightTexture.Get(), 0, nullptr,
        m_frame[1].data.data(), bufferMeta1.rowStride, 0);
    m_deviceContext->UpdateSubresource(m_renderResource.uvLeftTexture.Get(), 0, nullptr,
        m_frame[0].data.data() + bufferMeta0.rowStride * bufferMeta0.height, bufferMeta0.rowStride, 0);
    m_deviceContext->UpdateSubresource(m_renderResource.uvRightTexture.Get(), 0, nullptr,
        m_frame[1].data.data() + bufferMeta1.rowStride * bufferMeta0.height, bufferMeta1.rowStride, 0);
}

void StreamingApplication::updateConstantBuffer() {
    auto& constantBufferData = m_renderResource.constantBufferData;
    auto& frameMetaLeft = m_frame[0].metadata;
    auto& frameMetaRight = m_frame[1].metadata;
    auto& bufferMetaLeft = m_frame[0].metadata.bufferMetadata;
    auto& bufferMetaRight = m_frame[1].metadata.bufferMetadata;
    // 左右眼常数buffer：outputsize(自己指定)，外参，内参，inputsize(rawDataSize)，计算的投影矩阵
    constantBufferData.rawDataSize = glm::ivec2(bufferMetaLeft.width, bufferMetaLeft.height); // 固定的，就是相机捕捉的原始图像的w和h
    constantBufferData.interShape = glm::ivec2(m_interShape.x, m_interShape.y);
    const auto rawDataSize = constantBufferData.rawDataSize;
    // 左眼投影矩阵
    constantBufferData.inverseProjectionLeft = m_inverseProjMatrixLeft;
    // 右眼投影矩阵
    constantBufferData.inverseProjectionRight = m_inverseProjMatrixRight;
    // 外参
    constantBufferData.extrinsicsLeft = VarjoExamples::fromVarjoMatrix(frameMetaLeft.extrinsics); // 16 * 4 = 36 字节     
    constantBufferData.extrinsicsRight = VarjoExamples::fromVarjoMatrix(frameMetaRight.extrinsics); // 16 * 4 = 36 字节
    // 内参
    // principalPoint
    constantBufferData.principalPointXLeft = static_cast<float>(frameMetaLeft.intrinsics.principalPointX);
    constantBufferData.principalPointYLeft = static_cast<float>(frameMetaLeft.intrinsics.principalPointY);
    constantBufferData.principalPointXRight = static_cast<float>(frameMetaRight.intrinsics.principalPointX);
    constantBufferData.principalPointYRight = static_cast<float>(frameMetaRight.intrinsics.principalPointY);
    // focalLength
    constantBufferData.focalLengthXLeft = static_cast<float>(frameMetaLeft.intrinsics.focalLengthX);
    constantBufferData.focalLengthYLeft = static_cast<float>(frameMetaLeft.intrinsics.focalLengthY);
    constantBufferData.focalLengthXRight = static_cast<float>(frameMetaRight.intrinsics.focalLengthX);
    constantBufferData.focalLengthYRight = static_cast<float>(frameMetaRight.intrinsics.focalLengthY);
    // distortionCoefficients
    for (int i = 0; i < 6; i++) {
        constantBufferData.distortionCoefficientsLeft[i] = static_cast<float>(frameMetaLeft.intrinsics.distortionCoefficients[i]);
        constantBufferData.distortionCoefficientsRight[i] = static_cast<float>(frameMetaRight.intrinsics.distortionCoefficients[i]);
    }
    m_deviceContext->UpdateSubresource(m_renderResource.id3d11ConstantBuffer.Get(), 0, nullptr,
        &constantBufferData, 0, 0);
}

void StreamingApplication::initDeviceContext() {
    varjo_Luid luid = varjo_D3D11GetLuid(m_session);
#ifdef _DEBUG
    UINT deviceFlags = D3D11_CREATE_DEVICE_DEBUG;
#else
    UINT deviceFlags = 0;
#endif
    ComPtr<IDXGIAdapter> adapter = getAdapter(varjo_D3D11GetLuid(m_session));
    HRESULT result = D3D11CreateDevice(adapter.Get(), adapter ? D3D_DRIVER_TYPE_UNKNOWN : D3D_DRIVER_TYPE_HARDWARE, 0, deviceFlags, nullptr, 0, D3D11_SDK_VERSION,
        &m_device, nullptr, &m_deviceContext); // 初始化设备和上下文
    if (result != S_OK) {
        printf("Failed to create device\n");
        abort();
    }
}

void StreamingApplication::initViewports() {

	m_viewCount = m_useStereo ? 2 : varjo_GetViewCount(m_session);
	const varjo_TextureSize_Type textureSizeType = m_useStereo ? varjo_TextureSize_Type_Stereo : varjo_TextureSize_Type_Quad;

	int x = 0, y = 0;
	for (int32_t i = 0; i < m_viewCount; i++) {
		int32_t width = 0, height = 0;

		 // varjo_GetTextureSize(m_session, textureSizeType, i, &width, &height); // 这种方式下是 3140 / 2692 = 1.1664
         varjo_GetTextureSize(m_session, varjo_TextureSize_Type_Recommended, i, &width, &height); // 这种方式下是 2132 / 1828 = 1.1663

		width = (std::min)((std::max)(256, width), 8096);
		height = (std::min)((std::max)(256, height), 8096);
#ifndef _WIN64
		if (type == varjo_TextureSize_Type_Stereo) {
			// Limit texture size to save virtual memory when not on 64bit platform
			width /= 2;
			height /= 2;
		}
#endif
		const varjo_Viewport viewport = varjo_Viewport{ x, y, width, height };
		m_viewPorts.emplace_back(viewport);
		x += viewport.width;
		if (i > 0 && m_viewPorts.size() % 2 == 0) {
			x = 0;
			y += viewport.height;
		}
	}
	for (const auto& viewport : m_viewPorts) {
		printf("    {%d x %d}\n", viewport.width, viewport.height);
	}
}

void StreamingApplication::initSwapChains() 
{
	varjo_SwapChainConfig2 m_swapChainConfig{};
	m_swapChainConfig.numberOfTextures = 3;
	m_swapChainConfig.textureArraySize = 1;
	m_swapChainConfig.textureHeight = m_viewPorts.back().height + m_viewPorts.back().y; // 默认横向拼接两张图
	m_swapChainConfig.textureWidth = m_viewPorts[0].width + m_viewPorts[1].width;
	m_swapChainConfig.textureFormat = varjo_TextureFormat_R8G8B8A8_SRGB; // Supported by OpenGL and DirectX
	m_colorSwapChain = varjo_D3D11CreateSwapChain(m_session, m_device, &m_swapChainConfig);
	
    if (varjo_GetError(m_session) != varjo_NoError) {
		printf("ERROR: Failed to create swapchain\n");
		exit(EXIT_FAILURE);
	}

	m_colorTextureSize = { m_swapChainConfig.textureWidth, m_swapChainConfig.textureHeight };
    m_numberOfTexturesInColorSwapChain = m_swapChainConfig.numberOfTextures;    
}

void StreamingApplication::createColorUavSrv() 
{
    m_colorTextures.resize(m_numberOfTexturesInColorSwapChain);
    m_colorUAVs.resize(m_numberOfTexturesInColorSwapChain);

	for (int i = 0; i < m_numberOfTexturesInColorSwapChain; ++i) {
		const varjo_Texture colorTexture = varjo_GetSwapChainImage(m_colorSwapChain, i);
		ID3D11Texture2D* nativeTexture = varjo_ToD3D11Texture(colorTexture);
		m_colorTextures[i] = nativeTexture;

		D3D11_UNORDERED_ACCESS_VIEW_DESC uavDesc{};
		uavDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
		uavDesc.ViewDimension = D3D11_UAV_DIMENSION_TEXTURE2D;
		uavDesc.Texture2D.MipSlice = 0;
		auto hr = m_device->CreateUnorderedAccessView(nativeTexture, &uavDesc, &m_colorUAVs[i]);
		if (FAILED(hr)) {
			abort();
		}
	}
}

StreamingApplication::RelightORT::RelightORT(const std::string modelPath, std::string env_path, 
    const StreamingApplication* pStreamingApplication): m_pStreamingApplication(pStreamingApplication) {

    // dx12的相关准备
    {
        // 创建dx12 device
        CHECK_HRESULT(D3D12CreateDevice(nullptr, D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&m_d3d12Device)));
        // 创建dml device
        CHECK_HRESULT(DMLCreateDevice(m_d3d12Device.Get(), DML_CREATE_DEVICE_FLAG_NONE, IID_PPV_ARGS(&m_dmlDevice)));
        D3D12_COMMAND_QUEUE_DESC queueDesc = {};
        queueDesc.Flags = D3D12_COMMAND_QUEUE_FLAG_NONE;
        queueDesc.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
        CHECK_HRESULT(m_d3d12Device->CreateCommandQueue(&queueDesc, IID_PPV_ARGS(&m_commandQueue)));
    }
    // ort初始化
    {
        // Ort::Env对象，为ONNXRuntime的运行环境命名和设置日志级别。参数ORT_LOGGING_LEVEL_WARNING指定了日志级别为警告，即仅输出警告日志。"ONNX_DETECTION"是该环境的名称，用于记录日志。
        m_env = Ort::Env(OrtLoggingLevel::ORT_LOGGING_LEVEL_WARNING, "ONNX_RELIGHT");
        m_sessionOptions.SetExecutionMode(ExecutionMode::ORT_SEQUENTIAL);
        m_sessionOptions.DisableMemPattern();
        m_sessionOptions.SetGraphOptimizationLevel(GraphOptimizationLevel::ORT_ENABLE_ALL);
        //m_sessionOptions.EnableProfiling(L"Relight-profile");
        const auto& api = OrtGetApiBase()->GetApi(ORT_API_VERSION);
        Ort::ThrowOnError(api->GetExecutionProviderApi("DML", ORT_API_VERSION, reinterpret_cast<const void**>(&m_dmlApi)));
        // provider
        /*OrtDmlDeviceOptions dml_options = {};
        dml_options.Preference = HighPerformance;
        dml_options.Filter = Gpu;
        Ort::ThrowOnError(m_dmlApi->SessionOptionsAppendExecutionProvider_DML2(m_sessionOptions, &dml_options));*/
        Ort::ThrowOnError(m_dmlApi->SessionOptionsAppendExecutionProvider_DML1(m_sessionOptions, m_dmlDevice.Get(), m_commandQueue.Get()));
        // 创建session
#ifdef _WIN32 //当编译环境为 Windows 时，需要将 C++ 标准字符串类型（std::string）转换为宽字符字符串类型（std::wstring）
        std::wstring w_modelPath = charToWstring(modelPath.c_str());//modelPath中的c_str()函数返回一个指向以空字符串结尾的字符数组（C风格字符串）的指针，即指向第一个字符的指针。
        m_session = Ort::Session(m_env, w_modelPath.c_str(), m_sessionOptions);
#else
        session = Ort::Session(m_env, modelPath.c_str(), sessionOptions);//Ort::Session 的第二个参数必须是指向 ONNX 模型文件路径的 C 风格字符串指针。
#endif // _WIN32
    }
    m_initialized = true;
    
    // 输入输出信息
    Ort::AllocatorWithDefaultOptions allocator;
    const size_t num_input_nodes = m_session.GetInputCount();
    m_inputNamePtr.reserve(num_input_nodes);
    m_inputNodeName.reserve(num_input_nodes);
    m_inputNodeShape.reserve(num_input_nodes);
    for (size_t i = 0; i < num_input_nodes; i++) {
        // print input node names
        auto input_name = m_session.GetInputNameAllocated(i, allocator);
        // std::cout << "Input " << i << " : name =" << input_name.get() << std::endl;
        m_inputNodeName.push_back(input_name.get());
        m_inputNamePtr.push_back(std::move(input_name));

        // print input node types
        auto type_info = m_session.GetInputTypeInfo(i);
        auto tensor_info = type_info.GetTensorTypeAndShapeInfo();

        m_type = tensor_info.GetElementType();
        m_useFloat16Model = (m_type == ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT16);
        // std::cout << "Input " << i << " : type = " << type << std::endl;

        // print input shapes/dims
        std::vector<int64_t> input_node_dims = tensor_info.GetShape();
        input_node_dims[0] = abs(input_node_dims[0]);
        m_inputNodeShape.push_back(input_node_dims);
        // std::cout << "Input " << i << " : num_dims = " << input_node_dims.size() << '\n';
        /*for (size_t j = 0; j < input_node_dims.size(); j++) {
            std::cout << "Input " << i << " : dim[" << j << "] =" << input_node_dims[j] << '\n';
        }*/
        //std::cout << std::flush;
    }
    const size_t num_output_nodes = m_session.GetOutputCount();
    m_outputNamePtr.reserve(num_output_nodes);
    m_outputNodeName.reserve(num_output_nodes);
    for (size_t i = 0; i < num_output_nodes; i++) {
        auto output_name = m_session.GetOutputNameAllocated(i, allocator);
        m_outputNodeName.push_back(output_name.get());
        m_outputNamePtr.push_back(std::move(output_name));

        auto type_info = m_session.GetOutputTypeInfo(i);
        auto tensor_info = type_info.GetTensorTypeAndShapeInfo();
        ONNXTensorElementDataType type = tensor_info.GetElementType();
        std::vector<int64_t> output_node_dims = tensor_info.GetShape();
        output_node_dims[0] = abs(output_node_dims[0]);
        m_outputNodeShape.emplace_back(output_node_dims);
    }

    // 输入图像的shape，byte信息
    std::vector<int64_t>& inputTensorShape = m_inputNodeShape[0];
    Ort::AllocatedStringPtr& inputName = m_inputNamePtr[0];
    m_inputSize = inputTensorShape[0] * inputTensorShape[1] * inputTensorShape[2] * inputTensorShape[3]; // 似乎inputTensorShape[0]是-1
    m_inputSize = m_inputSize < 0 ? -m_inputSize : m_inputSize;
    std::vector<int64_t>& outputTensorShape = m_outputNodeShape[0];
    Ort::AllocatedStringPtr& outputName = m_outputNamePtr[0];
    m_outputSize = outputTensorShape[0] * outputTensorShape[1] * outputTensorShape[2] * outputTensorShape[3]; // 似乎inputTensorShape[0]是-1
    m_outputSize = m_outputSize < 0 ? -m_outputSize : m_outputSize;
    m_inputDataByteCount = m_inputSize * (m_useFloat16Model ? sizeof(float) >> 1 :  sizeof(float));
    m_inputDataByteCount = ALIGN_UP(m_inputDataByteCount, 4);
    m_outputDataByteCount = m_outputSize * (m_useFloat16Model ? sizeof(float) >> 1 : sizeof(float));
    m_outputDataByteCount = ALIGN_UP(m_outputDataByteCount, 4);
    // 输入env sh的shape，byte信息
    std::vector<int64_t>& envShShape = m_inputNodeShape[1];
    Ort::AllocatedStringPtr& envShNodeName = m_inputNamePtr[1];
    m_envShSize = envShShape[0] * envShShape[1] * envShShape[2];
    m_envShByteCount = m_envShSize * (m_useFloat16Model ? sizeof(float) >> 1 : sizeof(float));
    m_envShByteCount = ALIGN_UP(m_envShByteCount, 4);

    // 创建buffer以及对应的uav/srv
    {   
        // 创建输入图像buffer 推理结果buffer
        D3D11_BUFFER_DESC bufferDesc = {};
        bufferDesc.ByteWidth = m_inputDataByteCount;
        bufferDesc.Usage = D3D11_USAGE_DEFAULT;
        bufferDesc.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS;
        bufferDesc.MiscFlags = D3D11_RESOURCE_MISC_SHARED; // 关键标志
        CHECK_HRESULT(m_pStreamingApplication->m_device->CreateBuffer(&bufferDesc, nullptr, &m_d3d11InputBuffer));
        CHECK_HRESULT(m_pStreamingApplication->m_device->CreateBuffer(&bufferDesc, nullptr, &m_d3d11OutputBuffer));

        // 创建uav和rsv
        D3D11_UNORDERED_ACCESS_VIEW_DESC uavDesc = {};
        uavDesc.Format = (m_useFloat16Model ? DXGI_FORMAT_R16_FLOAT : DXGI_FORMAT_R32_FLOAT);
        uavDesc.ViewDimension = D3D11_UAV_DIMENSION_BUFFER;
        uavDesc.Buffer.FirstElement = 0;
        uavDesc.Buffer.NumElements = bufferDesc.ByteWidth / (m_useFloat16Model ? sizeof(float) >> 1 : sizeof(float));
        uavDesc.Buffer.Flags = 0;
        CHECK_HRESULT(m_pStreamingApplication->m_device->CreateUnorderedAccessView(m_d3d11InputBuffer.Get(), &uavDesc, &m_d3d11InputBufferUnorderedAccessView));
        D3D11_SHADER_RESOURCE_VIEW_DESC srvDesc = {};
        srvDesc.Format = (m_useFloat16Model ? DXGI_FORMAT_R16_FLOAT : DXGI_FORMAT_R32_FLOAT);
        srvDesc.ViewDimension = D3D11_SRV_DIMENSION_BUFFER;
        srvDesc.Buffer.NumElements = bufferDesc.ByteWidth / (m_useFloat16Model ? sizeof(float) >> 1 : sizeof(float));
        CHECK_HRESULT(m_pStreamingApplication->m_device->CreateShaderResourceView(m_d3d11OutputBuffer.Get(), &srvDesc, &m_d3d11OutputBufferResourceView));

        // 创建envsh buffer并初始化
        bufferDesc.ByteWidth = m_envShByteCount;
        bufferDesc.Usage = D3D11_USAGE_DEFAULT;
        bufferDesc.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS;;
        bufferDesc.MiscFlags = D3D11_RESOURCE_MISC_SHARED; // 关键标志

        // env sh绑定
        const int TARGET_COEFF_NUM = m_envShSize / 3; // 每个通道的系数数量
        std::vector<float> envShDataFloat(m_envShSize); // TODO : 改为从文件加载或者从外部传入
        {
            std::ifstream envsh_file(env_path);
            if (!envsh_file.is_open()) {
                std::cerr << "Error: Could not open envsh txt" << std::endl;
                exit(EXIT_FAILURE);
            }

            float r, g, b;
            int read_count = 0;
            // 假设文件每一行是：R G B
            while (read_count < TARGET_COEFF_NUM && envsh_file >> r >> g >> b) {
                // R 通道位置：从 0 开始
                envShDataFloat[read_count] = r;
                // G 通道位置：从 9 (TARGET_COEFF_NUM) 开始
                envShDataFloat[TARGET_COEFF_NUM + read_count] = g;

                // B 通道位置：从 18 (2 * TARGET_COEFF_NUM) 开始
                envShDataFloat[2 * TARGET_COEFF_NUM + read_count] = b;

                read_count++;
            }
            envsh_file.close();
            if (read_count < TARGET_COEFF_NUM) {
                std::cerr << "Warning: SH file contains fewer coefficients than required!" << std::endl;
                exit(EXIT_FAILURE);
            }
        }

        if (!m_useFloat16Model) {
            D3D11_SUBRESOURCE_DATA initData = {};
            initData.pSysMem = envShDataFloat.data();
            CHECK_HRESULT(m_pStreamingApplication->m_device->CreateBuffer(&bufferDesc, &initData, &m_d3d11EnvShBuffer));
        }
        else {
            std::vector<DirectX::PackedVector::HALF> envShDataHalf(envShDataFloat.size());
            // 使用DirectXMath提供的函数，将32位 float 批量转换为 16位 half
            DirectX::PackedVector::XMConvertFloatToHalfStream(
                envShDataHalf.data(),               // 目标HALF数组的指针
                sizeof(DirectX::PackedVector::HALF),// 目标数组的元素步长 (2字节)
                envShDataFloat.data(),              // 源float数组的指针
                sizeof(float),                      // 源数组的元素步长 (4字节)
                envShDataFloat.size()               // 要转换的元素数量
            );
			D3D11_SUBRESOURCE_DATA initData = {};
			initData.pSysMem = envShDataHalf.data();
			CHECK_HRESULT(m_pStreamingApplication->m_device->CreateBuffer(&bufferDesc, &initData, &m_d3d11EnvShBuffer));
        }
        // 创建envsh的srv
        srvDesc.Format = (m_useFloat16Model ? DXGI_FORMAT_R16_FLOAT : DXGI_FORMAT_R32_FLOAT);
        srvDesc.ViewDimension = D3D11_SRV_DIMENSION_BUFFER;
        srvDesc.Buffer.NumElements = bufferDesc.ByteWidth / (m_useFloat16Model ? sizeof(float) >> 1 : sizeof(float));
        CHECK_HRESULT(m_pStreamingApplication->m_device->CreateShaderResourceView(m_d3d11EnvShBuffer.Get(), &srvDesc, &m_d3d11EnvShBufferResourceView));
    }

    // d3d11和d3d12 buffer共享
    {
        // 创建共享句柄
        HANDLE sharedHandle = nullptr;
        // inputbuffer
        CHECK_HRESULT(m_d3d11InputBuffer.As(&m_dxgiResource));
        CHECK_HRESULT(m_dxgiResource->GetSharedHandle(&sharedHandle));
        CHECK_HRESULT(m_d3d12Device->OpenSharedHandle(sharedHandle, IID_PPV_ARGS(&m_d3d12InputBuffer)));
        //CloseHandle(sharedHandle);
        // output buffer
        CHECK_HRESULT(m_d3d11OutputBuffer.As(&m_dxgiResource));
        CHECK_HRESULT(m_dxgiResource->GetSharedHandle(&sharedHandle));
        CHECK_HRESULT(m_d3d12Device->OpenSharedHandle(sharedHandle, IID_PPV_ARGS(&m_d3d12OutputBuffer)));
        //CloseHandle(sharedHandle);
        // envsh buffer
        CHECK_HRESULT(m_d3d11EnvShBuffer.As(&m_dxgiResource));
        CHECK_HRESULT(m_dxgiResource->GetSharedHandle(&sharedHandle));
        CHECK_HRESULT(m_d3d12Device->OpenSharedHandle(sharedHandle, IID_PPV_ARGS(&m_d3d12EnvShBuffer)));
    }

    // 配置内存信息
    Ort::MemoryInfo dmlMemoryInfo = Ort::MemoryInfo("DML", OrtAllocatorType::OrtDeviceAllocator, 0, OrtMemType::OrtMemTypeDefault);
    Ort::ThrowOnError(m_dmlApi->CreateGPUAllocationFromD3DResource(m_d3d12InputBuffer.Get(), &m_dmlInputAllocation));
    Ort::ThrowOnError(m_dmlApi->CreateGPUAllocationFromD3DResource(m_d3d12OutputBuffer.Get(), &m_dmlOutputAllocation));
    Ort::ThrowOnError(m_dmlApi->CreateGPUAllocationFromD3DResource(m_d3d12EnvShBuffer.Get(), &m_dmlEnvShAllocation));

    // 创建输入输出ort::value
    m_inputTensor = Ort::Value::CreateTensor(dmlMemoryInfo, m_dmlInputAllocation, m_inputDataByteCount,
        inputTensorShape.data(), inputTensorShape.size(), (m_useFloat16Model ? ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT16 : ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT));  // ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT16
    m_outputTensor = Ort::Value::CreateTensor(dmlMemoryInfo, m_dmlOutputAllocation, m_outputDataByteCount,
        outputTensorShape.data(), outputTensorShape.size(), (m_useFloat16Model ? ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT16 : ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT));
    m_envShTensor = Ort::Value::CreateTensor(dmlMemoryInfo, m_dmlEnvShAllocation, m_envShByteCount,
        envShShape.data(), envShShape.size(), (m_useFloat16Model ? ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT16 : ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT));
    // bind输入输出
    m_ioBinding = Ort::IoBinding(m_session);
    m_ioBinding.BindInput(inputName.get(), m_inputTensor);
    m_ioBinding.BindOutput(outputName.get(), m_outputTensor);
    m_ioBinding.BindInput(envShNodeName.get(), m_envShTensor);
    //binding.SynchronizeInputs();

    // fence相关
    m_fenceEventHandle = CreateEvent(nullptr, FALSE, FALSE, nullptr);
    CHECK_HRESULT(m_d3d12Device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&m_fence)));
}

const float* StreamingApplication::RelightORT::GetOutputPtr() {
    return m_outputTensors[0].GetTensorData<float>(); // 只读权限
    // .GetTensorMutableData<float>() 允许修改
}

StreamingApplication::RelightORT::~RelightORT() {
    /*Ort::AllocatorWithDefaultOptions allocator;
    auto profile_file_path_ptr = m_session.EndProfilingAllocated(allocator);
    std::cout << "[SUCCESS] Profile data saved to file: " << profile_file_path_ptr << std::endl;*/
}

void StreamingApplication::RelightORT::inference() {
    
    m_session.Run(Ort::RunOptions{ nullptr }, m_ioBinding);
    m_commandQueue->Signal(m_fence.Get(), m_currentFenceValue);
    if (m_fence->GetCompletedValue() < m_currentFenceValue) {
        // 设置一个事件，当Fence达到目标值时，由GPU触发该事件
        m_fence->SetEventOnCompletion(m_currentFenceValue, m_fenceEventHandle);
        // CPU等待该事件被触发
        WaitForSingleObject(m_fenceEventHandle, INFINITE);
    }
    // 4. 为下一次循环准备，增加Fence的值
    m_currentFenceValue++;
}


std::wstring StreamingApplication::RelightORT::charToWstring(const char* str) {
    /*
    *表示指针，在这个函数中，const char* str 表示一个指向 char 类型的常量指针。也就是说，str 变量存储一个指向 char 类型数据的内存地址，且该地址不可以被修改（因为使用了 const 限定符）
    该函数的功能是将 C 风格字符串转换为 std::wstring 类型的字符串。
    具体实现过程如下：
    定义一个 typedef，用于指定字符串编码方式。这里使用了 codecvt_utf8<wchar_t> 类型，表示将 UTF-8 编码的字符串转换为宽字符编码（wchar_t）的字符串。
    创建一个 wstring_convert 对象 converter，用于进行字符串类型转换。
    使用 converter.from_bytes(str) 方法将输入的 C 风格字符串 str 转换为 std::wstring 字符串，并返回该字符串。在转换过程中，from_bytes() 方法会按照 converter 对象指定的编码方式将输入字符串转换为宽字符编码的字符串。
    需要注意的是，该函数实现依赖于 C++11 及以上版本提供的 std::wstring_convert 类和 codecvt_utf8<wchar_t> 类型。这些类型可以在头文件 <codecvt> 中找到。
    */
    typedef std::codecvt_utf8<wchar_t> convert_type;
    std::wstring_convert<convert_type, wchar_t> converter;
    return converter.from_bytes(str);
}

std::vector<std::string> StreamingApplication::RelightORT::loadNames(const std::string path) {
    // load class names
    std::vector<std::string> classNames;
    std::ifstream infile(path);
    if (infile.good()) {
        std::string line;
        while (std::getline(infile, line)) { // 读取文件中的每一行
            if (line.back() == '\r')  //如果该行以回车符 \r 结尾，则将其移除。这是因为 Windows 系统下的文本文件中，行末通常会包含 \r\n（即回车换行），而在 Linux 等系统中，则只包含 \n。
                line.pop_back();
            classNames.emplace_back(line);
        }
        infile.close();
    }
    /*else {
        std::cerr << "ERROR:Failed to access class name path:" << path << std::endl;
    }*/
    return classNames;
}
