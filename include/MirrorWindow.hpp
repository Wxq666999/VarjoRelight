#pragma once
#include <glm/gtc/type_ptr.hpp>
#include <Varjo.h>
#include <memory>
#include <vector>

#include "Window.hpp"
#include "Varjo_layers.h"
#include "Varjo_d3d11.h"

class MirrorWindow {
public:
	MirrorWindow(varjo_Session* session, ID3D11DeviceContext* deviceContext, ID3D11Device* device, bool useStereo);
	~MirrorWindow();
	void CreateMirrorSwapChain();
	void createMirrorWindow();
	void drawMirrorWindow();
	Window* getWindow() const { return m_window.get(); }
private:
	varjo_Session* m_session = nullptr;
	std::unique_ptr<Window> m_window;
	ID3D11DeviceContext* m_deviceContext = nullptr;
	ID3D11Device* m_device = nullptr;
	Microsoft::WRL::ComPtr<IDXGISwapChain1> m_windowSwapChain;
	Microsoft::WRL::ComPtr<ID3D11Texture2D> m_windowBackBufferTexture;
	varjo_SwapChain* m_mirrorSwapchain = nullptr;
	std::vector<varjo_MirrorView> m_mirrorViews{};
	bool m_useStereo{ true };
	glm::ivec2 MirrorWindow::getMirrorWindowSize();
	glm::ivec2 m_mirrorWindowTotalSize{ 0, 0 };

};