/*
 * Chapter 04: Logging + Shell + RTT on nRF52840 DK
 *
 * Demonstrates:
 *  - Zephyr Logging subsystem (multi-level, deferred mode)
 *  - Custom Shell commands via SHELL_CMD_ARG
 *  - RTT (Real-Time Transfer) as log and shell backend
 */

#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/shell/shell.h>

/* 注册日志模块，日志级别为 INF。
 * 要启用 DBG 级别，请设置 CONFIG_LOG_DEFAULT_LEVEL=4 或
 * LOG_MODULE_REGISTER(log_demo, LOG_LEVEL_DBG); */
LOG_MODULE_REGISTER(log_demo, LOG_LEVEL_INF);

/* -------------------------------------------------------------------------- */
/*  周期日志：每 3 秒输出系统运行时间                                            */
/* -------------------------------------------------------------------------- */

static void periodic_log_handler(struct k_work *work);

K_WORK_DELAYABLE_DEFINE(periodic_log, periodic_log_handler);

static void periodic_log_handler(struct k_work *work)
{
	LOG_INF("System uptime: %lld ms", k_uptime_get());
	k_work_schedule(&periodic_log, K_SECONDS(3));
}

/* -------------------------------------------------------------------------- */
/*  Shell 命令：demo led <on|off>                                              */
/* -------------------------------------------------------------------------- */

static int cmd_demo(const struct shell *sh, size_t argc, char **argv)
{
	/*
	 * 子命令分发模式：argv[0] = "demo", argv[1] = "led" 或 "info"
	 *
	 * shell 框架已解析空格分隔的参数：
	 *   "demo led on"  → argc=3, argv={"demo","led","on"}
	 *   "demo info"    → argc=2, argv={"demo","info"}
	 */

	if (argc < 2) {
		shell_help(sh);
		return -EINVAL;
	}

	/* --- 子命令：demo led on|off --- */
	if (strcmp(argv[1], "led") == 0) {
		if (argc < 3) {
			shell_print(sh, "Usage: demo led <on|off>");
			return -EINVAL;
		}

		if (strcmp(argv[2], "on") == 0) {
			LOG_INF("Shell command: LED turned ON (simulated)");
			shell_print(sh, "LED is now ON");
			/* 实际项目中使用 gpio_pin_set_dt(&led, 1); */
		} else if (strcmp(argv[2], "off") == 0) {
			LOG_INF("Shell command: LED turned OFF (simulated)");
			shell_print(sh, "LED is now OFF");
			/* 实际项目中使用 gpio_pin_set_dt(&led, 0); */
		} else {
			shell_print(sh, "Unknown LED state: %s. Use 'on' or 'off'.",
				    argv[2]);
			return -EINVAL;
		}
		return 0;
	}

	/* --- 子命令：demo info --- */
	if (strcmp(argv[1], "info") == 0) {
		shell_print(sh, "=== System Info ===");
		shell_print(sh, "Kernel Version: %s", KERNEL_VERSION_STRING);
		shell_print(sh, "Board:          %s", CONFIG_BOARD);
		shell_print(sh, "Uptime:         %lld ms", k_uptime_get());
		shell_print(sh, "Log Mode:       Deferred");
		shell_print(sh, "Shell Backend:  RTT");

		/* 演示多级日志宏 */
		LOG_DBG("This is a DEBUG level message (may be filtered)" );
		LOG_INF("This is an INFO level message");
		LOG_WRN("This is a WARNING level message");
		LOG_ERR("This is an ERROR level message");

		shell_print(sh, "All log levels demonstrated. Check RTT log output.");
		return 0;
	}

	/* 未知子命令 */
	shell_print(sh, "Unknown subcommand: %s", argv[1]);
	shell_help(sh);
	return -EINVAL;
}

/*
 * 注册 shell 命令：
 *   SHELL_CMD_ARG(name, subdirectory, help_string, handler, min_args, max_args)
 *
 *   - name: 命令名（用户输入的第一个 token）
 *   - subdirectory: NULL 表示注册到根目录
 *   - help_string: 在 "help" 输出中显示的描述
 *   - handler: 命令处理函数
 *   - min_args: 必需的最小参数个数（包括命令名本身）
 *   - max_args: 允许的最大参数个数（0 表示不限制）
 */
SHELL_CMD_ARG(demo, NULL,
	      "Demo commands:\n"
	      "  demo led <on|off>  : Simulate LED control\n"
	      "  demo info          : Show system information",
	      cmd_demo, 2, 0);

/* -------------------------------------------------------------------------- */
/*  主函数                                                                     */
/* -------------------------------------------------------------------------- */

int main(void)
{
	LOG_INF("=== nRF52840 Zephyr Tutorial - Chapter 04 ===");
	LOG_INF("Logging + Shell + RTT Demo");
	LOG_INF("Kernel version: %s", KERNEL_VERSION_STRING);
	LOG_INF("Board: %s", CONFIG_BOARD);

	/*
	 * 演示多级日志：
	 * 由于 LOG_MODULE_REGISTER 设置为 LOG_LEVEL_INF，
	 * LOG_DBG 消息默认不会输出。
	 * 在 prj.conf 中设置 CONFIG_LOG_DEFAULT_LEVEL=4 可启用所有级别。
	 */
	LOG_DBG("Debug message (will not appear with default INF level)");
	LOG_INF("Info message — always visible");
	LOG_WRN("Warning message — visible");
	LOG_ERR("Error message (simulated, no actual error)");

	LOG_INF("Shell ready. Type 'help' or press Tab in RTT Viewer.");
	LOG_INF("Available custom commands: demo led on|off, demo info");

	/* 启动周期性日志工作 */
	k_work_schedule(&periodic_log, K_SECONDS(3));

	/* 永久睡眠 — shell 由独立的 shell 线程处理 */
	k_sleep(K_FOREVER);
	return 0;
}
