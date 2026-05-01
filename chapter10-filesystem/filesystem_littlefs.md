# Chapter 10: LittleFS 文件系统 on QSPI Flash

## 1. nRF52840 DK QSPI Flash 硬件

### 1.1 MX25R64 芯片规格

nRF52840 DK 板载一颗 Macronix MX25R6435F QSPI NOR Flash 芯片，主要参数：

| 参数 | 值 |
|------|-----|
| 容量 | 64 Mbit = 8 MB |
| 接口 | QSPI（Quad SPI，支持 1/2/4 线模式） |
| 最大时钟频率 | 80 MHz（QSPI 模式）/ 33 MHz（SPI 模式） |
| 擦除块大小 | 4 KB（子扇区）、32 KB（扇区）、64 KB（块） |
| 写粒度 | 1 字节（可编程） |
| 擦写周期 | 100,000 次（典型值） |
| 数据保持 | 20 年 |
| 工作电压 | 1.65V - 3.6V |
| JEDEC ID | C2 28 17 |

### 1.2 nRF52840 DK 引脚连接

MX25R64 通过 nRF52840 的 QSPI 外设连接，引脚分配如下：

| QSPI 信号 | nRF52840 引脚 | 说明 |
|-----------|--------------|------|
| CS (片选)  | P0.17 | Chip Select，低电平有效 |
| SCK (时钟) | P0.19 | 串行时钟 |
| IO0 (MOSI) | P0.20 | 数据线 0（SI） |
| IO1 (MISO) | P0.21 | 数据线 1（SO） |
| IO2        | P0.22 | 数据线 2（WP#） |
| IO3        | P0.23 | 数据线 3（HOLD#/RESET#） |

注：在标准 SPI 模式下，IO0=SI（串行输入），IO1=SO（串行输出）；在 QSPI 模式下，IO0-IO3 均为双向数据线。

## 2. QSPI 协议详解

### 2.1 SPI 模式演进

传统 SPI 使用 2 根单向数据线（MOSI + MISO），每个时钟周期传输 1 bit 数据。QSPI 是 SPI 的扩展，通过复用更多引脚实现更高吞吐：

| 模式 | 数据线数 | 吞吐量 (@ 8 MHz) | 命令 | 地址 | 数据 |
|------|---------|------------------|------|------|------|
| Standard SPI | 1 (MOSI/MISO) | 1 MB/s | 1x | 1x | 1x |
| Dual SPI | 2 | 2 MB/s | 1x | 2x | 2x |
| Quad SPI | 4 | 4 MB/s | 1x | 4x | 4x |
| QPI | 4 | 4 MB/s | 4x | 4x | 4x |

- **1x**：使用 1 根数据线（标准 SPI）
- **2x**：使用 2 根数据线
- **4x**：使用 4 根数据线

### 2.2 QSPI 命令模式

MX25R64 支持多种命令和地址传输模式：

- **readoc（Read Opcode Mode）**：指定该读命令的数据线模式，如 `"read4io"` 表示 4 线快速读取
- **writeoc（Write Opcode Mode）**：指定写命令的数据线模式，如 `"pp4io"` 表示 4 线页编程
- **pp（Page Program）**：页编程命令
- **pp4io（Quad Page Program）**：四线页编程命令

### 2.3 吞吐量计算

以 nRF52840 配置为例：
- QSPI 时钟：8 MHz
- 四线模式：每个时钟周期 4 bit
- 理论带宽：8 MHz * 4 = 32 Mbps = 4 MB/s
- 实际带宽：考虑命令/地址开销，约 3-3.5 MB/s

## 3. Nordic QSPI NOR 驱动

### 3.1 驱动概述

Zephyr 的 `nordic,qspi-nor` 驱动专门针对 Nordic nRF52/nRF53 系列 SoC 的 QSPI 外设设计。它提供以下功能：

- **自动命令生成**：根据 devicetree 配置自动生成正确的 QSPI 命令序列
- **SFDP 支持**：通过 Serial Flash Discoverable Parameters 自动检测 Flash 参数
- **DMA 传输**：通过 EasyDMA 实现零 CPU 负载的数据传输
- **XIP（eXecute In Place）**：支持直接从 QSPI Flash 执行代码

### 3.2 Devicetree 绑定

