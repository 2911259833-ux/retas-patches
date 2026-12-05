# Deep Sketch Vectorization via Implicit Surface Extraction

安装「位图线条识别」和本扩展，在[作者仓库](https://github.com/Nauhcnay/Deep-Sketch-Vectorization)按说明准备 Python 环境和 pretrained 权重。设置 `STYLOS_DEEP_SKETCH_ROOT` 为仓库根目录，`STYLOS_DEEP_SKETCH_PYTHON` 为该环境 x64 python.exe 的完整路径。PyTorch 可使用 CPU 版，Windows 环境还需能导入作者使用的 edge_distance_aabb。存在成对的 udf_light.pth、ndc_light.pth 时优先使用轻量模型，否则使用 full 权重。

在 Stylos 目录下，用该环境安装 pnnx 后执行 `python StylosDeepSketch64.py --prepare-vulkan`。转换器读取 UDF 权重，进行两种输入尺寸的 FP32 对比，通过后把模型保存在 `%LOCALAPPDATA%\RETAS\RasterModels`。可以用 `STYLOS_NEURAL_MODELS` 指定其他目录。更新权重后重新转换。

重启 Stylos，在位图识别设置中选择 Deep Sketch。已转换并匹配当前权重的距离场和关键点网络通过 ncnn 在 Vulkan 上运行。NDC、拓扑修复和矢量输出使用 CPU。在「环境设置 → 位图线条识别」选择 CPU 可直接运行原模型。选择 Vulkan 需要已转换且与当前权重匹配的模型。
