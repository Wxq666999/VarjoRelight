#define GLM_ENABLE_EXPERIMENTAL

#include <thread>
#include <Varjo.h>

#include "MirrorWindow.hpp"
#include "StreamingApplication.hpp"



int main() {

	bool enable_relight = 1;

	//std::string model_path = "../../model/no-channel-concat_Oct23_20-01_sh_4_bs_4_shape_256.onnx"; // R"()";
	//std::string model_path = "../../model/sh-ae_Dec08_12-09_sh_9_bs_16_shape_128.onnx";
	//std::string model_path = "../../model/Dec14_16-24_cross_in_6_sh_4_bs_8_shape_256_l2_add_self_supervision.onnx";
	std::string model_path = "../../assets/model/sim2real_fp32_256_256.onnx";
	std::string env_path = "../../assets/env_sh/9.txt";
	model_path = enable_relight ? model_path : "";

	bool showMirrorWindow = 1;
	bool useStereo = true;

	Options appOptions{};
	appOptions.channels = varjo_ChannelFlag_First | varjo_ChannelFlag_Second;
	appOptions.streamType = varjo_StreamType_DistortedColor;
	appOptions.useStereo = useStereo;
	appOptions.showMirrorWindow = showMirrorWindow;

	varjo_Session* m_session = varjo_SessionInit(); // 会话初始化
	if (varjo_GetError(m_session) != varjo_NoError) {
		printf("ERROR: Failed to initialize Varjo session\n");
		exit(EXIT_FAILURE);
	}

	// 创建程序
	auto app = std::make_unique<StreamingApplication>(m_session, appOptions, model_path, env_path);
	app->run();	

	varjo_SessionShutDown(m_session);
	//
	//{ // 结束 释放资源
	//	// 纹理和视图的释放
	//	// 交换链和镜像交换链释放
	//	varjo_FreeSwapChain(m_colorSwapChain);
	//	// 帧信息释放
	//	varjo_FreeFrameInfo(frameInfo);
	//	// 会话释放
	//}


	return 0;
}