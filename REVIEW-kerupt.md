# lazybox 审查报告（kerupt 轮）

审查对象：WHC2006/lazybox @ 6eb200b（C11，src/include 约 4.4 万行，452 个注册名）。
方法：`make check` 全套件实测 + 与 GNU coreutils / bash 的差分测试（约 100 个用例）+ 源码定位。
原则：只修能复现的 bug，不大重构；每类修复带回归测试 `tests/review_kerupt.sh`（已接入 `make check`）。

## 修改意见清单（按严重程度）

### P0：挂死 / 数据错误
1. **awk 无主规则时挂死读 stdin**：`awk 'BEGIN{print 42}'` 打印后不退出，`make check` 的 p1 套件因此整体卡住（实测卡在该用例）。GNU awk 只跑 BEGIN/END 不读输入。
2. **tail -c 对文件完全失效**：`tail -c 4 file` 输出整个文件。文件分支忽略了字节模式（源码注释自认 "byte mode still uses the shared collector below via lines"），stdin 路径却正常，行为不一致最坑人。
3. **tail -n +N / -c +N 语义错误**：`tail -n +1` 只输出最后一行（应输出全部）。`+` 前缀被 atoi 吞掉，按"最后 N 行"执行。
4. **groups 输出为空**（无附加组时，如 root）：`getgroups()` 只返回附加组，不含 egid；GNU groups 含 egid。admin 套件因此失败。
5. **shell `(( a > b ))` 比较失效**：`(( 3 > 2 )) && echo gt` 不输出。词法器把 `>`/`<` 切成重定向 token，parser 重组算术表达式时丢弃了这些 token；`>=`/`<=` 还被拆成 `>` 与 `=N`。`$((3 > 2))` 却正常，同样不一致。README 声称支持 `(( ))`。

### P1：常用选项缺失 / 行为不一致
6. **head -n -N / -c -N 不支持**（输出全部但最后 N 行/字节）：负号被钳为 0，输出为空。
7. **cut 列表不支持范围**：`cut -c2-4` 只输出第 2 个字符；`-f2-4`、`-c-3`、`-c4-` 同理。范围是 cut 最常用写法。
8. **tr -s 单独使用报错**：`echo aabb | tr -s ab` 报 missing operand。GNU 允许 `tr -s SET` 只挤压不翻译。
9. **od 不认识 -A/-t**：`od -An -tx1` 把选项当文件名直接失败。脚本里最常见的 od 用法。
10. **ls -a 不显示 . 和 ..**：PAL readdir 省略了两者，ls 层未补。`ls -A` 行为正确。
11. **awk END 在 BEGIN 中 exit 后不执行**：`awk 'BEGIN{exit} END{print "end"}'` 无输出，GNU 会执行 END。
12. **head/tail 打开文件失败无报错信息**：只返回 rc=1，stderr 为空，排查困难。

### P2：格式细节
13. **uniq -c 无填充**：GNU 为 `%7d` 右对齐，lazybox 输出裸数字，管道对齐脚本会错位。

## 已修复（文件 + 原因 + 验证）

