# 运行上下文与数据域

`workspace/common/RuntimeContext`、`workspace/tools/RuntimeContext.py` 和桌面 `PathService` 读取同一 `contracts/RuntimeContext.schema.json`。解析过程只读取显式上下文、载荷清单、组件文件和工作根身份，不创建活动设置、实例凭据或缓存。公共接口见 [RuntimeContext](../workspace/common/doc/RuntimeContext.md) 和 [PathService](../workspace/desktop/services/doc/PathService.md)。

## 身份与清单

上下文固定为 `aime.v2.runtime-context.v1`，当前应用/版本/runtime 为 `AIMe2`、`v2.1`、`r2`。必填键由 schema 严格列出：模式与来源、三个应用身份、workspace/channel/test/release/build 身份、build_snapshot、namespace/instance、package_root/manifest_file、11条路径、cache_policy、Settings schema、初始暂停和参数快照。UUID 必须规范小写且非零；SHA-256 必须为64位小写十六进制。

`build_snapshot` 只有 `components`、`contracts`、`runtime_lock_sha256`、`model_sha256` 四组。components 固定 desktop/core/benchmark；contracts 固定 model/parameters/settings。按键排序、UTF-8、无缩进/空白的 JSON 编码计算 build_id；该结构仅含对象、字符串和 null，避免跨语言数值序列化差异。路径、签名字节、时间戳、instance 不参与 build_id。release_id 为当前 `app_version` 加 `-b` 和 build_id 前16位；当前为 `v2.1-b…`，dev 为 null。

载荷根的 dev-manifest.json 使用 `schema=aime.v2.dev-manifest.v1`；候选 release.json 使用 `layout_schema=aime.v2.package.v1`。清单和上下文的 application_id/app_version/runtime_id/workspace_id/release_id/build_id/build_snapshot 必须相等。清单 components 固定三个键，已构建项包含 component_id、artifact_sha256、相对 path；dev 未构建项可为 null，候选必须完整。消费者的实际文件与其记录路径绑定，并校验所有存在组件的实际产物 SHA。Benchmark 记录可指向只读源码快照清单，其来源生成和 worker 接入由后续任务实现。

清单 paths 固定 core_exe、runtime_root、model_file、contracts_dir 四个相对路径。dev 的 core 位于载荷，runtime/model 相对于工作根 shared，contracts 相对于工作根 workspace；候选全部相对于载荷根。解析器核对资源存在和限定位置；模型张量语义、实际 Runtime/模型锁和推理兼容性由 A03 验证工具及 A09 Core 接入检查，不能由上下文摘要字段推定推理已经验证。

## 模式与路径

| 模式/来源 | 数据根 | namespace | 策略 |
| --- | --- | --- | --- |
| dev/dev | 工作根 build/dev-data/workspace_id/dev_channel | dev:workspace_id:dev_channel | dev-compatible |
| test/dev 或 test/candidate | 工作根 build/test-data/test_run_id | test:workspace_id:test_run_id | isolated-test |
| release/candidate | Known Folder LocalAppData/AIMe2/releases/release_id | default | release-isolated |

dev 载荷必须为工作根 `build/run/dev-<channel>/AIMe`；工作根通过显式 LoadOptions 和 AIMe.json 绑定，不向父目录搜索。test 必须给出独立 test_run_id，即使使用候选载荷也不读取 dev 设置。生产 LocalAppData 通过 Windows Known Folder 解析；测试可由可信调用者注入项目 build 下的模拟目录。

state_root 为 data_root/state/instances/instance_id；credentials_file 为该目录下 credentials.json；logs 和 benchmarks 位于数据根，temp 为 data_root/temp/instance_id。dev/test cache_root 为 data_root/cache，release 为 data_root/cache/r2/model_sha256。这里只提供受限基目录；D01/A09 负责选择经过验证的兼容性子目录。

上下文中的绝对路径是见证值，必须与清单/模式推导出的路径逐一相等。载荷与数据根不得互相包含。路径严格使用 UTF-16 API 与 UTF-8 转换，拒绝相对路径、`.`/`..`、设备命名空间、保留设备名、重解析点及多硬链接文件。D:/AIMe 为默认保护根；没有该卷的用户机器不因维护者盘符被阻断，其他访问错误明确失败。写路径检查只允许当前 data_root 并继续保护载荷和旧根；实际写入服务还需执行原子提交及文件操作时的安全检查。

start_paused 必须为 true。launch_parameters 保留参数对象，递归拒绝 auth_token/private_key/access_token/lease_token 等凭据键；控制凭据只使用独立私有文件。缺清单、缺上下文、身份或边界错误报告 CTX_* 并退出，不选择旧根继续执行。

## 默认模板

contracts 的 MODEL_CONTRACT.json、TRACKING_PARAMETERS.json 保留冻结原契约字节；位置适配在 Core 接入阶段处理。defaults/profile.template.json 保留 A01 默认 Profile 原字节、raw/canonical/manifest 摘要。settings.template.json 是 `aime.v2.defaults.v1` 初始化模板，引用 Profile 的三类摘要、原目标/灵敏度/强度/热键、Benchmark 草稿与窗口默认值；活动 Settings 的持久化格式由 A17 实现。模板不包含维护者用户名、绝对目录或活动配置。

CMake 将契约/模板原字节复制到各 preset 的独立构建目录，并纳入组件输入记录。开发运行入口 D02 与发布收集 A29 消费这些已验证输入；模板不会由 A08 自动写入活动用户目录。

## 验证

在 workspace 中构建 test-release 的 RuntimeContextTests 与 AIMeDesktopTests，再执行 `ctest --preset test-release -R 'RuntimeContext|AIMeDesktopTests' --output-on-failure`。原生测试创建 build 内新 UUID 夹具，Python 与 Qt 复用其中四种模式并核对同一身份/路径；所有负例仅修改夹具。检查中文/空格、移动包、缺清单、错误身份、重复键、越界和旧根拒绝；不读写真实用户 Settings。

维护用 Draft 2020-12 验证器为 D:/DevTools/Python/validation-packages 的 jsonschema 4.26.0；通过显式 sys.path 注入运行环境，只用于 schema/meta-schema 和夹具检查，不进入冻结 r2 或产品依赖。
