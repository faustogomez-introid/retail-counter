APP := retail-counter

# ---- where things are --------------------------------------------------------
# Detected, so the same Makefile builds on the Jetson and on an x86 PC with an
# NVIDIA GPU. Override on the command line if needed, e.g.
#   make NVDS_INSTALL=/opt/nvidia/deepstream/deepstream-7.1 CUDA=/usr/local/cuda-12.6
NVDS_INSTALL ?= $(realpath /opt/nvidia/deepstream/deepstream)
CUDA ?= $(realpath /usr/local/cuda)
ifeq ($(NVDS_INSTALL),)
$(error DeepStream not found at /opt/nvidia/deepstream/deepstream; run make NVDS_INSTALL=<path>)
endif
ifeq ($(CUDA),)
$(error CUDA not found at /usr/local/cuda; run make CUDA=<path>)
endif

NVDS_INCLUDES := $(NVDS_INSTALL)/sources/includes
NVDS_LIB := $(NVDS_INSTALL)/lib
ARCH := $(shell uname -m)

CFLAGS := -Wno-deprecated-declarations
ifeq ($(ARCH),aarch64)
CFLAGS += -DPLATFORM_TEGRA
endif
CFLAGS += -I$(NVDS_INCLUDES)
CFLAGS += -I$(CUDA)/include
CFLAGS += $(shell pkg-config --cflags gstreamer-1.0)

LIBS := $(shell pkg-config --libs gstreamer-1.0)
LIBS += -L$(CUDA)/lib64 -lcudart -lcuda
LIBS += -L$(NVDS_LIB) -lnvdsgst_meta -lnvds_meta -lnvds_yml_parser -lnvds_batch_jpegenc

# ---- Jetson only: JPEG library fix for DeepStream 6.2 on L4T newer than R35.2.1
# DeepStream 6.2's JPEG encoder (libnvds_batch_jpegenc) was built against the
# libnvjpeg of L4T R35.2.1 (JetPack 5.1). On a newer L4T it fails with
# "JPEG parameter struct mismatch: library thinks size is 720, caller expects
# 728" and crashes. Fix: download R35.2.1's libnvjpeg.so into third_party/
# (not committed: NVIDIA licence) and make the app load it instead of the
# system's. Nothing outside the repo is changed. See docs/LEARNING_PLAN.md §8.
L4T_RELEASE := $(shell sed -n 's/^\# R\([0-9]*\) (release), REVISION: \([0-9.]*\),.*/\1.\2/p' /etc/nv_tegra_release 2>/dev/null)
L4T_SOC := $(shell sed -n 's|^deb .*/jetson/\(t[0-9]*\) .*|\1|p' /etc/apt/sources.list.d/nvidia-l4t-apt-source.list 2>/dev/null)
JPEG_FIX_DIR := third_party/l4t-35.2.1
JPEG_FIX_LIB := $(JPEG_FIX_DIR)/libnvjpeg.so
EXTRA_DEPS :=
ifeq ($(notdir $(NVDS_INSTALL)),deepstream-6.2)
ifneq ($(L4T_RELEASE),)
ifneq ($(L4T_RELEASE),35.2.1)
# DT_RPATH (not RUNPATH) so it also applies to the library DeepStream dlopens.
# $ORIGIN = the folder of the executable, so it works from any directory.
LIBS += -Wl,--disable-new-dtags -Wl,-rpath,'$$ORIGIN/$(JPEG_FIX_DIR)'
EXTRA_DEPS += $(JPEG_FIX_LIB)
endif
endif
endif

LIBS += -Wl,-rpath,$(NVDS_LIB)

SRCS := $(shell find src -name '*.c')
OBJS := $(SRCS:.c=.o)

$(APP): $(OBJS) $(EXTRA_DEPS)
	$(CC) -o $@ $(OBJS) $(LIBS)

%.o: %.c
	$(CC) -c -o $@ $(CFLAGS) $<

$(JPEG_FIX_LIB):
	@echo "L4T $(L4T_RELEASE) + DeepStream 6.2: fetching libnvjpeg.so from L4T R35.2.1 ($(L4T_SOC))"
	@set -e; repo=https://repo.download.nvidia.com/jetson/$(L4T_SOC); \
	tmp=$$(mktemp -d); trap 'rm -rf "$$tmp"' EXIT; \
	deb=$$(curl -fsSL $$repo/dists/r35.2/main/binary-arm64/Packages.gz | gunzip \
	  | awk '/^Package: nvidia-l4t-multimedia$$/{p=1} p && /^Filename:/{print $$2; exit}'); \
	test -n "$$deb"; \
	curl -fsSL -o "$$tmp/mm.deb" "$$repo/$$deb"; \
	dpkg-deb -x "$$tmp/mm.deb" "$$tmp/x"; \
	mkdir -p $(JPEG_FIX_DIR); \
	cp "$$tmp/x/usr/lib/aarch64-linux-gnu/tegra/libnvjpeg.so" $@

clean:
	rm -rf $(OBJS) $(APP)

.PHONY: clean
