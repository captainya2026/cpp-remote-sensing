# 遥感智能解译与空间决策平台

Windows 单机课程项目。C++17 负责影像目录、持久化任务队列、ONNX 推理、GDAL 空间处理和数学分析。Streamlit 保留表单、文件读取与数据整理、图表和结果查询。

## C++ 分析服务

- `ImageEngine` 统一解码、切片、拼接、推理与掩膜清理。道路通过 ONNX Runtime C API，建筑、FLAIR 和 EuroSAT 使用 OpenCV DNN。模型在第一次使用时加载。建筑案例和变化检测都过滤小于 8 像素的连通域。
- `GeoRaster` 管理 GDAL 数据集和内存文件。双期影像按前期网格最近邻重投影，只统计共同有效区域。只有投影坐标并具备线性单位时才输出平面平方米。地块输入为 WGS84，红光和近红外波段从 1 开始。
- `SurveyTasks` 执行专题分析，`Scheduler` 负责 SQLite 专题队列。建筑任务沿用现有 C++ 影像队列。两条队列经 JobSource 接口提交给同一个八线程 WorkerPool，各队列内部保持顺序，重启后重新执行中断任务。联合项目和子任务在同一事务登记。教学下载按数据源和产品去重，样区与日期在 teaching.json。每个数据目录只启动一个后端。
- `MathematicalAnalysis` 和 `CropModel` 提供时序插值、最近质心、KNN、决策树、线性回归、MAE、RMSE 和 R²。Winnipeg 使用训练集标准差和七类质心。按样本留出不代表跨区泛化。随交互请求同步计算的实验不经过持久化队列，按页面操作归档。
- `BatchInput` 从 build/inputs 读取同机网页端生成的临时文件。每份不超过 512 MiB，影像最多 1600 万像素。请求结束后客户端清理临时文件。普通影像表单仍限 10 MiB。

CMake 首次配置会校验并缓存 nlohmann/json 3.11.3 和 ONNX Runtime 1.19.2 头文件。Windows x64 服务直接加载 GIS_PACKAGES 下 rasterio.libs 和 onnxruntime/capi 的原生 DLL，无需启动 Python 推理进程。默认路径为 build/gis-env/Lib/site-packages，其他环境通过 -DGIS_PACKAGES=绝对路径 指定。模型与运行库不提交到仓库。

## 影像、数据库与农业算法

- 在影像库点“查看影像”，展开“影像质量检测”。接口 GET /api/catalog/{id}/quality 只读。亮度、对比度、灰度熵、拉普拉斯方差和明暗比例取自 8 位预览，尽可能用原图有效区掩膜排除无效像素。参考系和波段数读取原图。不同分辨率或不同拉伸方式之间不宜直接对比清晰度。
- backend/engine/remote_image.hpp 按需解码预览、打开 GDAL 栅格。analysis_strategy.cpp 注册六个案例的任务策略。建筑物沿用原任务队列，另五项使用专题队列。临时农业试验直接调用数学库。backend/database/repositories.hpp 管理影像、样本和队列访问，database.hpp 提供异常回滚。
- backend/algorithms/crop_models.hpp 封装最近质心、KNN、CART、随机森林和单产回归。自有地块及联合分析请求通过 POST /api/native/fit 的 compare=true 开启对照列。分类主结果使用最近质心。加权 KNN 按欧氏距离倒数投票，存在零距离时仅统计完全匹配项。森林使用固定种子 42、15 棵自助抽样树，每个节点随机选取特征数平方根向下取整个候选特征。
- 估产主结果沿用均值与峰值最小二乘回归。岭回归对照的惩罚系数为 0.01，截距不受惩罚。每类至少需要 4 个有效训练单产。联合估产按预测类别选取回归模型。大麦模板仍采用上年同站同品种作基线，Winnipeg 仍采用原七类验证流程。
- AGIcam 教学验证使用 50 个地块，按品种划分 35 个训练地块和 15 个留出地块。该次留出集最近质心正确 15 个，随机森林正确 14 个。主模型与岭回归的 MAE 分别为 646.91 和 713.25 kg/ha。样本仅涉及两类小麦，不能据此推断跨地区表现。

## 空间分析、报告与性能

