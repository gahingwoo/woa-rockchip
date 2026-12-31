# NPU and AI programs

English | [简体中文](npu.zh-CN.md)

The NPU driver is in the [driver package](update.md). It works on the CM5-IO,
the TaishanPi 3M, the ROCK 4D and the TaishanPi 4M.
The TaishanPi 1M has no NPU driver for Windows.

**Which programs use it:** today only [charsiu](https://github.com/gahingwoo/charsiu),
which runs language models. Other AI programs, Copilot included, do not.

## Chat with a model

1. Firmware setup: *NPU (experimental)* must be Enabled, the default.
2. Install the [tools package](update.md#tools) and restart.
3. In a new Command Prompt:

       charsiu pull
       charsiu pull <name from the list>
       charsiu "Name three colors."

   Plain `charsiu` starts a conversation. The first run of a model takes a
   minute or two longer.

`charsiu doctor` says what is missing. More:
[using charsiu](https://github.com/gahingwoo/woa-rockchip-npu/blob/main/docs/use.md).

## How fast

| Board | Model | Answer |
|---|---|---|
| TaishanPi 4M, NPU at 1 GHz, 2026-12-31 | Llama 3.2 1B, Q4 | 25.9 tokens a second |
| TaishanPi 4M, NPU at 1 GHz, 2026-12-31 | Qwen3 0.6B, Q4 | 27.9 tokens a second |
| TaishanPi 3M, 2026-12-31 | Llama 3.2 1B, Q4 | 18.6 tokens a second |
| TaishanPi 3M, 2026-12-31 | Qwen3 0.6B, Q8 | 22.8 tokens a second |
| TaishanPi 4M, NPU at 1 GHz, 2026-12-22 | Qwen3 0.6B, Q4 | 20.1 tokens a second |
| TaishanPi 3M, 2026-11-26 | Llama 3.2 1B, Q8 | 16.1 tokens a second |

All with a fan. The first word comes 7 to 8 seconds after Enter; the first
start of a model takes longer. More numbers:
[performance](https://github.com/gahingwoo/woa-rockchip-npu/blob/main/docs/dev/performance.md).

1 GHz on the TaishanPi 4M needs driver package 0.9.0 and firmware newer than
v1.1-tspi4m.1; otherwise it runs at 750 MHz.

About 3 tokens a second means the CPU is doing the work: run `charsiu
doctor`. Slower after a while means heat: fit a fan.

## See it working

rk-monitor shows the load of each NPU core. Task Manager shows the NPU only
on the TaishanPi 4M with Windows 11 24H2 or later.
