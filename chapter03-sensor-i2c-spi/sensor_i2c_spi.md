# 第3章：I2C/SPI 通信与传感器 API

## 3.1 本章概述

本章介绍 Zephyr 的传感器子系统 (Sensor API)，通过 BME280 环境传感器演示 I2C 总线通信。涵盖：

- Zephyr Sensor API 模型（fetch + channel_get）
- Devicetree 中传感器节点的绑定
- `sensor_value` 结构体的数据编码
- I2C vs SPI 传感器配置
- app.overlay 的编写方法
- Kconfig 依赖链（驱动使能）

## 3.2 Zephyr Sensor API 模型

### 3.2.1 架构设计

Zephyr 的传感器子系统采用统一的三步模型：

```
传感器设备 (struct device *)
        │
        ▼
① sensor_sample_fetch(dev)    ← 触发测量 / 读取寄存器
        │
        ▼
② sensor_channel_get(dev, CHAN_*, &value)  ← 获取特定通道数据
        │
        ▼
③ 应用使用 sensor_value 数据
```

这个模型使所有传感器（I2C、SPI、内部 SoC 传感器）使用相同的 API，应用代码与具体硬件解耦。

### 3.2.2 核心 API

```c
#include <zephyr/drivers/sensor.h>

/* 获取设备指针 */
const struct device *dev = DEVICE_DT_GET(DT_NODELABEL(bme280));

/* 触发传感器采样（阻塞当前线程直到采样完成） */
int sensor_sample_fetch(const struct device *dev);

/* 获取指定通道的数据 */
int sensor_channel_get(const struct device *dev,
                       enum sensor_channel chan,
                       struct sensor_value *val);

/* 获取设备属性 */
const char *sensor_name = dev->name;
```

**`sensor_sample_fetch` 的内部工作流程：**

对于 I2C 传感器（如 BME280）：
1. 向传感器发送测量命令（通过 I2C 写入寄存器）
2. 等待测量完成（查询状态寄存器或固定延时）
3. 从传感器读取所有通道数据到驱动内部缓冲区

之后 `sensor_channel_get` 从驱动的内部缓冲区读取特定通道，不产生 I2C 通信。

## 3.3 `sensor_value` 结构体

```c
struct sensor_value {
    int32_t val1;   // 整数部分
    int32_t val2;   // 小数部分（单位：百万分之一，即 10^-6）
};
```

**编码规则：**

| 通道类型 | val1 含义 | val2 含义 | 示例值 | 实际值 |
|---|---|---|---|---|
| 温度 | 摄氏度整数部分 | 摄氏度小数部分 × 10^6 | val1=23, val2=450000 | 23.45°C |
| 气压 | hPa 整数部分 | hPa 小数部分 × 10^6 | val1=1013, val2=250000 | 1013.25 hPa |
| 湿度 | % 整数部分 | % 小数部分 × 10^6 | val1=55, val2=300000 | 55.3% |
| 加速度 | m/s^2 整数部分 | m/s^2 小数部分 × 10^6 | val1=9, val2=810000 | 9.81 m/s^2 |
| 光照度 | lux 整数部分 | lux 小数部分 × 10^6 | — | — |

**格式化输出：**

```c
void print_value(const struct sensor_value *val, const char *unit)
{
    printk("%d.%06d %s", val->val1,
           val->val2 >= 0 ? val->val2 : -val->val2, unit);
}
```

**手动构造 sensor_value（用于测试）：**

```c
struct sensor_value mock_temp;
sensor_value_from_double(&mock_temp, 25.5);  // val1=25, val2=500000

double real_temp;
real_temp = sensor_value_to_double(&mock_temp);  // 25.5
```

## 3.4 BME280 传感器

### 3.4.1 芯片概述

BME280 是 Bosch Sensortec 生产的环境传感器，集成了温度、湿度和气压测量：

| 参数 | 范围 | 精度 | 分辨率 |
|---|---|---|---|
| 温度 | -40 ~ +85°C | ±0.5°C | 0.01°C |
| 湿度 | 0 ~ 100% RH | ±3% | 0.008% |
| 气压 | 300 ~ 1100 hPa | ±1 hPa | 0.18 Pa |

通信接口：I2C（地址 0x76 或 0x77）或 SPI。

### 3.4.2 关键寄存器