- 四个空间案例的结果下方和图层展示页提供「空间统计与模型评价」。范围留空时采用全图。局部范围示例为 [[0,0],[80,0],[80,20],[40,20],[40,60],[0,60]]，按列、行提供不自交多边形的 3 至 128 个整数顶点，起点不用重复。九宫格以原始结果图左上角为起点，分母仅包含各格在所选范围内的有效像素。分区样本量很小时覆盖率可能波动较大。
- 精度评价需要与输出网格对齐的单通道 8 位 0/255 参考掩膜。变化监测用新增与减少的并集作为前景。上传者需要确认空间配准。未提供真值时只做空间统计。分母为零的指标标为无定义。七类作物验证的宏平均 F1 排除实测和预测均为空的类别。
- 空间报告由 C++ 生成并保存到 analysis_reports。可在任务管理选中相应记录后查看、下载和删除。农业报告从已完成的归档数据按需生成，不额外写入数据库。需要长期保留时请在删除任务之前下载 HTML。
- 任务管理展开「运行性能」，点击刷新获取快照。排队和运行中来自 SQLite。活跃线程和待执行工作项来自共享线程池，一个工作项可能处理多条业务任务。耗时使用单调时钟，统计后台任务执行和同步地块模型拟合，不含排队，重启后重置。P95 取各类型最近最多 100 次执行的第 ceil(0.95 × N) 个顺序统计量。
- 任务检索、最近成功任务回退、项目列表、图层筛选和分类指标在 C++ 中处理。Python 保留 Streamlit 表单、视图、部分数据读取和绘图。

## 工程目录

本地样例、模型、数据库和构建目录不随 Git 提交。请保留 build/gis-env 运行环境。build/backups 仅保留代码回滚资料。当前数据库位于 data/。

- backend/ — core, api, database, engine, gis, algorithms, services
- web/ — index.html, pages/{data,studio,cases,results}, css, js, templates
- python/ — gis_app.py, views, services, analysis
- config/ — teaching.json, model-sources.json
- scripts/ — start-gis.ps1, fetch_models.py
- tests/ — cpp, python
- data/ — SQLite, uploads, results, backups
- datasets/ — public_samples, model_samples, UCI, AGIcam
- models/ — ONNX
- build/ — CMake, gis-env, inputs

- C++ 的 FarmStudy 读取 AGIcam 原始 CSV、按周取中位数、补缺测、按品种留出，并输出曲线 SVG。浏览器用本地 HTML、CSS、JavaScript 处理表单与交互。可上传八周 NDVI 表，或选择 3 至 512 期 GeoTIFF（每幅最多 10 MiB）、WGS84 地块 GeoJSON 及调查 CSV。文件名以 YYYY-MM-DD 开头，地块属性 plot 对应表头 plot,crop,yield_kg_ha，待测行留空后两列。原生版按时间排序并逐期提取 NDVI。较大文件仍可用开发版批处理。
- InferenceSession 抽象推理接口由 OpenCvSession 和 RoadSession 实现。JobSource 抽象持久化队列，Catalog 与 Scheduler 分别实现 processOne。任务提交后唤醒队列，同一队列顺序执行，两个队列可并发。光谱并行实验与 ExG 复用相同线程池，HTTP 和模型库的内部线程由各自库管理。
- SpatialCatalog 使用独立 app_migrations 记录升级，保留旧目录的 user_version。首次检索时以 GDAL 将影像边界加密采样并转换为 WGS84，缓存空间范围并维护 R*Tree。检索是外包矩形相交，非精确多边形相交，不支持跨日期变更线的查询。缺少地理坐标时仅参与普通检索。
- job_events 记录升级后任务状态的变化。run_inputs 关联专题任务及其输入影像，保留历史编号。检查使用 quick_check 和 foreign_key_check。备份通过 VACUUM INTO 写入 data/backups。恢复时应先退出所有服务，在保留原库副本后用验证过的快照恢复 catalog.sqlite3。

## Windows x64 一键部署

用 Git 克隆仓库后，在项目根目录双击「首次安装.bat」。首次运行需要联网，预留安装开发工具和下载模型的时间与磁盘空间。脚本会优先复用已有安装，缺少工具时通过 WinGet 请求安装 Visual Studio 2022 Build Tools、CMake 或 Python 3.12。系统可能要求确认许可、管理员权限或重启。已有 Visual Studio 但缺 SDK 时，用 Visual Studio Installer 补装 Windows SDK。使用 64 位 Python 3.11 及以上版本。没有 WinGet 时请先自行安装上述工具。