```dts
&qspi {
    status = "okay";
    pinctrl-0 = <&qspi_default>;
    pinctrl-1 = <&qspi_sleep>;
    pinctrl-names = "default", "sleep";
    mx25r64: mx25r6435f@0 {
        compatible = "nordic,qspi-nor";
        reg = <0>;
        writeoc = "pp4io";       /* 四线页编程 */
        readoc = "read4io";      /* 四线快速读取 */
        sck-frequency = <8000000>;
        jedec-id = [c2 28 17];
        sfdp-bfp = [...];
        size = <67108864>;
    };
};
```

关键属性说明：
- **sck-frequency**：QSPI 时钟频率（Hz），最大 32 MHz（高速模式需配置 pinctrl）
- **jedec-id**：厂商 + 设备 ID，用于识别 Flash 型号
- **sfdp-bfp**：SFDP Basic Flash Parameters 表，提供芯片的详细能力
- **size**：Flash 总容量（位），67108864 = 64 Mbit = 8 MB

### 3.3 Pinctrl 配置

pinctrl 配置指定了 QSPI 引脚的电气特性和驱动能力，在高速运行时至关重要：

```dts
&pinctrl {
    qspi_default: qspi_default {
        group1 {
            psels = <NRF_PSEL(QSPI_CSN, 0, 17)>,
                    <NRF_PSEL(QSPI_IO0, 0, 20)>,
                    <NRF_PSEL(QSPI_IO1, 0, 21)>,
                    <NRF_PSEL(QSPI_IO2, 0, 22)>,
                    <NRF_PSEL(QSPI_IO3, 0, 23)>,
                    <NRF_PSEL(QSPI_SCK, 0, 19)>;
            nordic,drive-mode = <NRF_DRIVE_H0H1>; /* 高速驱动 */
        };
    };
};
```

## 4. LittleFS 文件系统

### 4.1 LittleFS 特性

LittleFS（Little File System）是 ARM mbed 项目开发的嵌入式文件系统，专为资源受限的微控制器和 NOR Flash 设计。主要特性：

- **掉电安全（Power-loss Resilience）**：使用 copy-on-write 机制，即使写入过程中突然断电也能保持文件系统一致性
- **磨损均衡（Wear Leveling）**：动态和静态磨损均衡，均匀分布擦写次数
- **坏块管理**：检测并隔离坏块
- **小尺寸**：核心代码 < 15 KB ROM，RAM 使用可配置
- **目录支持**：支持多级目录结构

### 4.2 Copy-on-Write 原理

LittleFS 不会原地修改数据。每个写操作都会：
1. 将新数据写入一个新位置（预留的空闲块）
2. 更新元数据以指向新位置
3. 将旧位置标记为可回收

这样即使在第 1-2 步之间断电：
- 如果元数据未更新：系统恢复到旧数据状态（数据未丢失）
- 如果元数据已更新：使用新数据（写入成功完成）

### 4.3 磨损均衡

NOR Flash 的擦除次数有限（通常 10 万次）。磨损均衡策略确保：

- **动态磨损均衡**：写操作时优先选择擦除次数较少的块
- **静态磨损均衡**：定期将"冷"数据（很少修改的文件）移动到擦除次数较多的块，释放出擦除次数少的块

### 4.4 LittleFS 配置参数

```c
FS_LITTLEFS_DECLARE_DEFAULT_CONFIG(storage);
```

等效于：

```c
struct fs_littlefs_config storage = {
    .cache_size = 512,        /* 块缓存大小 */
    .lookahead_size = 32,     /* 预读缓冲区大小 */
    .block_cycles = 512,      /* 磨损均衡阈值 */
    .read_size = 16,          /* 最小读取字节数 */
    .prog_size = 16,          /* 最小编程字节数 */
};
```

- **cache_size**：页缓存大小，影响读写性能
- **lookahead_size**：空闲块搜索缓冲区，太大会导致挂载慢
- **block_cycles**：触发静态磨损均衡的擦除门槛
- **read_size/prog_size**：需与 Flash 实际扇区大小对齐

## 5. Zephyr 文件系统 API

### 5.1 API 概览

Zephyr 提供了与 POSIX 类似的文件系统 API：

| 函数 | 说明 |
|------|------|
| `fs_mount()` | 挂载文件系统 |
| `fs_unmount()` | 卸载文件系统 |
| `fs_open()` | 打开文件 |
| `fs_close()` | 关闭文件 |
| `fs_read()` | 读取文件 |
| `fs_write()` | 写入文件 |
| `fs_seek()` | 定位文件读写位置 |
| `fs_stat()` | 获取文件元数据 |
| `fs_statvfs()` | 获取文件系统统计信息 |
| `fs_unlink()` | 删除文件 |
| `fs_mkdir()` | 创建目录 |
| `fs_opendir()` | 打开目录 |
| `fs_readdir()` | 读取目录条目 |
| `fs_closedir()` | 关闭目录 |
| `fs_rename()` | 重命名/移动文件 |