| 寄存器地址 | 名称 | 功能 |
|---|---|---|
| 0xD0 | id | 芯片 ID（应返回 0x60） |
| 0xF2 | ctrl_hum | 湿度过采样控制 |
| 0xF4 | ctrl_meas | 温度和气压过采样 + 模式控制 |
| 0xF5 | config | 待机时间和 IIR 滤波器设置 |
| 0xF7-0xFE | press/temp/hum MSB/LSB | 测量结果数据寄存器 |

> Zephyr 的 BME280 驱动自动处理这些寄存器操作，应用代码无需关心底层寄存器和校准补偿算法。

### 3.4.3 测量流程

BME280 的完整测量流程（驱动内部实现）：

1. 配置过采样率（osrs_t, osrs_p, osrs_h）
2. 设置工作模式（Forced 模式：单次测量 + 自动休眠）
3. 等待测量完成（通过状态寄存器或固定最大时间）
4. 读取原始 ADC 数据（press_msb/lsb/xlsb, temp_msb/lsb/xlsb, hum_msb/lsb）
5. 应用校准补偿公式（读取校准寄存器，进行 32 位有符号整数运算）
6. 返回物理量值

## 3.5 Devicetree 传感器节点绑定

### 3.5.1 I2C 传感器

```dts
&i2c0 {
    status = "okay";  /* 必须显式使能 I2C 总线 */

    bme280: bme280@76 {
        compatible = "bosch,bme280";  /* 驱动匹配字符串 */
        reg = <0x76>;                 /* I2C 7 位地址 */
        label = "BME280";             /* 用户可读标签 */
    };
};
```

**I2C 地址说明：**
- BME280 的 I2C 地址由 SDO 引脚电平决定
- SDO = GND → 地址 0x76（默认，常见模块）
- SDO = VDD → 地址 0x77

### 3.5.2 SPI 传感器

如果使用 SPI 接口的 BME280：

```dts
&spi1 {
    status = "okay";
    cs-gpios = <&gpio0 17 GPIO_ACTIVE_LOW>;

    bme280: bme280@0 {
        compatible = "bosch,bme280";
        reg = <0>;                    /* SPI 片选索引 */
        spi-max-frequency = <1000000>;
        label = "BME280-SPI";
    };
};
```

### 3.5.3 节点标签 (Node Label) 和节点标识符

```c
/* 通过节点标签获取节点标识符 */
#define BME280 DT_NODELABEL(bme280)

/* 通过兼容字符串获取任意已启用设备 */
#define BME280 DT_COMPAT_GET_ANY_STATUS_OKAY(bosch_bme280)

/* 获取设备指针 */
const struct device *dev = DEVICE_DT_GET(BME280);
/* 或 */
const struct device *dev = DEVICE_DT_GET_ANY(bosch_bme280);
```

**DEVICE_DT_GET vs DEVICE_DT_GET_ANY:**

| API | 编译时/运行时 | 应用场景 |
|---|---|---|
| `DEVICE_DT_GET(node_id)` | 编译时绑定 | 已知确切的传感器节点 |
| `DEVICE_DT_GET_ANY(compat)` | 运行时查找 | 支持多种同型号传感器时选择第一个 |

## 3.6 app.overlay 详解

### 3.6.1 为什么需要 overlay？

Zephyr 为每个开发板提供默认的 Devicetree (`boards/<arch>/<board>/<board>.dts`)。默认配置只定义板载外设（LED、按钮、调试器接口等）。**外部连接的传感器不在默认 DTS 中**，必须通过 overlay 添加。

### 3.6.2 overlay 文件命名

构建系统自动查找以下位置：
```
<project>/app.overlay              # 推荐（项目根目录）
<project>/boards/<board>.overlay   # 板级 overlay
```

### 3.6.3 overlay 语法要点

```dts
/* 引用现有节点并修改属性 */
&i2c0 {
    status = "okay";                /* 覆盖状态 */
    clock-frequency = <400000>;    /* 覆盖时钟频率 */
};

/* 或者创建新节点（如传感器） */
&i2c0 {
    my_sensor: my_sensor@1a {
        compatible = "vendor,device";
        reg = <0x1a>;
    };
};
```

### 3.6.4 验证 overlay 是否生效

