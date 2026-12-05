# Stroke Vectorization via Involution Prediction

安装「位图线条识别」和本扩展。按[作者的说明](https://github.com/verven/InvolutionStrokeVectorization)准备 main 的 x64 Python 环境及两个 TorchScript 模型，在 main/config.env 中配置 CENTERLINE_MODEL 和 INTERSECTION_MODEL。转换路由模型时使用作者的 cpu 导出选项。设置 `STYLOS_INVOLUTION_ROOT` 为仓库根目录，`STYLOS_INVOLUTION_PYTHON` 为 main 环境的 python.exe 完整路径。可使用 CPU 版 PyTorch。

在 Stylos 目录下，用该环境安装 pnnx 后执行 `python StylosInvolution64.py --prepare-vulkan`。转换器比较两种输入尺寸的原模型和 Vulkan 输出，通过后将模型保存在 `%LOCALAPPDATA%\RETAS\RasterModels`。可通过 `STYLOS_NEURAL_MODELS` 指定目录。更新权重后重新转换。

重启 Stylos，在位图识别设置中选择 Involution。已转换并匹配权重的中心线网络通过 ncnn 使用 Vulkan，依赖本张图的半边集合与约束矩阵的交叉点路由继续在 CPU 上执行。在「环境设置 → 位图线条识别」选择 CPU 可直接运行原模型。选择 Vulkan 需要已转换且与当前权重匹配的模型。最终选线使用路由完成后的矢量折线。
