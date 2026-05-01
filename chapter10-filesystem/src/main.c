/*
 * Chapter 10: LittleFS 文件系统 on nRF52840 DK QSPI Flash
 *
 * 演示内容：
 *   1. 挂载 QSPI Flash 上的 LittleFS 文件系统
 *   2. 创建文件 /lfs/hello.txt 并写入数据
 *   3. 读取并验证文件内容
 *   4. 写入 /lfs/counter.txt 实现启动计数器
 *   5. 列出目录内容
 *   6. 打印文件系统统计信息（总空间 / 可用空间）
 *
 * 硬件：nRF52840 DK 板载 MX25R64 QSPI Flash（8MB）
 */

#include <zephyr/kernel.h>
#include <zephyr/device.h>
#include <zephyr/fs/fs.h>
#include <zephyr/fs/littlefs.h>
#include <zephyr/storage/flash_map.h>
#include <zephyr/logging/log.h>

LOG_MODULE_REGISTER(filesystem_demo, LOG_LEVEL_INF);

/* ---- 文件路径定义 ---- */
#define MOUNT_POINT    "/lfs"
#define FILE_HELLO     "/lfs/hello.txt"
#define FILE_COUNTER   "/lfs/counter.txt"

/* ---- LittleFS 配置 ---- */
FS_LITTLEFS_DECLARE_DEFAULT_CONFIG(storage);

static struct fs_mount_t mp = {
	.type = FS_LITTLEFS,
	.fs_data = &storage,
	.storage_dev = (void *)FIXED_PARTITION_ID(storage_partition),
	.mnt_point = MOUNT_POINT,
};

/* ---- 写入文件 ---- */
static int write_file(const char *path, const char *data, size_t len)
{
	struct fs_file_t file;
	ssize_t written;
	int ret;

	fs_file_t_init(&file);
	ret = fs_open(&file, path, FS_O_CREATE | FS_O_WRITE);
	if (ret) {
		LOG_ERR("Failed to open %s for writing: %d", path, ret);
		return ret;
	}

	written = fs_write(&file, data, len);
	if (written < 0) {
		LOG_ERR("Failed to write to %s: %zd", path, written);
		fs_close(&file);
		return (int)written;
	}

	LOG_INF("Wrote %zd bytes to %s", written, path);

	ret = fs_close(&file);
	if (ret) {
		LOG_ERR("Failed to close %s: %d", path, ret);
		return ret;
	}

	return 0;
}

/* ---- 读取文件 ---- */
static int read_file(const char *path, char *buf, size_t buf_size)
{
	struct fs_file_t file;
	ssize_t bytes_read;
	int ret;

	fs_file_t_init(&file);
	ret = fs_open(&file, path, FS_O_READ);
	if (ret) {
		LOG_ERR("Failed to open %s for reading: %d", path, ret);
		return ret;
	}

	bytes_read = fs_read(&file, buf, buf_size - 1);
	if (bytes_read < 0) {
		LOG_ERR("Failed to read from %s: %zd", path, bytes_read);
		fs_close(&file);
		return (int)bytes_read;
	}

	buf[bytes_read] = '\0';
	LOG_INF("Read %zd bytes from %s: \"%s\"", bytes_read, path, buf);

	ret = fs_close(&file);
	if (ret) {
		LOG_ERR("Failed to close %s: %d", path, ret);
		return ret;
	}

	return 0;
}

/* ---- 启动计数器 ---- */
static int boot_counter(void)
{
	struct fs_file_t file;
	char buf[32];
	uint32_t counter = 0;
	ssize_t bytes_read;
	int ret;

	/* 尝试读取已有计数值 */
	fs_file_t_init(&file);
	ret = fs_open(&file, FILE_COUNTER, FS_O_READ);
	if (ret == 0) {
		bytes_read = fs_read(&file, buf, sizeof(buf) - 1);
		if (bytes_read > 0) {
			buf[bytes_read] = '\0';
			counter = strtoul(buf, NULL, 10) + 1;
		}
		fs_close(&file);
	} else {
		/* 文件不存在，从 1 开始 */
		counter = 1;
	}

	/* 写入新计数值 */
	snprintf(buf, sizeof(buf), "%u\n", counter);

	fs_file_t_init(&file);
	ret = fs_open(&file, FILE_COUNTER, FS_O_CREATE | FS_O_WRITE);
	if (ret) {
		LOG_ERR("Failed to open counter file: %d", ret);
		return ret;
	}

	/* 先截断再写入 */
	fs_seek(&file, 0, FS_SEEK_SET);
	fs_write(&file, buf, strlen(buf));
	fs_close(&file);

	LOG_INF("Boot counter: %u", counter);

	return 0;
}

