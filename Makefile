APP := retail-counter

NVDS_INSTALL := /opt/nvidia/deepstream/deepstream-6.2
NVDS_INCLUDES := $(NVDS_INSTALL)/sources/includes
NVDS_LIB := $(NVDS_INSTALL)/lib
CUDA := /usr/local/cuda-11.4

CFLAGS := -DPLATFORM_TEGRA -Wno-deprecated-declarations
CFLAGS += -I$(NVDS_INCLUDES)
CFLAGS += -I$(CUDA)/include
CFLAGS += $(shell pkg-config --cflags gstreamer-1.0)

# nvdsgst_meta / nvds_meta / nvds_yml_parser not used until inference +
# probe land, but including them now keeps this Makefile stable as the
# project grows.
LIBS := $(shell pkg-config --libs gstreamer-1.0)
LIBS += -L$(CUDA)/lib64 -lcudart -lcuda
LIBS += -L$(NVDS_LIB) -lnvdsgst_meta -lnvds_meta -lnvds_yml_parser
LIBS += -Wl,-rpath,$(NVDS_LIB)

SRCS := $(shell find src -name '*.c')
OBJS := $(SRCS:.c=.o)

$(APP): $(OBJS)
	$(CC) -o $@ $(OBJS) $(LIBS)

%.o: %.c
	$(CC) -c -o $@ $(CFLAGS) $<

clean:
	rm -rf $(OBJS) $(APP)
