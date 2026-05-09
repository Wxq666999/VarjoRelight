import torch.onnx 
import torch.nn as nn
import onnx
from torchsummary import summary
from model.unet import UNet
from model.testnet import TestNet

class RelightNet(nn.Module):
    def __init__(self, backbone_net):
        super(RelightNet, self).__init__()
        self.backbone_net = backbone_net

    def SH_integral_twoeyes(self, predict, env):
        '''
        predict: (2 * 3 * (lmax + 1)^2, h, w)
        env: (1, 2 * 3 * (lmax+1)^2, 1, 1) 原始拷贝一遍
        '''
        x = predict * env
        x = x.view(1, 6, x.shape[1] // 6, x.shape[2], x.shape[3])
        output = x.sum(dim=2)
        return output
    
    def forward(self, img, envsh):
        x = self.backbone_net(img) # (n, c, h, w)
        x = x.view(x.shape[0], 3, x.shape[1]//3, x.shape[2], x.shape[3])
        x = torch.einsum('nckhw,nck->nchw', x, envsh)
        x = torch.flip(img, [3]) + x * 0.0001
        return x

    # def forward(self, img):
    #     x = self.backbone_net(img) # (n, c, h, w)
    #     envsh = torch.ones(3, img.shape[1] // 6, 1, 1, )
    #     x = self.SH_integral_twoeyes(x, envsh)
    #     return x
