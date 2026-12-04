# firmware/ —— 黄山派板级工程

本目录放置基于思澈 SiFli SDK 的板级工程（SF32LB52x，RT-Thread）。脚手架**不内置 SDK**，请按课程资料索引中的官方文档获取。

## 建议的分层方式

```
src/                  可移植、不依赖硬件的算法/逻辑（滤波、消抖、状态机、协议解析）
                      → 在 PC 上用 tests/ 做单元测试，通过后再引入板级工程
firmware/<项目名>/    板级工程：外设驱动、RT-Thread 线程、LVGL 界面
                      → 调用 src/ 中的模块；真机行为通过“物理验证”留证（见 docs/guides/agent-collaboration.md）
```

## 引入 src/ 模块的方式

在板级工程的构建脚本（SConscript）中把仓库根目录的 `src/` 加入源码与头文件路径即可。具体写法以你所用 SDK 版本的示例工程为准——让 agent 先读你工程里已有的 SConscript，再按同样风格修改，不要凭空生成构建脚本。

## 提交约定

- 板级工程的源码、配置入库；编译产物（`build/`、`*.elf`、`*.bin`）不入库（已在 .gitignore）。
- 每次烧录验证后，把串口日志/照片/录屏链接放入 `evidence/<里程碑>/`，并用 `hw(<scope>)` 类型提交。
