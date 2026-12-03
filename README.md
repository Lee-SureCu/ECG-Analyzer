# ECG Analyzer

C++20 离线 ECG 分析器，用于信号处理和科研验证。支持单导联分析和同步多导联融合，可读取 CSV 或 WFDB。JSON 报告包含心搏采样位置、RR 间期、瞬时心率、信号质量，评测模式还会输出逐拍匹配指标。

## 构建与测试

需要 CMake 3.24 或更新版本，以及支持 C++20 的编译器。Windows 可以在 Visual Studio 的开发者 PowerShell 中执行以下命令。

```powershell
cmake --preset default
cmake --build --preset default
ctest --preset default
```

Visual Studio 生成器的程序位于 `out/build/default/Debug/ecg_cli.exe`。单配置生成器的程序位于 `out/build/default/`。核心库和命令行均使用 C++ 标准库。

## 使用

CSV 支持 `mv` 或 `sample,mv` 表头。幅值单位为 mV，采样率通过 `--sample-rate` 指定，支持 100–2000 Hz。`mv` 格式从样点 0 开始顺序编号。`sample,mv` 格式的样点编号必须严格递增，跳号会记录为缺口。`NA`、`nan`、`NaN` 或带编号的空幅值表示缺测。

```csv
sample,mv
0,0.12
1,0.14
2,NA
5,0.18
6,0.20
```

```powershell
$ecgCli = '.\out\build\default\Debug\ecg_cli.exe'
& $ecgCli analyze --csv '.\record.csv' --sample-rate 250 --lead II |
    Set-Content -Encoding utf8 '.\analysis.json'
```

WFDB 读取器支持 MIT-BIH 风格的单段记录、格式 212 和 16、每导联每帧一个样点，以及标定后的 `V`、`mV`、`uV`。`.hea` 中的采样率、增益和基线用于时间和幅值换算。导联索引从 0 开始。将公开数据集的 `.hea`、`.dat` 和 `.atr` 放在同一目录即可运行以下示例。[PhysioNet MIT-BIH 数据集](https://physionet.org/content/mitdb/1.0.0/)

```powershell
& $ecgCli evaluate --wfdb '.\mitdb\100.hea' --lead 0 `
    --annotations '.\mitdb\100.atr' --tolerance-ms 150 |
    Set-Content -Encoding utf8 '.\100-evaluation.json'
```

`evaluate` 按时间顺序一对一匹配，默认容差为 ±150 ms，输出 TP、FP、FN、灵敏度、阳性预测值和已匹配心搏的平均绝对定位误差。低质量区间内的参考心搏仍计入灵敏度分母，同时报告信号覆盖率。常规分析 WFDB 时使用 `analyze --wfdb FILE.hea --lead INDEX`。两个命令都可以用 `--chunk-size` 改变每次读取的采样数。

### 多导联

用 `--leads` 指定两个或更多导联，参数顺序同时决定导联优先级。WFDB 使用从 0 开始的导联索引。CSV 使用表头中的导联名，例如 `sample,II,V1,V5`。每行的幅值单位为 mV，所有选定导联共享采样率和样点编号。省略 `sample` 列时从样点 0 开始编号。

```powershell
& $ecgCli analyze --csv '.\multilead.csv' --sample-rate 250 --leads II,V1,V5
& $ecgCli evaluate --wfdb '.\mitdb\100.hea' --leads 0,1 --annotations '.\mitdb\100.atr'
```

每路先独立检测。融合器将距离最早候选 80 ms 以内的候选合组，使用参与确认的最高优先级导联来定位心搏。两路及以上支持的候选优先保留。单路候选在该导联是当时优先级最高的可用导联时保留。200 ms 内发生冲突时，支持导联更多的候选优先，同等支持保留较早的候选。

多导联报告使用 JSON schema 2。顶层 `beats` 和 `quality` 是融合结果，`leads` 含各路的质量区间及摘要，`supporting_leads` 是对应心搏的 `leads` 数组索引。只要一路可用，融合时间线就连续。所有导联同时不可用时标记 `unavailable`，下一次心搏的 RR 重新起算。输入要求导联处在同一采样时钟上。融合在读完整条记录后执行，保留各路的检测事件和质量区间供复核。单导联命令继续使用 schema 1。

## 分析库与输出

- `ecg_core` 通过 `ecg::Analyzer` 提供 `process()` 和 `finish()`。每条记录创建一个实例，传入有序、无重叠的 `SampleBlock`。内核保留约一秒的质量判断数据及固定长度的检测状态。`finish()` 处理末尾未满一秒的样本，检测仅使用已读到的采样。
- `ecg_core` 也提供 `ecg::fuse_leads()`，接收同一时间轴上的各导联分析结果，输出融合心搏和可用覆盖区间。
- `ecg_io` 负责读取和标定输入，以及输出 JSON。`ecg_cli` 汇总各块结果并在标准输出写出完整报告，错误写入标准错误。
- 检测器使用因果带通滤波、斜率能量积分、自适应阈值和局部原始波形定位。对每个可用信号段，首个心搏的 `rr_seconds` 和 `heart_rate_bpm` 为 `null`。存在缺口、缺测、平线或幅值超限时，会开启新的连续段。
- 质量区间采用 `[first_sample, end_sample)`。初版质量标记基于缺测、平线和幅值阈值，`usable` 表示采样通过这些检查。`mean_heart_rate_bpm` 是有效逐拍心率的算术平均。

测试覆盖不同采样率和波形极性、分块一致性、缺口前后的 RR、CSV、WFDB 二进制解码、CLI JSON、多导联共识和导联缺测切换。
