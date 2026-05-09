import onnx

# 加载ONNX模型
onnx_model = onnx.load("test.onnx")

# 验证模型
onnx.checker.check_model(onnx_model)

print("ONNX模型验证成功。")
