# 遥感智能解译与空间决策平台

Windows 单机课程项目。C++17 负责影像目录、持久化任务队列、ONNX 推理、GDAL 空间处理和数学分析。Streamlit 保留表单、文件读取与数据整理、图表和结果查询。

## C++ 分析服务

- `ImageEngine` 统一解码、切片、拼接、推理与掩膜清理。道路通过 ONNX Runtime C API，建筑、FLAIR 和 EuroSAT 使用 OpenCV DNN。模型在第一次使用时加载。建筑案例和变化检测都过滤小于 8 像素的连通域。
- `GeoRaster` 管理 GDAL 数据集和内存文件。双期影像按前期网格最近邻重投影，只统计共同有效区域。只有投影坐标并具备线性单位时才输出平面平方米。地块输入为 WGS84，红光和近红外波段从 1 开始。
- `SurveyTasks` 执行专题分析，`Scheduler` 负责 SQLite 专题队列。建筑任务沿用现有 C++ 影像队列。两条队列经 JobSource 接口提交给同一个八线程 WorkerPool，各队列内部保持顺序，重启后重新执行中断任务。联合项目和子任务在同一事务登记。教学下载按数据源和产品去重，样区与日期在 teaching.json。每个数据目录只启动一个后端。
- `MathematicalAnalysis` 和 `CropModel` 提供时序插值、最近质心、KNN、决策树、线性回归、MAE、RMSE 和 R²。Winnipeg 使用训练集标准差和七类质心。按样本留出不代表跨区泛化。随交互请求同步计算的实验不经过持久化队列，按页面操作归档。
- `BatchInput` 从 build/inputs 读取同机网页端生成的临时文件。每份不超过 512 MiB，影像最多 1600 万像素。请求结束后客户端清理临时文件。普通影像表单仍限 10 MiB。

CMake 首次配置会校验并缓存 nlohmann/json 3.11.3 和 ONNX Runtime 1.19.2 头文件。Windows x64 服务直接加载 GIS_PACKAGES 下 rasterio.libs 和 onnxruntime/capi 的原生 DLL，无需启动 Python 推理进程。默认路径为 build/gis-env/Lib/site-packages，其他环境通过 -DGIS_PACKAGES=绝对路径 指定。模型与运行库不提交到仓库。

## 助教离线演示

开发版从 /studio.html 的“打开 C++ 本地工作台”进入 /native.html。离线包解压后双击 RemoteLab.exe，浏览器打开 http://127.0.0.1:18088/native.html。目标为 Windows x64，建议 Windows 11。不要在压缩文件中运行。交付只需 ZIP，保留 portable.ini。详细操作见 DEMO.txt。

- C++ 的 FarmStudy 读取 AGIcam 原始 CSV、按周取中位数、补缺测、按品种留出，并输出曲线 SVG。浏览器用本地 HTML、CSS、JavaScript 处理表单与交互。可上传八周 NDVI 表，或选择 3 至 512 期 GeoTIFF（每幅最多 10 MiB）、WGS84 地块 GeoJSON 及调查 CSV。文件名以 YYYY-MM-DD 开头，地块属性 plot 对应表头 plot,crop,yield_kg_ha，待测行留空后两列。原生版按时间排序并逐期提取 NDVI。较大文件仍可用开发版批处理。
- InferenceSession 抽象推理接口由 OpenCvSession 和 RoadSession 实现。JobSource 抽象持久化队列，Catalog 与 Scheduler 分别实现 processOne。任务提交后唤醒队列，同一队列顺序执行，两个队列可并发。光谱并行实验与 ExG 复用相同线程池，HTTP 和模型库的内部线程由各自库管理。
- SpatialCatalog 使用独立 app_migrations 记录升级，保留旧目录的 user_version。首次检索时以 GDAL 将影像边界加密采样并转换为 WGS84，缓存空间范围并维护 R*Tree。检索是外包矩形相交，非精确多边形相交，不支持跨日期变更线的查询。缺少地理坐标时仅参与普通检索。
- job_events 记录升级后任务状态的变化。run_inputs 关联专题任务及其输入影像，保留历史编号。检查使用 quick_check 和 foreign_key_check。备份通过 VACUUM INTO 写入 data/backups。恢复时应先退出所有服务，在保留原库副本后用验证过的快照恢复 catalog.sqlite3。
- 开发机上运行 build/gis-env/Scripts/python.exe package_demo.py 生成独立 ZIP，参数可指定尚不存在的输出路径。需要 Release 编译产物、Visual Studio x64 CRT、GIS 环境、三个提取模型、build 中两份原始小麦 CSV，以及影像库或 build/public_samples 中对应的四份 NAIP 数据。脚本按哈希白名单提取样例，排除现有数据库、密钥、上传文件及 Python 环境。离线包只保留所需原生库、教学数据和网页，不包含 EuroSAT 或在线 WorldCover 核验。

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

    ctest --test-dir build -C Release --output-on-failure
    .\build\gis-env\Scripts\python tests/check_native.py
    .\build\gis-env\Scripts\python tests/check_experiments.py
    .\build\gis-env\Scripts\python tests/check_masks.py

check_native.py 使用临时 SQLite 和端口 18080，检查旧表升级、重启恢复、任务删除、GDAL、掩膜和数学分析，不写入正式影像库。

检查包含相同双期、部分跨界、尺寸不一致及非二值像素。正确结果为四项通过。

可从 [Rasterio 官方样例](https://raw.githubusercontent.com/rasterio/rasterio/main/tests/data/RGB.byte.tif) 下载公开 GeoTIFF，在影像库登记后检查尺寸 791 × 718，再进入专题工作台读取波段和空间参考。建筑提取的领域样例可选用带参考标注的 WHU 512 × 512 航拍图。面积评估应核对分辨率与标注。

## 成果与复核
从“任务与调查报告 → 全部任务与调查成果”查看任务、网页调查与 GIS 报告。网页归档以本地后台保存，打开“调查简报与归档”会将当前浏览器旧记录同步到后台。旧网页记录按输入文件名关联，目录中的改名影像可通过“全部影像”查阅。

## 双案例工作台

使用 /studio.html 对同一幅影像联合提取建筑、耕地与道路，或用同一批地块进行分类和估产。单项实验从案例实践进入。数据管理按影像、参考资料、样本分区，下载入口在影像库内。任务管理维护记录，图层展示仅对照成果。

### 扩展实验

- `SpectralEngine` 处理 ExG、NDVI、NDWI、GNDVI、SAVI。第 4 通道须由用户确认为近红外。输入颜色值为相对亮度或反射率，不能将普通航拍亮度当作定标反射率。按块对比串行与线程池 2、4、8 分块，每组运行三次取中位数再求和。耗时包含调度，不含网络、解码及展示。按像素核对一致性。
- `RoadGraph` 在道路前景上按八邻域搜索，禁止穿过两个障碍像元的夹角。并查集统计连通域，默认通过两次 BFS 在最大分量上选取相距较远的点。骨架用于展示。Dijkstra 和欧氏启发式 A* 采用相同权重，水平与垂直为 1，对角为 √2。结果仅作栅格实验，不表示现实道路可达性。
- `ExperimentService` 负责接口校验与互斥访问，`WorkerPool` 负责队列和工作线程的生命周期。接口测试需本机后端运行，不改动影像库。
