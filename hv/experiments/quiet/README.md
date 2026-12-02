# 历史 quiet observer

这里保存被正式固件运行入口替代的基础 quiet observer、console/disk 片段，以及选择旧 disk 片段的 persistent 适配。它们保留原实验行为；迁移只调整 include 路径。

正式构建使用 `hv/runtime/firmware.c`，不编译此目录。历史 `experiments/efi-make` 入口显式引用这里，避免因正式实现更新而意外选择另一套 observer。

本次只验证基础 quiet observer 的独立 freestanding 编译。完整历史 Make 镜像及其运行结果未重新验证；这些源码仍依赖当前公共辅助模块，不是完整冻结的旧版本快照。