```bash
# 查看生成的头文件，确认节点存在
west build -b nrf52840dk_nrf52840
cat build/zephyr/include/generated/devicetree_generated.h | grep BME280

# 使用 devicetree 工具转储最终 DTS
west build -b nrf52840dk_nrf52840 -t devicetree
```

## 3.7 Kconfig 依赖链

启用 BME280 驱动需要满足以下 Kconfig 依赖：

```
CONFIG_SENSOR=y        ← 传感器子系统（必须）
    │
    └── CONFIG_BME280=y  ← BME280 驱动
            │
            └── 依赖 CONFIG_I2C=y  （I2C 总线驱动）
```

完整配置 (`prj.conf`)：
```ini
CONFIG_LOG=y
CONFIG_I2C=y
CONFIG_SENSOR=y
CONFIG_BME280=y
```

> CONFIG_SENSOR=y 和 CONFIG_BME280=y 都是必需的。如果只设置了 CONFIG_BME280=y 而没有 CONFIG_SENSOR=y，Kconfig 会自动启用 SENSOR（因为有 select 语句），但显式声明更加清晰。

## 3.8 常用传感器通道宏

| 宏 | 通道名称 | 传感器类型 |
|---|---|---|
| `SENSOR_CHAN_AMBIENT_TEMP` | 环境温度 | BME280, SHT3x, HTS221 |
| `SENSOR_CHAN_PRESS` | 大气压 | BME280, BMP280, LPS22HB |
| `SENSOR_CHAN_HUMIDITY` | 相对湿度 | BME280, SHT3x, HTS221 |
| `SENSOR_CHAN_ACCEL_X/Y/Z` | 加速度（三轴） | LIS2DH, ICM42605, MPU6050 |
| `SENSOR_CHAN_GYRO_X/Y/Z` | 角速度（三轴） | ICM42605, MPU6050 |
| `SENSOR_CHAN_MAGN_X/Y/Z` | 磁力计（三轴） | LIS2MDL, BMM150 |
| `SENSOR_CHAN_LIGHT` | 环境光照度 | BH1750, OPT3001 |
| `SENSOR_CHAN_PROX` | 接近检测 | VL53L0X, APDS9960 |
| `SENSOR_CHAN_DIE_TEMP` | 芯片内部温度 | nRF52840 TEMP 外设 |
| `SENSOR_CHAN_CO2` | CO2 浓度 | SCD30, SCD4x |
| `SENSOR_CHAN_GAUGE_VOLTAGE` | 电池电压 | 电量计 |

## 3.9 BME280 → nRF52840 DK 接线图

### 3.9.1 I2C 接线

```
nRF52840 DK (Arduino Header)            BME280 模块
─────────────────────────────          ────────────
VDD (3.3V)    ──────── P0.PWR ──────── VCC
GND           ──────── P0.GND ──────── GND
P0.27 (SDA)   ──────── A4     ──────── SDA (SDI)
P0.26 (SCL)   ──────── A5     ──────── SCL (SCK)
                                          │
                                      CSB ──── VDD (I2C 模式)
                                      SDO ──── GND (地址 0x76)
```

### 3.9.2 接线注意事项

1. **电平匹配**：BME280 模块通常支持 3.3V，与 nRF52840 的 GPIO 电平 (3.3V) 一致，无需电平转换
2. **I2C 上拉电阻**：大多数 BME280 模块板载 10kΩ 上拉电阻。如果自制 PCB，需要在 SDA 和 SCL 上各加 4.7kΩ~10kΩ 上拉电阻到 VDD
3. **地址选择**：SDO 引脚接地为 0x76，接 VDD 为 0x77。建议接地，避免与其他 I2C 设备地址冲突
4. **电源去耦**：模块 VCC 与 GND 之间加 0.1uF 陶瓷电容（通常模块已包含）

## 3.10 构建与测试

```bash
cd chapter03-sensor-i2c-spi
west build -b nrf52840dk_nrf52840
west flash
```

### 3.10.1 预期输出（传感器已连接）

