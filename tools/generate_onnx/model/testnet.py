import torch
import torch.nn as nn

class TestNet(nn.Module):
    def __init__(self, in_channels = 3, out_channels = 3):
        super(TestNet, self).__init__()
        # 定义网络层
        self.conv1 = nn.Conv2d(in_channels=in_channels, out_channels=4, kernel_size=3, padding=1)
        self.conv2 = nn.Conv2d(in_channels=4, out_channels=4, kernel_size=3, padding=1)
        self.conv3 = nn.Conv2d(in_channels=4, out_channels=4, kernel_size=3, padding=1)
        self.conv4 = nn.Conv2d(in_channels=4, out_channels=out_channels, kernel_size=3, padding=1)
        self.relu = nn.ReLU()
    
    def forward(self, x):
        ox = x
        x = self.relu(self.conv1(x))
        x = self.relu(self.conv2(x))
        x = self.relu(self.conv3(x))
        x = self.relu(self.conv4(x))
        return x + ox
        # result = x.clone()
        # # x = x.permute(1, 3, 0, 2)
        # # x = x.permute(3, 2, 0, 1)
        # # nhwc to nchw

        # x = x[:, :, :, :3]
        # x = x.permute(0, 3, 1, 2)
        # # 前向传播
        # x = self.relu(self.conv1(x))
        # x = self.relu(self.conv2(x))
        # x = self.relu(self.conv3(x))
        # x = self.relu(self.conv4(x))
        # # nchw to nchw
        # x = x.permute(0, 2, 3, 1)
        
        # # ones_channel = torch.ones((x.shape[0], x.shape[1], x.shape[2], 1), device=x.device, dtype=x.dtype)

        # # # 将现有的 3 个通道和新通道拼接在一起
        # # x = torch.cat((x, ones_channel), dim=-1)  # 在最后一维（通道维度）拼接
        # return result
    
if __name__ == "__main__":
    model = TestNet()

    input_tensor = torch.randn(1, 1152, 1152 * 2, 4)
    # input_tensor = torch.randn(2, 1152, 1152, 4)

    # 执行前向传播
    output_tensor = model(input_tensor)

    # 打印输出张量的形状
    print("Output shape:", output_tensor.shape)
    # print("Conv1 Weights:", model.conv1.weight)
    # print("Conv1 Bias:", model.conv1.bias)
    print(output_tensor)
