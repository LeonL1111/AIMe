# Benchmark worker 隔离加载

A24 复用 r2 的 CPython 3.14.3、标准库和原 DLL/PYD。普通桌面启动、Profile 编解码及分析包检查继续使用原生代码。worker 的受控加载入口为 `workspace/benchmark/WorkerBootstrap.py`，准备入口为 `tools/WorkerRuntime.py`。

## 开发入口

先使用现有 `aime.py dev-build python` 生成 producer manifest，并对已准备的 channel 执行 `dev-sync`。然后运行：

```powershell
& D:\AIMe2.0\shared\runtime\r2\python\python.exe -I -B -X utf8 D:\AIMe2.0\tools\WorkerRuntime.py --channel default --probe
```

省略 `--probe` 返回供调用方使用的绝对路径命令、context、payload 和 producer_id。准备函数调用既有 `dev_context(..., 'benchmark')`；context 字段、build_snapshot 和跨语言规则保持 `aime.v2.runtime-context.v1`。

每个 instance 的源码冻结于 `temp_root/producer/<producer_id>`，只包含明确声明的 Python 模块、模型/参数契约及 B01 版本化定义，共 25 个文件。Python、GPU runtime、模型和 SDK 复用已有目录。已有 snapshot 必须完整校验后才能复用；source 与已经同步的 descriptor 不一致时显式报错，需要重新 build/sync。

producer_id 是文件路径到 SHA-256 映射的 canonical JSON SHA-256。闭包包含 AIMeBenchmark、BenchmarkSession、TrackingProfile、V123RuntimeContract、RuntimeContext、WorkerContext、WorkerBootstrap、BenchmarkContracts，以及维护用途的 AIMePaths。AST 检查拒绝闭包外的非标准库静态导入。

## 启动和校验顺序

1. `prepare_python()` 仅安装第一方 `python314._pth`（`Lib`、`DLLs`，不包含 `import site`），验证版本、搜索路径和 isolated 状态。供应商锁及 PE/PYD 字节保持原样；RuntimeChecks 在原锁集合之外精确核验这一个第一方配置文件。
2. 启动命令使用绝对 `python.exe`、`-I -B -X utf8`，以及 `-X pycache_prefix=<payload>/.bytecode`。该 prefix 必须不存在；`-B` 禁止写入，独立 prefix 避开现有标准库 pyc 缓存。开发调用使用 `CREATE_NO_WINDOW`。
3. bootstrap 使用标准库读取有界、拒绝重复键/非有限数/过深嵌套的 JSON。验证 descriptor 的 schema、字段、声明文件集合、producer_id 和 artifact SHA，再校验全部 payload 文件。
4. Windows 输入句柄拒绝并发写入和删除；路径拒绝重解析点、硬链接、设备路径、越界及受保护的 v1 根。context/manifest/descriptor 仅在读取期间锁定，允许运行期间后续 dev-sync；冻结源码和契约在 worker 生命周期内保持锁定。
5. 从已验证的内存源码安装受限 `importlib` loader，调用冻结的 RuntimeContext 执行完整 A08 校验。仅指定的模块名可由此 loader 加载，payload 不进入 `sys.path`，cwd/PYTHONPATH/user-site 不能提供模块。
6. WorkerContext 将已验证的 Core、模型、实例 state、benchmark、cache 和冻结契约路径适配到既有 AIMePaths 接口，再导入 Benchmark 业务模块。V123RuntimeContract 的维护入口保留原路径行为；受控 worker 使用明确的 context 模型和 cache 路径。

loader 保存全部源码字节，因此延迟导入也使用同一 producer。当前 probe 只完成模块加载和身份输出；A25 接入 attach-only 的真实端口、namespace、会话和 lease 后再调用业务入口。

## 冻结载荷

发行准备阶段使用 `freeze_payload(package/tools/benchmark/payload, descriptor)` 冻结小源码一次，并将 descriptor 安装到 `package/tools/benchmark/source-manifest.json`。发行 worker 从该固定位置加载，运行期间不读取 workspace 源码，也不按会话重复制 Python 或 payload。解释器位于 context 的 `runtime_root/python/python.exe`，第一方 `_pth` 同时随 runtime 安装。

release 使用 Windows Known Folder 和已有 release context 规则。隔离 test context 通过 `--developer-root` 显式提供 workspace 所有者；载荷位置按 artifact_origin 选择，数据位置按既有 context 模式校验。A24 测试使用冻结发行布局夹具：真实私有解释器、冻结模块和契约，合成模型及 executable 身份文件，验证 release 重复加载及 candidate test 加载；它验证加载，不替代 A28 的正式包构建或 GPU 推理验收。

## 验证

`WorkerRuntimeTests` 已接入 CTest：空 PATH 和污染 Python 环境/cwd、完整 Hash 和模块闭包、dev snapshot 不含 runtime/model、workspace 编辑与延迟导入、冻结契约并发写拒绝、篡改/额外文件/硬链接拒绝、发行载荷重复加载。测试编辑独立 workspace 夹具，保留真实源码。

A08 的 RuntimeContextTests/RuntimeContextPythonTests 继续验证四种模式的 C++/Python 一致性。RuntimeChecks 仍严格拒绝供应商集合之外的历史 75 个 pyc；A24 不删除这些文件，worker 的独立 bytecode prefix 避开它们。该已有 inventory 门禁需在发行任务中单独闭环。