- 「首次安装.bat」创建 build/gis-env，安装 Python 依赖，校验并准备 OpenCV、模型和教学数据，编译 Release 后端和 C++ 启动器。OpenCV 优先查找 OpenCV_DIR、已有 CMake 缓存及 C:/opencv/build，找不到时使用带 SHA-256 校验的 OpenCV 4.14.0 Windows 自解压包，解压到 build/deps。可在 PowerShell 运行 .\scripts\setup.ps1 -NoInstall 禁止自动安装系统工具及解压 OpenCV，此选项仍会配置项目依赖。
- 「启动平台.bat」首次启动自动执行安装，后续执行增量编译。日常直接双击根目录 Launcher.exe 可跳过编译。等后端和 Streamlit 都就绪后自动打开 http://127.0.0.1:8080/ 。重复启动只打开网页。启动器窗口可最小化，关闭窗口会关闭本次托管的服务。
- 「关闭平台.bat」向本项目启动器发出关闭请求。队列有任务时会等待，建议在没有上传、同步计算或下载操作时关闭。使用旧方式手动启动的服务需要从原终端停止。端口 8080、8501 被占用时不会强制结束其他程序。
- 「检查环境.bat」检查工具链、Python 环境、模型、教学数据和编译产物。更新代码前先关闭平台，git pull 后双击「启动平台.bat」。依赖变化、首次安装中断或缺少文件时重跑「首次安装.bat」。不要复制其他电脑的 build 文件夹。生成的 Launcher.exe、build、models、datasets 和 data 不提交 Git。若项目整体移动，请在新位置重新配置构建环境。

模型来源和校验值在 config/model-sources.json。scripts/fetch_datasets.py 准备 Winnipeg、AGIcam 小麦与大麦数据和六幅 NAIP 教学影像。影像范围和时相在 config/teaching.json。模板优先使用已入库记录，再使用本地样例，其余样区和在线核验仍需要网络。运行时自动建立本机 SQLite 数据库，不会获取他人的上传影像和任务。样例下载校验失败时请核对来源，不要直接跳过校验。

启动器日志位于 build/launcher.log、build/backend.log 和 build/streamlit.log。需要单独调试服务时可在两个终端分别运行 .\build\Release\remote_backend.exe 和 .\scripts\start-gis.ps1 。关闭平台后运行 .\tests\windows\launcher.ps1 可测试端口保护、重复启动、健康检查和关闭。Launcher.exe 支持 --headless、--status 和 --stop，状态查询退出码 0 表示就绪、2 表示服务尚未就绪、3 表示没有运行中的启动器。

## 验收
先启动 C++ 后端，然后运行：

    ctest --test-dir build -C Release --output-on-failure
    .\build\gis-env\Scripts\python tests/python/check_native.py
    .\build\gis-env\Scripts\python tests/python/check_experiments.py
    .\build\gis-env\Scripts\python tests/python/check_masks.py

check_native.py 使用临时 SQLite 和端口 18080，检查旧表升级、重启恢复、任务删除、GDAL、掩膜和数学分析，不写入正式影像库。

检查包含相同双期、部分跨界、尺寸不一致及非二值像素。正确结果为四项通过。

可从 [Rasterio 官方样例](https://raw.githubusercontent.com/rasterio/rasterio/main/tests/data/RGB.byte.tif) 下载公开 GeoTIFF，在影像库登记后检查尺寸 791 × 718，再进入专题工作台读取波段和空间参考。建筑提取的领域样例可选用带参考标注的 WHU 512 × 512 航拍图。面积评估应核对分辨率与标注。

## 成果与复核
从“任务与成果 → 任务管理”查询记录，在“图层展示”查看成果。网页归档以本地后台保存，打开“调查简报与归档”会将当前浏览器旧记录同步到后台。旧网页记录按输入文件名关联，目录中的改名影像可通过“全部影像”查阅。

## 双案例工作台

使用 /studio.html 对同一幅影像联合提取建筑、耕地与道路，或用同一批地块进行分类和估产。单项实验从案例实践进入。数据管理按影像、参考资料、样本分区，下载入口在影像库内。任务管理维护记录，图层展示仅对照成果。

### 扩展实验

- `SpectralEngine` 处理 ExG、NDVI、NDWI、GNDVI、SAVI。第 4 通道须由用户确认为近红外。输入颜色值为相对亮度或反射率，不能将普通航拍亮度当作定标反射率。按块对比串行与线程池 2、4、8 分块，每组运行三次取中位数再求和。耗时包含调度，不含网络、解码及展示。按像素核对一致性。
- `RoadGraph` 在道路前景上按八邻域搜索，禁止穿过两个障碍像元的夹角。并查集统计连通域，默认通过两次 BFS 在最大分量上选取相距较远的点。骨架用于展示。Dijkstra 和欧氏启发式 A* 采用相同权重，水平与垂直为 1，对角为 √2。结果仅作栅格实验，不表示现实道路可达性。
- `ExperimentService` 负责接口校验与互斥访问，`WorkerPool` 负责队列和工作线程的生命周期。接口测试需本机后端运行，不改动影像库。
