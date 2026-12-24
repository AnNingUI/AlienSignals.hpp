=== alien_signals.hxx benchmark ===
环境：clang 22.1.6 (x86_64-pc-windows-msvc), -std=c++20 -O2
数据：5 轮取中位数（完整对照见 ISSUES.zh.md「修复后基准」）

effect reads  (100 sigs):     0.28 us/set
computed chain (50 deep):     1.43 us/set
fanout        (1000 eff):     8.26 us/set
set-same-value          :     0.00 us/set
link churn     (100 sig):    35.64 us/set
effect churn  (100/iter):     5.10 us/iter
wide computed  (200 sig):     0.55 us/set

--- 说明 ---
* 与修复前基线相比：除 effect churn 持平（5.10 vs 5.01，噪声内）外，其余各项略优。
* 幂等 dispose 句柄（防 double-free）的标志已改为「64 槽一批 + free list」，
  稳态零 malloc；此前每实例一次 new bool 曾使 effect churn 回退约 50%。
* ALIEN_SIGNALS_NODE_REGISTRY=0 可关掉存活节点登记表（约 4 ns/节点），
  换来 reset_reactive() 的安全保障；关闭后 effect churn 实测约 0.046 us/effect。
  默认 1，同一进程内所有 TU 必须一致。
* 分层菱形 DAG 的 propagate 访问数已由 2^(N-1) 降为 N（压测脚本已随 repro/ 清理移除，
  结论保留在 ISSUES.zh.md）。