/*
 * Chapter 03: Sensor API — BME280 环境传感器 (I2C)
 *
 * 演示 Zephyr Sensor API 的标准用法：
 *  - 通过 Devicetree 节点获取传感器设备
 *  - sensor_sample_fetch 触发测量
 *  - sensor_channel_get 读取各通道数据
 */

#include <zephyr/kernel.h>
#include <zephyr/drivers/sensor.h>
#include <zephyr/logging/log.h>

LOG_MODULE_REGISTER(sensor_demo, LOG_LEVEL_INF);

/*
 * 方式一：通过节点标签获取设备（推荐）
 * DT_NODELABEL(bme280) 对应 app.overlay 中的 bme280 节点标签
 */
#define BME280_NODE DT_NODELABEL(bme280)

/*
 * 方式二：通过兼容字符串获取任意已启用设备
 * #define BME280_NODE DT_COMPAT_GET_ANY_STATUS_OKAY(bosch_bme280)
 */

static const struct device *bme280_dev;

/* -------------------------------------------------------------------------- */
/*  辅助函数：将 sensor_value 格式化为易读的浮点数字符串                         */
/* -------------------------------------------------------------------------- */

static void print_sensor_value(const char *label, const char *unit,
			       const struct sensor_value *val)
{
	/*
	 * sensor_value 结构体：
	 *   val1 — 整数部分
	 *   val2 — 小数部分（单位：百万分之一，即 10^-6）
	 *
	 * 例如：温度 23.45°C
	 *   val1 = 23
	 *   val2 = 450000  (0.45 × 10^6)
	 */
	LOG_INF("  %s: %d.%06d %s", label, val->val1,
		val->val2 >= 0 ? val->val2 : -val->val2, unit);
}

/* -------------------------------------------------------------------------- */
/*  传感器数据读取                                                              */
/* -------------------------------------------------------------------------- */

static int read_bme280(void)
{
	struct sensor_value temp, press, humidity;
	int ret;

	/*
	 * 步骤 1：触发传感器测量（fetch）
	 * 对于 I2C 传感器，此函数从传感器寄存器读取最新的转换结果。
	 * 有些传感器需要等待转换完成后再 fetch。
	 */
	ret = sensor_sample_fetch(bme280_dev);
	if (ret < 0) {
		LOG_ERR("Failed to fetch sensor sample: %d", ret);
		return ret;
	}

	/*
	 * 步骤 2：获取各通道数据（channel_get）
	 * 每个通道返回一个 sensor_value 结构体
	 */

	/* 温度 */
	ret = sensor_channel_get(bme280_dev, SENSOR_CHAN_AMBIENT_TEMP, &temp);
	if (ret == 0) {
		print_sensor_value("Temperature", "°C", &temp);
	} else {
		LOG_ERR("Failed to read temperature: %d", ret);
	}

	/* 气压 */
	ret = sensor_channel_get(bme280_dev, SENSOR_CHAN_PRESS, &press);
	if (ret == 0) {
		print_sensor_value("Pressure", "hPa", &press);
	} else {
		LOG_ERR("Failed to read pressure: %d", ret);
	}

	/* 湿度 */
	ret = sensor_channel_get(bme280_dev, SENSOR_CHAN_HUMIDITY, &humidity);
	if (ret == 0) {
		print_sensor_value("Humidity", "%", &humidity);
	} else {
		LOG_ERR("Failed to read humidity: %d", ret);
	}

	return 0;
}

/* -------------------------------------------------------------------------- */
/*  BME280 无连接时的演示回退（模拟传感器数据）                                  */
/* -------------------------------------------------------------------------- */

static void demo_sensor_api_without_hardware(void)
{
	struct sensor_value mock_temp = {
		.val1 = 25,
		.val2 = 500000,   /* 0.5°C */
	};

	LOG_INF("--- Sensor API Demo (simulated data) ---");
	LOG_INF("This demonstrates the sensor_value struct format:");
	print_sensor_value("Mock Temperature", "°C", &mock_temp);

	LOG_INF("sensor_value.val1 = %d  (integer part)", mock_temp.val1);
	LOG_INF("sensor_value.val2 = %d  (fractional part, in millionths)",
		mock_temp.val2);
	LOG_INF("Actual value = val1 + val2/1000000 = %d.%06d",
		mock_temp.val1,
		mock_temp.val2 >= 0 ? mock_temp.val2 : -mock_temp.val2);
}

/* -------------------------------------------------------------------------- */
/*  主函数                                                                     */
/* -------------------------------------------------------------------------- */

int main(void)
{
	LOG_INF("=== nRF52840 Zephyr Tutorial - Chapter 03 ===");
	LOG_INF("Sensor API Demo: BME280 via I2C0");

	/*
	 * 方法 1：通过节点标识符获取设备
	 * DEVICE_DT_GET 在编译时解析设备树节点，返回 const struct device *
	 */
	bme280_dev = DEVICE_DT_GET(BME280_NODE);

	/*
	 * 方法 2：通过兼容字符串获取设备（运行时查找）
	 * bme280_dev = DEVICE_DT_GET_ANY(bosch_bme280);
	 *
	 * 两种方法等价，方法 1 在编译时绑定，效率更高。
	 */

	if (!device_is_ready(bme280_dev)) {
		LOG_WRN("BME280 sensor not found or not ready!");
		LOG_WRN("Check wiring: SDA=P0.27, SCL=P0.26 on nRF52840 DK");
		LOG_WRN("Falling back to simulated sensor data demo...\n");

		demo_sensor_api_without_hardware();

		LOG_INF("\nConnect a BME280 sensor to I2C0 and restart to see "
			"real readings.");
		return 0;
	}

	LOG_INF("BME280 sensor found and ready!");

	/*
	 * 可选：读取传感器属性
	 * 有些驱动支持获取传感器名称、供应商、采样频率等信息
	 */
	LOG_INF("Sensor name: %s",
		bme280_dev->name ? bme280_dev->name : "unknown");

	while (1) {
		LOG_INF("--- Reading BME280 ---");
		read_bme280();

		/* 每 2 秒读取一次 */
		k_msleep(2000);
	}

	return 0;
}
