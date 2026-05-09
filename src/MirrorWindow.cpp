#include "MirrorWindow.hpp"

namespace
{
#define HCHECK(value) HCheck(#value, __LINE__, value)

	void HCheck(const char* what, int line, HRESULT hr)
	{
		if (FAILED(hr)) {
			printf("%s failed with code %d at line %d\n", what, hr, line);
			abort();
		}
	}
}

MirrorWindow::MirrorWindow(varjo_Session* session, ID3D11DeviceContext* deviceContext, ID3D11Device* device, bool useStereo)
	: m_session(session)
	, m_deviceContext(deviceContext)
	, m_device(device)
	, m_useStereo(useStereo)
{
	m_mirrorWindowTotalSize = { 768 * 2, 0 };
	createMirrorWindow();
	CreateMirrorSwapChain();
}

MirrorWindow::~MirrorWindow()
{
	varjo_FreeSwapChain(m_mirrorSwapchain);
}

void MirrorWindow::createMirrorWindow()
{
	glm::ivec2 windowSize = getMirrorWindowSize();
	m_window = std::make_unique<Window>(windowSize.x, windowSize.y, false);

	Microsoft::WRL::ComPtr<IDXGIDevice2> dxgiDevice;
	HCHECK(m_device->QueryInterface(IID_PPV_ARGS(&dxgiDevice)));

	Microsoft::WRL::ComPtr<IDXGIAdapter> dxgiAdapter;
	HCHECK(dxgiDevice->GetParent(IID_PPV_ARGS(&dxgiAdapter)));

	Microsoft::WRL::ComPtr<IDXGIFactory2> dxgiFactory;
	HCHECK(dxgiAdapter->GetParent(IID_PPV_ARGS(&dxgiFactory)));

	DXGI_SWAP_CHAIN_DESC1 swapChainDesc;
	swapChainDesc.BufferCount = 2;
	swapChainDesc.Width = m_window->getWidth();
	swapChainDesc.Height = m_window->getHeight();
	swapChainDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
	swapChainDesc.Stereo = m_useStereo; // m_useStereo;
	swapChainDesc.SampleDesc.Count = 1;
	swapChainDesc.SampleDesc.Quality = 0;
	swapChainDesc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
	swapChainDesc.Scaling = DXGI_SCALING_NONE;
	swapChainDesc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
	swapChainDesc.AlphaMode = DXGI_ALPHA_MODE_UNSPECIFIED;
	swapChainDesc.Flags = 0;

	HCHECK(dxgiFactory->CreateSwapChainForHwnd(m_device, m_window->getHandle(), &swapChainDesc, nullptr, nullptr, m_windowSwapChain.GetAddressOf()));
	HCHECK(m_windowSwapChain->GetBuffer(0, IID_PPV_ARGS(&m_windowBackBufferTexture)));

}

void MirrorWindow::CreateMirrorSwapChain()
{

	glm::ivec2 windowSize = getMirrorWindowSize();
	const int width = windowSize.x / 2;
	const int height = windowSize.y;

	varjo_SwapChainConfig2 config{};
	config.numberOfTextures = 3;
	config.textureArraySize = 1;
	config.textureFormat = varjo_TextureFormat_R8G8B8A8_SRGB;
	config.textureWidth = width * 2;
	config.textureHeight = height;
	m_mirrorSwapchain = varjo_D3D11CreateSwapChain(m_session, m_device, &config);

	for (int i = 0; i < 2; i++) { // Side by side, first view left eye, second view right eye
		varjo_MirrorView mirrorView{};
		mirrorView.viewIndex = i;
		mirrorView.viewport = varjo_SwapChainViewport{ m_mirrorSwapchain, i * width, 0, width, height, 0 };
		m_mirrorViews.push_back(mirrorView);
	}
	varjo_SetMirrorConfig(m_session, m_mirrorViews.data(), static_cast<uint32_t>(m_mirrorViews.size()));
}




void MirrorWindow::drawMirrorWindow()
{
	int32_t index;
	varjo_AcquireSwapChainImage(m_mirrorSwapchain, &index);
	if (varjo_GetError(m_session) == varjo_NoError) {
		const varjo_Texture swapchainTexture = varjo_GetSwapChainImage(m_mirrorSwapchain, index);
		ID3D11Texture2D* src = varjo_ToD3D11Texture(swapchainTexture);

		for (int i = 0; i < 2; i++) {
			const varjo_MirrorView& view = m_mirrorViews[i];
			D3D11_BOX copyBox;
			copyBox.front = 0;
			copyBox.back = 1;
			copyBox.left = view.viewport.x;
			copyBox.top = view.viewport.y;
			copyBox.right = view.viewport.x + view.viewport.width;
			copyBox.bottom = view.viewport.y + view.viewport.height;
			m_deviceContext->CopySubresourceRegion(m_windowBackBufferTexture.Get(), 0, view.viewport.x, view.viewport.y, 0, src, 0, &copyBox);
		}
		varjo_ReleaseSwapChainImage(m_mirrorSwapchain);
	}

	if (m_window) {
		m_window->present(m_windowSwapChain.Get());
	}

	/*ID3D11RenderTargetView* nullTgts[2]{ nullptr, nullptr };
	m_deviceContext->OMSetRenderTargets(2, nullTgts, nullptr);*/
}

glm::ivec2 MirrorWindow::getMirrorWindowSize()
{
	if (m_mirrorWindowTotalSize.y != 0) return m_mirrorWindowTotalSize;

	const varjo_ViewDescription viewDesc = varjo_GetViewDescription(m_session, 0);
	const float aspectRatio = static_cast<float>(viewDesc.width) / viewDesc.height;
	// int windowWidth = 512;
	// int windowHeight = static_cast<int>(windowWidth / aspectRatio);
	//windowWidth *= 2;
	// return glm::ivec2(windowWidth, windowHeight);

	m_mirrorWindowTotalSize.y = static_cast<int>(m_mirrorWindowTotalSize.x / 2 / aspectRatio);
	return m_mirrorWindowTotalSize;
}
