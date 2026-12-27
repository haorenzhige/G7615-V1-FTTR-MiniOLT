# Cross-compile the AArch64 userspace helpers for G7615 V1.
# Example:
#   make CC=/root/ZWRT-build/staging_dir/toolchain-aarch64_cortex-a53_gcc-14.3.0_musl/bin/aarch64-openwrt-linux-musl-gcc
CC ?= aarch64-openwrt-linux-musl-gcc
CFLAGS ?= -O2 -static -Wall -Wextra
LDFLAGS ?= -static
STAGING_DIR ?=
ZLIB_CFLAGS ?= $(if $(STAGING_DIR),-I$(STAGING_DIR)/usr/include)
ZLIB_LIBS ?= $(if $(STAGING_DIR),-L$(STAGING_DIR)/usr/lib) -lz

TOOLS := \
	g7615_ux3326_init_stage \
	g7615_ux3326_diag \
	g7615_fpga_txoff \
	g7615_fpga_ploamd_deactivate \
	g7615_tx_heartbeat \
	g7615_i2c_tool \
	g7615_pty_run \
	g7615_miniolt_cal_extract

all: $(TOOLS)

g7615_ux3326_init_stage: g7615_ux3326_init_stage.c
	$(CC) $(CFLAGS) -o $@ $< $(LDFLAGS) -lm

g7615_miniolt_cal_extract: g7615_miniolt_cal_extract.c
	$(CC) $(CFLAGS) $(ZLIB_CFLAGS) -o $@ $< $(LDFLAGS) $(ZLIB_LIBS)

g7615_ux3326_diag: g7615_ux3326_diag.c
	$(CC) $(CFLAGS) -o $@ $< $(LDFLAGS) -lm

$(filter-out g7615_ux3326_init_stage g7615_ux3326_diag g7615_miniolt_cal_extract,$(TOOLS)): %: %.c
	$(CC) $(CFLAGS) -o $@ $< $(LDFLAGS)

clean:
	rm -f $(TOOLS)

.PHONY: all clean