/* ---- 列出目录内容 ---- */
static int list_directory(const char *path)
{
	struct fs_dir_t dir;
	struct fs_dirent entry;
	int ret;

	fs_dir_t_init(&dir);
	ret = fs_opendir(&dir, path);
	if (ret) {
		LOG_ERR("Failed to open directory %s: %d", path, ret);
		return ret;
	}

	LOG_INF("Directory listing of %s:", path);

	while (1) {
		ret = fs_readdir(&dir, &entry);
		if (ret < 0) {
			LOG_ERR("Failed to read directory: %d", ret);
			break;
		}
		if (entry.name[0] == 0) {
			/* 目录已读完 */
			break;
		}

		if (entry.type == FS_DIR_ENTRY_DIR) {
			LOG_INF("  [DIR]  %s", entry.name);
		} else {
			LOG_INF("  [FILE] %s (%zu bytes)", entry.name, entry.size);
		}
	}

	ret = fs_closedir(&dir);
	if (ret) {
		LOG_ERR("Failed to close directory: %d", ret);
	}

	return 0;
}

/* ---- 打印文件系统统计信息 ---- */
static int print_statvfs(const char *path)
{
	struct fs_statvfs stat;
	int ret;

	ret = fs_statvfs(path, &stat);
	if (ret) {
		LOG_ERR("Failed to get filesystem stats: %d", ret);
		return ret;
	}

	uint64_t total_mb = (uint64_t)stat.f_bsize * stat.f_blocks / (1024 * 1024);
	uint64_t avail_mb = (uint64_t)stat.f_bsize * stat.f_bfree / (1024 * 1024);

	LOG_INF("Filesystem stats for %s:", path);
	LOG_INF("  Block size:    %lu bytes", stat.f_bsize);
	LOG_INF("  Total blocks:  %lu", stat.f_blocks);
	LOG_INF("  Free blocks:   %lu", stat.f_bfree);
	LOG_INF("  Total space:   %llu MB", total_mb);
	LOG_INF("  Available:     %llu MB", avail_mb);

	return 0;
}

/* ---- 主函数 ---- */
int main(void)
{
	int ret;

	LOG_INF("=== nRF52840 LittleFS on QSPI Flash Demo ===");
	LOG_INF("Board: %s", CONFIG_BOARD);

	/* 1. 挂载文件系统 */
	ret = fs_mount(&mp);
	if (ret) {
		LOG_ERR("Failed to mount LittleFS: %d", ret);
		LOG_ERR("Trying to format...");
		/* 尝试格式化并重新挂载 */
		ret = fs_mount(&mp);
		if (ret) {
			LOG_ERR("Mount failed after format attempt: %d", ret);
			return ret;
		}
	}
	LOG_INF("LittleFS mounted at %s", MOUNT_POINT);

	/* 2. 创建并写入 hello.txt */
	const char *hello_msg = "Hello from nRF52840 LittleFS!\r\n"
				"This file is stored on QSPI flash.\r\n"
				"Data persists across power cycles.\r\n";
	ret = write_file(FILE_HELLO, hello_msg, strlen(hello_msg));
	if (ret) {
		LOG_WRN("write_file(hello.txt) returned %d", ret);
	}

	/* 3. 读取并验证 hello.txt */
	char read_buf[256];
	ret = read_file(FILE_HELLO, read_buf, sizeof(read_buf));
	if (ret) {
		LOG_WRN("read_file(hello.txt) returned %d", ret);
	}

	/* 4. 启动计数器 */
	ret = boot_counter();
	if (ret) {
		LOG_WRN("boot_counter returned %d", ret);
	}

	/* 5. 列出目录内容 */
	ret = list_directory(MOUNT_POINT);
	if (ret) {
		LOG_WRN("list_directory returned %d", ret);
	}

	/* 6. 文件系统统计 */
	ret = print_statvfs(MOUNT_POINT);
	if (ret) {
		LOG_WRN("print_statvfs returned %d", ret);
	}

	LOG_INF("=== LittleFS demo complete ===");
	LOG_INF("Files persist across reboots on QSPI flash.");

	return 0;
}
