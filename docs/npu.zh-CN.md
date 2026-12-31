# NPU 和 AI 程序

[English](npu.md) | 简体中文

NPU 驱动在[驱动包](update.zh-CN.md)里。CM5-IO、TaishanPi 3M、ROCK 4D 和 TaishanPi 4M 上都能用。TaishanPi 1M 没有 Windows 的 NPU 驱动。

**哪些程序会用它：** 目前只有 [charsiu](https://github.com/gahingwoo/charsiu)，用来跑语言模型。其他 AI 程序（包括 Copilot）不会用。

## 和模型对话

1. 固件设置里 *NPU (experimental)* 要是 Enabled（默认就是）。
2. 安装[工具包](update.zh-CN.md#工具)，重启。
3. 新开一个命令提示符：

       charsiu pull
       charsiu pull <列表里的名字>
       charsiu "Name three colors."

   只输入 `charsiu` 就开始对话。每个模型第一次运行要多等一两分钟。

`charsiu doctor` 会告诉你缺什么。更多：[使用 charsiu](https://github.com/gahingwoo/woa-rockchip-npu/blob/main/docs/zh-CN/use.md)。

## 有多快

| 板子 | 模型 | 回答速度 |
|---|---|---|
| TaishanPi 4M，NPU 1 GHz，2026-12-31 | Llama 3.2 1B，Q4 | 每秒 25.9 个 token |
| TaishanPi 4M，NPU 1 GHz，2026-12-31 | Qwen3 0.6B，Q4 | 每秒 27.9 个 token |
| TaishanPi 3M，2026-12-31 | Llama 3.2 1B，Q4 | 每秒 18.2 个 token |
| TaishanPi 3M，2026-12-31 | Qwen3 0.6B，Q8 | 每秒 22.7 个 token |
| TaishanPi 4M，NPU 1 GHz，2026-12-22 | Qwen3 0.6B，Q4 | 每秒 20.1 个 token |
| TaishanPi 3M，2026-11-26 | Llama 3.2 1B，Q8 | 每秒 16.1 个 token |

都有风扇。按下回车后 7 到 9 秒出第一个字，模型第一次启动要更久。更多数据：[性能](https://github.com/gahingwoo/woa-rockchip-npu/blob/main/docs/dev/performance.zh-CN.md)。

TaishanPi 4M 跑 1 GHz 需要 0.9.0 驱动包和比 v1.1-tspi4m.1 更新的固件，否则是 750 MHz。

每秒只有 3 个 token 左右，说明是 CPU 在算：运行 `charsiu doctor`。用一会儿变慢是因为热：装风扇。

## 看它有没有在工作

rk-monitor 显示每个 NPU 核心的负载。任务管理器只有在 TaishanPi 4M 加 Windows 11 24H2 或更新版本上才显示 NPU。
