# 时间窗装箱 C 模块

`ocis_window_packing.c` 提供独立的 C99 接口，C++ 可通过同一头文件调用。每个窗口输入连续时长、恒定流量和原起点，输出相对于公共时间范围起点的整数时段编号。时间步长和流量单位由调用方统一指定。

- `ocis_pack_bfd`：按流量乘时长降序放置，依次比较峰值、最大相邻变化和距原起点的距离。
- `ocis_pack_lns`：从 BFD 解出发，随机移动或交换窗口，按空档数、启停数、峰值、最大变化、最低流量不足量依次比较。固定随机种子和迭代次数可复现 C 版本的结果。
- `ocis_pack_evaluate`：计算聚合流量和指标，调用方可选择提供逐时段输出缓冲区。

该模块实现上次对比所用的 BFD + LNS，不包括 Python 的时间索引 MILP、NPZ 读写或主问题 LP 回解。C 版本的随机数生成器与 NumPy 不同，局部搜索结果不要求逐项一致。最低流量只是最后优先级的软偏好，不是硬约束。

这里的峰值是输入窗口流量的简单叠加；算法不读取渠系拓扑，不验证上下游嵌套、流量传播、需水期限、闸门操作和水位等约束。窗口在整个公共范围内可移动，结果需要由调用方另行校验。模块不会自动替换现有 OCIS 调度流程。

独立构建和测试：

```sh
cmake -S modules/window_packing -B build/window_packing -DOCIS_WINDOW_PACKING_BUILD_TESTS=ON
cmake --build build/window_packing
ctest --test-dir build/window_packing --output-on-failure
```

项目根 CMake 也提供静态库目标 `OCIS::WindowPacking`，由需要的目标显式链接。