```
[00:00:00.000] <inf> sensor_demo: === nRF52840 Zephyr Tutorial - Chapter 03 ===
[00:00:00.001] <inf> sensor_demo: Sensor API Demo: BME280 via I2C0
[00:00:00.002] <inf> sensor_demo: BME280 sensor found and ready!
[00:00:00.003] <inf> sensor_demo: Sensor name: BME280
[00:00:00.004] <inf> sensor_demo: --- Reading BME280 ---
[00:00:00.010] <inf> sensor_demo:   Temperature: 23.450000 °C
[00:00:00.010] <inf> sensor_demo:   Pressure: 1013.250000 hPa
[00:00:00.010] <inf> sensor_demo:   Humidity: 55.300000 %
[00:00:02.010] <inf> sensor_demo: --- Reading BME280 ---
[00:00:02.016] <inf> sensor_demo:   Temperature: 23.460000 °C
...
```

### 3.10.2 预期输出（传感器未连接）

```
[00:00:00.000] <inf> sensor_demo: === nRF52840 Zephyr Tutorial - Chapter 03 ===
[00:00:00.001] <inf> sensor_demo: Sensor API Demo: BME280 via I2C0
[00:00:00.500] <wrn> sensor_demo: BME280 sensor not found or not ready!
[00:00:00.500] <wrn> sensor_demo: Check wiring: SDA=P0.27, SCL=P0.26
[00:00:00.500] <wrn> sensor_demo: Falling back to simulated sensor data demo...
[00:00:00.500] <inf> sensor_demo: --- Sensor API Demo (simulated data) ---
[00:00:00.500] <inf> sensor_demo:   Mock Temperature: 25.500000 °C
```

## 3.11 扩展：添加自定义传感器

### 3.11.1 在 overlay 中添加另一个 I2C 传感器

```dts
&i2c0 {
    status = "okay";

    bme280: bme280@76 {
        compatible = "bosch,bme280";
        reg = <0x76>;
    };

    /* 添加 SHT3x 温湿度传感器（地址 0x44）*/
    sht3x: sht3x@44 {
        compatible = "sensirion,sht3xd";
        reg = <0x44>;
    };
};
```

### 3.11.2 驱动未内置时的处理

如果 Zephyr 没有你使用的传感器的驱动程序，有两种选择：

1. **编写 Zephyr 驱动**：实现 `sensor_driver_api` 接口，提交到上游
2. **直接使用 I2C API**：绕过 Sensor API，手动读写寄存器

```c
/* 直接使用 I2C API 的示例（仅用于无驱动场景） */
#include <zephyr/drivers/i2c.h>
const struct device *i2c = DEVICE_DT_GET(DT_NODELABEL(i2c0));

uint8_t reg = 0xD0;
uint8_t chip_id;
i2c_write_read(i2c, 0x76, &reg, 1, &chip_id, 1);
printk("Chip ID: 0x%02x\n", chip_id);
```

## 3.12 常见问题排查

| 问题 | 可能原因 | 解决方案 |
|---|---|---|
| `device_is_ready` 返回 false | I2C 总线未使能或 SDA/SCL 引脚冲突 | 确认 overlay 中 `&i2c0 { status = "okay" }` |
| 读取全为 0 | I2C 地址错误 | 用万用表测量 SDO 电平，确认地址是 0x76 还是 0x77 |
| `CONFIG_BME280` 在 menuconfig 中不可见 | 未启用 `CONFIG_SENSOR=y` | 先添加 `CONFIG_SENSOR=y` |
| 编译错误：节点未找到 | overlay 未正确放置 | 确认 `app.overlay` 在项目根目录 |
| 读数不准确 | 传感器需要预热 | BME280 上电后需要 ~2ms 初始化，前几次读数可丢弃 |
| I2C 通信超时 | 上拉电阻缺失或接线不良 | 检查 SDA/SCL 的 4.7kΩ 上拉，确认引脚连接 |

## 3.13 小结

本章介绍了 Zephyr Sensor API 和 I2C 传感器驱动：

- **统一传感器模型**：`sensor_sample_fetch` + `sensor_channel_get` 提供硬件无关的接口
- **Devicetree 绑定**：通过 `compatible` 字符串匹配驱动，`reg` 指定地址
- **app.overlay**：扩展板级设备树以添加外部传感器
- **sensor_value 编码**：val1/val2 的 10^6 小数表示法
- **Kconfig 依赖链**：I2C → SENSOR → BME280
- **BME280 接线**：I2C 地址选择、上拉电阻、电源去耦

下一章将介绍 Zephyr 的日志子系统高级用法、Shell 命令行和 RTT 调试通道。
