# PaiTune 黄山派板端固件（SF32LB52-ULP）

本目录保存基于教程 `ch13-power`（SiFli SDK v2.5.1 + RT-Thread + LVGL v9）新增与修改的全部 **PaiTune 板端模块源码**：

- `src/app/music_ctrl.h` / `music_ctrl.c`：与仓库根目录 `src/` 共用的纯 C99 音乐控制状态机与 JSON 编解码模块（PC 端 38/38 单元测试通过）
- `src/app/pb_paitune.h` / `pb_paitune.c`：后台 HTTP 工作线程（`pt_net`）、自动识别手机 BT PAN 网关 IP（`x.y.z.1:18080`）、RTT 延迟统计、语音 STT 音乐意图转 DeepSeek 桥接，以及 `pt_status` / `pt_ctrl` / `pt_ai` / `pt_host` MSH 命令
- `src/ui/pb_ui.h` / `pb_ui.c`：390×450 AMOLED 触控音乐控制界面（目标软件循环切换按钮、曲目/歌手/播放态/音量回显、上一首/播放暂停/下一首、音量-/刷新同步/音量+、底部语音与 DeepSeek 反馈区）
- `src/app/pb_app.c`：接入 `pb_paitune` 生命周期、BT PAN 上下线同步、15s 定期状态刷新与语音意图分流
- `src/mcp/pb_mcp_tools.c`：注册 `self.music.control` 与 `self.music.get_status` MCP 工具

## 复现构建与烧录（Windows + SiFli SDK v2.5.1）
1. 激活 SiFli SDK v2.5.1（英文路径工作区，避免 SCons 路径编码问题）；
2. 以 `happy-embedded/code/ch13-power` 为基线覆盖本目录 `src/` 下的上述文件；
3. 进入 `project/` 目录执行：
   ```powershell
   scons --board=sf32lb52-lchspi-ulp -j8
   cd build_sf32lb52-lchspi-ulp_hcpu
   sftool -p COM7 config sftool_param.json
   ```