### 5.2 挂载流程

```c
FS_LITTLEFS_DECLARE_DEFAULT_CONFIG(storage);

static struct fs_mount_t mp = {
    .type = FS_LITTLEFS,
    .fs_data = &storage,
    .storage_dev = (void *)FIXED_PARTITION_ID(storage_partition),
    .mnt_point = "/lfs",
};

int ret = fs_mount(&mp);
```

挂载步骤：
1. 初始化 LittleFS 内部状态
2. 扫描 Flash 上的元数据
3. 重建文件系统树
4. 注册挂载点（VFS 层）

### 5.3 文件操作模式

`fs_open()` 支持以下标志：

| 标志 | 说明 |
|------|------|
| `FS_O_CREATE` | 文件不存在时创建 |
| `FS_O_READ` | 只读打开 |
| `FS_O_WRITE` | 只写打开 |
| `FS_O_RDWR` | 读写打开 |
| `FS_O_APPEND` | 追加模式（写操作从文件末尾开始） |

## 6. Devicetree 分区与 fstab

### 6.1 固定分区（fixed-partitions）

通过 `fixed-partitions` 可以在 Flash 上定义逻辑分区：

```dts
&mx25r64 {
    partitions {
        compatible = "fixed-partitions";
        #address-cells = <1>;
        #size-cells = <1>;
        storage_partition: partition@0 {
            label = "storage";
            reg = <0x00000000 0x00400000>;  /* 4MB */
        };
    };
};
```

### 6.2 引导时自动挂载（fstab）

fstab（文件系统表）允许在 Zephyr 启动时自动挂载分区：

```dts
/ {
    fstab {
        compatible = "zephyr,fstab";
        lfs1: lfs1 {
            compatible = "zephyr,fstab,littlefs";
            mount-point = "/lfs";
            partition = <&storage_partition>;
            automount;
        };
    };
};
```

当配置了 `automount` 后，Zephyr 在启动过程中会自动调用 `fs_mount()`。应用代码可以选择手动挂载或依赖自动挂载。

## 7. QSPI Flash 内存布局

典型的 nRF52840 内存布局：

```
┌──────────────────────────────────────┐  0x00000000
│  Bootloader (optional)               │  ~48 KB
├──────────────────────────────────────┤
│  Application Image                   │  ~492 KB
├──────────────────────────────────────┤
│  External Storage Partition (QSPI)   │  0x00000000
│                                      │
│  /lfs/                               │
│  ├── hello.txt                       │
│  ├── counter.txt                     │
│  └── ...                             │
│                                      │  0x00400000 (4MB)
└──────────────────────────────────────┘
```

注意：内部 Flash 和 QSPI Flash 是独立的地址空间。QSPI Flash 不能被 MCU 直接寻址，必须通过 QSPI 外设访问。

## 8. 本章代码结构

```
chapter10-filesystem/
├── CMakeLists.txt        # 构建配置
├── prj.conf              # Kconfig 配置
├── app.overlay           # Devicetree 覆盖（QSPI + 分区 + fstab）
└── src/
    └── main.c            # 应用代码
```

**构建命令**：`west build -b nrf52840dk_nrf52840`

**预期输出**：
```
=== nRF52840 LittleFS on QSPI Flash Demo ===
LittleFS mounted at /lfs
Wrote 96 bytes to /lfs/hello.txt
Read 96 bytes from /lfs/hello.txt
Boot counter: 1  (第二次启动显示 2、3...)
Directory listing of /lfs:
  [FILE] hello.txt (96 bytes)
  [FILE] counter.txt (2 bytes)
Filesystem stats:
  Block size:    4096 bytes
  Total blocks:  1024
  Free blocks:   1020
  Total space:   4 MB
  Available:     3 MB
=== LittleFS demo complete ===
```

多次重启后，计数器会递增，证明数据确实持久化存储。

## 9. 常见问题

### 9.1 挂载失败

如果 `fs_mount()` 返回错误：
- 检查 QSPI devicetree 配置是否正确
- 确认 `CONFIG_NORDIC_QSPI_NOR=y` 已设置
- 可能需要先擦除 QSPI Flash（使用 nrfjprog 或板载 J-Link）
- 首次使用时 LittleFS 会自动格式化，但如果此前有其他数据可能需要手动擦除

