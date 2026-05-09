import torch.onnx 
import torch.nn as nn
import onnx
from torchsummary import summary
from model.unet import UNet
from model.testnet import TestNet
from model.relightnet import RelightNet

# 转换的onnx格式的名称，文件后缀需为.onnx
onnx_file_name = "../../build/bin/test.onnx"

# float32还是float16
useFloat16 = True

# 输入
sh_order = 2
height = 512
width = height * 2
aspectRatio = 1 #1.1663
backbone_net_input_channel = 3
backbone_net_output_channel = (sh_order + 1) * (sh_order + 1) * backbone_net_input_channel

input_img = torch.randn(1, backbone_net_input_channel, height, width)
envsh = torch.randn(1, 3, (sh_order + 1) * (sh_order + 1))

if useFloat16:
    input_img = input_img.half().to("cuda")
    envsh = envsh.half().to("cuda")

# 模型
backbone_net = TestNet(backbone_net_input_channel, backbone_net_output_channel)
backbone_net = UNet(backbone_net_input_channel, backbone_net_output_channel)
model = RelightNet(backbone_net)
if useFloat16:
    model = model.half().to("cuda")
# 加载权重，将model.pth转换为自己的模型权重
# 如果模型的权重是使用多卡训练出来，我们需要去除权重中多的module. 具体操作可以见5.4节
# model = model.load_state_dict(torch.load("model.pth"))
# 打印模型参数
# for name, param in model.named_parameters():
#     if param.requires_grad:
#         print(f"Layer: {name} | Size: {param.size()} | Values : {param[:2]} \n")

# 导出模型前，必须调用model.eval()或者model.train(False)
model.eval()
# summary(model, (4, 1152, 1152), batch_size=6, device='cpu')


# 导出模型
output = model(input_img, envsh)

torch.onnx.export(model,        # 模型的名称
                  (input_img, envsh),   # 一组实例化输入
                  onnx_file_name,   # 文件保存路径/名称
                  export_params=True,        #  如果指定为True或默认, 参数也会被导出. 如果你要导出一个没训练过的就设为 False.
                  # opset_version=10,          # ONNX 算子集的版本，当前已更新到15
                  do_constant_folding=True,  # 是否执行常量折叠优化
                  input_names = ['img', 'envsh'],   # 输入模型的张量的名称
                  output_names = ['output'], # 输出模型的张量的名称
                  # dynamic_axes将batch_size的维度指定为动态，
                  # 后续进行推理的数据可以与导出的input_img的batch_size不同
                #   dynamic_axes={'input' : {0 : 'batch_size'},    
                #                 'output' : {0 : 'batch_size'}}
                )

# 加载ONNX模型
onnx_model = onnx.load(onnx_file_name)

# 验证模型
onnx.checker.check_model(onnx_model)

print("ONNX模型验证成功。")

