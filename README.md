# 遥感智能解译与空间决策平台

Windows 单机课程项目。C++17 服务负责影像目录、SQLite 任务、OpenCV 推理与掩膜比较；Python GIS 服务负责地理资料、波段分析与专题报告。

## 在新电脑运行
安装 Visual Studio 2022 或更新版本的 C++ 桌面开发工具及 Windows SDK、CMake、64 位 OpenCV（含 DNN）与 64 位 Python 3.11 或以上版本。在仓库根目录用 PowerShell 执行下列命令。OpenCV 安装位置不同请相应修改。

    py -3 -m venv build/gis-env
    .\build\gis-env\Scripts\python -m pip install -r requirements-gis.txt onnx
    .\build\gis-env\Scripts\python fetch_models.py
    cmake -S . -B build -DOpenCV_DIR=C:/opencv/build
    cmake --build build --config Release
    $env:PATH="C:/opencv/build/x64/vc16/bin;$env:PATH"
    .\build\Release\remote_backend.exe

在第二个终端运行 .\start-gis.ps1 。打开 http://127.0.0.1:8080 ，专题服务位于 http://127.0.0.1:8501 。模型源地址及 SHA-256 见 model-sources.json。模型约占 460 MB，下载、转换和校验在本机进行。运行记录保存在 data 目录。

## 验收
先启动 C++ 后端，然后运行：

    .\build\gis-env\Scripts\python tests/check_masks.py

检查包含相同双期、部分跨界、尺寸不一致及非二值像素。正确结果为四项通过。

可从 [Rasterio 官方样例](https://raw.githubusercontent.com/rasterio/rasterio/main/tests/data/RGB.byte.tif) 下载公开 GeoTIFF，在影像库登记后检查尺寸 791 × 718，再进入专题工作台读取波段和空间参考。建筑提取的领域样例可选用带参考标注的 WHU 512 × 512 航拍图。面积评估应核对分辨率与标注。

## 成果与复核
从“任务与调查报告 → 全部任务与调查成果”查看任务、网页调查与 GIS 报告。网页归档以本地后台保存，打开“调查简报与归档”会将当前浏览器旧记录同步到后台。旧网页记录按输入文件名关联，目录中的改名影像可通过“全部影像”查阅。