### 9.2 写入速度慢

原因和优化：
- QSPI 时钟频率设置过低 → 提高到 32 MHz（需确保 pinctrl 配置正确）
- 小块频繁写入 → 使用应用层缓冲，积累到页大小再一次性写入
- 磨损均衡开销 → 增加 `block_cycles` 值

### 9.3 数据保持

- MX25R64 在 85°C 下数据保持 20 年
- 不需要定期刷新
- 避免在高温环境下长时间运行

## 10. 高级 LittleFS 配置

### 10.1 自定义 LittleFS 参数

当 `FS_LITTLEFS_DECLARE_DEFAULT_CONFIG` 的默认值不满足需求时，可以手动定义：

```c
#include <zephyr/fs/littlefs.h>

/* 自定义配置 */
struct fs_littlefs storage = {
    .cache_size = 1024,
    .lookahead_size = 64,
    .block_cycles = 1024,
    .read_size = 16,
    .prog_size = 16,
};

static struct fs_mount_t mp = {
    .type = FS_LITTLEFS,
    .fs_data = &storage,
    .storage_dev = (void *)FIXED_PARTITION_ID(storage_partition),
    .mnt_point = "/lfs",
};
```

参数说明：

| 参数 | 默认值 | 推荐范围 | 说明 |
|------|--------|---------|------|
| cache_size | 512 | 128-4096 | 块缓存（字节），影响随机读写性能 |
| lookahead_size | 32 | 16-256 | 空闲块搜索缓冲区，影响挂载速度 |
| block_cycles | 512 | 100-10000 | 触发静态磨损均衡的阈值 |
| read_size | 16 | 4-64 | 最小读取单位（字节），需与 Flash 页大小对齐 |
| prog_size | 16 | 4-256 | 最小编程单位（字节），需与 Flash 页大小对齐 |

### 10.2 性能调优建议

- **增大 cache_size**：如果经常对小文件进行随机读写，增大缓存可以提高命中率
- **增大 lookahead_size**：如果文件系统包含大量文件（>100），增大预读缓冲区可以加速目录遍历
- **减小 block_cycles**：如果频繁写入（如实时日志），减小此值可以加速磨损均衡回收
- **页大小对齐**：确保 read_size 和 prog_size 是 Flash 页大小（4KB）的整数约数

### 10.3 文件系统格式化

首次使用或需要清空数据时，LittleFS 支持格式化：

```c
#include <zephyr/fs/fs.h>

/* 卸载文件系统 */
fs_unmount(&mp);

/* 通过 flash_map API 擦除整个分区 */
const struct flash_area *fa;
flash_area_open(FIXED_PARTITION_ID(storage_partition), &fa);
flash_area_erase(fa, 0, fa->fa_size);
flash_area_close(fa);

/* 重新挂载（LittleFS 会检测到空 Flash 并自动格式化） */
fs_mount(&mp);
```

### 10.4 Flash 磨损监控

长时间运行的设备需要监控 Flash 磨损情况：

```c
/* 读取 LittleFS 内部统计（需扩展 LittleFS 源码中的 fs_littlefs 结构体） */

/* 判断是否需要预警 */
if (flash_erase_count > MAX_ERASE_COUNT * 0.8) {
    LOG_WRN("Flash erase count approaching limit: %u / %u",
            flash_erase_count, MAX_ERASE_COUNT);
}
```

注意：MX25R64 的额定擦写次数为 100,000 次。以每天擦写 100 次计算可使用约 2.7 年。对于频繁写入的场景建议：
- 使用 RAM 缓冲区批量写入
- 采用循环日志方式写入（避免重复擦除同一块）
- 定期均衡写入位置

### 10.5 断电安全验证

可以编写测试验证 LittleFS 的断电安全特性：

1. 编写一个循环写入脚本，写入过程中随机断开电源
2. 重新上电后检查文件系统完整性
3. 确认没有数据损坏或丢失的中间状态

## 11. 延伸阅读

- [LittleFS Design Documentation](https://github.com/littlefs-project/littlefs/blob/master/DESIGN.md)
- [Zephyr File System API](https://docs.zephyrproject.org/latest/services/file_system/index.html)
- [nRF52840 QSPI Peripheral Documentation](https://infocenter.nordicsemi.com/topic/ps_nrf52840/qspi.html)
- [MX25R64 Datasheet](https://www.macronix.com/en-us/products/NOR-Flash/Pages/default.aspx)
