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

## C++ 联合工作台

打开 `/studio.html` 使用原双案例界面。样例一的扩展实验提供光谱性能及道路通断模拟。样例二使用上传影像时调用 C++ NDVI，内置小麦样例直接读取观测指数。独立报告位于 `/survey` 和 `/survey/farm`。两条主线的表单、统计表、SVG、PNG 图层和离线 HTML 报告由 `backend/workbench.cpp` 生成。原项目管理与其他专题仍使用既有界面。依赖 Windows x64、OpenCV、原有模型和 `build/gis-env`。数据适配器 `workbench_data.py` 沿用 Python 的 SQLite 项目查询、模型调度、GeoTIFF 读入、按地块取 NDVI 中位数及试验数据预处理。临时数据在请求完成后清理。请本地保存报告，后处理参数和模型对比不会覆盖已有任务结果。

- 城乡空间调查使用同一网格的三张掩膜。8 邻域 BFS 过滤、封闭孔洞填充及道路闭运算后，比较冲突、斑块、窗口密度与道路距离。真值应为同网格 0/255 单通道 PNG。面积换算仅适用于已知方形像元。斑块数量不等于建筑栋数。
- 智慧农业使用 [AGIcam 试验数据](https://zenodo.org/records/17970104) 或自有多期数据。示例按品种分组留出。最近质心、欧氏距离 KNN 和基尼决策树仅从训练集学习。回归以预测类别选择训练模型，使用均值或均值加峰值，SVD 求解。测试数量和有效对照数量可能不同，不能仅凭小样本得出跨区域结论。

在完成原项目配置后运行以下检查。集成测试需要本地服务、艾姆斯样例以及已缓存或可联网下载的小麦资料。

```powershell
cmake --build build --config Release --target remote_backend survey_test experiments_test
ctest --test-dir build -C Release --output-on-failure
& build/gis-env/Scripts/python.exe tests/check_workbench.py
& build/gis-env/Scripts/python.exe tests/check_experiments.py
```

### 扩展实验

- `SpectralEngine` 处理 ExG、NDVI、NDWI、GNDVI、SAVI。第 4 通道须由用户确认为近红外。输入颜色值为相对亮度或反射率，不能将普通航拍亮度当作定标反射率。按块对比串行与线程池 2、4、8 分块，每组运行三次取中位数再求和。耗时包含调度，不含网络、解码及展示。按像素核对一致性。
- `RoadGraph` 在道路前景上按八邻域搜索，禁止穿过两个障碍像元的夹角。并查集统计连通域，默认通过两次 BFS 在最大分量上选取相距较远的点。骨架用于展示。Dijkstra 和欧氏启发式 A* 采用相同权重，水平与垂直为 1，对角为 √2。结果仅作栅格实验，不表示现实道路可达性。
- `ExperimentService` 负责接口校验与互斥访问，`WorkerPool` 负责队列和工作线程的生命周期。接口测试需本机后端运行，不改动影像库。