| # | 文件 | 修复 | 验证 |
|---|------|------|------|
| 1 | `src/applets/awk_ops.c` | 无主规则且无文件参数时跳过输入循环 | `timeout 2 ./lazybox awk 'BEGIN{print 42}'` → 42, rc=0；p1 套件通过 |
| 11 | `src/applets/awk_ops.c` | END 规则无条件执行（exit 后也跑） | `BEGIN{exit} END{print "end"}` → end |
| 2,3 | `src/applets/tail.c`、`src/common/textio.{c,h}` | 文件分支走字节拷贝；新增 `lb_ht_from` 解析 `+N`，行/字节两种 from 模式 | `tail -c 4 file`→bar；`tail -n +1`→全部；`tail -c +3` 与 GNU 一致 |
| 6 | `src/applets/head.c`、`src/common/textio.{c,h}` | 新增 `lb_ht_neg`，head 负数模式收集后丢弃尾部 | `head -n -1`、`head -c -5` 与 GNU 一致 |
| 12 | `src/applets/head.c`、`src/applets/tail.c` | 打开失败打印 `cannot open ... for reading: <err>` | `tail missing` 有 stderr 且 rc=1 |
| 4 | `src/pal/pal_posix.c` | `lb_groups`/`lb_group_ids` 把 egid 放首位并去重 | `./lazybox groups` → root；admin 套件通过 |
| 5 | `src/shell/parser.c` | `(( ))` 重组时保留 `<`/`>`/`>>`/`<<` token，`>=`/`<=` 粘连 | `((3>2))`、`((3>=3))`、`((2<=1))`、`((x<2))`、`<<` 均正确 |
| 7 | `src/applets/cut.c` | `field_wanted` 解析 `N-M`/`N-`/`-M` | `-c2-4`→bcd，`-f2-4`、`-c-3`、`-c4-` 正确 |
| 8 | `src/applets/tr.c` | `-s` 无第二操作数时只挤压 | `echo aabb \| tr -s ab` → ab |
| 9 | `src/applets/small_ops.c` | od 重写选项解析：`-A n/d/x/o`、`-t x1/x2/x4/c/d/o/a`、`-j`、`-N`、组合写法 | `od -An -tx1` → ` 41 42`；`od -c` 带偏移与结尾行 |
| 10 | `src/applets/ls.c` | `ls -a` 注入合成 `.`/`..`（去重），递归不下降入 | `ls -a d` → . .. .h v；`ls -A` 不变 |
| 13 | `src/applets/uniq.c` | 计数前缀 `%7d` | 与 GNU 输出逐字一致 |
| — | `tests/review_kerupt.sh`、`Makefile` | 新增 20 条回归断言并接入 `make check` | `sh tests/review_kerupt.sh ./lazybox` → ok |

修复后 `make check` 全绿（32 个套件，含 corpus_real），差分测试剩余差异见下。

## 未修但建议

1. **错误信息格式与 GNU 不一致**：`ls/cp/mv/rm` 报错为 `ls: <path>: No such...`，GNU 为 `ls: cannot access '<path>': ...`；ls 失败退出码 GNU 为 2、lazybox 为 1（BusyBox 也是 1，可接受，但建议文档注明）。若想对齐 GNU 脚本的 grep 匹配，值得统一一轮 `lb_fail_cmd` 格式。
2. **du 计数口径**：空目录 GNU `du -s` 为 0（按块），lazybox 为 1。需确认是按 KB 向上取整还是含目录本身，建议与 BusyBox 对齐并写进 README。
3. **shell 花括号展开缺失**：`echo {a,b,c}` 原样输出。README 自称 ash 导向 + bash 子集，花括号是 bash 特性，不修也可以，但建议在 README 的子集清单里明确列"不支持"。
4. **后台任务提示**：非交互 shell 里 `sleep 0.1 & wait` 打印 `[1] 1`，bash 非交互不打印。建议仅交互模式打印 job 通知。
5. **全局状态可重入性**：head/tail 用全局 `lb_ht_*`、awk 用大量全局、ls 用全局 `ls_sort`。嵌入式多线程调用（README 有 Concurrency 一节）下 applet 并发会互相踩。建议长期把这类状态收进 ctx 或栈上结构体；本轮未动，避免大重构。
6. **strcpy 普遍存在但多为 malloc(strlen+1) 后拷贝**，抽查未发现溢出；建议 CI 加一轮 ASan/UBSan 跑 `make check`（仓库已有 fuzz 目录，可把差分用例喂进去）。
7. **`--help` 约定不统一**：如 `split --help` 返回 1。建议所有 applet 统一 `-h/--help` 输出用法并返回 0。

## 测试记录

- 修复前：`make check` 卡死在 p1（awk BEGIN 用例）；单独跑 admin 失败（groups empty）。
- 修复后：`make check` exit=0，32 套件全 ok（含新增 review_kerupt、corpus、corpus_real）。
- 差分测试：约 100 用例，修复前 13 处不一致，修复后仅剩上节所列格式/口径差异。
