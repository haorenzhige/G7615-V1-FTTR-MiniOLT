// SPDX-License-Identifier: GPL-2.0
/*
 * Extract the per-unit UX3326 calibration blob from the G7615 V1
 * "parameter tags" JFFS2 MTD partition.
 *
 * The blob is stored as a 1344-byte JFFS2 file (zlib compressed).  It is
 * unique to each unit, so a shareable firmware must read it from the target
 * device's own flash instead of embedding a donor blob.
 *
 * Usage: g7615_miniolt_cal_extract [mtd_dev] [out_file]
 * Defaults: /dev/mtd2 -> /tmp/g7615_bob_ux3326.bin
 */
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include <zlib.h>

#define JFFS2_MAGIC		0x1985U
#define JFFS2_NODETYPE_INODE	0xE002U
#define CAL_SIZE		1344U
#define MTD_READ_SIZE		(2U * 1024U * 1024U)

static uint32_t jffs2_crc(const uint8_t *buf, size_t len)
{
	uint32_t crc = 0;
	size_t i;
	int b;

	for (i = 0; i < len; i++) {
		crc ^= buf[i];
		for (b = 0; b < 8; b++)
			crc = (crc >> 1) ^ ((crc & 1U) ? 0xEDB88320U : 0U);
	}
	return crc;
}

static uint32_t le32(const uint8_t *p)
{
	return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
	       ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static uint16_t le16(const uint8_t *p)
{
	return (uint16_t)p[0] | ((uint16_t)p[1] << 8);
}

static int try_inode(const uint8_t *buf, size_t size, size_t off,
		     uint8_t *out, uint32_t *version_out, uint32_t *ino_out)
{
	uint32_t total, hcrc, ino, ver, mode, isize, offset, csize, dsize;
	uint32_t data_crc, node_crc;
	uint16_t uid, gid, flags;
	uint8_t compr, usercompr;
	uint8_t tmp[CAL_SIZE];
	unsigned long dlen = sizeof(tmp);
	uint32_t stored_inner;

	if (off + 68 > size)
		return 0;
	if (le16(buf + off) != JFFS2_MAGIC ||
	    le16(buf + off + 2) != JFFS2_NODETYPE_INODE)
		return 0;
	total = le32(buf + off + 4);
	hcrc = le32(buf + off + 8);
	if (total < 68 || total > 0x10000 || off + total > size)
		return 0;
	if (jffs2_crc(buf + off, 8) != hcrc)
		return 0;

	ino = le32(buf + off + 12);
	ver = le32(buf + off + 16);
	mode = le32(buf + off + 20);
	uid = le16(buf + off + 24);
	gid = le16(buf + off + 26);
	isize = le32(buf + off + 28);
	offset = le32(buf + off + 44);
	csize = le32(buf + off + 48);
	dsize = le32(buf + off + 52);
	compr = buf[off + 56];
	usercompr = buf[off + 57];
	flags = le16(buf + off + 58);
	data_crc = le32(buf + off + 60);
	node_crc = le32(buf + off + 64);
	(void)mode; (void)uid; (void)gid; (void)flags; (void)usercompr;

	if (isize != CAL_SIZE || dsize != CAL_SIZE || offset != 0 ||
	    csize == 0 || 68U + csize > total)
		return 0;
	if (jffs2_crc(buf + off + 12, 48) != node_crc)
		return 0;
	if (jffs2_crc(buf + off + 68, csize) != data_crc)
		return 0;
	if (compr != 6)		/* JFFS2_COMPR_ZLIB */
		return 0;
	if (uncompress(tmp, &dlen, buf + off + 68, csize) != Z_OK ||
	    dlen != CAL_SIZE)
		return 0;
	stored_inner = le32(tmp + CAL_SIZE - 4);
	if (crc32(0L, tmp, CAL_SIZE - 4) != stored_inner)
		return 0;
	memcpy(out, tmp, CAL_SIZE);
	*version_out = ver;
	*ino_out = ino;
	(void)mode;
	return 1;
}

int main(int argc, char **argv)
{
	const char *mtd = argc > 1 ? argv[1] : "/dev/mtd2";
	const char *outpath = argc > 2 ? argv[2] : "/tmp/g7615_bob_ux3326.bin";
	uint8_t *buf, best[CAL_SIZE];
	uint32_t best_ver = 0, best_ino = 0;
	ssize_t n, got = 0;
	size_t off;
	int fd, ofd, found = 0;

	fd = open(mtd, O_RDONLY | O_CLOEXEC);
	if (fd < 0) {
		fprintf(stderr, "cal_extract: open %s: %s\n", mtd, strerror(errno));
		return 1;
	}
	buf = malloc(MTD_READ_SIZE);
	if (!buf) {
		close(fd);
		return 1;
	}
	while (got < (ssize_t)MTD_READ_SIZE) {
		n = read(fd, buf + got, MTD_READ_SIZE - got);
		if (n < 0) {
			if (errno == EINTR)
				continue;
			fprintf(stderr, "cal_extract: read %s: %s\n", mtd,
				strerror(errno));
			free(buf);
			close(fd);
			return 1;
		}
		if (n == 0)
			break;
		got += n;
	}
	close(fd);
	fprintf(stderr, "cal_extract: read %zd bytes from %s\n", got, mtd);
	for (off = 0; off + 68 <= (size_t)got; off += 4) {
		uint8_t candidate[CAL_SIZE];
		uint32_t ver, ino;

		if (!try_inode(buf, (size_t)got, off, candidate, &ver, &ino))
			continue;
		fprintf(stderr,
			"cal_extract: valid node at 0x%zx ino=%u ver=%u\n",
			off, ino, ver);
		if (!found || ver > best_ver) {
			memcpy(best, candidate, CAL_SIZE);
			best_ver = ver;
			best_ino = ino;
			found = 1;
		}
	}
	free(buf);
	if (!found) {
		fprintf(stderr,
			"cal_extract: no CRC-valid %u-byte UX3326 blob in %s\n",
			CAL_SIZE, mtd);
		return 1;
	}
	ofd = open(outpath, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
	if (ofd < 0) {
		fprintf(stderr, "cal_extract: open %s: %s\n", outpath,
			strerror(errno));
		return 1;
	}
	if (write(ofd, best, CAL_SIZE) != (ssize_t)CAL_SIZE) {
		fprintf(stderr, "cal_extract: write %s failed\n", outpath);
		close(ofd);
		return 1;
	}
	close(ofd);
	printf("cal_extract: wrote %u bytes (ino=%u ver=%u) to %s\n",
	       CAL_SIZE, best_ino, best_ver, outpath);
	printf("cal_extract: final crc32=0x%08x\n", le32(best + CAL_SIZE - 4));
	return 0;
}
