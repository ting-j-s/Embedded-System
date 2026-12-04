# T1 Git 规范训练

**目标**：能写出合规的提交信息；被钩子拒绝时能读懂并改对；会用分支与标签。　**时长**：约 1.5 小时　**前置**：T0

## 背景

本课程的所有检查都以 git 历史为证据。提交写得好不好，直接决定别人（包括评审 agent）能不能看懂你的工作。先读 `docs/guides/git-workflow.md`。

## 步骤

1. 新建分支：`git switch -c docs/t1-git-practice`
2. 创建 `training/workspace/git-practice.md`（目录自建），写下你对“type 与 scope 如何选”的理解（5 行以内）。提交：`docs(training)`，4 项正文都写（即使 docs 只强制“改动”和“AI协作”）。
3. **故意写一次坏提交**：改动任意文件后执行
   ```bash
   git add -A && git commit -m "update code"
   ```
   把钩子的拒绝输出复制到 `evidence/T1/hook_reject.txt`，在日志里解释每条 ✗ 的含义。
4. 再写一次**半坏提交**：标题合规，但正文缺 `验证:`（用 `feat(training): ...`）。观察钩子提示的差异。
5. 用正确格式完成这次提交（改成 `test(training)` 或 `feat(training)` 均可，内容自拟，如新增一个小练习脚本及其运行记录）。
6. 再做 2 个合规提交：一个 `fix(...)`（修正上面练习文件里的一处错误，`背景` 写清错在哪），一个 `chore(...)`（整理）。
7. 合并：
   ```bash
   git switch main
   git merge --no-ff docs/t1-git-practice
   ```
8. 打标签：`git tag -a T1-done -m "T1 完成"`，用 `git log --oneline --graph --decorate -10` 截图/复制到日志。
9. 写开发日志并提交。

## 让 agent 参与（必做）

- 让 agent 根据你的 `git diff` 起草一条提交信息，**逐项审**：哪些写得好、哪些是空话、`AI协作:` 是否如实。把你的评价写进日志。

## 完成标准

- [ ] `git tag` 包含 `T1-done`
- [ ] `python scripts/check_commit_msg.py --log` 全部合规（被拒绝的坏提交不会进入历史，这是预期的）
- [ ] 历史中至少 4 个本任务产生的合规提交，含一个 `fix` 和一个 `chore`
- [ ] `evidence/T1/hook_reject.txt` 存在，日志中逐条解释了被拒原因
- [ ] 能回答：为什么 `feat` 要求写 `验证:`，而 `docs` 不强制？
